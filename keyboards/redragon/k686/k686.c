/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "k686.h"
#include "led_pwm.h"
#include "radio.h"
#include "usb_device.h"

/* The switch pins P0.6 and P0.7 connect to GND at 2.4G and BT, and P7.5-P7.7 keep the levels of the stock firmware
 * (P7.7 is the charge status): the LED driver drives none of them. */
#define NOT_RESERVED(p, b) &&!(((p) == 0 && (b) >= 6) || ((p) == 7 && (b) >= 5))
_Static_assert(LED_PWM_ROWS == 6 && (1 LED_PWM_COLUMN_PINS(NOT_RESERVED)), "LED_PWM_ROWS: 6; LED_PWM_COLUMN_PINS: not P0.6, P0.7 or P7.5-P7.7");

/* Saved with the lighting settings: [0] knob mode, 1 = key LED brightness, 0 = volume; [1] BT channel, 1-3 */
__xdata uint8_t redragon_kb_settings[REDRAGON_KB_SETTINGS];
#define knob_light redragon_kb_settings[0]
#define bt_channel redragon_kb_settings[1]

/*
 * Every pin at the direction, pull-up and level of the stock firmware in wired mode. The key matrix rows (also the
 * LED columns) are outputs, high. The six key inputs, the knob (P0.3, P4.1), the MAC/WIN switch (P0.4) and the
 * 3-position switch (P0.6, P0.7) are inputs with pull-ups: a switch position connects its pin to GND. The LED
 * channels on P1-P3 are outputs, low. P4.4 (high with USB power) and P4.7 (from the radio) are inputs without
 * pull-ups, P7.7 (low while the charger charges) is an input with pull-up, and P7.5 and P7.6 are outputs, low.
 * The radio's lines (radio.c): TXD (P5.5) is an output, high, until the EUART sends its first byte, and RXD (P5.6)
 * and P0.2 are inputs without pull-ups. P0.0 and P0.1 are the USB pins. The levels are written before the directions.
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
    if (bt_channel < 1 || bt_channel > 3) {
        bt_channel = 1;
    }
    radio_init();
    keyboard_post_init_user();
}

/* Consumer page usage of K686_VCMD */
#define VOICE_COMMAND 0x0CF

/* The protocol's host driver: k686.c sets it again at OFF, and a keymap can type through it at 2.4G and BT. */
host_driver_t *k686_usb_driver;

/* The USB device is off at 2.4G and BT, as in the stock firmware. A keymap can keep it on. */
__attribute__((weak)) bool k686_usb_at_radio(void) {
    return false;
}

static uint8_t k686_mode = RADIO_OFF;
static bool    usb_stopped;

/* A link key held in its mode (1-3 for Fn+1-Fn+3 at BT, LINK_KEY_24G for Fn+4 at 2.4G, 0 none), the time of its
 * press, and whether the hold has started pairing */
#define PAIR_HOLD_MS 3000
#define LINK_KEY_24G 4
static uint8_t  link_key;
static uint16_t link_key_time;
static bool     link_key_paired;

/* The battery (housekeeping_task_kb): K686_BATT is held; the battery is low or critical; the changes of the battery
 * LED's blink still to come, and the polls of the current change */
#define BLINK_CHANGES 10
static bool    battery_key;
static bool    battery_low;
static bool    battery_critical;
static uint8_t blink_changes;
static uint8_t blink_polls;

/* The keys are released through the driver of the mode that ends. At OFF the radio receives its OFF frames after those
 * releases (radio.c). */
static void set_mode(uint8_t mode) {
    if (mode == k686_mode) {
        return;
    }
    clear_keyboard();
    link_key = 0;
    if (mode != RADIO_OFF) {
        if (!usb_stopped && !k686_usb_at_radio()) {
            usb_device_stop();
            usb_stopped = true;
        }
        host_set_driver(&radio_driver);
        radio_connect(mode == RADIO_BT ? bt_channel : 0, false);
    } else {
        radio_disconnect();
        host_set_driver(k686_usb_driver);
        if (usb_stopped) {
            usb_device_init();
            usb_stopped = false;
        }
    }
    k686_mode = mode;
}

/* Channel 0 is 2.4G, and 1-3 are BT1-BT3; the BT channel is saved. */
static void select_channel(uint8_t ch, bool pair) {
    if (ch && bt_channel != ch) {
        bt_channel = ch;
        redragon_save_settings();
    }
    radio_connect(ch, pair);
}

/* QK_CLEAR_EEPROM or RD_KTOGC pressed with Ctrl held: the settings are cleared at the release (redragon_sh68f90.c) */
static bool reset_armed;

