include keyboards/redragon/common-sh68f90/redragon_sh68f90.mk

# The link to the radio, with the EUART interrupt handler
SRC += radio.c
MCS51_ISR_HEADERS += radio.h
