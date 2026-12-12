/* SPDX-License-Identifier: GPL-2.0-or-later */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "sh68f90a.h"

/* Maximum reply bytes kept, matching the stock firmware. */
#define LINK_RX_MAX 30
/* Length of an F1 reply, matching the stock firmware. */
#define LINK_REPLY_LEN 6
/* F1 reply byte 4 encodes the slide switches: bit 7 is set in MAC mode, and bits 5:4 (LINK_SW_MODE) are 11 = OFF, 10 =
 * 2.4G, 01 = BT. */
#define LINK_SW_MAC 0x80
#define LINK_SW_MODE 0x30
#define LINK_SW_BT 0x10

/* Initialize EUART0 with the stock baud rate and interrupt priority, then start F1 polling. */
void link_init(void);
/* Main-loop link driver: polls F1 every LINK_POLL_MS and processes replies. */
void link_task(void);
/* Called by link_task() with byte 4 of each F1 reply where byte 1 is F1 and byte 3 is not AA (the replies the stock
 * firmware treats as switch positions). Defined in k761.c. */
void link_switches_received(uint8_t switches);

/* Declared here so main.c (which includes this header via MCS51_ISR_HEADERS in rules.mk) registers it in the interrupt
 * vector table. */
void link_isr(void) __interrupt(INT_NO_EUART0);
