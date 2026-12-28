/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "redragon_ch555.h"
#include "led_dma.h"
#include "flash_store.h"
#ifdef EEPROM_CH555_CODE_FLASH
#    include "eeprom_ch555_code_flash.h"
#endif
#ifdef RAW_ENABLE
#    include "raw_hid.h"
#    include "usb_descriptor.h" // RAW_EPSIZE
#endif
#ifdef VIA_ENABLE
#    include "via.h"
#endif

_Static_assert(LED_FX_SAVE_SIZE + REDRAGON_KB_SETTINGS <= FLASH_STORE_SIZE, "saved settings: at most FLASH_STORE_SIZE bytes");

/* Win Lock: while it is on, LGUI/RGUI presses are blocked and the Win Lock LED (if any) is lit. Releases pass, so a
 * GUI key held when Win Lock turns on is released on the host. */
static bool win_lock = false;

/* QK_CLEAR_EEPROM was pressed with Ctrl held */
static bool clear_armed = false;

/* Settings saved in the data flash SAVE_DELAY after the last change: the lighting settings (led_fx.c), then
 * redragon_kb_settings[]. */
#define SAVE_DELAY 3000 // ms
static uint16_t save_time;
static bool     save_pending = false;

/* Jump to the bootloader if Esc is held at power-up, before any other QMK code runs. Esc is at column P0.0, row P4.0.
 * Temporarily switches P4 from LED drive to key input with a pull-up for the read, then restores the mode registers. */
void early_hardware_init_pre(void) {
    uint8_t         p4_led_key = P4_LED_KEY;
    uint8_t         p4_mod_oc  = P4_MOD_OC;
    uint8_t         p0_mod_oc  = P0_MOD_OC;
    uint8_t         p0_dir_pu  = P0_DIR_PU;
    __xdata uint8_t esc;

    P4_LED_KEY = 0xFF;
    P4_MOD_OC  = 0xFF;
    P4_0       = 1;
    P0_MOD_OC &= ~(uint8_t)1;
    P0_DIR_PU |= 1;
    P0_0 = 0;
    wait_us(50);
    esc  = !P4_0;
    P0_0 = 1;
    P0_DIR_PU  = p0_dir_pu;
    P0_MOD_OC  = p0_mod_oc;
    P4_MOD_OC  = p4_mod_oc;
    P4_LED_KEY = p4_led_key;
    if (esc) {
        bootloader_jump();
    }
}

void redragon_settings_changed(void) {
    save_pending = true;
    save_time    = timer_read();
}

__code const uint8_t *redragon_init(void) {
    __code const uint8_t *p;

#ifdef LED_INDICATOR_ENABLE_PIN
    gpio_set_pin_output(LED_INDICATOR_ENABLE_PIN);
    gpio_write_pin_low(LED_INDICATOR_ENABLE_PIN);
#endif
#ifdef LED_WIN_LOCK_PIN
    gpio_set_pin_output(LED_WIN_LOCK_PIN);
    gpio_write_pin_low(LED_WIN_LOCK_PIN);
#endif

    p = flash_store_find();
    if (!p) {
        return 0;
    }
    led_fx_load(p);
    return p + LED_FX_SAVE_SIZE;
}

/* Key presses for the lighting effects: the LED of key (row, column) is group row of COM column. Encoder events
 * have row numbers above the matrix and no LED. */
bool pre_process_record_kb(uint16_t keycode, keyrecord_t *record) {
    if (record->event.pressed && record->event.key.row < MATRIX_ROWS) {
        led_fx_key_pressed(record->event.key.col * LED_DMA_GROUPS + record->event.key.row);
    }
    return pre_process_record_user(keycode, record);
}

bool redragon_process_record(uint16_t keycode, keyrecord_t *record) {
    if (keycode >= RD_KMODE && keycode < RD_KB_SAFE_RANGE) {
        if (record->event.pressed) {
            led_fx_adjust(keycode - RD_KMODE, get_mods() & MOD_MASK_SHIFT);
            redragon_settings_changed();
        }
        return false;
    }
    switch (keycode) {
    case RD_WINLK:
        if (record->event.pressed) {
            win_lock = !win_lock;
#ifdef LED_WIN_LOCK_PIN
            gpio_write_pin(LED_WIN_LOCK_PIN, win_lock);
#endif
#ifdef LED_WIN_LOCK_BYTE
            led_dma_buf[LED_WIN_LOCK_BYTE] = win_lock ? 0xFF : 0;
#endif
        }
        return false;
    case QK_CLEAR_EEPROM:
        /* Only with Ctrl held at the press. On release, so that the key is up when the keyboard starts again. */
        if (record->event.pressed) {
            clear_armed = (get_mods() & MOD_MASK_CTRL) != 0;
        } else if (clear_armed) {
            flash_store_clear();
#ifdef EEPROM_CH555_CODE_FLASH
            eeprom_code_flash_clear();
#endif
            soft_reset_keyboard();
        }
        return false;
    case KC_LGUI:
    case KC_RGUI:
        return !win_lock || !record->event.pressed;
    }
    return true;
}

