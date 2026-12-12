/* SPDX-License-Identifier: GPL-2.0-or-later */

/*
 * UART link to the other chip, which handles the slide switches, battery level, LCD, and 2.4G/BT radio.
 *
 * Uses EUART0 in mode 1 (8N1) on P5.5 (TXD) and P5.6 (RXD) at 24 MHz / (16 * 5 + 12) = 260870 baud, plus two control
 * lines:
 * - P4.1: driven low before each 5A frame and released after the last byte.
 * - P0.5: low for replies to the last frame; high for unsolicited 20-byte frames from the other chip, which are
 *   ignored.
 *
 * 5A frame format: [5A, cmd, frame_len, data..., checksum], where checksum = FF - sum(cmd, frame_len, data...). Every
 * 5A frame expects a reply. Commands (timed to match stock firmware): F1 00 (switch positions), A0 00 (battery level),
 * C3 (USB power level), B4 01 (wired mode, sent after the switch moves to OFF), and B6 00 (sent before USB suspend).
 *
 * LCD frames: [50, cmd, data_len, data..., checksum] (same checksum: FF - sum(cmd, data_len, data...)). They expect no
 * reply and skip the P4.1 handshake. The other chip caches each frame's data and renders its screens from it. link.c
 * sends the battery frame automatically, plus anything queued via link_lcd_set() or link_lcd_screen().
 */

#include "link.h"
#include "mcs51_isr.h"
#include "timer.h"
#include "wait.h"

/* P4.1 bit in P4CR */
#define REQUEST_BIT 0x02
/* Bit masks for P0.5 in P0PCR, and for TXD (P5.5) and RXD (P5.6) in P5CR and P5PCR. */
#define P0_5_BIT 0x20
#define TXD_BIT 0x20
#define RXD_BIT 0x40
/* Stock firmware timing: F1 every 420 ms; first byte 1.0-1.2 ms after P4.1 goes low; reply timeout 600 ms after the
 * last byte (30 ms for A0). Because the timer has 1 ms resolution, LINK_WAKE_MS gives a 1-2 ms delay. A 5-byte frame
 * takes ~0.2 ms on the wire. */
#define LINK_POLL_MS 420
#define LINK_WAKE_MS 2
#define LINK_TX_TIMEOUT_MS 10
#define LINK_REPLY_TIMEOUT_MS 600
#define LINK_SHORT_TIMEOUT_MS 30
/* Stock firmware sends A0 3 s after any USB power level change (including startup), then every 10 s. We measure the 10
 * s interval from send rather than reply. */
#define LINK_BATTERY_FIRST_MS 3000
#define LINK_BATTERY_MS 10000
/* Stock firmware holds off LCD frames for 400 ms after startup and blocks 5A frames while any LCD frame is pending in
 * that window. After each LCD frame, it waits two 20 ms ticks (20-40 ms) before sending anything else; we wait a flat
 * 40 ms. */
#define LCD_START_MS 400
#define LCD_SPACING_MS 40
/* The stock firmware samples P4.3 (inferred to be USB power) every 20 ms; a new level takes effect after 10 consecutive
 * samples differ from the current one. Because the level starts unknown, the first level takes effect 200 ms after
 * startup. */
#define USB_POWER_POLL_MS 20
#define USB_POWER_SAMPLES 10

#define FRAME_START 0x5A
#define LCD_FRAME_START 0x50
#define CMD_F1 0xF1
#define CMD_A0 0xA0
#define CMD_C3 0xC3
#define CMD_B4 0xB4
#define CMD_B6 0xB6
#define REQUEST_FRAME 5
/* Expected reply length for C3, B4, and B6 (matches stock). */
#define LINK_REPLY_SHORT 4
/* Longest frame: the LCD battery frame (3 header bytes, 4 data bytes, and the checksum) */
#define TX_MAX 8
/* Reply byte 3 is AA for A0 and other commands, never for F1 (stock firmware 0x3108). */
#define REPLY_OTHER 0xAA

/* Initial battery percentage before the first A0 reply, matching the stock firmware. BATTERY_USB is the charging-bolt
 * bit in the battery frame. */
#define BATTERY_DEFAULT 99
#define BATTERY_FULL 100
#define BATTERY_USB 0x80

/* Queue capacity for LCD_SCREEN frames so menu events arrive in order without being merged. */
#define SCREEN_QUEUE 16
_Static_assert((SCREEN_QUEUE & (SCREEN_QUEUE - 1)) == 0, "SCREEN_QUEUE: a power of 2");

/* Sentinel lcd_value for an unset frame. 0xFF is outside every frame's valid range; link_resume() skips unset frames
 * rather than sending them (a battery value above 100 would select a full-screen image on the other chip). */
