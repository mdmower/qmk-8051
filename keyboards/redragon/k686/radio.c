/* SPDX-License-Identifier: GPL-2.0-or-later */

/*
 * The link to the radio: the EUART in mode 1 (8 data bits, 1 stop bit) on TXD P5.5 and RXD P5.6, at
 * 24 MHz / (16 * 5 + 12) = 260870 baud, and two more lines. The MCU drives P0.2 low while it sends a frame, and the
 * radio holds P4.7 low while it sends one; the MCU starts a frame only while P4.7 is high. These are the stock
 * firmware's settings and line states.
 *
 * A frame to the radio is 0x01, a command, its parameters, and a checksum: 0x55 minus the sum of the bytes before it.
 * Commands without a report have three parameters. A frame from the radio starts with its type. A reply to a command
 * (type 2: 02, the command, 00, the data) and type 8 end with the same checksum.
 *
 * The timing and the order of the frames are those of the stock firmware.
 */

#include <stddef.h>
#include "radio.h"
#include "mcs51_isr.h"
#include "timer.h"
#include "wait.h"

/* P0.2 in P0CR */
#define REQUEST_BIT 0x04
#define RADIO_TX_TIMEOUT_MS 10
#define TX_MAX 32

/* The BT names: type 0 for BT 5.0 (BLE), type 1 for BT 3.0. Each name frame has 32 bytes, with room for 27. The
 * stock firmware sends them at start-up and waits about 32 ms after each before the next frame. */
#define NAME_FRAME 32
#define NAME_WAIT_MS 32
static __code const char name_bt5[] = "K686 Eisa Pro BT5.0";
static __code const char name_bt3[] = "K686 Eisa Pro BT3.0";
_Static_assert(sizeof(name_bt5) - 1 <= NAME_FRAME - 5 && sizeof(name_bt3) - 1 <= NAME_FRAME - 5, "BT names: at most 27 bytes");

/* Frames to the radio, without the checksum */
#define SHORT_FRAME 5     /* 01, the command, three parameters */
#define KEYBOARD_FRAME 29 /* 01 02, the modifiers, 5 key codes, 00, a bitmap of usages 0x00-0x9F */
#define EXTRA_FRAME 12    /* 01 03, the consumer usage (low byte first), the system bits, 7 bytes 0 */
#define KEY_CODES 3
#define BITMAP 9
#define BITMAP_LEN 20
_Static_assert(BITMAP + BITMAP_LEN == KEYBOARD_FRAME, "KEYBOARD_FRAME: the bitmap ends the frame");

#define CMD_LINK 0x01
#define CMD_KEYBOARD 0x02
#define CMD_EXTRA 0x03
#define CMD_RESET 0x04
#define CMD_STATUS 0x06
#define CMD_NAME 0x09
#define CMD_SLEEP 0x0B
#define CMD_SLEEP_LINKED 0x0C
#define CMD_BATTERY 0x0D
#define CMD_OFF 0x0E
#define CMD_ACK3 0xF0
#define CMD_ACK8 0xF1

#define STATUS_INTERVAL_MS 200
/* Report frames start at least this far apart. The stock firmware sends at most one per scan frame of 2 ms at 2.4G and
 * one per four at BT. */
#define FRAME_INTERVAL_24G_MS 2
#define FRAME_INTERVAL_BT_MS 8
/* The OFF frame starts at least this long after the last report frame: the stock firmware waits about 13 ms after it
 * releases the keys. */
#define OFF_WAIT_MS 13
#define QUEUE_LEN 6
/* After all keys are released: a report with ErrorRollOver (0x01), the empty report GUARD_EMPTY_MS later, and the next
 * ErrorRollOver report GUARD_ROLLOVER_MS after that, GUARD_ROUNDS times */
