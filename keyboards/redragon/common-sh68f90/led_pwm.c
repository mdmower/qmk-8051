/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "led_pwm.h"
#include "led_fx.h"
#include "mcs51_isr.h"
#include "usb_device.h"

_Static_assert(LED_FX_COLUMNS == LED_PWM_COLUMNS && LED_FX_ROWS == LED_PWM_ROWS, "LED_FX_COLUMNS, LED_FX_ROWS: LED_PWM_COLUMNS, LED_PWM_ROWS");
_Static_assert(LED_PWM_ROWS == 6 || LED_PWM_ROWS == 7, "LED_PWM_ROWS: 6 or 7");

#ifndef LED_PWM_PHASES
#    define LED_PWM_PHASES LED_PWM_COLUMNS
#endif
_Static_assert(LED_PWM_PHASES >= LED_PWM_COLUMNS && LED_PWM_PHASES < 256, "LED_PWM_PHASES: LED_PWM_COLUMNS to 255");
#ifndef LED_PWM_LIT
#    define LED_PWM_LIT (usb_configured && !usb_suspended)
#endif

#define CHANNELS (LED_PWM_ROWS * 3)
/* The pulse of channel ch starts at count DUTY1(ch), so that no two channels switch on at the same count, and lasts
 * LED_PWM_STEP counts per step of the color value. With DUTY2 = DUTY1 the output stays low (datasheet 8.2.1, note 4). */
#define DUTY1(ch) (LED_PWM_PULSE_START + (ch))
#define DUTY2(ch, v) (DUTY1(ch) + (uint16_t)LED_PWM_STEP * (v))
_Static_assert(DUTY2(CHANNELS - 1, 255) < LED_PWM_PERIOD, "LED_PWM_PULSE_START + CHANNELS - 1 + 255 * LED_PWM_STEP: below LED_PWM_PERIOD");

#define BANK_ON (bPWM_EN | bPWM_SS | LED_PWM_CLOCK)

/* Key inputs with pull-up: matrix columns 0-3 P7.0-P7.3, columns 4 and 5 P5.3 and P5.4 */
#define KEYS_P7 0x0F
#define KEYS_P5 0x18
/* The key inputs as INT4 channels: P7.0 INT40, P7.1 INT41, P7.2 INT44, P7.3 INT45, P5.3 INT46, P5.4 INT47 */
#define KEYS_INT4 0xF3
/* LED channel pins: P1.0-P1.5, P2.0-P2.5, P3.0-P3.5, and with 7 rows P7.5-P7.7 */
#define CHANNELS_P123 0x3F
#define CHANNELS_P7 0xE0

/* Strobe bits per port, from LED_PWM_COLUMN_PINS */
#define PIN_MASK(port, p, b) ((p) == (port) ? 1U << (b) : 0U)
#define MASK_P0(p, b) | PIN_MASK(0, p, b)
#define MASK_P4(p, b) | PIN_MASK(4, p, b)
#define MASK_P5(p, b) | PIN_MASK(5, p, b)
#define MASK_P6(p, b) | PIN_MASK(6, p, b)
#define MASK_P7(p, b) | PIN_MASK(7, p, b)
#define COLUMNS_P0 ((uint8_t)(0U LED_PWM_COLUMN_PINS(MASK_P0)))
#define COLUMNS_P4 ((uint8_t)(0U LED_PWM_COLUMN_PINS(MASK_P4)))
#define COLUMNS_P5 ((uint8_t)(0U LED_PWM_COLUMN_PINS(MASK_P5)))
#define COLUMNS_P6 ((uint8_t)(0U LED_PWM_COLUMN_PINS(MASK_P6)))
#define COLUMNS_P7 ((uint8_t)(0U LED_PWM_COLUMN_PINS(MASK_P7)))

