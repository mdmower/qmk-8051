/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "bootloader.h"
#include "mcs51_mcu.h"
#include "sh68f90a.h"

/* Enter the Sinowealth ISP bootloader (enumerates as 0603:1020) using the vendor firmware's sequence: disable
 * interrupts, load B = 0xA5 and A = 0x5A, and jump to 0xFF00.
 *
 * The 0xFF00 entry point does not configure the 3.3 V USB regulator (REGCON) or the clock. Enable the regulator here,
 * and start the PLL for USB if it is not already selected (e.g. when called from early_hardware_init_pre() before
 * platform_setup()). The bootloader does not enable USB until at least 16,000 cycles (0.67 ms) after entry, which is
 * more than the 500 us the regulator needs. */
void bootloader_jump(void) {
    REGCON = bREGEN;
    if (!(PLLCON & bPLLFS)) {
        mcs51_clock_init();
    }
    __asm__("clr _EA\n mov b,#0xa5\n mov a,#0x5a\n ljmp 0xff00");
}
