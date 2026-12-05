# Hey Emacs, this is a -*- makefile -*-
##############################################################################
# MCS-51 (8051) with SDCC.
#
# $(CC) is sdcc_cc.py: a driver that accepts GCC's options and runs SDCC, so that QMK's compile and link rules
# work unchanged. It resolves weak symbols at the link and removes unused functions there; it needs clang and
# llvm-nm besides SDCC. The link writes $(TARGET).ihx and converts it to $(TARGET).elf, from which the .hex and .bin
# rules make the firmware.

# Compiler settings
#
CC = $(PLATFORM_COMMON_DIR)/sdcc_cc.py
OBJCOPY = objcopy
OBJDUMP = objdump
SIZE = size
NM = nm
AR = sdar
HEX = $(OBJCOPY) -O $(FORMAT)
BIN = $(OBJCOPY) -I elf32-little -O binary
EVISION_OEM_IMAGE = $(TOP_DIR)/util/evision_oem_image.py
EVISION_FLASH = $(TOP_DIR)/util/evision_flash.py
SINOWEALTH_FLASH = $(TOP_DIR)/util/sinowealth_flash.py
WCH_ISP_FLASH = $(TOP_DIR)/util/wch_isp.py
EEP =

# Require a release of the mdmower SDCC fork: upstream SDCC silently miscompiles some C constructs, and sdcc_cc.py
# relies on .rel area flags from newer SDCC and the fork's linker placement. Fork releases print "/mdmower-" in
# --version.
MCS51_SDCC_VERSION := $(shell $(CC) --version 2>/dev/null)
ifeq ($(findstring /mdmower-,$(MCS51_SDCC_VERSION)),)
    $(call CATASTROPHIC_ERROR,Unsupported SDCC,Install SDCC from https://github.com/mdmower/sdcc/releases (found: $(MCS51_SDCC_VERSION)))
endif

MCUFLAGS = -mmcs51 --model-large
MCUFLAGS += --iram-size $(IRAM_SIZE) --xram-size $(XRAM_SIZE) --xram-loc $(XRAM_LOC) --code-size $(CODE_SIZE)
ifneq ($(strip $(MCS51_CODE_LOC)),)
    MCUFLAGS += --code-loc $(MCS51_CODE_LOC)
endif

# MCU support: vendors/$(MCU_FAMILY)/$(MCU_SERIES).mk, or $(MCU_FAMILY).mk when one file serves the family. It
# compiles the MCU's GPIO, clock, delay, chip ID and reset code (the interface is mcs51_mcu.h).
ifneq ("$(wildcard $(PLATFORM_COMMON_DIR)/vendors/$(MCU_FAMILY)/$(MCU_SERIES).mk)","")
    include $(PLATFORM_COMMON_DIR)/vendors/$(MCU_FAMILY)/$(MCU_SERIES).mk
else ifneq ("$(wildcard $(PLATFORM_COMMON_DIR)/vendors/$(MCU_FAMILY)/$(MCU_FAMILY).mk)","")
    include $(PLATFORM_COMMON_DIR)/vendors/$(MCU_FAMILY)/$(MCU_FAMILY).mk
else
    $(call CATASTROPHIC_ERROR,Unsupported MCU,No vendors/$(MCU_FAMILY)/$(MCU_SERIES).mk or $(MCU_FAMILY).mk in $(PLATFORM_COMMON_DIR))
endif

# config.h files of the MCU series, the MCU family and the platform, included after the keyboard's and the keymap's
# config.h
ifneq ("$(wildcard $(PLATFORM_COMMON_DIR)/vendors/$(MCU_FAMILY)/$(MCU_SERIES)/config.h)","")
    CONFIG_H += $(PLATFORM_COMMON_DIR)/vendors/$(MCU_FAMILY)/$(MCU_SERIES)/config.h
endif
ifneq ("$(wildcard $(PLATFORM_COMMON_DIR)/vendors/$(MCU_FAMILY)/config.h)","")
    CONFIG_H += $(PLATFORM_COMMON_DIR)/vendors/$(MCU_FAMILY)/config.h
endif
CONFIG_H += $(PLATFORM_COMMON_DIR)/config.h

# warning  85: unreferenced function argument
# warning 115: unsupported pragma
# warning 190: empty translation unit
CFLAGS += --std-sdcc11
CFLAGS += --disable-warning 85 --disable-warning 115 --disable-warning 190
CFLAGS += --opt-code-speed
CFLAGS += -DF_CPU=$(F_CPU)
# Definitions that replace GCC built-ins in QMK headers, included before everything else
CFLAGS += -include $(PLATFORM_COMMON_DIR)/sdcc_compat.h

# Functions that nothing calls are removed at the link (sdcc_cc.py); MCS51_DCE = no keeps them. MCS51_DCE_KEEP:
# names of C functions that only SDCC's library calls, besides putchar, getchar and __sdcc_external_startup.
MCS51_DCE ?= yes
ifeq ($(strip $(MCS51_DCE)), no)
    LDFLAGS += --no-dce
endif
LDFLAGS += $(addprefix --dce-keep=,$(MCS51_DCE_KEEP))

# SDCC puts an interrupt handler into its vector table only if main.c sees its declaration (`__interrupt(n)`).
# The platform, the protocol and the keyboard (rules.mk) add the headers that declare their handlers.
MCS51_ISR_HEADERS += $(PLATFORM_COMMON_DIR)/_timer.h
$(INTERMEDIATE_OUTPUT)/quantum/main.o: FILE_SPECIFIC_CFLAGS += $(foreach h,$(MCS51_ISR_HEADERS),-include $(h))

# SDCC keeps values that do not fit in registers in spill locations in direct RAM (0x08-0x7F), which they share
# with bit variables and the stack. The below files are compiled without global CSE, induction, invariant and
# loop-reversal optimization, which removes most of their spill locations.
MCS51_FEWER_SPILLS_SRC += quantum/debounce/sym_defer_g.c quantum/send_string/send_string.c
ifeq ($(strip $(VIA_ENABLE)), yes)
    MCS51_FEWER_SPILLS_SRC += quantum/via.c quantum/dynamic_keymap.c quantum/action_layer.c quantum/action_tapping.c
    MCS51_FEWER_SPILLS_SRC += quantum/keyboard.c protocol/host.c eeprom_driver.c nvm_eeconfig.c
    MCS51_FEWER_SPILLS_SRC += quantum/nvm/eeprom/nvm_via.c quantum/nvm/eeprom/nvm_dynamic_keymap.c
endif
$(foreach f,$(MCS51_FEWER_SPILLS_SRC),$(eval $(INTERMEDIATE_OUTPUT)/$(f:.c=.o): FILE_SPECIFIC_CFLAGS += --nogcse --noinduction --noinvariant --noloopreverse))

bin: $(BUILD_DIR)/$(TARGET).bin

# Evision OEM bootloader: evision_oem_image.py makes the flash image, based at 0x2800, from the app linked at
# 0x3027: the LJMP at 0x2800, the interrupt table at 0x3000 and the check of the Esc key at power-up.
ifeq ($(strip $(BOOTLOADER)), evision-oem)
$(BUILD_DIR)/$(TARGET).bin: $(BUILD_DIR)/$(TARGET).elf
	@$(SILENT) || printf "$(MSG_BIN) $@" | $(AWK_CMD)
	$(eval CMD=$(EVISION_OEM_IMAGE) sdcc $(BUILD_DIR)/$(TARGET).ihx $(INTERMEDIATE_OUTPUT)/quantum/main.asm $@ --code-loc $(MCS51_CODE_LOC) --code-end $(CODE_SIZE))
	@$(BUILD_CMD)
endif

# The flash tool of the bootloader checks the image before it is copied to the top directory.
ifeq ($(strip $(BOOTLOADER)), evision-oem)
    MCS51_IMAGE_CHECK = $(EVISION_FLASH) check
endif
ifeq ($(strip $(BOOTLOADER)), sinowealth-isp)
    MCS51_IMAGE_CHECK = $(SINOWEALTH_FLASH) check
endif
ifeq ($(strip $(BOOTLOADER)), wch-isp)
    MCS51_IMAGE_CHECK = $(WCH_ISP_FLASH) check
endif
ifneq ($(MCS51_IMAGE_CHECK),)
cpfirmware_qmk: check-image
check-image: $(BUILD_DIR)/$(TARGET).$(FIRMWARE_FORMAT)
	@$(SILENT) || printf "Checking $(TARGET).$(FIRMWARE_FORMAT)" | $(AWK_CMD)
	$(eval CMD={ $(MCS51_IMAGE_CHECK) $< >/dev/null; })
	@$(BUILD_CMD)
.PHONY: check-image
endif

# Code end and internal RAM, from the linker's memory map
check-size: build
	@$(SILENT) || grep -E "ROM/EPROM/FLASH|EXTERNAL RAM|Stack starts" $(BUILD_DIR)/$(TARGET).mem
