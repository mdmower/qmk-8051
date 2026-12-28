/* SPDX-License-Identifier: GPL-2.0-or-later */

#pragma once

#include <stddef.h>
#include <stdint.h>
#include "eeconfig.h"
#include "nvm_eeconfig.h"
#ifdef VIA_ENABLE
#    include "keycodes.h"
#    include "dynamic_keymap.h"
#    include "via.h"
#    include "nvm_eeprom_eeconfig_internal.h"
#    include "nvm_eeprom_via_internal.h"
#    ifdef ENCODER_MAP_ENABLE
#        include "encoder.h"
#    endif
#endif

/* Record embedded in firmware images that store QMK's EEPROM in code flash. Flash tools find it by its marker to
 * check compatibility before copying saved settings into a new image. The firmware will not load a store with a
 * mismatched size or layout. QMK resets all settings if the magic number at the start of the EEPROM differs, or just
 * the keyboard data block if its version does. All multi-byte fields are little-endian. Bump EEPROM_RECORD_FORMAT
 * when changing any fields after it. */
#define EEPROM_RECORD_MARKER {'Q', 'E', 'E', 'P', 'R', 'O', 'M'}
#define EEPROM_RECORD_FORMAT 2

/* At startup, VIA resets the dynamic keymap, encoder map, and macros if the build date stored at via_magic does not
 * match the running firmware's build date. Two firmware images with the same arrangement value store them at the same
 * EEPROM offsets with the same keycode encoding, so a flash tool can preserve them across an update by writing the new
 * build date into the copied EEPROM data. The arrangement value is a 32-bit FNV-1a hash of QMK's keycode version and
 * the values that determine those offsets. */
#ifdef VIA_ENABLE
#    ifdef ENCODER_MAP_ENABLE
#        define EEPROM_RECORD_ENCODERS NUM_ENCODERS
#    else
#        define EEPROM_RECORD_ENCODERS 0
#    endif
#    define EEPROM_RECORD_FNV(h, v) ((uint32_t)(((uint32_t)(h) ^ (uint32_t)(v)) * 16777619UL))
#    define EEPROM_RECORD_H1 EEPROM_RECORD_FNV(2166136261UL, QMK_KEYCODES_VERSION_BCD)
#    define EEPROM_RECORD_H2 EEPROM_RECORD_FNV(EEPROM_RECORD_H1, VIA_EEPROM_MAGIC_ADDR)
#    define EEPROM_RECORD_H3 EEPROM_RECORD_FNV(EEPROM_RECORD_H2, VIA_EEPROM_LAYOUT_OPTIONS_SIZE)
#    define EEPROM_RECORD_H4 EEPROM_RECORD_FNV(EEPROM_RECORD_H3, VIA_EEPROM_CUSTOM_CONFIG_SIZE)
#    define EEPROM_RECORD_H5 EEPROM_RECORD_FNV(EEPROM_RECORD_H4, DYNAMIC_KEYMAP_LAYER_COUNT)
#    define EEPROM_RECORD_H6 EEPROM_RECORD_FNV(EEPROM_RECORD_H5, MATRIX_ROWS)
#    define EEPROM_RECORD_H7 EEPROM_RECORD_FNV(EEPROM_RECORD_H6, MATRIX_COLS)
#    define EEPROM_RECORD_ARRANGEMENT EEPROM_RECORD_FNV(EEPROM_RECORD_H7, EEPROM_RECORD_ENCODERS)
#    define EEPROM_RECORD_VIA_MAGIC VIA_EEPROM_MAGIC_ADDR
#else
#    define EEPROM_RECORD_ARRANGEMENT 0
#    define EEPROM_RECORD_VIA_MAGIC 0
#endif

typedef struct {
    uint8_t  marker[7];
    uint8_t  format;
    uint16_t size;            // EEPROM_SIZE
    uint16_t address;         // start of the store in code flash
    uint16_t layout;          // layout number in each saved copy's header
    uint16_t magic;           // EECONFIG_MAGIC_NUMBER
    uint32_t kb_data_version; // EECONFIG_KB_DATA_VERSION; ignore if 0 (no data block)
    uint32_t arrangement;     // EEPROM_RECORD_ARRANGEMENT; 0 without VIA
    uint16_t via_magic;       // EEPROM offset of VIA's build date (3 BCD bytes: YY, MM, DD); 0 without VIA
} eeprom_code_flash_record_t;

/* 26 bytes on 8051; check offsetof instead of sizeof because host compilers pad to 28 bytes. */
_Static_assert(offsetof(eeprom_code_flash_record_t, via_magic) == 24, "EEPROM record: 26 bytes");
