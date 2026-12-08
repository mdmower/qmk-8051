/* SPDX-License-Identifier: GPL-2.0-or-later */

#pragma once

#include "redragon_sh68f90.h"

/* Keyboard keycodes (k686.c):
 *   K686_KNMD             knob mode: volume or key LED brightness, saved with the lighting settings
 *   K686_KNDN, K686_KNUP  knob turns in the encoder map: volume or key LED brightness, down and up
 *   K686_KNPR             knob press: Mute, or the key LEDs on and off while the knob is in brightness mode
 *   K686_VCMD             F4 of the MAC base layer: the consumer usage Voice Command (0xCF), which QMK has no
 *                         keycode for
 *   K686_BT1-K686_BT3     at BT: a press of less than 3 s selects BT channel 1-3, and a press of 3 s pairs it
 *   K686_24G              at 2.4G: a press of less than 3 s connects, and a press of 3 s pairs a receiver
 *   K686_BATT             at 2.4G and BT on battery: while held, the number row shows the battery percent
 *   K686_ATAB             Alt+Tab: holds Alt until its layer turns off, or for 840 ms after the last release on
 *                         the base layer
 */
enum k686_keycodes {
    K686_KNMD = RD_KB_SAFE_RANGE,
    K686_KNDN,
    K686_KNUP,
    K686_KNPR,
    K686_VCMD,
    K686_BT1,
    K686_BT2,
    K686_BT3,
    K686_24G,
    K686_BATT,
    K686_ATAB,
};
