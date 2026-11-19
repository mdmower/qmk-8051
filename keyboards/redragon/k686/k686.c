/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "k686.h"
#include "led_pwm.h"

/* The switch pins P0.6 and P0.7 connect to GND at 2.4G and BT, and P7.5-P7.7 keep the levels of the stock firmware
 * (P7.7 is the charge status): the LED driver drives none of them. */
#define NOT_RESERVED(p, b) &&!(((p) == 0 && (b) >= 6) || ((p) == 7 && (b) >= 5))
_Static_assert(LED_PWM_ROWS == 6 && (1 LED_PWM_COLUMN_PINS(NOT_RESERVED)), "LED_PWM_ROWS: 6; LED_PWM_COLUMN_PINS: not P0.6, P0.7 or P7.5-P7.7");

/* Saved with the lighting settings: [0] knob mode, 1 = key LED brightness, 0 = volume */
__xdata uint8_t redragon_kb_settings[REDRAGON_KB_SETTINGS];
#define knob_light redragon_kb_settings[0]

/*
 * Every pin at the direction, pull-up and level of the stock firmware in wired mode. The key matrix rows (also the
 * LED columns) are outputs, high. The six key inputs, the knob (P0.3, P4.1), the MAC/WIN switch (P0.4) and the
 * 3-position switch (P0.6, P0.7) are inputs with pull-ups: a switch position connects its pin to GND. The LED
 * channels on P1-P3 are outputs, low. P4.4 (high with USB power) and P4.7 (from the radio) are inputs without
 * pull-ups, P7.7 (low while the charger charges) is an input with pull-up, and P7.5 and P7.6 are outputs, low.
 * The radio's UART lines are at the levels they have in a stock wired session after its start-up frames, and no
 * frame is sent: TXD (P5.5) is an output, high, RXD (P5.6) and P0.2 are inputs without pull-ups. P0.0 and P0.1 are
 * the USB pins. The levels are written before the directions.
 */
static void port_init(void) {
    P0    = 0x24;
    P0PCR = 0xF8;
    P0CR  = 0x20;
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
    P5    = 0xA7;
    P5PCR = 0x9F;
    P5CR  = 0xA7;
    P6    = 0xFF;
    P6PCR = 0xFF;
    P6CR  = 0xFF;
    P7    = 0x10;
    P7PCR = 0xFF;
    P7CR  = 0x70;
}

/* Esc held at power-up starts the bootloader, before USB starts. Esc is on the strobe P6.0 and the input P7.0. */
void keyboard_pre_init_kb(void) {
    port_init();

    gpio_write_pin_low(PORT6_0);
    wait_us(50);
    if (!gpio_read_pin(PORT7_0)) {
        bootloader_jump();
    }
    gpio_write_pin_high(PORT6_0);

    keyboard_pre_init_user();
}

void keyboard_post_init_kb(void) {
    redragon_init();
    keyboard_post_init_user();
}

/* Consumer page usage of K686_VCMD */
#define VOICE_COMMAND 0x0CF

/* The volume and Mute codes of the knob keycodes are released at each key release in either mode, so that a mode
 * switch while a key is held does not leave a code pressed on the host. */
bool process_record_kb(uint16_t keycode, keyrecord_t *record) {
    if (!process_record_user(keycode, record) || !redragon_process_record(keycode, record)) {
        return false;
    }
    switch (keycode) {
    case K686_KNMD:
        if (record->event.pressed) {
            knob_light = !knob_light;
            redragon_save_settings();
        }
        return false;
    case K686_KNDN:
    case K686_KNUP:
        if (!record->event.pressed) {
            unregister_code(keycode == K686_KNDN ? KC_VOLD : KC_VOLU);
        } else if (knob_light) {
            led_fx_adjust(LED_FX_VAL, keycode == K686_KNDN);
            redragon_save_settings();
        } else {
            register_code(keycode == K686_KNDN ? KC_VOLD : KC_VOLU);
        }
        return false;
    case K686_KNPR:
        if (!record->event.pressed) {
            unregister_code(KC_MUTE);
        } else if (knob_light) {
            led_fx_adjust(LED_FX_ON, false);
            redragon_save_settings();
        } else {
            register_code(KC_MUTE);
        }
        return false;
    case K686_VCMD:
        host_consumer_send(record->event.pressed ? VOICE_COMMAND : 0);
        return false;
    }
    return true;
}

