/* Copyright 2021 QMK
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "platform_deps.h"

/* Override this in keyboard code to run before C startup initializes variables, matching ChibiOS. Runs before
 * platform_setup() sets the clock. Do not use static or global variables: they are not initialized yet, and startup
 * will overwrite anything written to them. */
__attribute__((weak)) void early_hardware_init_pre(void) {}

/* Called by SDCC startup code after setting SP and before initializing static and global variables. Returning 0 lets
 * that initialization run. */
unsigned char __sdcc_external_startup(void) {
    early_hardware_init_pre();
    return 0;
}

void platform_setup(void) {
    mcs51_clock_init();
#ifndef NO_PRINT
    mcs51_print_init();
#endif
}