/* The volume and Mute codes of the knob keycodes are released at each key release in either mode, so that a mode
 * switch while a key is held does not leave a code pressed on the host. */
bool process_record_kb(uint16_t keycode, keyrecord_t *record) {
    /* While the battery is low, each key press makes the battery LED blink red, as in the stock firmware. */
    if (record->event.pressed && battery_low && !battery_critical) {
        blink_changes = BLINK_CHANGES;
        blink_polls   = 0;
    }
    if (!process_record_user(keycode, record)) {
        return false;
    }
    /* The radio's bonds are reset with the settings, before the restart */
    if (keycode == QK_CLEAR_EEPROM || keycode == RD_KTOGC) {
        if (record->event.pressed) {
            reset_armed = (get_mods() & MOD_MASK_CTRL) != 0;
        } else if (reset_armed) {
            radio_reset_bonds();
        }
    }
    if (!redragon_process_record(keycode, record)) {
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
    case K686_BT1:
    case K686_BT2:
    case K686_BT3:
    case K686_24G: {
        uint8_t key = keycode - K686_BT1 + 1;

        if (record->event.pressed) {
            if (k686_mode == (key == LINK_KEY_24G ? RADIO_24G : RADIO_BT)) {
                link_key        = key;
                link_key_time   = timer_read();
                link_key_paired = false;
            }
        } else if (link_key == key) {
            if (!link_key_paired) {
                select_channel(key == LINK_KEY_24G ? 0 : key, false);
            }
            link_key = 0;
        }
        return false;
    }
    case K686_BATT:
        battery_key = record->event.pressed;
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

/* While the MCU sleeps in USB suspend, the LEDs and the key scan are off and P7.5 is high, as in the stock firmware's
 * wired suspend; the keys wake the MCU (led_pwm.h). */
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

/* Every LED is off at critical battery. */
static void lock_leds_set(led_t led_state) {
    bool lit = !battery_critical;

    led_fx_set_color(LOCK_LED_SLOT, lit && led_state.num_lock ? INDICATOR_VAL : 0, 0, lit && led_state.caps_lock ? INDICATOR_VAL : 0);
}

bool led_update_kb(led_t led_state) {
    bool res = led_update_user(led_state);

    if (res) {
        lock_leds_set(led_state);
    }
    return res;
}

/* The battery LED (matrix row 11, column 4), in the colors of the number-row keys (led_fx_color()). With USB power it
 * shows P7.7, as in the stock firmware: red while the charger charges (P7.7 low) and green otherwise. P7.7 is polled
 * with P4.4, and a level counts after 20 low or 200 high polls in a row. On battery at 2.4G and BT it has the color of
 * the last number-row key that K686_BATT lights. While the battery is low, a key press makes it blink red:
 * BLINK_CHANGES changes of BLINK_POLLS polls, starting lit. */
#define BATTERY_LED_SLOT (11 * LED_FX_ROWS + 4)
#define CHARGE_LOW_POLLS 20
#define CHARGE_HIGH_POLLS 200
#define BLINK_POLLS 16

/* Low battery, on battery at 2.4G and BT: a battery value below BATTERY_LOW (30 %) makes the battery low, one below
 * BATTERY_CRITICAL (10 %) for CRITICAL_POLLS polls in a row makes it critical, and one above BATTERY_RECOVERED (40 % and
 * above) for RECOVERED_POLLS polls in a row clears both, as USB power does. Low or critical turns the key lighting off,
 * and critical turns every LED off. These are the stock firmware's values, except BATTERY_RECOVERED, which is 912
 * there (90 %), so that only a charge clears the low battery. */
#define BATTERY_LOW 781
#define BATTERY_CRITICAL 737
#define BATTERY_RECOVERED 802
#define CRITICAL_POLLS 200
#define RECOVERED_POLLS 100

/*
 * While K686_BATT is held at 2.4G and BT, the number row shows the battery percent in place of the key lighting:
 * key k (0 for Grave, 1-9, 10 for 0) stands for k * 10 %. It is lit fully at that percent and above, and the key above
 * the last one lit fully shows the rest of the percent in tenths (87 % lights Grave through 8 fully and 9 at 7 tenths).
 * The key colors run from red at Grave to green at 0, at hue k * 6.4 on led_fx's wheel of 192. A key at f tenths has
 * percent_val[f], the perceived brightness of f tenths by CIE 1931 lightness.
 */
#define NUMBER_ROW 1
#define NUMBER_KEYS 11
static __code const uint8_t key_red[NUMBER_KEYS]   = {255, 255, 255, 255, 255, 255, 207, 151, 103, 47, 0};
static __code const uint8_t key_green[NUMBER_KEYS] = {0, 48, 104, 152, 208, 255, 255, 255, 255, 255, 255};
static __code const uint8_t percent_val[11]        = {0, 3, 8, 16, 29, 47, 72, 104, 145, 195, 255};
/* a * b / 255, rounded down; b = 255 gives a */
#define SCALE8(a, b) ((uint8_t)(((uint16_t)(a) * (b) + (a)) >> 8))
/* The battery LED's colors by battery_led: off, then the key colors at INDICATOR_VAL */
static __code const uint8_t battery_red[NUMBER_KEYS + 1]   = {0, 208, 208, 208, 208, 208, 208, 168, 123, 84, 38, 0};
static __code const uint8_t battery_green[NUMBER_KEYS + 1] = {0, 0, 39, 84, 124, 169, 208, 208, 208, 208, 208, 208};
_Static_assert(INDICATOR_VAL == 208, "battery_red, battery_green: the key colors at INDICATOR_VAL");

/* The 3-position switch: P0.7 low at 2.4G, P0.6 low at BT, both high at OFF. A position counts after 10 polls in a
 * row, as in the stock firmware, except the position at start-up, which counts at once. */
#define SWITCH_POLLS 10

static uint8_t switch_position(void) {
    return !gpio_read_pin(PORT0_7) ? RADIO_24G : !gpio_read_pin(PORT0_6) ? RADIO_BT : RADIO_OFF;
}

/* The M LED (matrix row 11, column 5) at 2.4G and BT: white at 2.4G, and blue, red, or green for BT1-BT3, blinking
 * with half-periods of 80 ms (8 polls) at link state 1 and 250 ms at link state 2, and steady at link state 3, as in
 * the stock firmware. It is off at OFF and at link state 0. Its colors by channel, as bits: 1 red, 2 green, 4 blue. */
#define MODE_LED_SLOT (11 * LED_FX_ROWS + 5)
static __code const uint8_t mode_led_colors[] = {7, 4, 1, 2};

static uint16_t power_poll_time;
static uint8_t  power_count;
static bool     usb_power = false;
static uint8_t  charge_count;
static bool     charging = false;
static uint8_t  battery_led;
static uint8_t  critical_count;
static uint8_t  recovered_count;
static uint8_t  switch_next = RADIO_OFF;
static uint8_t  switch_count;
static uint8_t  mode_led;
static uint8_t  mode_led_count;
static bool     mode_led_blink;
/* The percent that the number row shows, RADIO_NO_PERCENT for none; the key lighting is off */
static uint8_t light_percent = RADIO_NO_PERCENT;
static bool    light_off;

static void mode_led_task(void) {
    uint8_t half = radio_link == 1 ? 8 : radio_link == 2 ? 25 : 0;
    uint8_t color;

    if (k686_mode == RADIO_OFF || radio_link == 0 || radio_link > 3 || battery_critical) {
        color = 0;
    } else {
        color = mode_led_colors[k686_mode == RADIO_BT ? bt_channel : 0];
        if (half) {
            if (++mode_led_count >= half) {
                mode_led_count = 0;
                mode_led_blink = !mode_led_blink;
            }
            if (!mode_led_blink) {
                color = 0;
            }
        }
    }
    if (color != mode_led) {
        mode_led = color;
        led_fx_set_color(MODE_LED_SLOT, color & 1 ? INDICATOR_VAL : 0, color & 2 ? INDICATOR_VAL : 0, color & 4 ? INDICATOR_VAL : 0);
    }
}

static void battery_check(void) {
    uint16_t v        = radio_battery;
    bool     critical = battery_critical;

    if (usb_power || k686_mode == RADIO_OFF) {
        battery_low     = false;
        critical        = false;
        critical_count  = 0;
        recovered_count = 0;
    } else {
        if (v < BATTERY_LOW) {
            battery_low = true;
        }
        if (v >= BATTERY_CRITICAL) {
            critical_count = 0;
        } else if (critical_count < CRITICAL_POLLS && ++critical_count == CRITICAL_POLLS) {
            critical = true;
        }
        if (v <= BATTERY_RECOVERED) {
            recovered_count = 0;
        } else if (++recovered_count >= RECOVERED_POLLS) {
            recovered_count = 0;
            battery_low     = false;
            critical        = false;
        }
    }
    if (critical != battery_critical) {
        led_t leds = host_keyboard_led_state();

        battery_critical = critical;
        blink_changes    = 0;
        lock_leds_set(leds);
    }
}

/* battery_led: 0 off, or 1 + the number-row key whose color the LED has (1 red, NUMBER_KEYS green) */
static void battery_led_task(void) {
    uint8_t c = 0;

    if (!battery_critical) {
        if (blink_changes) {
            if (!(blink_changes & 1)) {
                c = 1;
            }
            if (++blink_polls >= BLINK_POLLS) {
                blink_polls = 0;
                blink_changes--;
            }
        } else if (usb_power) {
            c = charging ? 1 : NUMBER_KEYS;
        } else if (k686_mode != RADIO_OFF && radio_percent != RADIO_NO_PERCENT) {
            c = radio_percent + 9;
            c = c / 10 + 1;
        }
    }
    if (c != battery_led) {
        battery_led = c;
        led_fx_set_color(BATTERY_LED_SLOT, battery_red[c], battery_green[c], 0);
    }
}

/* The key lighting is rendered again when what led_fx_color() gives changes. */
static void light_task(void) {
    uint8_t p   = RADIO_NO_PERCENT;
    bool    off = battery_low || battery_critical;

    if (battery_key && k686_mode != RADIO_OFF && !battery_critical) {
        p = radio_percent;
    }
    if (p != light_percent || off != light_off) {
        light_percent = p;
        light_off     = off;
        led_fx_refresh();
    }
}

void led_fx_color(uint8_t slot, __data uint8_t *rgb) {
    uint8_t k, f, t, v;

    if (light_percent != RADIO_NO_PERCENT) {
        k = slot / LED_FX_ROWS;
        if (slot - k * LED_FX_ROWS == NUMBER_ROW && k < NUMBER_KEYS) {
            t = light_percent + 10;
            f = t > k * 10 ? t - k * 10 : 0;
            v = percent_val[f > 10 ? 10 : f];
            rgb[0] = SCALE8(key_red[k], v);
            rgb[1] = SCALE8(key_green[k], v);
            rgb[2] = 0;
            return;
        }
    } else if (!light_off) {
        return;
    }
    rgb[0] = 0;
    rgb[1] = 0;
    rgb[2] = 0;
}

/* In USB suspend at OFF (usb_sleep()): the switch position counts as in housekeeping_task_kb(), and a new position that
 * has counted ends the sleep, so that housekeeping_task_kb() selects its mode at once. A key press that woke the MCU
 * ends it too. */
bool sh68f90_sleep_poll_kb(void) {
    uint8_t pos;

    if (LED_PWM_KEY_WOKE()) {
        return true;
    }
    pos = switch_position();
    if (pos != switch_next) {
        switch_next  = pos;
        switch_count = 0;
    } else if (switch_count < SWITCH_POLLS && ++switch_count == SWITCH_POLLS) {
        return pos != k686_mode;
    }
    return false;
}

void housekeeping_task_kb(void) {
    if (!k686_usb_driver) {
        k686_usb_driver = host_get_driver();
        /* The position at start-up counts at once. Without a host, the USB controller reports a suspend a few
         * milliseconds after the start-up, and the MCU would sleep USB_SLEEP_HOLD_MS later (SH68F90_SUSPEND_SLEEP) and
         * select the mode only after SWITCH_POLLS polls in the sleep. set_mode() stops the USB device at 2.4G and BT. */
        switch_next  = switch_position();
        switch_count = SWITCH_POLLS;
        set_mode(switch_next);
    }
    if (link_key && !link_key_paired && timer_elapsed(link_key_time) >= PAIR_HOLD_MS) {
        select_channel(link_key == LINK_KEY_24G ? 0 : link_key, true);
        link_key_paired = true;
    }

    if (timer_elapsed(power_poll_time) >= POWER_POLL_MS) {
        bool    level = gpio_read_pin(PORT4_4);
        bool    low   = !gpio_read_pin(PORT7_7);
        uint8_t pos   = switch_position();

        if (pos != switch_next) {
            switch_next  = pos;
            switch_count = 0;
        } else if (switch_count < SWITCH_POLLS) {
            switch_count++;
        }
        if (switch_count == SWITCH_POLLS) {
            set_mode(switch_next);
        }
        mode_led_task();

        power_poll_time = timer_read();
        if (level == usb_power) {
            power_count = 0;
        } else if (++power_count >= POWER_POLLS) {
            usb_power   = level;
            power_count = 0;
            radio_set_usb_power(level);
        }
        gpio_write_pin(PORT7_6, !usb_power);

        if (low == charging) {
            charge_count = 0;
        } else if (++charge_count >= (low ? CHARGE_LOW_POLLS : CHARGE_HIGH_POLLS)) {
            charging     = low;
            charge_count = 0;
        }
        battery_check();
        battery_led_task();
        light_task();
    }
    redragon_task();
    radio_task();

    housekeeping_task_user();
}