#define ERROR_ROLLOVER 0x01
#define GUARD_EMPTY_MS 20
#define GUARD_ROLLOVER_MS 100
#define GUARD_ROUNDS 3
#define RESET_REPLY_MS 200
/* Stock firmware sleep/wake timings: before idle sleep, wait about 154 ms after releasing keys, then send
 * `01 0C 08 07 00` and `01 0B 00` in link state 3, or `01 0B 01` in other states, waiting about 13 ms after each
 * frame. On wake, drive P0.2 low and wait about 13 ms. */
#define SLEEP_RELEASE_MS 154
#define SLEEP_FRAME_MS 13

/*
 * The battery percent on battery, as in the stock firmware: (value - 715) * 10 / 22, limited to 0-100, so 935 is
 * 100 %. It is computed at every sixth status reply, and at the next one at start-up, after a change of mode, and after
 * a type 3 frame, where the result replaces the percent and is sent to the radio also when it is the same. Otherwise a
 * result PERCENT_JUMP or more away replaces it, a smaller rise is ignored, and a smaller drop lowers it by one once that
 * many results in a row have been below it: percent_steps[] by the difference / 10.
 */
#define BATTERY_EMPTY 715
#define BATTERY_FULL 935
#define BATTERY_START 934
#define PERCENT_REPLIES 6
#define PERCENT_JUMP 30
static __code const uint8_t percent_steps[4] = {20, 10, 5, 2};

/* Frames that wait for the link: acknowledgments, the link, the two frames of the change to OFF, and the battery
 * percent */
#define CTRL_ACK3 0x01
#define CTRL_ACK8 0x02
#define CTRL_LINK 0x04
#define CTRL_OFF 0x08
#define CTRL_SLEEP 0x10
#define CTRL_BATTERY 0x20
/* Report frames that did not fit the queue: their current state is queued once an entry is free. */
#define PENDING_KEYBOARD 0x01
#define PENDING_EXTRA 0x02

#ifdef RADIO_STATS_ENABLE
__xdata radio_stats_t radio_stats;
#endif
__xdata uint8_t radio_frame[RADIO_RX_MAX];
__xdata uint8_t radio_frame_len;
__xdata uint8_t  radio_host_leds;
__xdata uint8_t  radio_link;
__xdata uint16_t radio_battery = BATTERY_START;
__xdata uint8_t  radio_percent = RADIO_NO_PERCENT;
__xdata bool     radio_type8;

/* Status replies until the next computation of the percent; computations in a row with a result below the percent;
 * the next result replaces the percent */
static __xdata uint8_t percent_wait = 1;
static __xdata uint8_t percent_count;
static __xdata bool    percent_direct;
static __xdata bool    usb_power;
#ifdef RADIO_BATTERY_MOCK
static __xdata bool mock;
#    define MOCK_ON mock
#else
#    define MOCK_ON 0
#endif

static __xdata uint8_t          tx_buf[TX_MAX];
static volatile __xdata uint8_t tx_busy;
static __xdata uint16_t         tx_time;

/* The start-up names: 1 and 2 after each name frame, 3 once NAME_WAIT_MS has passed after the second, when other frames
 * may follow */
static __xdata uint8_t  names_sent;
static __xdata uint16_t name_time;

/* The handler fills one half of rx_buf while radio_task() reads the other. */
static __xdata uint8_t rx_buf[2 * RADIO_RX_MAX];

/* The indices that the handler uses are in direct RAM, since the handler delays the PWM0 handler and xdata access
 * takes longer. rx_base is 0 or RADIO_RX_MAX, the half of rx_buf that the handler fills. */
static __data uint8_t   tx_len;
static __data uint8_t   tx_pos;
static __data uint8_t   rx_base;
volatile __data uint8_t radio_rx_len;

static __xdata uint8_t  mode;
static __xdata uint8_t  channel;
static __xdata uint8_t  link_pair;
static __xdata uint8_t  ctrl;
static __xdata uint16_t status_time;
/* A status request has no reply yet, and the reply that comes is to a request sent before the last link frame */
static __xdata bool status_wait;
static __xdata bool status_stale;

