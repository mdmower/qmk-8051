/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "quantum.h"
#include "sh68f90a.h"

/*
 * Every pin at the direction, pull-up and level of the stock firmware in wired mode. The key matrix rows (also the
 * LED columns) are outputs, high. The six key inputs, the knob (P0.3, P4.1), the MAC/WIN switch (P0.4) and the
 * 3-position switch (P0.6, P0.7) are inputs with pull-ups: a switch position connects its pin to GND. The LED
 * channels on P1-P3 are outputs, low. P4.4 (high with USB power) and P4.7 (from the radio) are inputs without
 * pull-ups, P7.7 (low while the charger charges) is an input with pull-up, and P7.5 and P7.6 are outputs, low.
 * The radio's UART lines are at the levels they have in a stock wired session after its start-up frames, and no
 * frame is sent: TXD (P5.5) is an output, high, RXD (P5.6) and P0.2 are inputs without pull-ups. P0.0 and P0.1 are
 * the USB pins. The levels are written before the directions.
 */
static void port_init(void) {
    P0    = 0x24;
    P0PCR = 0xF8;
    P0CR  = 0x20;
    P1    = 0x00;
    P1PCR = 0x3F;
    P1CR  = 0x3F;
    P2    = 0x00;
    P2PCR = 0x3F;
    P2CR  = 0x3F;
    P3    = 0x00;
    P3PCR = 0x3F;
    P3CR  = 0x3F;
    P4    = 0x6D;
    P4PCR = 0x6F;
    P4CR  = 0x6D;
    P5    = 0xA7;
    P5PCR = 0x9F;
    P5CR  = 0xA7;
    P6    = 0xFF;
    P6PCR = 0xFF;
    P6CR  = 0xFF;
    P7    = 0x10;
    P7PCR = 0xFF;
    P7CR  = 0x70;
}

/* Esc held at power-up starts the bootloader, before USB starts. Esc is on the strobe P6.0 and the input P7.0. */
void keyboard_pre_init_kb(void) {
    port_init();

    gpio_write_pin_low(PORT6_0);
    wait_us(50);
    if (!gpio_read_pin(PORT7_0)) {
        bootloader_jump();
    }
    gpio_write_pin_high(PORT6_0);

    keyboard_pre_init_user();
}

/* P7.6 is the inverse of P4.4, as in the stock firmware: P4.4 is polled every 10 ms, and a level counts after 5 polls
 * in a row. The level starts low (no USB power), so P7.6 is high from the first poll until P4.4 has been high for 5
 * polls. */
#define POWER_POLL_MS 10
#define POWER_POLLS 5

static uint16_t power_poll_time;
static uint8_t  power_count;
static bool     usb_power = false;

void housekeeping_task_kb(void) {
    if (timer_elapsed(power_poll_time) >= POWER_POLL_MS) {
        bool level = gpio_read_pin(PORT4_4);

        power_poll_time = timer_read();
        if (level == usb_power) {
            power_count = 0;
        } else if (++power_count >= POWER_POLLS) {
            usb_power   = level;
            power_count = 0;
        }
        gpio_write_pin(PORT7_6, !usb_power);
    }

    housekeeping_task_user();
}

/* No key scan: the matrix rows are also the LED columns, and this firmware does not drive the LED matrix yet. */
void matrix_init_custom(void) {}

bool matrix_scan_custom(matrix_row_t current_matrix[]) {
    return false;
}
