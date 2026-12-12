/* SPDX-License-Identifier: GPL-2.0-or-later */

#pragma once

#include "redragon_sh68f90.h"

/* Keyboard keycodes (k761.c):
 *   K761_ATAB             Alt+Tab (stock Fn+F3); keeps Alt held until its layer deactivates, or for 840 ms after the
 *                         last release on the base layer
 *   K761_RLMD             toggle roller mode between volume and key LED brightness (saved with lighting settings)
 *   K761_RLDN, K761_RLUP  roller down/up (encoder map): adjust volume or key LED brightness
 *   K761_RLPR             roller press: tap to mute (volume mode) or toggle key LEDs (brightness mode); hold 2 s for
 *                         LCD date/time setup
 *   K761_VCMD             Voice Command consumer usage (0xCF) for F4 on the MAC base layer (no built-in QMK keycode)
 */
enum k761_keycodes {
    K761_ATAB = RD_KB_SAFE_RANGE,
    K761_RLMD,
    K761_RLDN,
    K761_RLUP,
    K761_RLPR,
    K761_VCMD,
};
