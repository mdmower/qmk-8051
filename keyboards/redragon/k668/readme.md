# Redragon K668 Trundle

Full-size wired ANSI mechanical keyboard with four extra shortcut keys above the numpad and RGB side strips, using a Sinowealth SH68F90A microcontroller. Only the wired K668 RGB (`258a:0049`) is supported; wireless K668 models are not supported. Because other Redragon keyboards share USB ID `258a:0049`, verify that the label on the back of your keyboard states **K668**.

- **Keyboard Maintainer:** [mdmower](https://github.com/mdmower)
- **Hardware Supported:** Wired Redragon K668 RGB with Sinowealth SH68F90A MCU (stock `258a:0049`, QMK `5244:0668`)
- **Status:** Tested on Linux and Windows 11

Before flashing for the first time, follow the [Prerequisites](../../../readme.md#prerequisites) and [Getting Started](../../../readme.md#getting-started) sections in the top-level README to install the Sinowealth ISP udev rule (on Linux) and back up your stock firmware:

```sh
# Build the default keymap (or pass `via` to build the VIA keymap)
python -I util/mcs51_build.py redragon/k668

# Reboot into the ISP bootloader and flash QMK
python -I util/sinowealth_flash.py flash redragon_k668_default.hex --expect 5244:0668 --send
```

## Bootloader

Enter the Sinowealth ISP bootloader (`0603:1020`) in one of three ways:

- **Automatic via script:** Run `util/sinowealth_flash.py` with `backup --send` or `flash --send` (works from both stock firmware and QMK)
- **Keymap shortcut:** Press **Fn+Esc** (`QK_BOOT`) while QMK is running
- **Plug-in reset:** Hold **Esc** while plugging in the keyboard (QMK only)

## Keymaps and Lighting

- **Keymaps:** `default` and `via` ([redragon_k668_via.json](keymaps/via/redragon_k668_via.json), ~1220 bytes available for macros).
- **Free flash space:** 27.3 KB (`default`, store at `0xEA00–0xEDFF`), 16.6 KB (`via`, store at `0xDE00–0xEDFF`).
- **Base layer:** Full-size ANSI layout (`LAYOUT_fullsize_ansi`) plus four dedicated keys above the numpad: **Mute**, **Calculator**, **Lock Screen** (`Win+L`), and **Show Desktop** (`Win+D`). Lock Screen and Show Desktop remain active even when Win Lock is enabled.
- **Fn layer:**
    - **Fn+F1 / Fn+F2:** Decrease / increase key lighting brightness.
    - **Fn+F3–F12:** Mail (`F3`), Calculator (`F4`), My Computer (`F5`), Media Player (`F6`), Previous (`F7`), Play/Pause (`F8`), Next (`F9`), Mute (`F10`), Volume Down (`F11`), Volume Up (`F12`).
    - **Fn+Esc** (bootloader), **Fn+Win** (Win Lock), **Fn+Ctrl+Backspace** (clear saved settings), and **Fn+Ins/Home/PgUp/Del/End/PgDn** (key lighting controls).

See [Using the Keyboard](../../../readme.md#using-the-keyboard) for VIA setup, backing up and restoring code flash settings (`--settings`), and the full list of key and side lighting modes.

### Side Lighting Shortcuts

The side light strip wraps around the left, front, and right edges of the case (running from the back-left corner, across the front, to the back-right corner in directional effects) and is controlled independently from the key lighting using the numpad:

| Setting    | Next Step    | Previous Step      |
| ---------- | ------------ | ------------------ |
| Mode       | **Fn+Num 7** | **Fn+Shift+Num 7** |
| Color      | **Fn+Num 8** | **Fn+Shift+Num 8** |
| Saturation | **Fn+Num 9** | **Fn+Shift+Num 9** |
| Brightness | **Fn+Num 4** | **Fn+Shift+Num 4** |
| Speed      | **Fn+Num 5** | **Fn+Shift+Num 5** |
| On / Off   | **Fn+Num 6** |                    |

## Board-Specific Limitations

In addition to the general [8051 platform limitations](../../../readme.md#known-limitations):

- **NKRO keycode range:** The K668's NKRO report uses a 14-byte bitmap (`NKRO_REPORT_BITS = 14`) to fit the shared 16-byte USB endpoint, covering usages up to `F20`. Keycodes above `F20` (such as `F21–F24` and international/language keys) are sent only when NKRO is turned off.
- **No debug console:** `print` and the QMK console are unavailable (`NO_PRINT`).

## Hardware

- **MCU:** Sinowealth SH68F90A at 24 MHz, 64 KB code flash in 512-byte sectors (rated for 10,000 erase cycles per sector), 4 KB xRAM (stock firmware V1.6.6, `bcdDevice` `0x0105`).
- **Key matrix:** 21 rows × 6 columns (`P6.0–P6.7, P5.0–P5.2, P5.7, P4.0, P4.2, P4.3, P4.5, P4.6, P7.4, P0.5–P0.7` driven low one at a time × `P7.0–P7.3, P5.3, P5.4` inputs with pull-ups), scanned in the PWM0 interrupt ([led_pwm.c](../common-sh68f90/led_pwm.c)). Esc is at `(P6.0, P7.0)`. `P5.5` and `P5.6` are unused.
- **LEDs:** PWM-driven matrix sharing the key matrix row strobes as LED columns. The 6 key rows use RGB PWM channels on `P1.0–P1.5`, `P2.0–P2.5`, and `P3.0–P3.5` (LED row `r` on matrix row `n` drives the key at matrix row `n`, column `r`); the 17 side LEDs form a 7th LED row on `P7.5–P7.7` across matrix rows 0–16.
- **Indicators (active low):** Num Lock (`P0.4`), Caps Lock (`P0.3`), Scroll Lock (`P0.2`), and Win Lock (`P4.7`).
