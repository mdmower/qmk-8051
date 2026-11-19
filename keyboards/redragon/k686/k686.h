/* SPDX-License-Identifier: GPL-2.0-or-later */

#pragma once

#include "redragon_sh68f90.h"

/* Keyboard keycodes (k686.c):
 *   K686_KNMD             knob mode: volume or key LED brightness, saved with the lighting settings
 *   K686_KNDN, K686_KNUP  knob turns in the encoder map: volume or key LED brightness, down and up
 *   K686_KNPR             knob press: Mute, or the key LEDs on and off while the knob is in brightness mode
 *   K686_VCMD             F4 of the MAC base layer: the consumer usage Voice Command (0xCF), which QMK has no
 *                         keycode for
 */
enum k686_keycodes {
    K686_KNMD = RD_KB_SAFE_RANGE,
    K686_KNDN,
    K686_KNUP,
    K686_KNPR,
    K686_VCMD,
};