#define LCD_UNSET 0xFF

static __code const uint8_t lcd_bit[LCD_COUNT] = {0x01, 0x02, 0x04, 0x08, 0x10};
static __code const uint8_t lcd_cmd[LCD_COUNT] = {0x02, 0x04, 0x13, 0x15, 0x18};
static __code const uint8_t lcd_len[LCD_COUNT] = {2, 4, 1, 2, 1};
enum { STATE_IDLE, STATE_WAKE, STATE_SEND, STATE_REPLY };

__xdata uint8_t link_usb_power;
__xdata uint8_t link_battery;

static __xdata uint8_t          tx_buf[TX_MAX];
static __xdata uint8_t          rx_buf[LINK_RX_MAX];
static volatile __xdata uint8_t tx_busy;
static __xdata uint8_t          state;
static __xdata uint8_t          request; /* command of the 5A frame being sent, or 0 for an LCD frame */
static __xdata uint8_t          reply_len;
static __xdata uint16_t         reply_timeout;
static __xdata uint16_t         poll_time;
static __xdata uint16_t         battery_time;
static __xdata uint16_t         state_time;
static __xdata uint16_t         lcd_time;
static __xdata uint8_t          lcd_sent; /* 1 once the first LCD frame is sent */
static __xdata uint8_t          lcd_pending;
static __xdata uint8_t          lcd_value[LCD_COUNT];
static __xdata uint8_t          screen_queue[SCREEN_QUEUE];
static __xdata uint8_t          screen_head;
static __xdata uint8_t          screen_count;
static __xdata uint16_t         usb_time;
static __xdata uint8_t          usb_samples;
static __xdata uint8_t          usb_notify; /* 1 until the other chip answers C3 */
static __xdata uint8_t          paused;     /* 1 from link_suspend() until link_resume() */
static __xdata uint8_t          b6_pending; /* 1 from link_suspend() until B6 is sent */
static __xdata uint8_t          b4_pending; /* 1 until the other chip replies to B4 */
static __xdata uint8_t          b4_mode;

/* Keep the ISR's indices in direct RAM, since xdata access is slower and this handler delays the PWM0 handler. */
static __data uint8_t          tx_len;
static __data uint8_t          tx_pos;
static volatile __data uint8_t rx_len;

/* Runs at priority 3, above PWM0 (2) and USB (1), matching the stock firmware: a received byte only stays in SBUF until
 * the next byte arrives 38 us later. Each invocation services a single flag to minimize PWM0 latency; if the other flag
 * is also set, the interrupt fires again immediately. */
#pragma save
#pragma nooverlay
MCS51_ISR(link_isr, INT_NO_EUART0) {
    if (RI) {
        RI = 0;
        if (!P0_5 && rx_len < LINK_RX_MAX) {
            rx_buf[rx_len++] = SBUF;
        }
    } else if (TI) {
        TI = 0;
        if (++tx_pos < tx_len) {
            SBUF = tx_buf[tx_pos];
        } else {
            P4CR &= ~REQUEST_BIT;
            tx_busy = 0;
        }
    }
    /* With PCON.SSTAT set, SCON bits 7-5 report FE, RXOV, and TXCOL, which must be cleared by software. */
    if (SCON & 0xE0) {
        SCON &= 0x1F;
    }
}
#pragma restore

/* Transmits tx_buf[0] through tx_buf[len - 2] followed by the checksum, and starts a new reply. For a 5A frame,
 * link_task() must drive P4.1 low beforehand; the ISR releases it after the last byte. */
static void tx_start(uint8_t len) {
    uint8_t i;
    uint8_t sum = 0;

    for (i = 1; i < len - 1; i++) {
        sum += tx_buf[i];
    }
    tx_buf[len - 1] = 0xFF - sum;

    rx_len  = 0;
    tx_len  = len;
    tx_pos  = 0;
    tx_busy = 1;
    SBUF    = tx_buf[0];
}

/* Frame payloads: C3 sends the USB power level; B4 sends the mode byte; F1, A0, and B6 send 0. Stock puts the C2 reply
 * count in B6, which is always 0 here since we never send C2. */
static void send_request(void) {
    tx_buf[0] = FRAME_START;
    tx_buf[1] = request;
    tx_buf[2] = REQUEST_FRAME;
    tx_buf[3] = 0;
    if (request == CMD_C3) {
        tx_buf[3] = link_usb_power;
    } else if (request == CMD_B4) {
        tx_buf[3] = b4_mode;
    }
    tx_start(REQUEST_FRAME);
}

