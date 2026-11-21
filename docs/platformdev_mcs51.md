# MCS-51 (8051) Platform Development

The `mcs51` platform supports keyboards built around 8051 microcontrollers. Because 8051 targets are compiled with [SDCC](https://sdcc.sourceforge.net/) rather than GCC, the build pipeline, C dialect, and memory model differ from QMK's AVR and Arm platforms. This guide covers how the MCS-51 build works, what to keep in mind when writing code for SDCC, how the platform is organized, and how to add support for another 8051 MCU.

**SDCC 4.6.0 is required.**

## Supported MCUs and Bootloaders

| `processor` | `MCU_FAMILY` | `MCU_SERIES` | USB Protocol | Supported Bootloaders    |
| ----------- | ------------ | ------------ | ------------ | ------------------------ |
| `ch555`     | `WCH`        | `CH555`      | `CH555`      | `evision-oem`, `wch-isp` |
| `sh68f90a`  | `SINOWEALTH` | `SH68F90`    | `SH68F90`    | `sinowealth-isp`         |

Select the processor and bootloader in the keyboard's `keyboard.json`. For example, Evision's VS11K28A and VS11K33A are CH555-family parts and both use `"processor": "ch555"`:

```json
{
    "processor": "ch555",
    "bootloader": "evision-oem"
}
```

| Bootloader       | Output Format  | Description                                                                                                                                                                                                       |
| ---------------- | -------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `evision-oem`    | `<target>.bin` | Evision OEM bootloader (`0c45:7687`) at `0x0000–0x27FF`. Application images start at `0x2800`. See the [root README](../readme.md#flash-layout-and-bootloader-safety) for the flash layout.                       |
| `sinowealth-isp` | `<target>.hex` | Sinowealth ISP bootloader (`0603:1020`) at `0xF000–0xFFFF`. Application images span `0x0000–0xEFFA`; `0xEFFB–0xEFFD` holds the start marker (`0x02`) and relocated reset vector maintained by the bootloader.     |
| `wch-isp`        | `<target>.bin` | WCH factory ISP bootloader (`4348:55e0`) at `0xF400`. Application images span `0x0000–0xEFFF`, replacing the Evision bootloader. See [WCH ISP Bootloader](wch_isp_bootloader.md).                                 |
| `custom`         | —              | Custom bootloader; the keyboard must implement `bootloader_jump()`.                                                                                                                                               |

For `evision-oem`, `sinowealth-isp`, and `wch-isp`, the corresponding tool in `util/` (`evision_flash.py check`, `sinowealth_flash.py check`, or `wch_isp.py check`) validates the compiled image during `qmk compile` and aborts the build if validation fails. Running `qmk flash` invokes the appropriate flash tool: `evision_flash.py` and `wch_isp.py` poll up to 15 seconds for the keyboard to enter the bootloader, while `sinowealth_flash.py` automatically reboots a running keyboard into ISP mode before writing.

## Build System

### Compiler Driver (`sdcc_cc.py`)

QMK's makefiles invoke `$(CC)` using GCC command-line flags. On the `mcs51` platform, `$(CC)` points to [platforms/mcs51/sdcc_cc.py](../platforms/mcs51/sdcc_cc.py), a wrapper that translates GCC options for SDCC and converts SDCC's `.ihx` linker output into an ELF binary so QMK's standard `.bin` and `.hex` rules work without modification.

The compiler driver also performs four steps that SDCC does not provide natively:

- **Weak symbol resolution:** QMK relies heavily on `__attribute__((weak))` functions for user and keyboard overrides, which SDCC does not support. During compilation, the driver parses each preprocessed source file with `clang` (blanking out SDCC `__asm ... __endasm;` blocks) to record weak definitions. At link time, when both strong and weak definitions of a symbol exist, the driver strips the weak definitions before invoking SDCC's linker. Any translation unit containing weak definitions is compiled with `--nopurity` so SDCC does not inline or elide calls to empty default hooks within the same file.
- **Static checks for SDCC codegen bugs:** SDCC 4.6.0 silently miscompiles several valid C constructs. The driver runs `clang-query` with the AST matchers in [platforms/mcs51/sdcc_check.query](../platforms/mcs51/sdcc_check.query) on every compiled file and stops the build if a match is found. It also checks SDCC's assembly output for a miscompilation that `clang-query` cannot detect in C source (see [Constructs Miscompiled by SDCC](#constructs-miscompiled-by-sdcc)).
- **Dead function elimination:** Unlike GCC's `--gc-sections`, SDCC's linker includes every function from every linked object file—including unused `static inline` functions emitted from headers into each translation unit. Before linking, the driver builds a call/reference graph from the `.rel` and `.asm` files and strips unreachable functions, logging the removed symbols to `.build/<target>.dce.txt`.
- **Code placement around reserved flash ranges:** When `--codeseg-per-object` is enabled in `CFLAGS` (as on the SH68F90A), each object file is placed in its own code segment (`CSEG_<object>`). By default, when SDCC's linker encounters a fixed-address segment (`flash_reserved.c`), any segment that would overlap the fixed range is placed up to 31 bytes past its end, leaving the space before the fixed range unused. To avoid wasting flash, the driver performs a two-pass link: the first pass discovers where the fixed segments end, and the second pass reorders object files to pack the largest fitting code segments into each gap (placing any object larger than the space between two fixed segments after the last one).

### Build Options (`rules.mk`)

| Variable                       | Default    | Description                                                                                                                                                                            |
| ------------------------------ | ---------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `F_CPU`                        | `24000000` | System clock frequency in Hz. The CH555 supports `12000000`, `16000000`, `24000000`, and `32000000`; the SH68F90A requires `24000000` for USB operation.                               |
| `MCS51_ISR_HEADERS`            |            | Header files declaring interrupt service routines (see [Interrupt Handlers](#interrupt-handlers)).                                                                                     |
| `MCS51_DCE`                    | `yes`      | Set to `no` to disable dead function elimination at link time.                                                                                                                         |
| `MCS51_DCE_KEEP`               |            | Space-separated list of functions called only by SDCC's runtime library that must not be stripped (`putchar`, `getchar`, and `__sdcc_external_startup` are always kept).               |
| `MCS51_FEWER_SPILLS_SRC`       |            | Source files to compile with reduced optimization to lower direct RAM usage (see [Memory Model and RAM Constraints](#memory-model-and-ram-constraints)).                               |
| `CH555_DATA_FLASH_ENABLE`      | `no`       | Set to `yes` to compile the driver for the CH555's 1 KB data flash (`data_flash.h`).                                                                                                   |
| `CH555_EEPROM_SIZE`            | `1024`     | Size in bytes (multiple of 64) of QMK's code-flash EEPROM on CH555 when `EEPROM_DRIVER = vendor`.                                                                                      |
| `CH555_EEPROM_CODE_FLASH_XRAM` | `0x1800`   | xRAM base address of the working copy of the CH555 code-flash EEPROM.                                                                                                                  |
| `SH68F90_EEPROM_SIZE`          | `496`      | Size in bytes (`512 * n - 16`) of QMK's code-flash EEPROM on SH68F90A when `EEPROM_DRIVER = vendor`.                                                                                   |

## Writing Code for SDCC

### C Dialect and Standard Library

`platform.mk` compiles C sources with `--std-sdcc11` (C11 with SDCC extensions) and force-includes [platforms/mcs51/sdcc_compat.h](../platforms/mcs51/sdcc_compat.h) before every translation unit. `sdcc_compat.h` strips unsupported GCC `__attribute__` annotations and provides portable definitions for macros like `ARRAY_SIZE` that normally rely on GCC built-ins.

Keep the following SDCC language limitations in mind:

- **Unsupported GCC extensions:** SDCC rejects `case A ... B:` case ranges, casts to union types, variable-length arrays (VLAs), and empty structs.
- **Zero-initializing structs with leading arrays:** If a struct's first member is an array, initialize it with `{{0}}` rather than `{0}` (SDCC rejects `{0}` with `error 69: struct/union/array '': initialization needs curly braces`).
- **Printf and console output:** When `NO_PRINT` is not defined, debug output uses SDCC's built-in `printf()` routed to the MCU's UART via `putchar()` rather than QMK's `lib/printf`.

### Constructs Miscompiled by SDCC

The compiler driver rejects the following C constructs at build time because SDCC 4.6.0 generates faulty code for them without warning:

| Disallowed Construct                                                                                                                                      | Workaround                                                          |
| --------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------- |
| Returning a struct or union from anything other than a variable (such as `return f();` or `return *p;`)                                                   | Assign the result to a local variable first, then `return` it.      |
| Returning the same local struct or union variable from multiple `return` statements in one function                                                       | Use a single `return` statement for that variable.                  |
| Using a struct-valued ternary (`?:`) with an operand other than a variable, a member access, or a compound literal (such as `c ? x : f()` or `c ? x : *p`) | Replace the ternary expression with `if` / `else`.                  |
| Passing a struct argument other than a variable, a member access, an element of an array variable, or a compound literal (such as `use(f())` or `use(*p)`) | Copy the struct into a local variable and pass the local variable.  |
| Taking the address of a compound literal at file scope (`&(T){...}`)                                                                                      | Define a named `static` object and take its address.                |
| Using a designated initializer for a member of an anonymous struct or union inside a union, or of an anonymous union inside a struct                      | Assign the members at runtime instead.                              |
| Performing pointer arithmetic on `void *` (SDCC treats `sizeof(void)` as `0`, so the pointer does not advance)                                            | Cast to `uint8_t *` before adding an offset.                        |
| Evaluating `sizeof(void)` or `sizeof` on a `void` expression (evaluates to `0` in SDCC)                                                                   | Use `1` explicitly.                                                 |
| Declaring an `extern` variable inside a function block                                                                                                    | Move the `extern` declaration to file scope.                        |
| Chaining an assignment to an 8-bit variable from a value of opposite signedness or a negative constant (`i = u8 = s8;`)                                   | Perform the assignment in a separate statement before reading `u8`. |
| Applying a bitwise operator between a negative constant and a compound constant expression (`-1 & (30 * 8)`)                                              | Replace the expression with a single precomputed literal.           |
| Storing the result of a generic pointer comparison (`==`, `<`) in an `__xdata` variable, or passing it as a later argument (`f(x, p == q)`)     | Store constants in an `if` / `else` on the comparison.              |

### Reentrancy and Calling Conventions

In SDCC's large memory model, functions are **non-reentrant by default**: local variables and the second and subsequent parameters are allocated at fixed memory locations owned by the callee. This has three practical consequences:

- **Recursive functions and ISR-shared functions:** Any function that calls itself, or is called from both the main loop and an interrupt handler, must be marked `__reentrant`.
- **Function pointers with multiple parameters:** When calling through a function pointer with two or more arguments, SDCC cannot statically determine the callee's parameter frame. Both the function pointer typedef and every target function assigned to it must be declared `__reentrant` (for example, `send_raw_hid` in `host_driver.h`).
- **`__naked` functions:** If a `__naked` function is defined in the same translation unit as its caller, SDCC assumes registers other than `A`, `B`, `DPTR`, and `PSW` are preserved across the call. Save and restore any `R0–R7` registers modified inside the `__naked` function.

### Memory Model and RAM Constraints

`platform.mk` compiles all code with SDCC's `--model-large`, placing variables in external RAM (`__xdata` / xRAM) by default unless annotated otherwise.

| Memory Region | CH555                                                                                                                               | SH68F90A                                                                                                         |
| ------------- | ----------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------- |
| **xRAM**      | `0x0100–0x0FFF`: general variables<br>`0x1000–0x13FF`: USB DMA buffers<br>`0x1400–0x1FFF`: fixed buffers (LED DMA, EEPROM RAM copy) | `0x0000–0x0FFF`: general variables and active 512-byte EEPROM sector buffer<br>`0x1100–0x11FF`: USB endpoint RAM |
| **xSFRs**     | N/A                                                                                                                                 | `0xFF80–0xFFFF`: PWM bank 0–3 registers (accessed via `MOVX`)                                                    |
| **Direct RAM**| `0x08–0x7F` (internal RAM shared by compiler spill slots, `bit` variables, and the hardware stack)                                  | `0x08–0x7F` (internal RAM shared by compiler spill slots, `bit` variables, and the hardware stack)               |

Direct internal RAM (`0x08–0x7F`) is the tightest resource on the 8051. SDCC places register spill locations in direct RAM, and whatever remains above the spills and `bit` variables becomes the call stack. Avoid placing variables in `__data` / `__idata` unless required for timing-critical inner loops. If a build overflows direct RAM or leaves insufficient stack space (reported in `.build/<target>.mem` and printed at the end of `qmk compile`), add the heaviest translation units to `MCS51_FEWER_SPILLS_SRC` in `rules.mk` (`platform.mk` does this automatically for several core files when `VIA_ENABLE = yes`).

#### SH68F90A Reserved Code Flash Ranges

On the Sinowealth SH68F90A, an undocumented hardware erratum causes `MOVX` instructions (external RAM accesses) to fail if placed at offsets `0x10FE–0x1107` within any 8 KB block of code flash. To prevent code from landing on those addresses, `platforms/mcs51/vendors/SINOWEALTH/flash_reserved.c` fills the seven 24-byte ranges `0x10F0–0x1107`, `0x30F0–0x3107`, ..., `0xD0F0–0xD107` with `0xA5` (the SH68F90A's `OVL` reset opcode), and the compiler driver packs object code around them. `util/sinowealth_flash.py check` verifies that these ranges contain only `0xA5`.

### Interrupt Handlers

SDCC only emits an interrupt vector entry in `__interrupt_vect` if the handler's prototype is visible when compiling `main.c`. Whenever a keyboard or driver defines an interrupt handler, register its header in `rules.mk`:

```make
MCS51_ISR_HEADERS += my_handler.h
```

`platform.mk` passes each header in `MCS51_ISR_HEADERS` to `main.c` via `-include`.

Define handlers using `MCS51_ISR(name, vector_num)` from `mcs51_isr.h`, where `vector_num` is one of the MCU's `INT_NO_*` constants:

- **Preventing overlay corruption (`#pragma nooverlay`):** Under the Evision OEM bootloader (`evision-oem`), the hardware vector table resides in the bootloader, which saves registers and calls the application's handler at `0x3000 + 3*k` as a normal function (`RET`) rather than an `RETI` interrupt handler. Because SDCC sees a normal function, it may place the handler's local variables in the shared `OSEG` overlay area if the handler makes no further function calls, corrupting main-loop variables on interrupt. Always wrap interrupt handlers—and any leaf helper functions they call—in `#pragma save`, `#pragma nooverlay`, and `#pragma restore` (all handlers in this tree do so regardless of the bootloader).
- **SH68F90A `FLASHCON` preservation:** On the SH68F90A, `MOVC` instructions read the flash information block instead of code flash whenever `FLASHCON.FAC` is set. Any ISR that reads constants or descriptors from code space (such as the USB interrupt handler) must save `FLASHCON`, clear it to `0x00`, and restore it before returning.

### Modifying QMK Core Files

When QMK core code requires changes to compile cleanly under SDCC:

1. If the change is clean, standard C that also works under GCC and has been submitted upstream to QMK, apply it unconditionally without `#ifdef __SDCC`.
2. Otherwise, guard the change with `#ifdef __SDCC`, keep the original upstream code in the `#else` branch, and include a brief comment referencing the relevant SDCC bug or limitation.

### SDCC Bug Reports and Feature Requests

The following upstream SDCC tickets are worked around in this repository (either in `sdcc_cc.py` / `sdcc_check.query` or under `#ifdef __SDCC`):

- [Feature Request 595: Weak linkage](https://sourceforge.net/p/sdcc/feature-requests/595/)
- [Feature Request 1038: Compile case ranges as ranges instead of one case per value](https://sourceforge.net/p/sdcc/feature-requests/1038/)
- [Bug 1900: calling inline function](https://sourceforge.net/p/sdcc/bugs/1900/)
- [Bug 3857: Ternary operator in struct assignment using a function call fails](https://sourceforge.net/p/sdcc/bugs/3857/) (checked by the driver; no code in the build uses it)
- [Bug 3886: Compiler don't create constant for compound literal](https://sourceforge.net/p/sdcc/bugs/3886/) (fixed after 4.6.0 in r16747)
- [Bug 3979: error 147: excess elements in struct initializer](https://sourceforge.net/p/sdcc/bugs/3979/) (designated initializers into an anonymous struct: [comment 5099](https://sourceforge.net/p/sdcc/bugs/3979/#5099))
- [Bug 4044: Initializer loses const qualifier](https://sourceforge.net/p/sdcc/bugs/4044/) (fixed after 4.6.0 in r16763)
- [Bug 4157: Struct returned from a function call is not copied to the caller](https://sourceforge.net/p/sdcc/bugs/4157/)
- [Bug 4158: mcs51: second return of the same struct variable gives wrong values (large model)](https://sourceforge.net/p/sdcc/bugs/4158/)
- [Bug 4159: Repeated typedef of a struct or union tag gives error 141](https://sourceforge.net/p/sdcc/bugs/4159/)

## Platform Architecture and Source Layout

Code shared across all 8051 targets lives in `platforms/mcs51/`, while vendor-specific support is under `platforms/mcs51/vendors/<MCU_FAMILY>/`:

| Path                                  | Contents                                                                                                                                    |
| ------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------- |
| `platforms/mcs51/`                    | Core platform layer: millisecond timer, GPIO API, suspend handling, `platform_setup()`, `sdcc_cc.py`, and MCU/bootloader makefiles.         |
| `platforms/mcs51/vendors/WCH/`        | CH555 vendor support: `CH555.mk`, `mcs51_mcu.h`, default `config.h`, `_pin_defs.h`, GPIO, chip ID, reset, and data flash driver.            |
| `platforms/mcs51/vendors/SINOWEALTH/` | SH68F90A vendor support: `SH68F90.mk`, `sh68f90a.h` register definitions, `mcs51_mcu.h`, `_pin_defs.h`, GPIO, clock/delay, chip ID, reset.  |
| `platforms/mcs51/drivers/eeprom/`     | Two-slot code-flash EEPROM drivers (`eeprom_ch555_code_flash.c` and `eeprom_sh68f90_code_flash.c`).                                         |
| `platforms/mcs51/bootloaders/`        | `bootloader_jump()` implementations for each supported bootloader.                                                                          |
| `lib/ch555/`                          | WCH CH555 register headers and vendor helper routines (clock, delays, UART).                                                                |
| `tmk_core/protocol/ch555/`            | USB device stack for the CH555 USB controller.                                                                                              |
| `tmk_core/protocol/sh68f90/`          | USB device stack for the SH68F90A USB controller.                                                                                           |

### Configuration Include Order

During makefile evaluation, `builddefs/common_features.mk` runs before `platforms/mcs51/platform.mk` (which includes the vendor `.mk` file), and the USB protocol `.mk` file runs afterward. Consequently, a vendor `.mk` file cannot branch on variables defined by the protocol `.mk`. Place C configuration defaults in `config.h` files rather than makefile conditionals.

`platform.mk` appends `vendors/<MCU_FAMILY>/<MCU_SERIES>/config.h`, `vendors/<MCU_FAMILY>/config.h`, and `platforms/mcs51/config.h` (when present) **after** the keyboard and keymap `config.h` files. Guard every default in platform and vendor `config.h` files with `#ifndef` so keyboards and keymaps can override them.

### GPIO Pin Encoding

Pins are named `PORT<port>_<pin>` (for example, `PORT4_0` for `P4.0`) and encoded into a single byte: the port number occupies the upper 5 bits and the pin number (`0–7`) occupies the lower 3 bits. Because the 8051 can only shift by a variable count using a loop, each vendor's `gpio.c` provides a `pin_to_pinmask` lookup table.

8051 GPIO ports do not have internal pull-down resistors; calling `gpio_set_pin_input_low()` triggers a compile-time error.

### EEPROM Drivers

Setting `EEPROM_DRIVER = vendor` selects the MCU series' code-flash EEPROM driver in `builddefs/common_features.mk` (falling back to `transient` RAM-only storage if the MCU has no flash driver):

- **CH555 (`eeprom_ch555_code_flash.c`):** Maintains a full working copy of the EEPROM in xRAM (`CH555_EEPROM_CODE_FLASH_XRAM`) and flushes dirty data to one of two alternating slots at the top of application code flash 2 seconds after the last write. `CH555.mk` reduces `CODE_SIZE` automatically so application code never overlaps the EEPROM slots.
- **SH68F90A (`eeprom_sh68f90_code_flash.c`):** Uses two alternating multi-sector slots in code flash (512-byte sectors, with a 16-byte header at the end of each slot's final sector). To conserve xRAM, only a single 512-byte sector is cached in xRAM at a time while other sectors are read directly from the active flash slot; cross-sector writes flush the dirty sector before switching.

## Adding an MCU

To port the `mcs51` platform to another 8051 microcontroller, follow the structure used by the CH555 and SH68F90A ports:

1. **Register the MCU in `platforms/mcs51/mcu_selection.mk`:** Define `PROTOCOL`, `MCU_FAMILY`, `MCU_SERIES`, `IRAM_SIZE`, `XRAM_LOC`, `XRAM_SIZE`, `CODE_SIZE`, and a default `F_CPU`.
2. **Create `platforms/mcs51/vendors/<MCU_FAMILY>/`:**
    - `<MCU_SERIES>.mk` (or `<MCU_FAMILY>.mk`) to add the vendor source files and compiler flags to the build.
    - `mcs51_mcu.h` providing the platform hardware interface:
        - `EA` (global interrupt enable bit);
        - `mcs51_clock_init()` to configure the system clock to `F_CPU`;
        - `mcs51_print_init()` to initialize the UART used by `putchar()` (or emit an `#error` if `NO_PRINT` is not defined on an MCU without UART support);
        - `MCS51_TIMER_INIT()` and `MCS51_TIMER_RELOAD()` to drive the 1 ms system tick interrupt (`INT_NO_TIMER`);
        - `mcs51_delay_us(n)` and `mcs51_delay_ms(n)` to wait at least `n` microseconds or milliseconds (for `n` up to `65535`).
    - `_pin_defs.h` and `gpio.c` implementing `platforms/mcs51/gpio.h` (define `MCS51_NO_OPEN_DRAIN` in `_pin_defs.h` if the MCU lacks open-drain outputs).
    - `mcu_reset.c` and, if the MCU provides a unique chip ID, `hardware_id.c` (without it, the platform's default `get_hardware_id()` returns zeros; define `SERIAL_NUMBER_USE_HARDWARE_ID FALSE` in `config.h` to omit the USB serial number instead).
    - `config.h` for MCU-specific defaults such as `SERIAL_NUMBER_LENGTH`.
    - Place third-party vendor headers in `lib/<mcu>/`, or place clean-room register headers written from the datasheet directly in `platforms/mcs51/vendors/<MCU_FAMILY>/`.
3. **Add an EEPROM driver (optional):** Implement a flash-backed driver in `platforms/mcs51/drivers/eeprom/` and wire its `MCU_SERIES` in `builddefs/common_features.mk`.
4. **Add a USB protocol stack:** Implement the MCU's USB controller driver under `tmk_core/protocol/<name>/` and configure its endpoint numbers in `tmk_core/protocol/usb_descriptor.h` if they differ from QMK's defaults.
5. **Add bootloader support:** Register the bootloader in `platforms/mcs51/bootloader.mk`, implement `bootloader_jump()` in `platforms/mcs51/bootloaders/<name>.c`, and wire any image post-processing or flash tool checks in `platforms/mcs51/platform.mk` and `platforms/mcs51/flash.mk`.
6. **Update QMK CLI and schema definitions:** Add the processor and bootloader names to `lib/python/qmk/constants.py` (`MCS51_PROCESSORS`), `data/schemas/keyboard.jsonschema`, and `mcs51_processor_rules()` in `lib/python/qmk/info.py`.

When bringing up a new 8051 MCU, verify the timer prescaler and reload calculation against the datasheet carefully, as 8051 derivatives vary widely in their timer clock dividers.