static __xdata uint8_t  queue[QUEUE_LEN][KEYBOARD_FRAME];
static __xdata uint8_t  queue_len[QUEUE_LEN];
static __xdata uint8_t  queue_head;
static __xdata uint8_t  queue_count;
static __xdata uint16_t report_time;
/* Of the last radio mode, so that the reports queued before the change to OFF keep it */
static __xdata uint8_t frame_interval = FRAME_INTERVAL_24G_MS;

/* The current state of the keyboard and of the extra keys, as frames. keyboard_frame has its first two bytes from
 * radio_init() on, since radio_send_nkro() writes only the report bytes. */
static __xdata uint8_t  keyboard_frame[KEYBOARD_FRAME];
static __xdata uint8_t  extra_frame[EXTRA_FRAME];
static __xdata uint16_t consumer_usage;
static __xdata uint8_t  system_bits;
static __xdata uint8_t  pending;

/* Release guard: 0 off, 1 the ErrorRollOver report next, 2 the empty report next */
static __xdata uint8_t  guard_step;
static __xdata uint8_t  guard_rounds;
static __xdata uint16_t guard_time;

/*
 * At priority 3, above PWM0 (2) and USB (1), as in the stock firmware: a received byte waits in SBUF only until the
 * next one has arrived, 38 us later. Each call handles one flag, so that it delays the PWM0 handler as little as
 * possible, and the interrupt is taken again while the other flag is set.
 */
#pragma save
#pragma nooverlay
MCS51_ISR(radio_isr, INT_NO_EUART0) {
    if (RI) {
        RI = 0;
        if (radio_rx_len < RADIO_RX_MAX) {
            rx_buf[(uint8_t)(rx_base + radio_rx_len++)] = SBUF;
        }
    } else if (TI) {
        TI = 0;
        if (++tx_pos < tx_len) {
            SBUF = tx_buf[tx_pos];
        } else {
            P0CR &= ~REQUEST_BIT;
            P0_2    = 1;
            tx_busy = 0;
        }
    }
    /* With PCON.SSTAT set, SCON bits 7-5 are the flags FE, RXOV and TXCOL, which only software clears. */
    if (SCON & 0xE0) {
#ifdef RADIO_STATS_ENABLE
        radio_stats.uart_errors |= SCON & 0xE0;
#endif
        SCON &= 0x1F;
    }
}
#pragma restore

/* Sends tx_buf[0] to tx_buf[len - 2] and the checksum. P0.2 goes low before the first byte, and the handler releases
 * it after the last one: an input without pull-up, with the data bit at 1. */
static void tx_start(uint8_t len) {
    uint8_t i;
    uint8_t sum = 0;

    for (i = 0; i < len - 1; i++) {
        sum += tx_buf[i];
    }
    tx_buf[len - 1] = 0x55 - sum;
    tx_len          = len;
    tx_pos          = 0;
    tx_busy         = 1;
    tx_time         = timer_read();
#ifdef RADIO_STATS_ENABLE
    radio_stats.sent++;
    radio_stats.last_cmd = tx_buf[1];
#endif
    P0_2 = 0;
    P0CR |= REQUEST_BIT;
    SBUF = tx_buf[0];
}

static void tx_check_timeout(void) {
    if (tx_busy && timer_elapsed(tx_time) >= RADIO_TX_TIMEOUT_MS) {
        IEN1 &= ~bES0;
        if (tx_busy) {
            P0CR &= ~REQUEST_BIT;
            P0_2    = 1;
            tx_busy = 0;
#ifdef RADIO_STATS_ENABLE
            radio_stats.timeouts++;
#endif
        }
        IEN1 |= bES0;
    }
}

static void send_short(uint8_t cmd, uint8_t p1, uint8_t p2) {
    tx_buf[0] = 0x01;
    tx_buf[1] = cmd;
    tx_buf[2] = p1;
    tx_buf[3] = p2;
    tx_buf[4] = 0;
    tx_start(SHORT_FRAME + 1);
}