/* Sends the highest-priority queued LCD frame, using the stock firmware's priority order. */
static void send_lcd(void) {
    uint8_t frame = 0;
    uint8_t len;
    uint8_t i;

    while (!(lcd_pending & lcd_bit[frame])) {
        frame++;
    }
    if (frame == LCD_SCREEN) {
        tx_buf[3]   = screen_queue[screen_head];
        screen_head = (screen_head + 1) & (SCREEN_QUEUE - 1);
        if (--screen_count == 0) {
            lcd_pending &= ~lcd_bit[frame];
        }
    } else {
        tx_buf[3] = lcd_value[frame];
        lcd_pending &= ~lcd_bit[frame];
    }
    len       = lcd_len[frame];
    tx_buf[0] = LCD_FRAME_START;
    tx_buf[1] = lcd_cmd[frame];
    tx_buf[2] = len;
    for (i = 4; i < len + 3; i++) {
        tx_buf[i] = 0;
    }
    request = 0;
    tx_start(len + 4);
}

void link_lcd_set(uint8_t frame, uint8_t value) {
    if (lcd_value[frame] != value) {
        lcd_value[frame] = value;
        lcd_pending |= lcd_bit[frame];
    }
}

bool link_lcd_screen(uint8_t value, uint8_t reserve) {
    if (screen_count + reserve >= SCREEN_QUEUE) {
        return false;
    }
    screen_queue[(screen_head + screen_count) & (SCREEN_QUEUE - 1)] = value;
    screen_count++;
    lcd_pending |= lcd_bit[LCD_SCREEN];
    return true;
}

/* Queues the battery frame even when the data has not changed, matching the stock firmware after each A0 reply and USB
 * power change. The data byte holds the battery percentage, with BATTERY_USB set when on USB power and below 100%. */
static void battery_update(void) {
    lcd_value[LCD_BATTERY] = link_usb_power == 1 && link_battery < BATTERY_FULL ? link_battery | BATTERY_USB : link_battery;
    lcd_pending |= lcd_bit[LCD_BATTERY];
}

/* Drive P4.1 low and start a 5A frame; link_task() sends the first byte after LINK_WAKE_MS. */
static void request_start(uint8_t cmd) {
    request       = cmd;
    reply_len     = cmd == CMD_F1 || cmd == CMD_A0 ? LINK_REPLY_LEN : LINK_REPLY_SHORT;
    reply_timeout = cmd == CMD_A0 ? LINK_SHORT_TIMEOUT_MS : LINK_REPLY_TIMEOUT_MS;
    state_time    = timer_read();
    P4_1          = 0;
    P4CR |= REQUEST_BIT;
    state = STATE_WAKE;
}

/* The baud rate generator counts from SBRT = 0x7FFB to 0x7FFF, plus SFINE = 12 extra system clocks per bit (datasheet
 * 8.5.3). */
void link_init(void) {
    uint8_t i;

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
    for (i = 0; i < LCD_COUNT; i++) {
        lcd_value[i] = LCD_UNSET;
    }
    poll_time      = timer_read();
    lcd_time       = poll_time;
    usb_time       = poll_time;
    battery_time   = poll_time - (LINK_BATTERY_MS - LINK_BATTERY_FIRST_MS);
    link_usb_power = LINK_USB_POWER_UNKNOWN;
    link_battery   = BATTERY_DEFAULT;
}

void link_connect(uint8_t mode) {
    b4_mode    = mode;
    b4_pending = 1;
}

