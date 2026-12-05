# Bootloaders of MCS-51 keyboards; set BOOTLOADER in rules.mk or "bootloader" in keyboard.json.
#
# Bootloader options:
#     wch-isp         CH555 (MCU = ch555): WCH factory bootloader (USB 4348:55e0) at 0xF400; the image starts at 0x0000
#     sinowealth-isp  SH68F90A (MCU = sh68f90a): Sinowealth ISP bootloader (USB 0603:1020) at 0xF000-0xFFFF; the image
#                     starts at 0x0000
#
# BOOTLOADER = custom: the keyboard supplies bootloader_jump() (bootloaders/custom.c).

ifeq ($(strip $(BOOTLOADER)), custom)
    OPT_DEFS += -DBOOTLOADER_CUSTOM
    BOOTLOADER_TYPE = custom
endif

ifeq ($(strip $(BOOTLOADER)), wch-isp)
    ifneq ($(strip $(MCU)), ch555)
        $(call CATASTROPHIC_ERROR,Invalid BOOTLOADER,Bootloader wch-isp needs MCU = ch555.)
    endif
    OPT_DEFS += -DBOOTLOADER_WCH_ISP
    BOOTLOADER_TYPE = wch_isp
    # The app's last address is 0xEFFF: the data flash follows at 0xF000.
    CODE_SIZE = 0xf000
    FIRMWARE_FORMAT = bin
endif

ifeq ($(strip $(BOOTLOADER)), sinowealth-isp)
    ifneq ($(strip $(MCU)), sh68f90a)
        $(call CATASTROPHIC_ERROR,Invalid BOOTLOADER,Bootloader sinowealth-isp needs MCU = sh68f90a.)
    endif
    OPT_DEFS += -DBOOTLOADER_SINOWEALTH_ISP
    BOOTLOADER_TYPE = sinowealth_isp
    # The app's last address is 0xEFFA: the bootloader keeps its start marker and the app's reset vector at
    # 0xEFFB-0xEFFD and puts its own jump at 0x0000.
    CODE_SIZE = 0xeffb
    FIRMWARE_FORMAT = hex
endif

ifeq ($(strip $(BOOTLOADER_TYPE)),)
    ifneq ($(strip $(BOOTLOADER)),)
        $(call CATASTROPHIC_ERROR,Invalid BOOTLOADER,Invalid bootloader specified. Please set an appropriate bootloader in your rules.mk or info.json.)
    else
        $(call CATASTROPHIC_ERROR,Invalid BOOTLOADER,No bootloader specified. Please set an appropriate bootloader in your rules.mk or info.json.)
    endif
endif