static void send_status(void) {
    send_short(CMD_STATUS, 0, 0);
    status_time = timer_read();
    status_wait = true;
}

/* Without the P4.7 test, as in the stock firmware's start-up name frames */
static void send_name(uint8_t type, const __code char *name) {
    uint8_t i = 0;

    tx_buf[0] = 0x01;
    tx_buf[1] = CMD_NAME;
    tx_buf[2] = type;
    while (name[i]) {
        tx_buf[4 + i] = name[i];
        i++;
    }
    tx_buf[3] = i;
    for (i += 4; i < NAME_FRAME - 1; i++) {
        tx_buf[i] = 0;
    }
    tx_start(NAME_FRAME);
    names_sent++;
    name_time = timer_read();
}

static void clear_keyboard_frame(void) {
    uint8_t i;

    keyboard_frame[0] = 0x01;
    keyboard_frame[1] = CMD_KEYBOARD;
    for (i = 2; i < KEYBOARD_FRAME; i++) {
        keyboard_frame[i] = 0;
    }
}

/* The baud rate generator counts from SBRT = 0x7FFB to 0x7FFF, with SFINE = 12 more system clocks per bit
 * (datasheet 8.5.3). */
void radio_init(void) {
    IEN1 &= ~bES0;
    SCON  = 0x50;
    SBRTH = bSBRTEN | 0x7F;
    SBRTL = 0xFB;
    SFINE = 12;
    TI    = 0;
    RI    = 0;
    PCON |= bSSTAT;
    IPH1 |= bPS0H;
    IPL1 |= bPS0L;
    IEN1 |= bES0;

    clear_keyboard_frame();
    send_name(0, name_bt5);
}

static void percent_restart(void) {
    percent_direct = true;
    percent_wait   = 1;
}

static void percent_update(void) {
    uint8_t p = 100;
    uint8_t d;

    if (MOCK_ON && percent_direct) {
        percent_direct = false;
        ctrl |= CTRL_BATTERY;
    }
    if (usb_power || MOCK_ON) {
        return;
    }
    if (radio_battery < BATTERY_FULL) {
        p = radio_battery <= BATTERY_EMPTY ? 0 : (radio_battery - BATTERY_EMPTY) * 10 / 22;
    }
    if (percent_direct || radio_percent == RADIO_NO_PERCENT) {
        percent_direct = false;
        percent_count  = 0;
        radio_percent  = p;
        ctrl |= CTRL_BATTERY;
        return;
    }
    if (p < radio_percent) {
        d = radio_percent - p;
        if (++percent_count < percent_steps[d < 30 ? d / 10 : 3]) {
            return;
        }
        percent_count = 0;
        if (d < PERCENT_JUMP) {
            p = radio_percent - 1;
        }
    } else {
        percent_count = 0;
        if (p - radio_percent < PERCENT_JUMP) {
            return;
        }
    }
    if (p != radio_percent) {
        radio_percent = p;
        ctrl |= CTRL_BATTERY;
    }
}

static bool checksum_ok(const __xdata uint8_t *f, uint8_t len) {
    uint8_t i;
    uint8_t sum = 0;

    for (i = 0; i < len - 1; i++) {
        sum += f[i];
    }
    return f[len - 1] == (uint8_t)(0x55 - sum);
}

/*
 * Each end at P4.7 high is one frame. A reply to a command (type 2, with the command in byte 1) and type 8 end with the
 * checksum; the status reply (02 06) has 10 bytes and type 8 has 22. In a radio mode, the status reply gives the host
 * LEDs and the link: a link byte other than 0 on the selected channel is the link state, and otherwise the link frame
 * is sent again. A reply to a request sent before the last link frame, and a reply while a link frame waits, show the
 * link before that frame and leave it alone. Each status reply gives the battery value. Type 3 and type 8 frames are
 * acknowledged, and a type 3 frame restarts the percent, as in the stock firmware.
 */
