/* SPDX-License-Identifier: GPL-2.0-or-later */

#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "sh68f90a.h"

/*
 * The LED matrix and key scan of the Redragon SH68F90A keyboards. The matrix rows (MATRIX_ROWS) are the LED columns:
 * in each phase of the PWM0 interrupt one of them is driven low and sinks the current of that column's LEDs, and the
 * six key inputs P7.0-P7.3, P5.3 and P5.4 (matrix columns 0-5) are read. The PWM channels are the LED rows, one
 * channel per color.
 *
 * The keyboard's config.h defines:
 * - LED_PWM_COLUMN_PINS(X): the strobe pins in phase order as X(port, bit), such as X(6, 0) X(6, 1) for P6.0 and
 *   P6.1. Ports 0 and 4-7.
 * - LED_PWM_ROWS: 6 (PWM00-PWM25 on P1-P3) or 7 (also PWM30-PWM32 on P7.5-P7.7).
 * - LED_PWM_ROW_CHANNELS: the index of each LED row's red channel in the order PWM00-05, 10-15, 20-25, 30-32, as an
 *   initializer such as {12, 15, 6, 9, 3, 0}; green and blue are the next two channels.
 * - LED_PWM_CLOCK: the PWM clock, a PWMxCK value (1: SYSCLK/2).
 * - LED_PWM_PERIOD: the counts of a phase.
 * - LED_PWM_STEP: the counts per step of a color value.
 * - LED_PWM_PULSE_START: the count at which the pulses start.
 * - LED_PWM_PHASES (optional): the phases of a frame, LED_PWM_COLUMNS by default. The phases after the columns
 *   drive no strobe.
 * - LED_PWM_LIT (optional): the condition for lighting the LEDs, by default that the device is configured and the
 *   bus is not suspended: USB 2.0 allows 100 mA before SET_CONFIGURATION and 2.5 mA in suspend.
 */

/* LED_PWM_COLUMN_P<port>_<bit>: the phase of each strobe; LED_PWM_COLUMNS: the number of strobes */
enum {
#define LED_PWM_COLUMN_INDEX(port, bit) LED_PWM_COLUMN_P##port##_##bit,
    LED_PWM_COLUMN_PINS(LED_PWM_COLUMN_INDEX)
#undef LED_PWM_COLUMN_INDEX
        LED_PWM_COLUMNS
};

/* Key inputs read in each phase: bit n set = the key at matrix row (phase), column n is pressed. */
extern volatile __xdata uint8_t led_pwm_keys[LED_PWM_COLUMNS];

/* Sets up the ports and the PWM banks and starts the scan, with all LEDs off. */
void led_pwm_init(void);
/* Turns the LEDs off and stops the scan; the channel pins are then GPIO, low, and all strobes high. */
void led_pwm_stop(void);
/* Before the MCU sleeps in USB suspend: led_pwm_stop(), then every strobe low, so that a pressed key pulls its input
 * low; with key_wake, a falling edge on a key input wakes the MCU through INT4. */
void led_pwm_sleep(bool key_wake);
/* After the wake: INT4 off, then the scan starts again with the colors from before. */
void led_pwm_wake(void);
/* Between led_pwm_sleep() and led_pwm_wake(): a key press has woken the MCU. IENC is set only while the keys are a wake
 * source, and led_pwm_key_wake_isr() turns INT4 off. */
#define LED_PWM_KEY_WOKE() (IENC && !EX4)

/* Declared here so that main.c, which includes this (MCS51_ISR_HEADERS in rules.mk), puts them in the interrupt
 * vector table. */
void led_pwm_isr(void) __interrupt(INT_NO_PWM0);
void led_pwm_key_wake_isr(void) __interrupt(INT_NO_INT4);
