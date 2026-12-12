/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "k761.h"
#include "led_pwm.h"
#include "link.h"

/* Saved in EEPROM alongside lighting settings:
 *   [0] roller mode (0 = volume, 1 = key LED brightness) */
__xdata uint8_t redragon_kb_settings[REDRAGON_KB_SETTINGS];
#define roller_light redragon_kb_settings[0]

/* Ensure the LED driver never drives pins used by the other chip, roller, USB power, or LED supply: P0.5-P0.7, P4.1,
 * P4.3, P4.7, P5.5, P5.6, and P7.5-P7.7. */
#define NOT_RESERVED(p, b) &&!(((p) == 0 && (b) >= 5) || ((p) == 4 && ((b) == 1 || (b) == 3 || (b) == 7)) || ((p) == 5 && ((b) == 5 || (b) == 6)) || ((p) == 7 && (b) >= 5))
_Static_assert(LED_PWM_ROWS == 6 && (1 LED_PWM_COLUMN_PINS(NOT_RESERVED)), "LED_PWM_ROWS: 6; LED_PWM_COLUMN_PINS: not P0.5-P0.7, P4.1, P4.3, P4.7, P5.5, P5.6, or P7.5-P7.7");

/*
 * Configure all pins to match the stock firmware's direction, pull-up, and initial level (output levels are written
 * before directions):
 * - Key matrix: rows (shared with LED columns) are outputs driven high; the six key inputs are inputs with pull-ups.
 * - LEDs: channels on P1-P3 are outputs driven low.
 * - Other chip (link.c): TXD (P5.5) is an output driven high until the EUART sends its first byte; RXD (P5.6), request
 *   line P4.1, and P0.5 are inputs with pull-ups. P4.1 has its data bit at 0, so link.c drives it low by making it an
 *   output.
 * - Roller: P0.6 and P0.7 are inputs with pull-ups.
 * - USB: P0.0 and P0.1 are the USB pins; P4.3 (USB power, inferred) is an input without a pull-up.
 * - Other outputs: P4.7 and P7.5 driven high; P7.6 and P7.7 driven low.
 */
