/* SPDX-License-Identifier: GPL-2.0-or-later */

#pragma once

/* LED matrix and key scan (keyboards/redragon/common-sh68f90/led_pwm.h). The strobes are the matrix rows: P6.0-P6.7,
 * P5.0-P5.2, P5.7, P4.0, P4.2, P4.3, P4.5, P4.6, P7.4, P0.5-P0.7. The PWM channels are the LED rows: rows 0-5 (the key
 * rows, top row 0) and row 6 (the side lights, in columns 0-16), with one channel per color: rows 0 and 1 PWM20-PWM25
 * (P1.0-P1.5), rows 2 and 3 PWM10-PWM15 (P2.0-P2.5), row 4 PWM03-PWM05 (P3.3-P3.5), row 5 PWM00-PWM02 (P3.0-P3.2),
 * row 6 PWM30-PWM32 (P7.5-P7.7). */
#define LED_PWM_COLUMN_PINS(X) X(6, 0) X(6, 1) X(6, 2) X(6, 3) X(6, 4) X(6, 5) X(6, 6) X(6, 7) X(5, 0) X(5, 1) X(5, 2) X(5, 7) X(4, 0) X(4, 2) X(4, 3) X(4, 5) X(4, 6) X(7, 4) X(0, 5) X(0, 6) X(0, 7)
#define LED_PWM_ROWS 7
#define LED_PWM_ROW_CHANNELS {12, 15, 6, 9, 3, 0, 18}
/* Phases of 2160 counts at SYSCLK/2, 180 us, and pulses of 5 counts per step: an LED at full value is lit for 2.8 % of
 * the 3.78 ms frame, the share of the stock firmware. The pulses start after the handler has read the keys. */
#define LED_PWM_CLOCK 1
#define LED_PWM_PERIOD 2160
#define LED_PWM_STEP 5
#define LED_PWM_PULSE_START 0x350

/* LEDs for the lighting effects: one column per matrix row, 7 LEDs per column; the key LEDs and the side lights (LED
 * row 6) have separate settings. */
#define LED_FX_COLUMNS MATRIX_ROWS
#define LED_FX_ROWS 7
#define LED_FX_ZONES 2
/* The lighting settings are saved in the keyboard's EEPROM data block: LED_FX_SAVE_SIZE bytes (led_fx.h). */
#define EECONFIG_KB_DATA_SIZE 12

/* MCU power-down in USB suspend; the keys wake it if the host enabled remote wake-up (k668.c) */
#define SH68F90_SUSPEND_SLEEP

/* Win Lock LED, active low */
#define LED_WIN_LOCK_PIN PORT4_7

/* The NKRO report has a 14-byte key bitmap (usages 0x00-0x6F) so that it fits a 16-byte packet of the shared
 * endpoint. The keymap has no keycode above 0x6F. */
#define NKRO_REPORT_BITS 14

/* Tap keys (LT, MT, TT, *_T, tap-toggle) and one-shot keys (OSM, OSL) are off: action_tapping.c does not compile
 * with SDCC (compound literal assignments, case ranges). MO() works. */
#define NO_ACTION_TAPPING
#define NO_ACTION_ONESHOT