static void parse(const __xdata uint8_t *f, uint8_t n) {
    uint8_t i;
    uint8_t type = f[0];

    for (i = 0; i < n; i++) {
        radio_frame[i] = f[i];
    }
    radio_frame_len = n;
#ifdef RADIO_STATS_ENABLE
    radio_stats.received++;
#endif
    if (type == 2 || type == 8) {
        if (n < 3 || !checksum_ok(f, n) || (type == 2 && f[1] == CMD_STATUS && n != 10) || (type == 8 && n != 22)) {
#ifdef RADIO_STATS_ENABLE
            radio_stats.bad++;
#endif
            return;
        }
    }
    if (mode == RADIO_OFF) {
        return;
    }
    if (type == 2 && f[1] == CMD_STATUS) {
        radio_host_leds = f[3];
        status_wait     = false;
        if (!MOCK_ON) {
            radio_battery = f[6] | (uint16_t)f[7] << 8;
        }
        if (!--percent_wait) {
            percent_wait = PERCENT_REPLIES;
            percent_update();
        }
        if (status_stale) {
            status_stale = false;
        } else if (!(ctrl & CTRL_LINK)) {
            if (f[5] != 0 && f[4] == channel) {
                radio_link = f[5];
            } else {
                radio_link = 0;
                link_pair  = 0;
                ctrl |= CTRL_LINK;
            }
        }
    } else if (type == 3) {
        ctrl |= CTRL_ACK3;
        percent_restart();
    } else if (type == 8) {
        ctrl |= CTRL_ACK8;
        radio_type8 = true;
    }
}

static void end_frame(void) {
    uint8_t base;
    uint8_t n;

    if (radio_rx_len && P4_7) {
        IEN1 &= ~bES0;
        base         = rx_base;
        n            = radio_rx_len;
        rx_base      = base ^ RADIO_RX_MAX;
        radio_rx_len = 0;
        IEN1 |= bES0;
        parse(rx_buf + base, n);
    }
}

static bool queue_add(const __xdata uint8_t *f, uint8_t len) {
    uint8_t i;
    uint8_t slot;

    if (queue_count == QUEUE_LEN) {
        return false;
    }
    slot = queue_head + queue_count;
    if (slot >= QUEUE_LEN) {
        slot -= QUEUE_LEN;
    }
    for (i = 0; i < len; i++) {
        queue[slot][i] = f[i];
    }
    queue_len[slot] = len;
    queue_count++;
    return true;
}

static void queue_pending(void) {
    if ((pending & PENDING_KEYBOARD) && queue_add(keyboard_frame, KEYBOARD_FRAME)) {
        pending &= ~PENDING_KEYBOARD;
    }
    if ((pending & PENDING_EXTRA) && queue_add(extra_frame, EXTRA_FRAME)) {
        pending &= ~PENDING_EXTRA;
    }
}

static void set_bitmap(uint8_t usage) {
    if (usage < BITMAP_LEN * 8) {
        keyboard_frame[BITMAP + (usage >> 3)] |= 1 << (usage & 7);
    }
}

/* Queues the state in keyboard_frame. A report without keys and modifiers starts the release guard, and any other
 * report ends it. */
static void keyboard_changed(bool empty) {
    if (!(pending & PENDING_KEYBOARD) && !queue_add(keyboard_frame, KEYBOARD_FRAME)) {
        pending |= PENDING_KEYBOARD;
    }
    if (empty) {
        guard_step   = 1;
        guard_rounds = GUARD_ROUNDS;
        guard_time   = timer_read() - GUARD_ROLLOVER_MS;
    } else {
        guard_step = 0;
    }
}

static uint8_t radio_keyboard_leds(void) {
    return radio_host_leds;
}

/* The first 5 keys go into the key codes and the sixth into the bitmap, as the stock firmware does with its sixth key. */
static void radio_send_keyboard(report_keyboard_t *report) {
    uint8_t i;
    uint8_t any = report->mods;

    clear_keyboard_frame();
    keyboard_frame[2] = report->mods;
    for (i = 0; i < 5; i++) {
        keyboard_frame[KEY_CODES + i] = report->keys[i];
        any |= report->keys[i];
    }
    if (report->keys[5]) {
        set_bitmap(report->keys[5]);
    }
    any |= report->keys[5];
    keyboard_changed(!any);
}