static void port_init(void) {
    P0    = 0x1C;
    P0PCR = 0xFC;
    P0CR  = 0x1C;
    P1    = 0x00;
    P1PCR = 0x00;
    P1CR  = 0x3F;
    P2    = 0x00;
    P2PCR = 0x00;
    P2CR  = 0x3F;
    P3    = 0x00;
    P3PCR = 0x02;
    P3CR  = 0x3F;
    P4    = 0xF5;
    P4PCR = 0xF7;
    P4CR  = 0xF5;
    P5    = 0xA7;
    P5PCR = 0xDF;
    P5CR  = 0xA7;
    P6    = 0xFF;
    P6PCR = 0xFF;
    P6CR  = 0xFF;
    P7    = 0x30;
    P7PCR = 0xFF;
    P7CR  = 0xF0;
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

/* Skip the stock startup animation and go straight to the home screen. The other chip triggers that animation on the
 * stock firmware's first LCD frame (50 08 01 00), so we never send it or the connection splash (50 17). Until the
 * switches are read, report wired WIN mode to match the default layer. */
void keyboard_post_init_kb(void) {
    redragon_init();
    link_init();
    link_lcd_set(LCD_STATUS, LCD_STATUS_WIRED);
    link_lcd_set(LCD_SCREEN, LCD_SCREEN_HOME);
    keyboard_post_init_user();
}

/* Consumer page usage for K761_VCMD */
#define VOICE_COMMAND 0x0CF

/* K761_ATAB (matches stock firmware): the first press holds Alt. If triggered from a layer above the base layer, Alt is
 * released when that layer turns off; otherwise, it is released ALT_TAB_TIMEOUT ms after the last release. The stock
 * firmware counts 400 key-processing passes (2 per 4.2 ms LED frame, or 840 ms). */
#define ALT_TAB_TIMEOUT 840
static bool          alt_tab_active;
static bool          alt_tab_held;
static layer_state_t alt_tab_layers;
static uint16_t      alt_tab_time;

/* On release, always unregister volume or Mute for roller keycodes regardless of mode, so switching modes mid-press
 * cannot leave a key stuck on the host. */
bool process_record_kb(uint16_t keycode, keyrecord_t *record) {
    if (!process_record_user(keycode, record) || !redragon_process_record(keycode, record)) {
        return false;
    }
    switch (keycode) {
        case K761_ATAB:
            if (record->event.pressed) {
                if (!alt_tab_active) {
                    alt_tab_layers = layer_state;
                    register_code(KC_LALT);
                    alt_tab_active = true;
                }
                register_code(KC_TAB);
            } else {
                unregister_code(KC_TAB);
                alt_tab_time = timer_read();
            }
            alt_tab_held = record->event.pressed;
            return false;
        case K761_RLMD:
            if (record->event.pressed) {
                roller_light = !roller_light;
                redragon_save_settings();
            }
            return false;
        case K761_RLDN:
        case K761_RLUP:
            if (!record->event.pressed) {
                unregister_code(keycode == K761_RLDN ? KC_VOLD : KC_VOLU);
            } else if (roller_light) {
                led_fx_adjust(LED_FX_VAL, keycode == K761_RLDN);
                redragon_save_settings();
            } else {
                register_code(keycode == K761_RLDN ? KC_VOLD : KC_VOLU);
            }
            return false;
        case K761_RLPR:
            if (!record->event.pressed) {
                unregister_code(KC_MUTE);
            } else if (roller_light) {
                led_fx_adjust(LED_FX_ON, false);
                redragon_save_settings();
            } else {
                register_code(KC_MUTE);
            }
            return false;
        case K761_VCMD:
            host_consumer_send(record->event.pressed ? VOICE_COMMAND : 0);
            return false;
    }
    return true;
}

/* Process the WIN/MAC switch from F1 reply byte 4 (called by link.c). As in stock firmware, a new position takes effect
 * after two consecutive identical replies. The 2.4G/OFF/BT switch is ignored. Default layer is 0 for WIN and 2 for MAC
 * (layers 2-3 hold the stock MAC keymaps). Entering MAC mode clears and saves Win Lock (matching GU_TOGG and K686),
 * unlike stock firmware, which leaves it enabled and ignores it in MAC mode. */
#define SWITCH_REPLIES 2
static __xdata uint8_t win_replies;
static __xdata uint8_t mac_replies;
static __xdata uint8_t mac_state = 0xFF;

void link_switches_received(uint8_t switches) {
    uint8_t mac = (switches & LINK_SW_MAC) ? 1 : 0;

    if (mac) {
        win_replies = 0;
        if (mac_replies < SWITCH_REPLIES) {
            mac_replies++;
        }
    } else {
        mac_replies = 0;
        if (win_replies < SWITCH_REPLIES) {
            win_replies++;
        }
    }
    if ((mac ? mac_replies : win_replies) < SWITCH_REPLIES || mac == mac_state) {
        return;
    }
    mac_state = mac;
    default_layer_set((layer_state_t)1 << (mac ? 2 : 0));
    if (mac && keymap_config.no_gui) {
        keymap_config.no_gui = false;
        eeconfig_update_keymap(&keymap_config);
    }
}

#define INDICATOR_VAL 208

/* Lock LED at matrix (14, 3), matching stock: Num Lock = blue (PWM15), Caps Lock = green (PWM14), Scroll Lock = red
 * (PWM13). Win Lock has no dedicated indicator; LWin follows the active lighting effect like other keys. */
#define LOCK_LED_SLOT (14 * LED_FX_ROWS + 3)

bool led_update_kb(led_t led_state) {
    bool res = led_update_user(led_state);

    if (res) {
        led_fx_set_color(LOCK_LED_SLOT, led_state.scroll_lock ? INDICATOR_VAL : 0, led_state.caps_lock ? INDICATOR_VAL : 0, led_state.num_lock ? INDICATOR_VAL : 0);
    }
    return res;
}

void housekeeping_task_kb(void) {
    if (alt_tab_active && (alt_tab_layers ? (layer_state & alt_tab_layers) != alt_tab_layers : !alt_tab_held && timer_elapsed(alt_tab_time) >= ALT_TAB_TIMEOUT)) {
        unregister_code(KC_LALT);
        alt_tab_active = false;
    }
    redragon_task();
    /* MAC mode clears Win Lock in link_switches_received(), so the Win Lock bit is set only in WIN mode, matching the
     * stock firmware. */
    link_lcd_set(LCD_LOCKS, (host_keyboard_leds() & 0x07) | (keymap_config.no_gui ? LCD_LOCKS_WIN_LOCK : 0));
    link_lcd_set(LCD_ROLLER, roller_light ? LCD_ROLLER_LIGHT : LCD_ROLLER_VOLUME);
    link_lcd_set(LCD_STATUS, mac_state == 1 ? LCD_STATUS_WIRED | LCD_STATUS_MAC : LCD_STATUS_WIRED);
    link_task();
}
