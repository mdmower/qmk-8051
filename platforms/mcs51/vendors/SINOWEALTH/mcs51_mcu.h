/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

/* The SH68F90A part of the MCS-51 platform: registers, clock, the 1 ms timer and delays. */

#include <stdbool.h>
#include <stdint.h>
#include "sh68f90a.h"

#ifndef NO_PRINT
#    error "NO_PRINT is not defined, and there is no print output for the SH68F90A"
#endif

/* SYSCLK = F_CPU = 24 MHz, the PLL's 48 MHz divided by 2 */
void mcs51_clock_init(void);
/* SYSCLK = 128 kHz with the PLL and the 24 MHz RC oscillator off, before power-down; and back to F_CPU after it */
void mcs51_clock_stop(void);
void mcs51_clock_restart(void);

/* Enter idle mode (datasheet 8.9.2) or power-down (8.9.3) with interrupts enabled, resuming after the waking ISR
 * returns. Writing SUSLO = 0x55 and setting the PCON bit must be consecutive instructions followed by at least three
 * NOPs. Because writing IE on the 8051 delays interrupts by one instruction, any interrupt already pending at SETB EA
 * runs between the SUSLO and PCON writes, preventing entry into the low-power mode. */
#define MCS51_IDLE() __asm__("setb _EA\n mov _SUSLO,#0x55\n orl _PCON,#0x01\n nop\n nop\n nop\n nop\n nop\n nop")
#define MCS51_POWER_DOWN() __asm__("setb _EA\n mov _SUSLO,#0x55\n orl _PCON,#0x02\n nop\n nop\n nop\n nop\n nop\n nop")
/* Timer 2 counts (SYSCLK / 12) for ms milliseconds with SYSCLK at 128 kHz (mcs51_clock_stop()) */
#define MCS51_POLL_COUNTS(ms) (128000UL / 12 * (ms) / 1000)
/* Enter idle mode at 128 kHz (mcs51_clock_stop()) with the USB regulator off, waking periodically on Timer 2 (interval
 * set by counts via MCS51_POLL_COUNTS()) or on any other enabled interrupt. After each wake, poll() runs at 128 kHz
 * with interrupts disabled; sleep ends when poll() returns true. Each Timer 2 wake adds one tick to the QMK timer. The
 * watchdog stays active in idle mode and is cleared on each wake. Call with interrupts disabled, the USB module off,
 * and only wake interrupts enabled. Returns with interrupts disabled, SYSCLK back at F_CPU, and the 1 ms timer and USB
 * regulator restored. */
void mcs51_idle_poll(uint16_t counts, bool (*poll)(void));

/* The 1 ms tick: Timer 2 in 16-bit auto-reload mode at SYSCLK / 12 (T2MOD.TCLKP2 = 0). TF2 is cleared by software
 * only: the handler clears it. */
#define MCS51_TIMER_COUNTS (F_CPU / 12 / 1000)
#define MCS51_TIMER_RELOAD() (TF2 = 0)
#define MCS51_TIMER_INIT()                                       \
    do {                                                         \
        T2MOD  = 0;                                              \
        T2CON  = 0;                                              \
        RCAP2L = (0x10000 - MCS51_TIMER_COUNTS) & 0xff;          \
        RCAP2H = ((0x10000 - MCS51_TIMER_COUNTS) >> 8) & 0xff;   \
        TL2    = RCAP2L;                                         \
        TH2    = RCAP2H;                                         \
        TR2    = 1;                                              \
        ET2    = 1;                                              \
    } while (0)
#define INT_NO_TIMER INT_NO_TIMER2

void mcs51_delay_us(uint16_t n);
void mcs51_delay_ms(uint16_t n);
