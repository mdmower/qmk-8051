# Keyboard and extra key reports share EP1; the SH68F90 protocol needs it.
KEYBOARD_SHARED_EP = yes

# The PWM0 interrupt handler (led_pwm.c) drives the matrix rows, which are also the LED columns, and reads the keys;
# matrix.c takes them from there (matrix_pins.custom_lite in keyboard.json).
SRC += keyboards/redragon/common-sh68f90/led_pwm.c keyboards/redragon/common-sh68f90/matrix.c
# Lighting effects
SRC += keyboards/redragon/common-sh68f90/led_fx.c
# The declarations of the PWM0 and INT4 interrupt handlers, for SDCC's vector table
MCS51_ISR_HEADERS += keyboards/redragon/common-sh68f90/led_pwm.h

# USB serial number, optional: qmk compile ... -e SERIAL_NUMBER=<serial>. Without it, the serial number is the
# chip ID (SERIAL_NUMBER_USE_HARDWARE_ID). Letters, digits and . _ : - only (the value passes through the shell),
# at most 126 characters.
ifneq ($(strip $(SERIAL_NUMBER)),)
    OPT_DEFS += -DSERIAL_NUMBER=\"$(strip $(SERIAL_NUMBER))\"
endif
