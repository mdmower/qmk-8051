include keyboards/redragon/common-ch555/redragon_ch555.mk

# Fsys 32 MHz, as the stock firmware V0107. The LED frame, and with it the key sampling period, is 270336 clocks:
# 8.4 ms at 32 MHz.
F_CPU = 32000000

# No EEPROM: QMK's settings (eeconfig) are kept in RAM until the keyboard loses power.
EEPROM_DRIVER = transient

# Disabled to save flash space. Remove this line if you need send_string() (used by macros and QK_MAKE).
SEND_STRING_ENABLE = no