void link_task(void) {
    uint8_t  n;
    uint8_t  ok;
    uint16_t t;

    if (timer_elapsed(usb_time) >= USB_POWER_POLL_MS) {
        usb_time = timer_read();
        n        = P4_3;
        if (n == link_usb_power) {
            usb_samples = 0;
        } else if (++usb_samples >= USB_POWER_SAMPLES) {
            usb_samples    = 0;
            link_usb_power = n;
            usb_notify     = 1;
            battery_time   = timer_read() - (LINK_BATTERY_MS - LINK_BATTERY_FIRST_MS);
            battery_update();
        }
    }

    switch (state) {
        case STATE_IDLE:
            if (lcd_sent && timer_elapsed(lcd_time) < LCD_SPACING_MS) {
                break;
            }
            /* Between link_suspend() and link_resume(), only B6 is sent. Every 5A frame pulls P4.1 low; the stock
             * firmware pulses P4.1 low on wake from USB suspend, presumably to wake the other chip, so other frames are
             * suppressed while suspended. */
            if (paused) {
                if (b6_pending) {
                    b6_pending = 0;
                    request_start(CMD_B6);
                }
                break;
            }
            /* LCD frames go first, then 5A frames in stock priority order (0xA37F): C3, F1, B4, A0. C3 and B4 retry
             * until acknowledged. */
            if (lcd_pending) {
                if (lcd_sent || timer_elapsed(lcd_time) >= LCD_START_MS) {
                    lcd_time   = timer_read();
                    lcd_sent   = 1;
                    state_time = lcd_time;
                    send_lcd();
                    state = STATE_SEND;
                }
            } else if (usb_notify) {
                request_start(CMD_C3);
            } else if (timer_elapsed(poll_time) >= LINK_POLL_MS) {
                poll_time = timer_read();
                request_start(CMD_F1);
            } else if (b4_pending) {
                request_start(CMD_B4);
            } else if (timer_elapsed(battery_time) >= LINK_BATTERY_MS) {
                battery_time = timer_read();
                request_start(CMD_A0);
            }
            break;
        case STATE_WAKE:
            if (timer_elapsed(state_time) >= LINK_WAKE_MS) {
                state_time = timer_read();
                send_request();
                state = STATE_SEND;
            }
            break;
        case STATE_SEND:
            if (!tx_busy) {
                state_time = timer_read();
                state      = request ? STATE_REPLY : STATE_IDLE;
            } else if (timer_elapsed(state_time) >= LINK_TX_TIMEOUT_MS) {
                IEN1 &= ~bES0;
                P4CR &= ~REQUEST_BIT;
                tx_busy = 0;
                IEN1 |= bES0;
                state = STATE_IDLE;
            }
            break;
        case STATE_REPLY:
            n = rx_len;
            t = timer_elapsed(state_time);
            if (n < reply_len && t < reply_timeout) {
                break;
            }
            state = STATE_IDLE;
            ok    = n >= LINK_REPLY_SHORT && rx_buf[0] == FRAME_START && rx_buf[1] == request && rx_buf[3] == REPLY_OTHER;
            if (request == CMD_F1) {
                if (n >= LINK_REPLY_LEN && rx_buf[0] == FRAME_START && rx_buf[1] == CMD_F1 && rx_buf[3] != REPLY_OTHER) {
                    link_switches_received(rx_buf[4]);
                }
            } else if (request == CMD_C3) {
                /* If the USB power level changed after C3 was sent, keep C3 pending so it is resent with the new
                 * level. */
                if (ok && tx_buf[3] == link_usb_power) {
                    usb_notify = 0;
                }
            } else if (request == CMD_A0) {
                if (n >= LINK_REPLY_LEN && ok) {
                    /* Reply byte 2 is the battery percentage (stock firmware 0x3336). A value above 100 would
                     * select a full-screen image on the other chip. */
                    link_battery = rx_buf[2] > BATTERY_FULL ? BATTERY_FULL : rx_buf[2];
                    battery_update();
                }
            } else if (request == CMD_B4 && ok) {
                b4_pending = 0;
            }
            break;
    }
}

/* Both functions read RSTSTAT to reset the watchdog, since finishing an in-flight exchange plus the B6 exchange can
 * exceed the 1024 ms watchdog period. */
void link_suspend_begin(void) {
    paused = 1;
    while (state != STATE_IDLE) {
        (void)RSTSTAT;
        link_task();
    }
}

void link_suspend(void) {
    paused     = 1;
    b6_pending = 1;
    while (b6_pending || state != STATE_IDLE) {
        (void)RSTSTAT;
        link_task();
    }
}

/* Matches the stock firmware (0xEC7C), except stock also disables the entire EUART (0xED9B). Here we only disable
 * reception so SCON stays in mode 1 for link_wake(). */
void link_sleep(void) {
    REN = 0;
    P0PCR &= ~P0_5_BIT;
    P4PCR &= ~REQUEST_BIT;
    P5CR &= ~TXD_BIT;
    P5PCR &= ~RXD_BIT;
}

void link_wake(void) {
    P5PCR |= RXD_BIT;
    P5CR |= TXD_BIT;
    P4PCR |= REQUEST_BIT;
    P0PCR |= P0_5_BIT;
    REN = 1;
}

/* Stock firmware pulses P4.1 for 10 NOPs at 24 MHz (~0.5 us, 0x71DC). */
void link_resume(void) {
    uint8_t i;

    P4_1 = 0;
    P4CR |= REQUEST_BIT;
    wait_us(1);
    P4CR &= ~REQUEST_BIT;
    lcd_sent     = 0;
    lcd_time     = timer_read();
    poll_time    = lcd_time;
    battery_time = lcd_time - (LINK_BATTERY_MS - LINK_BATTERY_FIRST_MS);
    paused       = 0;
    for (i = 0; i < LCD_COUNT; i++) {
        if (i != LCD_SCREEN && lcd_value[i] != LCD_UNSET) {
            lcd_pending |= lcd_bit[i];
        }
    }
}
