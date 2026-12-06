/* SPDX-License-Identifier: GPL-2.0-or-later */

#pragma once

#include "quantum.h"
#include "led_fx.h"

/*
 * Functions shared by the Redragon SH68F90A keyboards: the lighting keycodes and the lighting settings (led_fx.h),
 * saved in QMK's EEPROM data block. The keyboard's own code calls them from its *_kb functions. redragon_sh68f90.c
 * also defines eeconfig_init_kb_datablock(), pre_process_record_kb() and shutdown_kb().
 *
 * The keyboard's config.h defines EECONFIG_KB_DATA_SIZE as LED_FX_SAVE_SIZE + REDRAGON_KB_SETTINGS.
 *
 * Optional, in the keyboard's config.h:
 *   REDRAGON_KB_SETTINGS      number of bytes in redragon_kb_settings[], saved after the lighting settings
 */

/* Keycodes from QK_KB_0: the lighting settings in led_fx.h order, key LEDs, then side lights (with 2 zones); Shift
 * steps a setting back. RD_KVALD and RD_KSPDD step the key LED brightness and speed down (Shift: up). RD_KTOGC turns
 * the key LEDs on and off, and with Ctrl held it is QK_CLEAR_EEPROM. A keyboard's own keycodes start at
 * RD_KB_SAFE_RANGE. */
enum redragon_keycodes {
    RD_KMODE = QK_KB_0,
    RD_KHUE,
    RD_KSAT,
    RD_KVAL,
    RD_KSPD,
    RD_KTOG,
#if LED_FX_ZONES > 1
    RD_SMODE,
    RD_SHUE,
    RD_SSAT,
    RD_SVAL,
    RD_SSPD,
    RD_STOG,
#endif
    RD_KVALD,
    RD_KSPDD,
    RD_KTOGC,
    RD_KB_SAFE_RANGE
};

#ifndef REDRAGON_KB_SETTINGS
#    define REDRAGON_KB_SETTINGS 0
#endif
#if REDRAGON_KB_SETTINGS > 0
/* Defined by the keyboard, loaded by redragon_init(), and saved by redragon_save_settings(). */
extern __xdata uint8_t redragon_kb_settings[REDRAGON_KB_SETTINGS];
#endif

/* From keyboard_post_init_kb: loads the saved lighting settings and redragon_kb_settings[]. */
void redragon_init(void);
/* Writes the lighting settings and redragon_kb_settings[] to the EEPROM data block. */
void redragon_save_settings(void);
/* From process_record_kb: the lighting keycodes, each change written to the EEPROM data block; QK_CLEAR_EEPROM and
 * RD_KTOGC (pressed with Ctrl held, on release: clears QMK's EEPROM, then restarts the keyboard); and the keycodes
 * with a GUI modifier, which are sent also while Win Lock is on. Returns false for a key it has handled. */
bool redragon_process_record(uint16_t keycode, keyrecord_t *record);
/* From housekeeping_task_kb: the lighting effects. */
void redragon_task(void);
