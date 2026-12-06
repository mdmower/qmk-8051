/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "k689.h"
#include "led_pwm.h"

/* Ensure the LED driver does not touch pins reserved to match stock firmware behavior: P0.2 and P7.5 keep their stock
 * output levels, and P0.3, P0.4, P4.1, P4.4, P4.7, P5.5, P5.6, P7.6, and P7.7 stay inputs. */
#define NOT_RESERVED(p, b) &&!(((p) == 0 && (b) >= 2 && (b) <= 4) || ((p) == 4 && ((b) == 1 || (b) == 4 || (b) == 7)) || ((p) == 5 && ((b) == 5 || (b) == 6)) || ((p) == 7 && (b) >= 5))
_Static_assert(LED_PWM_ROWS == 6 && (1 LED_PWM_COLUMN_PINS(NOT_RESERVED)), "LED_PWM_ROWS: 6; LED_PWM_COLUMN_PINS: not P0.2-P0.4, P4.1, P4.4, P4.7, P5.5, P5.6, or P7.5-P7.7");

/*
 * Configure every pin to match the stock firmware's direction, pull-up, and level. Key matrix rows (also the LED
 * columns) are outputs driven high, and the six key inputs are inputs with pull-ups. LED channels on P1-P3 are outputs
 * driven low. P0.2 is an output driven high; P7.5 is an output driven low. P0.3, P0.4, P4.1, P7.6, and P7.7 are inputs
 * with pull-ups; P4.4, P4.7, P5.5, and P5.6 are inputs without pull-ups. P0.0 and P0.1 are the USB pins. Output levels
 * are written before pin directions.
 */
static void port_init(void) {
    P0    = 0xE4;
    P0PCR = 0xF8;
    P0CR  = 0xE4;
    P1    = 0x00;
    P1PCR = 0x3F;
    P1CR  = 0x3F;
    P2    = 0x00;
    P2PCR = 0x3F;
    P2CR  = 0x3F;
    P3    = 0x00;
    P3PCR = 0x3F;
    P3CR  = 0x3F;
    P4    = 0x6D;
    P4PCR = 0x6F;
    P4CR  = 0x6D;
    P5    = 0x87;
    P5PCR = 0x9F;
    P5CR  = 0x87;
    P6    = 0xFF;
    P6PCR = 0xFF;
    P6CR  = 0xFF;
    P7    = 0x10;
    P7PCR = 0xFF;
    P7CR  = 0x30;
}

/* Initialize the ports, then jump to the bootloader if Esc is held at power-up, before any other QMK code runs. Esc is
 * at strobe P6.0, input P7.0. */
void early_hardware_init_pre(void) {
    port_init();

    gpio_write_pin_low(PORT6_0);
    wait_us(50);
    if (!gpio_read_pin(PORT7_0)) {
        bootloader_jump();
    }
    gpio_write_pin_high(PORT6_0);
}

void keyboard_post_init_kb(void) {
    redragon_init();
    keyboard_post_init_user();
}

bool process_record_kb(uint16_t keycode, keyrecord_t *record) {
    return process_record_user(keycode, record) && redragon_process_record(keycode, record);
}

/* In USB suspend, LEDs and key scanning are off and P7.5 is held high, matching the stock firmware; keys wake the MCU
 * (see led_pwm.h). */
void sh68f90_sleep_enter_kb(bool key_wake) {
    led_pwm_sleep(key_wake);
    gpio_write_pin_high(PORT7_5);
}

void sh68f90_sleep_exit_kb(void) {
    gpio_write_pin_low(PORT7_5);
    led_pwm_wake();
}

/* Indicators always use a fixed value of 208, regardless of the lighting settings. The stock firmware lights them for
 * 833-835 counts per phase (208 at 4 counts per step), and a given value produces the same frame duty cycle under both
 * timings. */
#define INDICATOR_VAL 208

/* Num Lock, Caps Lock, and Scroll Lock use the red (PWM13), green (PWM14), and blue (PWM15) channels of the LED at
 * matrix row 14, column 3. Win Lock uses the blue channel (PWM15) at matrix row 15, column 3; the stock firmware leaves
 * its red and green channels unused. */
#define LOCK_LED_SLOT (14 * LED_FX_ROWS + 3)
#define WIN_LOCK_LED_SLOT (15 * LED_FX_ROWS + 3)

bool led_update_kb(led_t led_state) {
    bool res = led_update_user(led_state);

    if (res) {
        led_fx_set_color(LOCK_LED_SLOT, led_state.num_lock ? INDICATOR_VAL : 0, led_state.caps_lock ? INDICATOR_VAL : 0, led_state.scroll_lock ? INDICATOR_VAL : 0);
    }
    return res;
}

/* Cached Win Lock LED state; lit while GUI keys are disabled (keymap_config.no_gui, toggled with GU_TOGG). */
static bool win_lock_lit = false;

void housekeeping_task_kb(void) {
    if (keymap_config.no_gui != win_lock_lit) {
        win_lock_lit = keymap_config.no_gui;
        led_fx_set_color(WIN_LOCK_LED_SLOT, 0, 0, win_lock_lit ? INDICATOR_VAL : 0);
    }
    redragon_task();

    housekeeping_task_user();
}