static bool codes_have(uint8_t usage) {
    uint8_t i;

    for (i = 0; i < 5; i++) {
        if (keyboard_frame[KEY_CODES + i] == usage) {
            return true;
        }
    }
    return false;
}

static bool codes_add(uint8_t usage) {
    uint8_t i;

    for (i = 0; i < 5; i++) {
        if (!keyboard_frame[KEY_CODES + i]) {
            keyboard_frame[KEY_CODES + i] = usage;
            return true;
        }
    }
    return false;
}

/* A held key keeps its place, as in the stock firmware: the key codes hold up to 5 keys in the order of their presses,
 * and the bitmap holds the keys pressed while all 5 were in use. A key that moved between the two would reach the host
 * as a release and a press. QMK's bitmap has the radio's layout: usage n is bit n & 7 of byte n >> 3. */
static void radio_send_nkro(report_nkro_t *report) {
    __xdata uint8_t *bitmap = keyboard_frame + BITMAP;
    uint8_t          i, j, u, now, add;
    uint8_t          any = report->mods;

    for (i = 0; i < 5; i++) {
        u = keyboard_frame[KEY_CODES + i];
        if ((u >> 3) >= NKRO_REPORT_BITS || !(report->bits[u >> 3] & (1 << (u & 7)))) {
            keyboard_frame[KEY_CODES + i] = 0;
        }
    }
    for (i = 0; i < BITMAP_LEN; i++) {
        now = i < NKRO_REPORT_BITS ? report->bits[i] : 0;
        add = now & ~bitmap[i];
        bitmap[i] &= now;
        any |= now;
        for (j = 0; add; j++, add >>= 1) {
            if (add & 1) {
                u = (i << 3) + j;
                if (!codes_have(u) && !codes_add(u)) {
                    bitmap[i] |= 1 << j;
                }
            }
        }
    }
    keyboard_frame[2] = report->mods;
    keyboard_changed(!any);
}

/* The system bits are usages 0x81-0x83 (power down, sleep, wake up), as in the stock firmware's system report. */
static void radio_send_extra(report_extra_t *report) {
    uint8_t i;

    if (report->report_id == REPORT_ID_SYSTEM) {
        system_bits = (report->usage >= SYSTEM_POWER_DOWN && report->usage <= SYSTEM_WAKE_UP) ? 1 << (report->usage - SYSTEM_POWER_DOWN) : 0;
    } else {
        consumer_usage = report->usage;
    }
    extra_frame[0] = 0x01;
    extra_frame[1] = CMD_EXTRA;
    extra_frame[2] = consumer_usage & 0xFF;
    extra_frame[3] = consumer_usage >> 8;
    extra_frame[4] = system_bits;
    for (i = 5; i < EXTRA_FRAME; i++) {
        extra_frame[i] = 0;
    }
    if (!(pending & PENDING_EXTRA) && !queue_add(extra_frame, EXTRA_FRAME)) {
        pending |= PENDING_EXTRA;
    }
}

host_driver_t radio_driver = {
    .keyboard_leds = radio_keyboard_leds,
    .send_keyboard = radio_send_keyboard,
    .send_nkro     = radio_send_nkro,
    .send_mouse    = NULL,
    .send_extra    = radio_send_extra,
#ifdef RAW_ENABLE
    .send_raw_hid = NULL,
#endif
};

