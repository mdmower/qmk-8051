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
 * 5A frame expects a reply. link.c sends one command (timed to match stock firmware): F1 00 (switch positions).
 */

#include "link.h"
#include "mcs51_isr.h"
#include "timer.h"

/* P4.1 bit in P4CR */
#define REQUEST_BIT 0x02
/* Stock firmware timing: F1 every 420 ms; first byte 1.0-1.2 ms after P4.1 goes low; reply timeout 600 ms after the
 * last byte. Because the timer has 1 ms resolution, LINK_WAKE_MS gives a 1-2 ms delay. A 5-byte frame takes ~0.2 ms on
 * the wire. */
#define LINK_POLL_MS 420
#define LINK_WAKE_MS 2
#define LINK_TX_TIMEOUT_MS 10
#define LINK_REPLY_TIMEOUT_MS 600

#define FRAME_START 0x5A
#define CMD_F1 0xF1
#define REQUEST_FRAME 5
/* Reply byte 3 is AA for A0 and other commands, never for F1 (stock firmware 0x3108). */
#define REPLY_OTHER 0xAA

enum { STATE_IDLE, STATE_WAKE, STATE_SEND, STATE_REPLY };

static __xdata uint8_t          tx_buf[REQUEST_FRAME];
static __xdata uint8_t          rx_buf[LINK_RX_MAX];
static volatile __xdata uint8_t tx_busy;
static __xdata uint8_t          state;
static __xdata uint16_t         poll_time;
static __xdata uint16_t         state_time;

/* Keep the ISR's indices in direct RAM, since xdata access is slower and this handler delays the PWM0 handler. */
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
        if (++tx_pos < REQUEST_FRAME) {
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

/* Transmits the F1 frame and starts a new reply. link_task() must drive P4.1 low beforehand; the ISR releases it after
 * the last byte. */
static void send_request(void) {
    uint8_t i;
    uint8_t sum = 0;

    tx_buf[0] = FRAME_START;
    tx_buf[1] = CMD_F1;
    tx_buf[2] = REQUEST_FRAME;
    tx_buf[3] = 0;
    for (i = 1; i < REQUEST_FRAME - 1; i++) {
        sum += tx_buf[i];
    }
    tx_buf[REQUEST_FRAME - 1] = 0xFF - sum;

    rx_len  = 0;
    tx_pos  = 0;
    tx_busy = 1;
    SBUF    = tx_buf[0];
}

/* The baud rate generator counts from SBRT = 0x7FFB to 0x7FFF, plus SFINE = 12 extra system clocks per bit (datasheet
 * 8.5.3). */
void link_init(void) {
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
    poll_time = timer_read();
}

void link_task(void) {
    uint8_t  n;
    uint16_t t;

    switch (state) {
        case STATE_IDLE:
            if (timer_elapsed(poll_time) >= LINK_POLL_MS) {
                poll_time  = timer_read();
                state_time = poll_time;
                P4_1       = 0;
                P4CR |= REQUEST_BIT;
                state = STATE_WAKE;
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
                state      = STATE_REPLY;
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
            if (n < LINK_REPLY_LEN && t < LINK_REPLY_TIMEOUT_MS) {
                break;
            }
            state = STATE_IDLE;
            if (n >= LINK_REPLY_LEN && rx_buf[0] == FRAME_START && rx_buf[1] == CMD_F1 && rx_buf[3] != REPLY_OTHER) {
                link_switches_received(rx_buf[4]);
            }
            break;
    }
}