/* The MAC/WIN switch (DIP switch 0) connects P0.4 to GND at MAC. The default layer is 2 at MAC, where layers 2 and 3
 * hold the stock firmware's MAC tables, and 0 at WIN. Win Lock is turned off at MAC, as in the stock firmware, whose
 * MAC Fn table has no Win Lock key. The change is saved, as it is for GU_TOGG. */
bool dip_switch_update_kb(uint8_t index, bool active) {
    if (!dip_switch_update_user(index, active)) {
        return false;
    }
    if (index == 0) {
        default_layer_set((layer_state_t)1 << (active ? 2 : 0));
        if (active && keymap_config.no_gui) {
            keymap_config.no_gui = false;
            eeconfig_update_keymap(&keymap_config);
        }
    }
    return true;
}

/* While the MCU is powered down in USB suspend, the LEDs and the key scan are off and P7.5 is high, as in the stock
 * firmware's wired suspend; the keys wake the MCU (led_pwm.h). */
void sh68f90_sleep_enter_kb(bool key_wake) {
    led_pwm_sleep(key_wake);
    gpio_write_pin_high(PORT7_5);
}

void sh68f90_sleep_exit_kb(void) {
    gpio_write_pin_low(PORT7_5);
    led_pwm_wake();
}

/* P7.6 is the inverse of P4.4, as in the stock firmware: P4.4 is polled every 10 ms, and a level counts after 5 polls
 * in a row. The level starts low (no USB power), so P7.6 is high from the first poll until P4.4 has been high for 5
 * polls. */
#define POWER_POLL_MS 10
#define POWER_POLLS 5

/* The indicators are lit for about 69 % of a phase, the stock firmware's lit time, whatever the lighting settings. */
#define INDICATOR_VAL 208

/* Num Lock and Caps Lock are LEDs at matrix row 14, column 0, on the red (PWM20) and blue (PWM22) channels, as in the
 * stock firmware, which drives nothing on the green channel (PWM21) there. */
#define LOCK_LED_SLOT (14 * LED_FX_ROWS + 0)

bool led_update_kb(led_t led_state) {
    bool res = led_update_user(led_state);

    if (res) {
        led_fx_set_color(LOCK_LED_SLOT, led_state.num_lock ? INDICATOR_VAL : 0, 0, led_state.caps_lock ? INDICATOR_VAL : 0);
    }
    return res;
}

/* The battery LED (matrix row 11, column 4) shows P7.7, as in the stock firmware: with USB power it is red while the
 * charger charges (P7.7 low) and green otherwise. P7.7 is polled with P4.4, and a level counts after 20 low or 200
 * high polls in a row. */
#define BATTERY_LED_SLOT (11 * LED_FX_ROWS + 4)
#define CHARGE_LOW_POLLS 20
#define CHARGE_HIGH_POLLS 200

enum { BATTERY_OFF, BATTERY_RED, BATTERY_GREEN };

static uint16_t power_poll_time;
static uint8_t  power_count;
static bool     usb_power = false;
static uint8_t  charge_count;
static bool     charging    = false;
static uint8_t  battery_led = BATTERY_OFF;

void housekeeping_task_kb(void) {
    if (timer_elapsed(power_poll_time) >= POWER_POLL_MS) {
        bool    level = gpio_read_pin(PORT4_4);
        bool    low   = !gpio_read_pin(PORT7_7);
        uint8_t color;

        power_poll_time = timer_read();
        if (level == usb_power) {
            power_count = 0;
        } else if (++power_count >= POWER_POLLS) {
            usb_power   = level;
            power_count = 0;
        }
        gpio_write_pin(PORT7_6, !usb_power);

        if (low == charging) {
            charge_count = 0;
        } else if (++charge_count >= (low ? CHARGE_LOW_POLLS : CHARGE_HIGH_POLLS)) {
            charging     = low;
            charge_count = 0;
        }
        color = !usb_power ? BATTERY_OFF : charging ? BATTERY_RED : BATTERY_GREEN;
        if (color != battery_led) {
            battery_led = color;
            led_fx_set_color(BATTERY_LED_SLOT, color == BATTERY_RED ? INDICATOR_VAL : 0, color == BATTERY_GREEN ? INDICATOR_VAL : 0, 0);
        }
    }
    redragon_task();

    housekeeping_task_user();
}
