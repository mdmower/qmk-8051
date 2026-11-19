# Redragon K552RGB-2

Tenkeyless (TKL) ANSI mechanical keyboard (Kumara RGB). Only revisions using the Evision VS11K28A microcontroller (WCH CH555 family) with stock USB ID `320f:5000` are supported; revisions using a Sonix MCU are not supported.

- **Keyboard Maintainer:** [mdmower](https://github.com/mdmower)
- **Hardware Supported:** Redragon K552RGB-2 with Evision VS11K28A MCU (stock `320f:5000`, QMK `5244:0552`)
- **Status:** Untested (derived from stock firmware V0101)

Before flashing for the first time, follow the [Getting Started guide](../../../readme.md#getting-started) to verify compatibility and back up your stock firmware:

```sh
# Build the default keymap (or pass `via` to build the VIA keymap)
python -I util/mcs51_build.py redragon/k552

# Flash QMK once in the Evision bootloader
python -I util/evision_flash.py flash redragon_k552_default.bin --expect 5244:0552 --send
```

## Bootloader

Enter the Evision bootloader (`0c45:7687`) in one of three ways:

- **Keymap shortcut:** Press **Fn+Esc** (`QK_BOOT`) while QMK is running
- **Plug-in reset:** Hold **Esc** while plugging in the keyboard (QMK only)
- **From stock firmware:** Run `python -I util/evision_flash.py enter --send`

## Keymaps and Lighting

- **Keymaps:** `default`, `via` ([redragon_k552_via.json](keymaps/via/redragon_k552_via.json), ~1420 bytes available for macros), and `via_isp` (for the [WCH ISP bootloader](../../../docs/wch_isp_bootloader.md)).
- **Free flash space:** 23.7 KB (`default`), 10.2 KB (`via`, store at `0xDF40`), 13.6 KB (`via_isp`, store at `0xDF80`).
- **Base layer:** Standard ANSI TKL layout (`LAYOUT_tkl_ansi`).
- **Fn layer:**
    - **Fn+F1–F12:** Media Player (`F1`), Volume Down (`F2`), Volume Up (`F3`), Mute (`F4`), Stop (`F5`), Previous (`F6`), Play/Pause (`F7`), Next (`F8`), Mail (`F9`), Browser Home (`F10`), Calculator (`F11`), Search (`F12`).
    - **Fn+Esc** (bootloader), **Fn+Win** (Win Lock), **Fn+Ctrl+Backspace** (clear saved settings), and **Fn+Ins/Home/PgUp/Del/End/PgDn** (RGB lighting controls).

See [Using the Keyboard](../../../readme.md#using-the-keyboard) for VIA setup, settings persistence, and the full list of lighting shortcuts and modes.

## Hardware

From static analysis of stock firmware V0101:

- **Key matrix:** 6 rows × 16 columns (`P4.0–P4.5` × `P0.0–P0.7, P3.0–P3.7`), scanned in the CH555 LED DMA interrupt ([led_dma.c](../common-ch555/led_dma.c)). The stock key table also includes ISO, ABNT2, and JIS positions (`(4, 1)`, `(3, 12)`, `(4, 12)`, and JIS keys in row 5); only ANSI is defined here.
- **LEDs:** CH555 LED controller with RGB rows on `P4`, `P2`, `P1` and common lines on `P0`, `P3` shared with the key matrix (LED row `n` on common line `c` drives the key at matrix row `n`, column `c`; common line 10 appears between Esc and F1 in the stock effects).
- **Indicators:** Caps Lock (COM 9, red) and Scroll Lock (COM 8, green) on LED row 7 to the right of the logo; they remain active even when key backlighting is off. The K552 has no Num Lock or Win Lock LED. Nothing is connected on `P5` or `P7`.
- **Clock:** Stock firmware runs at 48 MHz (listed for test use only in the CH555 datasheet); QMK runs at 32 MHz.