/* The next guard report, once the queue is empty and its time has come */
static void guard_task(void) {
    uint8_t wait = guard_step == 1 ? GUARD_ROLLOVER_MS : GUARD_EMPTY_MS;

    if (!guard_step || queue_count || pending || timer_elapsed(guard_time) < wait) {
        return;
    }
    clear_keyboard_frame();
    if (guard_step == 1) {
        keyboard_frame[KEY_CODES] = ERROR_ROLLOVER;
        guard_step                = 2;
    } else {
        guard_step = --guard_rounds ? 1 : 0;
    }
    queue_add(keyboard_frame, KEYBOARD_FRAME);
    keyboard_frame[KEY_CODES] = 0;
    guard_time                = timer_read();
}

/* Sends at most one frame per call: the start-up names and the acknowledgments without the P4.7 test, then the link,
 * the frames of the change to OFF once the reports before them are sent, the battery percent in a radio mode after the
 * link, the status request, and the reports, at least the frame interval of the mode apart. The timer counts whole milliseconds, so a report waits until more than
 * the interval has been counted. */
void radio_task(void) {
    tx_check_timeout();
    end_frame();
    queue_pending();
    guard_task();

    if (tx_busy) {
        return;
    }
    if (names_sent < 3) {
        if (timer_elapsed(name_time) >= NAME_WAIT_MS) {
            if (names_sent == 1) {
                send_name(1, name_bt3);
            } else {
                names_sent = 3;
            }
        }
        return;
    }
    if (ctrl & CTRL_ACK3) {
        ctrl &= ~CTRL_ACK3;
        send_short(CMD_ACK3, 0, 0);
        return;
    }
    if (ctrl & CTRL_ACK8) {
        ctrl &= ~CTRL_ACK8;
        send_short(CMD_ACK8, 0, 0);
        return;
    }
    if (!P4_7) {
        return;
    }
    /* The reports queued before a change of the link, such as the releases of set_mode(), go to the link that ends */
    if ((ctrl & CTRL_LINK) && !queue_count && !pending) {
        ctrl &= ~CTRL_LINK;
        send_short(CMD_LINK, link_pair, channel);
        status_time  = timer_read();
        status_stale = status_wait;
        return;
    }
    if ((ctrl & (CTRL_OFF | CTRL_SLEEP)) && !queue_count && !pending && timer_elapsed(report_time) >= OFF_WAIT_MS) {
        if (ctrl & CTRL_OFF) {
            ctrl &= ~CTRL_OFF;
            send_short(CMD_OFF, 0, 0);
        } else {
            ctrl &= ~CTRL_SLEEP;
            send_short(CMD_SLEEP, 0, 0);
        }
        return;
    }
    if ((ctrl & (CTRL_BATTERY | CTRL_LINK)) == CTRL_BATTERY && mode != RADIO_OFF) {
        ctrl &= ~CTRL_BATTERY;
        send_short(CMD_BATTERY, radio_percent, 0);
        return;
    }
    if (mode != RADIO_OFF && timer_elapsed(status_time) >= STATUS_INTERVAL_MS) {
        send_status();
        return;
    }
    if (queue_count && timer_elapsed(report_time) > frame_interval) {
        uint8_t i;
        uint8_t len = queue_len[queue_head];

        for (i = 0; i < len; i++) {
            tx_buf[i] = queue[queue_head][i];
        }
        tx_start(len + 1);
        report_time = timer_read();
        if (++queue_head == QUEUE_LEN) {
            queue_head = 0;
        }
        queue_count--;
    }
}

bool radio_request_status(void) {
    if (tx_busy || !P4_7 || names_sent < 3) {
        return false;
    }
    send_status();
    return true;
}

void radio_connect(uint8_t ch, bool pair) {
    uint8_t m = ch ? RADIO_BT : RADIO_24G;

    if (m != mode) {
        percent_restart();
    }
    mode           = m;
    frame_interval = ch ? FRAME_INTERVAL_BT_MS : FRAME_INTERVAL_24G_MS;
    channel        = ch;
    link_pair      = pair;
    radio_link     = 0;
    ctrl           = (ctrl & ~(CTRL_OFF | CTRL_SLEEP)) | CTRL_LINK;
}

