/* SPDX-License-Identifier: GPL-2.0-or-later */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "sh68f90a.h"
#include "host_driver.h"

/* Longest frame from the radio that is kept; the stock firmware keeps 23 bytes. */
#define RADIO_RX_MAX 32

/* The modes, numbered as in the stock firmware */
enum { RADIO_OFF, RADIO_24G, RADIO_BT };

#ifdef RADIO_STATS_ENABLE
/* Link counters, each wrapping at 256, for a keymap's readout */
typedef struct {
    uint8_t sent;        /* frames to the radio */
    uint8_t received;    /* frames from the radio */
    uint8_t bad;         /* replies (type 2) and frames of type 8 with a wrong checksum or length */
    uint8_t timeouts;    /* frames to the radio whose last byte was not sent within RADIO_TX_TIMEOUT_MS */
    uint8_t uart_errors; /* FE, RXOV and TXCOL as they have occurred, ORed (SCON bits 7-5) */
    uint8_t last_cmd;    /* the command of the last frame to the radio */
} radio_stats_t;

extern __xdata radio_stats_t radio_stats;
#endif
/* The last frame from the radio, and its length */
extern __xdata uint8_t radio_frame[RADIO_RX_MAX];
extern __xdata uint8_t radio_frame_len;
/* Bytes from the radio of a frame that has not ended yet */
extern volatile __data uint8_t radio_rx_len;
/* From the last status reply in a radio mode: the host's LED state, and the link state on the selected channel (0 when
 * the radio reports another channel or no link) */
extern __xdata uint8_t radio_host_leds;
extern __xdata uint8_t radio_link;
/* The battery value of the last status reply in a radio mode, which the radio measures, and the battery percent on
 * battery in a radio mode, RADIO_NO_PERCENT while there is none (with USB power, and before the first result) */
#define RADIO_NO_PERCENT 0xFF
extern __xdata uint16_t radio_battery;
extern __xdata uint8_t  radio_percent;
/* Set on each type 8 frame from the radio (inferred to be a vendor-app command forwarded by the receiver or BT host);
 * cleared by k686.c. The stock firmware resets its idle timer on these frames. */
extern __xdata bool radio_type8;

/* The host driver at 2.4G and BT */
extern host_driver_t radio_driver;

/* Sets up the EUART and sends the first BT name; radio_task() sends the second. */
void radio_init(void);
/* Ends the frames from the radio and the frames to it that did not complete, and sends the next frame to it. */
void radio_task(void);
/* Sends the status request, if the link is free and the BT names have been sent. */
bool radio_request_status(void);
/* Selects channel ch (0 for 2.4G, 1-3 for BT1-BT3) and, with pair, starts pairing on it. */
void radio_connect(uint8_t ch, bool pair);
/* Sends the radio to its OFF state once the reports before it are sent. */
void radio_disconnect(void);
/* Sends the bond reset of the stock firmware's factory reset and waits for the reply. */
void radio_reset_bonds(void);
/* Prepare the radio for idle sleep, matching the stock firmware: send already-queued reports (such as key releases) for
 * about 154 ms, drop any remaining ones, put the radio to sleep, and disable the EUART interrupt. Blocks for about
 * 180 ms. */
void radio_sleep(void);
/* Wake the radio after idle sleep, matching the stock firmware: re-enable the EUART interrupt, drive P0.2 low (it stays
 * low until the next frame finishes), and wait 13 ms. */
void radio_wake(void);
/* Whether USB powers the board (k686.c): the radio's value does not show the charge then, so there is no percent. */
void radio_set_usb_power(bool on);
#ifdef RADIO_BATTERY_MOCK
/* With RADIO_BATTERY_MOCK in a keymap's config.h: a mock percent, which replaces the percent, also with USB power, and
 * gives the battery value of that percent; RADIO_NO_PERCENT ends the mock. */
void radio_mock_percent(uint8_t percent);
#endif

/* Declared here so that main.c, which includes this (MCS51_ISR_HEADERS in rules.mk), puts it in the interrupt vector
 * table. */
void radio_isr(void) __interrupt(INT_NO_EUART0);
