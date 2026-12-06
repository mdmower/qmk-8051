# Redragon K580RGB

Full-size ANSI mechanical keyboard (Vata RGB) with dedicated macro keys (`G1–G5`, `Rec`), media keys, a volume/brightness roller, and RGB side strips. Only revisions using the Evision VS11K33A microcontroller (WCH CH555 family) with stock USB ID `320f:5000` are supported; revisions using a Sonix MCU are not supported.

- **Keyboard Maintainer:** [mdmower](https://github.com/mdmower)
- **Hardware Supported:** Redragon K580RGB with Evision VS11K33A MCU (stock `320f:5000`, QMK `5244:0580`)
- **Status:** Tested on Linux and Windows 11

Before flashing for the first time, follow the [Getting Started guide](../../../readme.md#getting-started) to verify compatibility and back up your stock firmware:

```sh
# Build the default keymap (or pass `via` or `macro`)
python -I util/mcs51_build.py redragon/k580

# First flash from stock firmware (replaces the Evision bootloader with the WCH bootloader)
python -I util/evision_wch_switch.py redragon_k580_default.bin k580_stock.bin --expect 5244:0580

# Later flashes (in the WCH bootloader)
python -I util/wch_isp.py flash redragon_k580_default.bin --expect 5244:0580
```

## Bootloader

If QMK is installed, you can enter the WCH bootloader (`4348:55e0`) in either of two ways:

- **Keymap shortcut:** Press **Fn+Esc** (`QK_BOOT`) while QMK is running
- **Plug-in Esc:** Hold **Esc** while plugging in the keyboard

If you are still on stock firmware, or on a QMK image that enters the Evision bootloader (`0c45:7687`) on **Fn+Esc**, your first flash with `util/evision_wch_switch.py` takes you through the Evision bootloader to the WCH bootloader; see [WCH ISP Bootloader](../../../docs/wch_isp_bootloader.md).

## Keymaps

See [Using the Keyboard](../../../readme.md#using-the-keyboard) for VIA setup, settings persistence, and the full list of key and side lighting modes. Remaining free flash space in the application region is 23.8 KB (`default`), 16.3 KB (`macro`, store at `0xDF80`), and 8.8 KB (`via`, store at `0xDF80`).

### `default` and `via`

- **Base layer:** Matches the stock keycaps, with **G1–G5** mapped to `F13–F17` and **Rec** mapped to `F18`. The dedicated media keys (`Previous`, `Play/Pause`, `Next`) and the roller mode toggle button (switching the roller between volume and key brightness, persisted in data flash) behave like stock firmware.
- **Fn layer:**
    - **Fn+F1–F12:** Media Player (`F1`), Volume Down (`F2`), Volume Up (`F3`), Mute (`F4`), Stop (`F5`), Previous (`F6`), Play/Pause (`F7`), Next (`F8`), Mail (`F9`), Browser Home (`F10`), Calculator (`F11`), Search (`F12`).
    - **Fn+R:** Toggles the **Rec** key's red backlight on or off (unlit by default; persisted in data flash).
    - **Fn+Esc** (bootloader), **Fn+Win** (Win Lock), **Fn+Ctrl+Backspace** (clear saved settings), and **Fn+Ins/Home/PgUp/Del/End/PgDn** (key lighting controls).
- **VIA (`via`):** Uses [redragon_k580_via.json](keymaps/via/redragon_k580_via.json) (~1240 bytes available for macros). The roller is exposed as encoder `0` and can be customized per layer (VIA's encoder panel displays its default custom actions as `CUSTOM(n)`, while the key panels show their names).

### `macro` (On-Board Macro Recording)

The `macro` keymap replicates the stock firmware's on-board macro recorder on **G1–G5** and **Rec** without requiring VIA. Each macro stores up to 200 key events (100 keystrokes) of standard keys, modifiers, and media keys (including **Fn+F1–F12**). Lighting keys, Win Lock, **Fn+Esc**, **G1–G5**, and the roller are not recorded, and **Rec** stays dark outside recording (no **Fn+R** toggle).

- **Record a macro:** Press **Rec** (the Rec key lights up and G1–G5 blink), press the target **G1–G5** key (Rec starts blinking), type your sequence, and press **Rec** again to save (recording ends automatically if the 200-event limit is reached; the LEDs blink briefly when saved).
- **Play a macro:** Press **G1–G5** (sends one press or release event every 10 ms; unassigned G keys send nothing).
- **Clear a macro:** Press **Rec**, press the target **G1–G5** key, and immediately press **Rec** without typing any keys.

On-board macros live in the code-flash EEPROM store, which is erased every time you flash a new firmware image. As long as the new `macro` build uses the same store layout, you can back up your macros before entering the bootloader and merge them into the new image:

```sh
python -I util/ch555_store.py backup k580_macros.bin
python -I util/ch555_store.py merge redragon_k580_macro.bin k580_macros.bin k580_macro_restore.bin
# Enter the bootloader (Fn+Esc), then flash the merged image:
python -I util/wch_isp.py flash k580_macro_restore.bin --expect 5244:0580
```

## Side Lighting Shortcuts

Key lighting uses the standard `Fn+Ins/Home/PgUp/Del/End/PgDn` keys. Side strip lighting is controlled independently with **Fn+G1–G5** and **Fn+Rec** (see [Side Lighting Modes](../../../readme.md#side-lighting-modes-k580-and-k668)):

| Setting    | Next Step  | Previous Step    |
| ---------- | ---------- | ---------------- |
| Mode       | **Fn+G1**  | **Fn+Shift+G1**  |
| Color      | **Fn+G2**  | **Fn+Shift+G2**  |
| Saturation | **Fn+G3**  | **Fn+Shift+G3**  |
| Brightness | **Fn+G4**  | **Fn+Shift+G4**  |
| Speed      | **Fn+G5**  | **Fn+Shift+G5**  |
| On / Off   | **Fn+Rec** |                  |

The `G1–G5` (white), `Rec` (red), and media (red) keys have single-color LEDs whose brightness tracks the main key lighting brightness.

## Hardware

- **Key matrix:** 7 rows × 18 columns (`P4.0–P4.6` × `P0.0–P0.7, P3.0–P3.7, P7.0–P7.1`), scanned in the CH555 LED DMA interrupt ([led_dma.c](../common-ch555/led_dma.c)). Stock firmware 1.04 runs at 32 MHz.
- **Port 5:** Quadrature roller on `P5.5/P5.6`; indicator LED enable on `P5.4` (active low); Num Lock, Caps Lock, Scroll Lock, and Win Lock LEDs on `P5.3, P5.2, P5.1, P5.0` (active high).
- **LEDs:** CH555 LED controller with RGB rows on `P4`, `P2`, `P1` and common lines on `P0`, `P3`, `P7` shared with the key matrix (LED row `n` on common line `c` drives the key at matrix row `n`, column `c` for rows 0–6; LED row 7 on common lines 0–15 drives the side strips; `G1–G5`, `Rec`, and the media keys use single-color LEDs on the red row).