#define PORT_OK(p, b) &&((p) == 0 || (p) >= 4)
_Static_assert(1 LED_PWM_COLUMN_PINS(PORT_OK), "LED_PWM_COLUMN_PINS: ports 0 and 4-7");
_Static_assert(!(COLUMNS_P7 & KEYS_P7) && !(COLUMNS_P5 & KEYS_P5), "LED_PWM_COLUMN_PINS: not on the key inputs");
_Static_assert(LED_PWM_ROWS == 6 || !(COLUMNS_P7 & CHANNELS_P7), "LED_PWM_COLUMN_PINS: not on P7.5-P7.7 with LED_PWM_ROWS 7");

#define FOR_COLUMN_PORTS(OP) OP(0) OP(4) OP(5) OP(6) OP(7)
#define PORT_HIGH(n) \
    if (COLUMNS_P##n) P##n |= COLUMNS_P##n;
#define PORT_LOW(n) \
    if (COLUMNS_P##n) P##n &= (uint8_t)~COLUMNS_P##n;
#define PORT_OUTPUT(n) \
    if (COLUMNS_P##n) P##n##CR |= COLUMNS_P##n;
#define COLUMNS_HIGH() FOR_COLUMN_PORTS(PORT_HIGH)
#define COLUMNS_LOW() FOR_COLUMN_PORTS(PORT_LOW)
#define COLUMNS_OUTPUT() FOR_COLUMN_PORTS(PORT_OUTPUT)

/*
 * The DUTY2 values of each column, then a block with every color value 0: per block, the high and the low byte of
 * each channel in register order. The interrupt handler reads a block with MOVX @R0, which XPAGE pages, so no block
 * crosses a 256-byte page: led_pwm_init() places the blocks in order and moves one that would cross to the next page.
 */
#define BLOCK (CHANNELS * 2)
#define BLOCKS (LED_PWM_COLUMNS + 1)
#define OFF_BLOCK LED_PWM_COLUMNS
#define BLOCKS_PER_PAGE (256 / BLOCK)
static __xdata uint8_t duty_buf[BLOCKS * BLOCK + (BLOCKS / BLOCKS_PER_PAGE + 1) * (BLOCK - 1)];
static __xdata uint8_t *__xdata block[BLOCKS];

volatile __xdata uint8_t led_pwm_keys[LED_PWM_COLUMNS];
/* The phase that starts at the next overflow */
static __data uint8_t phase;
/* XPAGE and the low byte of the address of the block that the handler copies next */
static __data uint8_t next_page;
static __data uint8_t next_ofs;

/* Input bits of the current phase: bit n set = the key in matrix column n is pressed */
#define READ_KEYS() ((uint8_t)~((P7 & KEYS_P7) | ((P5 & KEYS_P5) << 1)) & 0x3F)

/* In the switch of the handler: the strobe low in its own phase, high again in the next one */
#define STROBE_CASE(p, b)                 \
    P##p##_##b = 0;                       \
    break;                                \
    case LED_PWM_COLUMN_P##p##_##b + 1: \
        P##p##_##b = 1;

/* The two bytes of channel ch from the block at R0 to DUTY2H and DUTY2L, high byte first (datasheet 8.2.1). */
#define COPY(ch) __asm__("movx a,@r0\n inc r0\n mov dptr,#(0xFFE8+" #ch ")\n movx @dptr,a\n movx a,@r0\n inc r0\n mov dptr,#(0xFFD0+" #ch ")\n movx @dptr,a");

/*
 * Runs at the end of each PWM0 period. The four banks keep running; at each overflow they load the duty registers
 * into their counters (datasheet 8.2.1), so a duty write takes effect in the next phase. The handler drives the strobe
 * of the phase that has just started, before its pulses start at LED_PWM_PULSE_START; a later write would light the
 * previous column with the start of those pulses. PWM0 is at priority 2: USB, at 1, does not delay the strobe, and a
 * handler at priority 3 delays it by its own run time.
 * Then it writes the duties of the next phase, reads the keys of this phase, and selects the block to copy next: the
 * LED_PWM_LIT check takes effect one phase later.
 * While FLASHCON.FAC is set, MOVC reads the information area instead of the program. The switch reads its jump table
 * with MOVC, so the handler clears FLASHCON first and restores it at the end.
 */
#pragma save
#pragma nooverlay
MCS51_ISR(led_pwm_isr, INT_NO_PWM0) {
    uint8_t p;

    __asm__("push _FLASHCON\n mov _FLASHCON,#0");
    switch (phase) {
        case 0:
            COLUMNS_HIGH();
            LED_PWM_COLUMN_PINS(STROBE_CASE)
            break;
    }
    /* Also clears PWM0IF */
    PWM00CON = BANK_ON | bPWM_IE;

    /* SDCC saves A and DPTR, which the C code of the handler also uses */
    __asm__("push ar0\n push _XPAGE\n mov _XPAGE,_next_page\n mov r0,_next_ofs");
    COPY(0) COPY(1) COPY(2) COPY(3) COPY(4) COPY(5)
    COPY(6) COPY(7) COPY(8) COPY(9) COPY(10) COPY(11)
    COPY(12) COPY(13) COPY(14) COPY(15) COPY(16) COPY(17)
#if LED_PWM_ROWS == 7
    COPY(18) COPY(19) COPY(20)
#endif
    __asm__("pop _XPAGE\n pop ar0");

    /* After the copy, so that an input that a key of the previous column pulled low has returned high through its
     * pull-up */
    p = phase;
    if (p < LED_PWM_COLUMNS) {
        led_pwm_keys[p] = READ_KEYS();
    }

    p++;
    if (p == LED_PWM_PHASES) {
        p = 0;
    }
    phase = p;
    p++;
    if (p == LED_PWM_PHASES) {
        p = 0;
    }
    {
        __xdata uint8_t *d = (p < LED_PWM_COLUMNS && LED_PWM_LIT) ? block[p] : block[OFF_BLOCK];
        next_page          = (uint16_t)d >> 8;
        next_ofs           = (uint16_t)d & 0xFF;
    }

    __asm__("pop _FLASHCON");
}
#pragma restore

/*
 * Strobes: outputs, high (the low strobe is the selected one). Key inputs: pull-ups. Channel pins: outputs, low, at
 * full source drive (25 mA); the reset value of PxDRV, 2, is 10/24 of it. Every duty register at its start, so that
 * the LEDs stay off until the handler has copied a block. The PWM0 interrupt is at priority 2 of 0-3.
 */
static void start(void) {
    volatile __xdata uint8_t *reg = &PWM00CON;
    uint8_t                   ch;

    phase     = 0;
    next_page = (uint16_t)block[OFF_BLOCK] >> 8;
    next_ofs  = (uint16_t)block[OFF_BLOCK] & 0xFF;

    COLUMNS_HIGH();
    COLUMNS_OUTPUT();

    P7PCR |= KEYS_P7;
    P5PCR |= KEYS_P5;
    P7CR &= ~KEYS_P7;
    P5CR &= ~KEYS_P5;

    P1 &= ~CHANNELS_P123;
    P2 &= ~CHANNELS_P123;
    P3 &= ~CHANNELS_P123;
    P1CR |= CHANNELS_P123;
    P2CR |= CHANNELS_P123;
    P3CR |= CHANNELS_P123;
#if LED_PWM_ROWS == 7
    P7 &= ~CHANNELS_P7;
    P7CR |= CHANNELS_P7;
#endif

    /* DRVCON selects the port in bits 7-6, and 0x5 in bits 3-0 allows the change; DRVCON = 0 locks the drive
     * registers again. */
    DRVCON = 0x05;
    P1DRV  = 0;
    DRVCON = 0x45;
    P2DRV  = 0;
    DRVCON = 0x85;
    P3DRV  = 0;
    DRVCON = 0;

    PWM0PERDH = LED_PWM_PERIOD >> 8;
    PWM0PERDL = LED_PWM_PERIOD & 0xFF;
    PWM1PERDH = LED_PWM_PERIOD >> 8;
    PWM1PERDL = LED_PWM_PERIOD & 0xFF;
    PWM2PERDH = LED_PWM_PERIOD >> 8;
    PWM2PERDL = LED_PWM_PERIOD & 0xFF;
#if LED_PWM_ROWS == 7
    PWM3PERDH = LED_PWM_PERIOD >> 8;
    PWM3PERDL = LED_PWM_PERIOD & 0xFF;
#endif
    /* PWMxyCON at 0xFF80, DUTY1L at 0xFFA0, DUTY1H at 0xFFB8, DUTY2L at 0xFFD0, DUTY2H at 0xFFE8; high bytes first */
    for (ch = 0; ch < CHANNELS; ch++) {
        reg[0x38 + ch] = DUTY1(ch) >> 8;
        reg[0x20 + ch] = DUTY1(ch) & 0xFF;
        reg[0x68 + ch] = DUTY1(ch) >> 8;
        reg[0x50 + ch] = DUTY1(ch) & 0xFF;
        reg[ch]        = bPWM_SS;
    }

    IPH1 |= bPPWM0H;
    IPL1 &= ~bPPWM0L;
    IEN1 |= bEPWM0;
    PWM10CON = BANK_ON;
    PWM20CON = BANK_ON;
#if LED_PWM_ROWS == 7
    PWM30CON = BANK_ON;
#endif
    PWM00CON = BANK_ON | bPWM_IE;
}

void led_pwm_init(void) {
    __xdata uint8_t *d = duty_buf;
    uint8_t          i, ch;

    for (i = 0; i < BLOCKS; i++) {
        if (((uint16_t)d & 0xFF) + BLOCK > 0x100) {
            d = (__xdata uint8_t *)(((uint16_t)d + 0xFF) & 0xFF00);
        }
        block[i] = d;
        for (ch = 0; ch < CHANNELS; ch++) {
            *d++ = DUTY1(ch) >> 8;
            *d++ = DUTY1(ch) & 0xFF;
        }
    }
    start();
}

/* The PWMxyCON registers are at 0xFF80-0xFF95. */
void led_pwm_stop(void) {
    volatile __xdata uint8_t *con = &PWM00CON;
    uint8_t                   i;

    IEN1 &= ~bEPWM0;
    for (i = 0; i < 0x16; i++) {
        con[i] = 0;
    }
    COLUMNS_HIGH();
}

void led_pwm_sleep(bool key_wake) {
    led_pwm_stop();
    COLUMNS_LOW();
    if (key_wake) {
        EXF0 = (EXF0 & ~MASK_IT4) | 0x40; /* IT4 = 01: falling edge */
        EXF1 = 0;
        IENC = KEYS_INT4;
        EX4  = 1;
    }
}

void led_pwm_wake(void) {
    EX4  = 0;
    IENC = 0;
    EXF1 = 0;
    start();
}

/* A key press woke the MCU (led_pwm_sleep()). INT4's flags are cleared by software only; the handler also turns INT4
 * off, since one wake is enough. */
MCS51_ISR(led_pwm_key_wake_isr, INT_NO_INT4) {
    EX4  = 0;
    EXF1 = 0;
}

static __code const uint8_t row_channel[LED_PWM_ROWS] = LED_PWM_ROW_CHANNELS;

/* With interrupts off, so that the handler never copies a high and a low byte of two different values. */
static void set_duty(__xdata uint8_t *p, uint8_t ch, uint8_t v) {
    uint16_t d = DUTY2(ch, v);

    __critical {
        p[0] = d >> 8;
        p[1] = d & 0xFF;
    }
}

/* Slot c * LED_PWM_ROWS + r is the LED in row r of column c. */
void led_fx_set_color(uint8_t slot, uint8_t r, uint8_t g, uint8_t b) {
    uint8_t          ch = row_channel[slot % LED_PWM_ROWS];
    __xdata uint8_t *p  = block[slot / LED_PWM_ROWS] + ch * 2;

    set_duty(p, ch, r);
    set_duty(p + 2, ch + 1, g);
    set_duty(p + 4, ch + 2, b);
}
