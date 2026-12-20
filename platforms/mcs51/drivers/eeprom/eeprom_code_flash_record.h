/* SPDX-License-Identifier: GPL-2.0-or-later */

#pragma once

#include <stdint.h>
#include "eeconfig.h"
#include "nvm_eeconfig.h"

/* Record embedded in firmware images that store QMK's EEPROM in code flash. Flash tools find it by its marker to
 * check compatibility before copying saved settings into a new image. The firmware will not load a store with a
 * mismatched size or layout. QMK resets all settings if the magic number at the start of the EEPROM differs, or just
 * the keyboard data block if its version does. All multi-byte fields are little-endian. Bump EEPROM_RECORD_FORMAT
 * when changing any fields after it. */
#define EEPROM_RECORD_MARKER {'Q', 'E', 'E', 'P', 'R', 'O', 'M'}
#define EEPROM_RECORD_FORMAT 1

typedef struct {
    uint8_t  marker[7];
    uint8_t  format;
    uint16_t size;            // EEPROM_SIZE
    uint16_t address;         // start of the store in code flash
    uint16_t layout;          // layout number in each saved copy's header
    uint16_t magic;           // EECONFIG_MAGIC_NUMBER
    uint32_t kb_data_version; // EECONFIG_KB_DATA_VERSION; ignore if 0 (no data block)
} eeprom_code_flash_record_t;

_Static_assert(sizeof(eeprom_code_flash_record_t) == 20, "EEPROM record: 20 bytes");