void radio_disconnect(void) {
    mode            = RADIO_OFF;
    radio_link      = 0;
    radio_host_leds = 0;
    guard_step      = 0;
    ctrl            = (ctrl & ~(CTRL_LINK | CTRL_ACK3 | CTRL_ACK8)) | CTRL_OFF | CTRL_SLEEP;
}

/* Waits up to RESET_REPLY_MS for the link and up to RESET_REPLY_MS for the radio's reply, so that the frame has been
 * sent before a restart. */
void radio_reset_bonds(void) {
    uint16_t t = timer_read();

    while ((tx_busy || !P4_7) && timer_elapsed(t) < RESET_REPLY_MS) {
        tx_check_timeout();
        end_frame();
    }
    if (tx_busy || !P4_7) {
        return;
    }
    radio_frame_len = 0;
    send_short(CMD_RESET, 0x02, 0);
    t = timer_read();
    while (!(radio_frame_len >= 2 && radio_frame[0] == 2 && radio_frame[1] == CMD_RESET) && timer_elapsed(t) < RESET_REPLY_MS) {
        tx_check_timeout();
        end_frame();
    }
}

/* Wait up to RADIO_TX_TIMEOUT_MS for the link to become free, send a short frame if it does, and then wait
 * SLEEP_FRAME_MS. The stock firmware skips these frames if the link is busy. */
static void send_sleep_frame(uint8_t cmd, uint8_t p1, uint8_t p2) {
    uint16_t t = timer_read();

    while ((tx_busy || !P4_7) && timer_elapsed(t) < RADIO_TX_TIMEOUT_MS) {
        tx_check_timeout();
        end_frame();
    }
    if (!tx_busy && P4_7) {
        send_short(cmd, p1, p2);
    }
    t = timer_read();
    while (timer_elapsed(t) < SLEEP_FRAME_MS) {
        tx_check_timeout();
        end_frame();
    }
}

/* Any reports still queued after SLEEP_RELEASE_MS, along with any remaining release guard, are dropped (the stock
 * firmware clears its queue when releasing keys). The sleep frames are chosen from the link state at entry. */
void radio_sleep(void) {
    uint16_t t      = timer_read();
    uint8_t  linked = radio_link == 3;

    while (timer_elapsed(t) < SLEEP_RELEASE_MS) {
        radio_task();
    }
    queue_count = 0;
    pending     = 0;
    guard_step  = 0;
    if (linked) {
        send_sleep_frame(CMD_SLEEP_LINKED, 0x08, 0x07);
    }
    send_sleep_frame(CMD_SLEEP, !linked, 0);
    IEN1 &= ~bES0;
}

/* Any frame the radio was sending when the EUART interrupt was disabled is discarded. P0.2 stays low until the next
 * frame's TX interrupt releases it in radio_isr(). */
void radio_wake(void) {
    radio_rx_len = 0;
    TI           = 0;
    RI           = 0;
    SCON &= 0x1F;
    IEN1 |= bES0;
    P0_2 = 0;
    P0CR |= REQUEST_BIT;
    wait_ms(SLEEP_FRAME_MS);
}

/* At either change the percent is cleared, and after USB power ends the first result comes PERCENT_REPLIES replies
 * later, as in the stock firmware. */
void radio_set_usb_power(bool on) {
    usb_power = on;
    if (!MOCK_ON) {
        radio_percent = RADIO_NO_PERCENT;
        ctrl &= ~CTRL_BATTERY;
    }
    percent_wait = PERCENT_REPLIES;
}

#ifdef RADIO_BATTERY_MOCK
/* The battery value of the percent is rounded up, so that each threshold of the low-battery checks (k686.c) falls
 * between two whole percents. */
void radio_mock_percent(uint8_t percent) {
    mock          = percent != RADIO_NO_PERCENT;
    radio_percent = percent;
    if (mock) {
        radio_battery = BATTERY_EMPTY + ((uint16_t)percent * 22 + 9) / 10;
        ctrl |= CTRL_BATTERY;
    } else {
        percent_restart();
    }
}
#endif