static void save_settings(void) {
    __xdata uint8_t rec[LED_FX_SAVE_SIZE + REDRAGON_KB_SETTINGS];

    save_pending = false;
    led_fx_save(rec);
#if REDRAGON_KB_SETTINGS > 0
    {
        uint8_t i;
        for (i = 0; i < REDRAGON_KB_SETTINGS; i++) {
            rec[LED_FX_SAVE_SIZE + i] = redragon_kb_settings[i];
        }
    }
#endif
    flash_store_save(rec, sizeof(rec));
}

void redragon_task(void) {
    led_fx_task();
    if (save_pending && timer_elapsed(save_time) >= SAVE_DELAY) {
        save_settings();
    }
}

#if defined(LED_NUM_LOCK_BYTE) || defined(LED_CAPS_LOCK_BYTE) || defined(LED_SCROLL_LOCK_BYTE)
void redragon_led_update(led_t led_state) {
#    ifdef LED_NUM_LOCK_BYTE
    led_dma_buf[LED_NUM_LOCK_BYTE] = led_state.num_lock ? 0xFF : 0;
#    endif
#    ifdef LED_CAPS_LOCK_BYTE
    led_dma_buf[LED_CAPS_LOCK_BYTE] = led_state.caps_lock ? 0xFF : 0;
#    endif
#    ifdef LED_SCROLL_LOCK_BYTE
    led_dma_buf[LED_SCROLL_LOCK_BYTE] = led_state.scroll_lock ? 0xFF : 0;
#    endif
}
#endif

#ifdef RAW_ENABLE
/*
 * Read-only access to code and data flash over raw HID, used by flash tools for backups.
 * All replies are 32 bytes, zero-padded.
 *
 * Request: byte 0 = FLASH_READ, bytes 1-2 = little-endian address, byte 3 = count (1-28).
 *          The read must stay below BOOT_LOAD_ADDR.
 * Reply:   bytes 0-3 echo the request header, followed by count bytes from flash.
 * Error:   byte 0 = 0xFF (zero-padded) on an out-of-range read or bad count, or on any
 *          other command when VIA is disabled. With VIA enabled, other commands go to VIA.
 */
#    define FLASH_READ 0x82

static void flash_read(uint8_t *data) {
    static uint8_t reply[RAW_EPSIZE];
    uint16_t       addr  = data[1] | (uint16_t)data[2] << 8;
    uint8_t        count = data[3];

    memset(reply, 0, sizeof(reply));
    if (data[0] == FLASH_READ && count >= 1 && count <= sizeof(reply) - 4 && addr <= BOOT_LOAD_ADDR - count) {
        memcpy(reply, data, 4);
        memcpy(reply + 4, (__code const uint8_t *)addr, count);
    } else {
        reply[0] = 0xFF;
    }
    raw_hid_send(reply, sizeof(reply));
}

#    ifdef VIA_ENABLE
bool via_command_kb(uint8_t *data, uint8_t length) {
    (void)length;
    if (data[0] != FLASH_READ) {
        return false;
    }
    flash_read(data);
    return true;
}
#    else
void raw_hid_receive(uint8_t *data, uint8_t length) {
    (void)length;
    flash_read(data);
}
#    endif
#endif

/* Settings that wait for their save are saved at the start of a suspend: the timer of the delay stops while the MCU
 * sleeps (CH555_SUSPEND_SLEEP), and the host can cut the power during the suspend. */
void redragon_suspend(bool suspended) {
    if (suspended && save_pending) {
        save_settings();
    }
#ifdef LED_INDICATOR_ENABLE_PIN
    gpio_write_pin(LED_INDICATOR_ENABLE_PIN, suspended);
#endif
    led_dma_output(!suspended);
}
