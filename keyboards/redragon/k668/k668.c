/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "k668.h"
#include "led_pwm.h"

/* Jump to the bootloader if Esc is held at power-up, before any other QMK code runs. Esc is at strobe P6.0, input
 * P7.0. */
void early_hardware_init_pre(void) {
    gpio_set_pin_input_high(PORT7_0);
    gpio_set_pin_output(PORT6_0);
    gpio_write_pin_low(PORT6_0);
    wait_us(50);
    if (!gpio_read_pin(PORT7_0)) {
        bootloader_jump();
    }
    gpio_set_pin_input_high(PORT6_0);
}

void keyboard_pre_init_kb(void) {
    /* P5.5 and P5.6 are unused: inputs with pull-ups, so that they do not float */
    gpio_set_pin_input_high(PORT5_5);
    gpio_set_pin_input_high(PORT5_6);

    gpio_set_pin_output(LED_WIN_LOCK_PIN);
    gpio_write_pin_high(LED_WIN_LOCK_PIN);

    keyboard_pre_init_user();
}

void keyboard_post_init_kb(void) {
    redragon_init();
    keyboard_post_init_user();
}

bool process_record_kb(uint16_t keycode, keyrecord_t *record) {
    return process_record_user(keycode, record) && redragon_process_record(keycode, record);
}

/* The LEDs and the key scan off while the MCU is powered down in USB suspend; the keys wake it (led_pwm.h). */
void sh68f90_sleep_enter_kb(bool key_wake) {
    led_pwm_sleep(key_wake);
}

void sh68f90_sleep_exit_kb(void) {
    led_pwm_wake();
}

static bool suspended = false;

/* The Win Lock LED is lit while the GUI keys are off (keymap_config.no_gui, toggled with GU_TOGG), except while the
 * host is suspended. The lighting effects are rendered here. */
void housekeeping_task_kb(void) {
    gpio_write_pin(LED_WIN_LOCK_PIN, !keymap_config.no_gui || suspended);
    redragon_task();

    housekeeping_task_user();
}

void suspend_power_down_kb(void) {
    suspended = true;
    suspend_power_down_user();
}

void suspend_wakeup_init_kb(void) {
    suspended = false;
    suspend_wakeup_init_user();
}
