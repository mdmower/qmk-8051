/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

/*
 * MCS51_ISR(name, num) { ... } defines the handler for interrupt num (INT_NO_* in mcs51_mcu.h). SDCC only adds a
 * handler to the vector table if main.c sees its declaration, so add the declaring header to MCS51_ISR_HEADERS (see
 * platform.mk).
 */
#define MCS51_ISR(name, num) void name(void) __interrupt(num)
