/* SPDX-License-Identifier: GPL-2.0-or-later */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "sh68f90a.h"

/* Maximum reply bytes kept, matching the stock firmware. */
#define LINK_RX_MAX 30
/* Length of an F1 or A0 reply, matching the stock firmware. */
#define LINK_REPLY_LEN 6
/* F1 reply byte 4 encodes the slide switches: bit 7 is set in MAC mode, and bits 5:4 (LINK_SW_MODE) are 11 = OFF, 10 =
 * 2.4G, 01 = BT. */
#define LINK_SW_MAC 0x80
#define LINK_SW_MODE 0x30
#define LINK_SW_BT 0x10

/* Mode byte for B4 (matches stock): wired */
#define LINK_MODE_WIRED 0x01
#define LINK_USB_POWER_UNKNOWN 0xFF

/* Debounced P4.3 level (USB power); LINK_USB_POWER_UNKNOWN until first sampled. */
extern __xdata uint8_t link_usb_power;
/* Battery percentage from the last A0 reply (starts at 99). */
extern __xdata uint8_t link_battery;
/* LCD frames, ordered by the stock firmware's send priority. Each takes one data byte; the remaining data bytes are
 * 0. */
enum {
    LCD_STATUS,  /* 50 02: connection status */
    LCD_BATTERY, /* 50 04: battery level (set by link.c) */
    LCD_LOCKS,   /* 50 13: lock states */
    LCD_SCREEN,  /* 50 15: screen selection and menu events (use link_lcd_screen()) */
    LCD_ROLLER,  /* 50 18: roller icon */
    LCD_COUNT
};
/* LCD_SCREEN payload values. The other chip handles date and time editing internally; any value outside 0xB0-0xBF exits
 * the time-set screen without updating the clock. */
#define LCD_SCREEN_HOME 0x00       /* home screen 1 */
#define LCD_SCREEN_FORMAT_24H 0xC0 /* time-format screen with 24H selected (saved by the other chip) */
#define LCD_SCREEN_FORMAT_12H 0xC1 /* time-format screen with 12H selected (saved by the other chip) */
#define LCD_SCREEN_TIME_OPEN 0xB0  /* time-set screen at the first field, loaded with the clock's date and time */
#define LCD_SCREEN_TIME_UP 0xB1    /* increment current field */
#define LCD_SCREEN_TIME_DOWN 0xB2  /* decrement current field */
#define LCD_SCREEN_TIME_SAVE 0xB3  /* save edited date and time to the clock */
#define LCD_SCREEN_TIME_NEXT 0xB4  /* advance to next field: year, month, day, hour, minute, second */
/* LCD_STATUS bitmask: wired, ORed with LCD_STATUS_MAC in MAC mode. */
#define LCD_STATUS_WIRED 0x01
#define LCD_STATUS_MAC 0x80
/* LCD_LOCKS value: Num Lock, Caps Lock, and Scroll Lock in bits 0-2 (as in the HID LED report), plus this bit for Win
 * Lock. The other chip draws only Caps Lock and Win Lock. */
#define LCD_LOCKS_WIN_LOCK 0x08
/* LCD_ROLLER values: the other chip shows icon 1 until it receives this frame. */
#define LCD_ROLLER_VOLUME 1
#define LCD_ROLLER_LIGHT 0

/* Initialize EUART0 with the stock baud rate and interrupt priority, then start F1/A0 polling and USB power
 * sampling. */
void link_init(void);
/* Main-loop link driver: sends queued frames, polls F1 every LINK_POLL_MS and A0 every 10 s, and processes replies.
 * Also sends C3 and updates the LCD battery frame on USB power changes. */
void link_task(void);
/* Send B4 with the given mode, retrying until the other chip replies. */
void link_connect(uint8_t mode);
/* Sets an LCD frame's data byte and queues the frame if the value changed. Use link_lcd_screen() for LCD_SCREEN. */
void link_lcd_set(uint8_t frame, uint8_t value);
/* Queues an LCD_SCREEN frame if more than reserve queue slots are free, returning true if queued. Frames are sent in
 * order without deduplicating repeated values. */
bool link_lcd_screen(uint8_t value, uint8_t reserve);
/* Call before USB suspend. Blocks until any in-flight exchange finishes, resetting the watchdog while waiting.
 * Afterward, link_task() sends only B6 until link_resume() is called. */
void link_suspend_begin(void);
/* Call after link_suspend_begin(). Sends B6 (matching stock firmware) and waits up to LINK_REPLY_TIMEOUT_MS for the
 * reply. Unlike stock firmware, which waits indefinitely, this times out so a missing reply cannot stall suspend.
 * Blocks and resets the watchdog while waiting. */
void link_suspend(void);
/* Call before each power-down. Disables UART RX and sets P0.5, P4.1, P5.5, and P5.6 to floating inputs, matching stock
 * USB suspend. */
void link_sleep(void);
/* Call after each wake from power-down to restore what link_sleep() changed. */
void link_wake(void);
/*
 * Call on USB resume. Pulses P4.1 low to match stock wake behavior, re-queues all previously set LCD frames, and
 * restarts the link with startup delays (LCD frames after LCD_START_MS, A0 after LINK_BATTERY_FIRST_MS).
 *
 * After B6, the LCD wakes up blank and the battery frame alone does not restore it, so we resend all LCD frames as at
 * startup; the caller must still queue LCD_SCREEN. (Stock firmware does not resend LCD frames after USB suspend.)
 */
void link_resume(void);
/* Called by link_task() with byte 4 of each F1 reply where byte 1 is F1 and byte 3 is not AA (the replies the stock
 * firmware treats as switch positions). Defined in k761.c. */
void link_switches_received(uint8_t switches);

/* Declared here so main.c (which includes this header via MCS51_ISR_HEADERS in rules.mk) registers it in the interrupt
 * vector table. */
void link_isr(void) __interrupt(INT_NO_EUART0);
