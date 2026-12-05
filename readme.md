# QMK for 8051 Keyboards

This is an unofficial fork of [QMK](https://github.com/qmk/qmk_firmware) targeting keyboards built around 8051 microcontrollers, compiled with [SDCC](https://sdcc.sourceforge.net/). It currently supports Redragon keyboards using Evision MCUs from the WCH CH555 family (VS11K28A and VS11K33A) or the Sinowealth SH68F90A, including 2.4 GHz and Bluetooth modes on wireless models.

_Use this software at your own risk. Flashing custom firmware can render your hardware inoperable if interrupted or used on an incompatible device._

## Supported Keyboards

| Keyboard                                       | Target          | MCU                 | Stock USB ID | QMK USB ID  | Status                         |
| ---------------------------------------------- | --------------- | ------------------- | ------------ | ----------- | ------------------------------ |
| [Redragon K551RGB-1](keyboards/redragon/k551/) | `redragon/k551` | Evision VS11K28A    | `320f:5000`  | `5244:0551` | Untested                       |
| [Redragon K552RGB-2](keyboards/redragon/k552/) | `redragon/k552` | Evision VS11K28A    | `320f:5000`  | `5244:0552` | Tested on Windows 11           |
| [Redragon K580RGB](keyboards/redragon/k580/)   | `redragon/k580` | Evision VS11K33A    | `320f:5000`  | `5244:0580` | Tested on Linux and Windows 11 |
| [Redragon K582RGB](keyboards/redragon/k582/)   | `redragon/k582` | Evision VS11K28A    | `320f:5000`  | `5244:0582` | Tested on Linux and Windows 11 |
| [Redragon K589RGB](keyboards/redragon/k589/)   | `redragon/k589` | Evision VS11K28A    | `320f:5000`  | `5244:0589` | Untested                       |
| [Redragon K668](keyboards/redragon/k668/)      | `redragon/k668` | Sinowealth SH68F90A | `258a:0049`  | `5244:0668` | Tested on Linux and Windows 11 |
| [Redragon K686](keyboards/redragon/k686/)      | `redragon/k686` | Sinowealth SH68F90A | `258a:010c`  | `5244:0686` | Tested on Linux and Windows 11 |

Many Redragon keyboards have multiple hardware revisions (such as wireless variants or boards using Sonix ARM MCUs). **Only keyboards whose stock USB VID:PID matches the table above are supported.** See each keyboard's directory for board-specific keymaps, shortcuts, and hardware notes.

## Prerequisites

- **Python 3 on Linux or Windows** to run the backup and flash scripts (which use only the Python standard library; macOS is not supported).
    - **Linux:** Install the udev rules so your user can access the keyboard's `hidraw` and USB device nodes, and confirm your user is in the `plugdev` group (view current groups with `groups`):
        ```sh
        sudo cp util/udev/70-redragon.rules /etc/udev/rules.d/
        # Required only for Sinowealth SH68F90A keyboards (such as the K668):
        sudo cp util/udev/70-sinowealth-isp.rules /etc/udev/rules.d/
        sudo udevadm control --reload && sudo udevadm trigger
        ```
    - **Windows:** Install Python from [python.org](https://www.python.org/downloads/windows/) or the Microsoft Store. No additional drivers are needed for the Evision or Sinowealth bootloaders. The WCH ISP bootloader (used by the `via_isp` keymap) requires the WinUSB driver; see [WCH ISP Bootloader](docs/wch_isp_bootloader.md). Windows Smart App Control can block unsigned Python builds (such as those installed via `uv`) from loading required DLLs. Close any running Redragon software before backing up or flashing, and run commands in PowerShell.
- **Docker** (or Docker Desktop on Windows) to build firmware in a container without installing compiler tools locally, or a [local SDCC + QMK toolchain](#building-with-a-local-toolchain).
- **The `lib/lufa` git submodule:** Clone this repository with `--recurse-submodules`, or initialize the submodule in an existing clone:
    ```sh
    git submodule update --init lib/lufa
    ```
- **A second keyboard** connected to your computer when flashing. Once the flash process erases the firmware (or enters the Evision bootloader on CH555 keyboards), the target keyboard cannot type until a firmware image is flashed.

## Getting Started

Run all commands from the root of this repository. On Linux, use `python3` if `python` is not aliased to Python 3.

In the examples below, replace `k580` / `5244:0580` (for CH555 keyboards) or `k668` / `5244:0668` (for SH68F90A keyboards) with your keyboard's name and QMK USB ID from the [Supported Keyboards](#supported-keyboards) table.

### 1. Verify and Back Up Stock Firmware

Always back up your factory firmware before flashing QMK for the first time.

#### CH555 keyboards (`k551`, `k552`, `k580`, `k582`, `k589`)

Check that the keyboard is detected (`status` reports `app` for stock firmware, `bootloader`, or `QMK`), read the full 64 KB flash, and extract the application region:

```sh
python -I util/evision_flash.py status
python -I util/evision_dump.py --out k580_stock.bin
python -I util/evision_flash.py extract k580_stock.bin k580_stock_app.bin
```

`evision_dump.py` reads the flash twice while the stock firmware is running and saves `k580_stock.bin` only if both reads match. It also checks that the boot marker `AA 55 33 CC` is present at `0x27C0`. **If the boot marker is not at `0x27C0`, stop here—your keyboard uses a different flash layout and is not compatible with this fork.**

Keep both `k580_stock.bin` (the full 64 KB dump including the bootloader) and `k580_stock_app.bin` (the application image used to restore stock firmware). Note that `0xF400–0xFBFF` in the WCH factory bootloader area reads as zeros on some units; this is normal and does not affect restoring stock firmware.

#### SH68F90A keyboards (`k668`, `k686`)

On wireless models, set the switch to wired mode (labeled OFF on some models) before backing up, flashing, or restoring firmware; both stock firmware and QMK disable USB in wireless modes.

Check that the keyboard is detected (`status` reports `stock firmware`, `ISP bootloader`, or `QMK`) and back up the full 64 KB flash:

```sh
python -I util/sinowealth_flash.py status
python -I util/sinowealth_flash.py backup k668_stock.bin
```

The script reboots the keyboard into the Sinowealth ISP bootloader, reads the flash twice, saves `k668_stock.bin` if both reads match, and restarts the stock firmware. No separate extract step is needed.

### 2. Build QMK

`util/mcs51_build.py` builds the firmware inside a Docker container (building the container image takes a few minutes on the first run):

```sh
# Build the default keymap (uses the MCU chip ID as the USB serial number)
python -I util/mcs51_build.py redragon/k580

# Or build the VIA keymap (optionally specifying the serial number from your keyboard's label)
python -I util/mcs51_build.py redragon/k580 via --serial RDK580RGB00000000000
```

The compiled firmware is written to the repository root as `redragon_<kb>_<keymap>.bin` for CH555 keyboards or `redragon_<kb>_<keymap>.hex` for SH68F90A keyboards.

### 3. Flash QMK

Several Redragon keyboards share the same stock and bootloader USB IDs, and the stock bootloaders do not verify which model an image was built for. Double-check that you are flashing the image built for your exact keyboard model, and make sure a second keyboard is connected before proceeding.

#### CH555 keyboards

If your keyboard is currently running **stock firmware**, reboot it into the Evision bootloader:

```sh
python -I util/evision_flash.py enter
```

If your keyboard is already running **QMK**, enter the bootloader by pressing **Fn+Esc** or by holding **Esc** while plugging in the keyboard. (Once in the Evision bootloader, the boot marker is erased and the keyboard stays in the bootloader—even across USB replugs—until a flash completes.)

Flash the compiled image:

```sh
python -I util/evision_flash.py flash redragon_k580_default.bin --expect 5244:0580
```

The script validates the image before erasing anything, writes only the application region (`0x2800–0xEFBF`) while leaving the bootloader untouched, and waits for the `--expect` USB ID to enumerate. You can also pass `--poll` (or run `qmk flash` with a local toolchain) so the script waits up to 15 seconds for you to press **Fn+Esc**. If a flash is interrupted, the keyboard stays in the bootloader and you can run the `flash` command again.

#### SH68F90A keyboards

The same command flashes QMK whether the keyboard is currently running stock firmware or QMK:

```sh
python -I util/sinowealth_flash.py flash redragon_k668_default.hex --expect 5244:0668
```

The script reboots the keyboard into the ISP bootloader if needed, verifies the bootloader, erases and writes the application region (`0x0000–0xEFFF`), reads the flash back to verify the write, and restarts the keyboard. If a flash fails after the erase step, the keyboard remains in the ISP bootloader across replugs so you can re-run the command.

### Restoring Stock Firmware

#### CH555 keyboards

Enter the bootloader (**Fn+Esc** in QMK) and flash the extracted stock application image from Step 1:

```sh
python -I util/evision_flash.py flash k580_stock_app.bin
```

For safety, `evision_flash.py` only flashes images that either contain the known stock bootloader-entry sequence or start with QMK's hold-Esc bootloader check. If your stock backup is rejected as unrecognized, add the hold-Esc check to it first and flash the modified file:

```sh
python -I util/evision_oem_image.py stock k580_stock_app.bin k580_stock_esc.bin
python -I util/evision_flash.py flash k580_stock_esc.bin
```

To verify the restored firmware against your backup once stock firmware is running:

```sh
python -I util/evision_dump.py --start 0x2800 --end 0xEFC0 --out readback.bin
python -I util/evision_flash.py verify readback.bin k580_stock_app.bin
```

_Tip: QMK stores lighting settings in the CH555 data flash (`0xF000–0xF3FF`), which stock firmware does not use and flashing does not erase. Press **Fn+Ctrl+Backspace** before restoring stock firmware if you want to clear data flash first._

#### SH68F90A keyboards

Flash the 64 KB backup file from Step 1:

```sh
python -I util/sinowealth_flash.py flash k668_stock.bin
```

The script writes and verifies the firmware region (`0x0000–0xEFFF`) and restarts the stock firmware.

## Using the Keyboard

### Common Shortcuts

All supported keyboards provide the following `Fn` layer shortcuts in their default layouts:

| Shortcut              | Action                                                                                         |
| --------------------- | ---------------------------------------------------------------------------------------------- |
| **Fn+Esc**            | Enter the bootloader (`QK_BOOT`)                                                               |
| **Fn+Win**            | Toggle Win Lock (disables the Windows/GUI key)                                                 |
| **Fn+Ctrl+Backspace** | Clear all saved settings and restart the keyboard (`EE_CLR`)                                   |
| **Fn+F1–F12**         | Media and application shortcuts matching the stock keycap legends (see each keyboard's README) |

In VIA builds, mapping `EE_CLR` to a key also requires holding **Ctrl** when pressing that key to prevent accidental resets.

### Keymaps (`default` and `via`)

Every supported keyboard includes a `default` keymap and a `via` keymap with the same base layout, `Fn` layer, and lighting controls:

- **`default`:** Keymap changes require editing the source code, rebuilding, and reflashing.
- **`via`:** Allows live remapping of 3 or 4 layers and macros (~1–1.4 KB macro space) in a WebHID-supported browser such as Chrome or Chromium. Layers start as the `default` keymap, with an extra transparent layer when `default` has only 2 layers.

To configure your keyboard in VIA:

1. Build and flash the `via` keymap (`redragon_<kb>_via.bin` or `redragon_<kb>_via.hex`).
2. Open [usevia.app](https://usevia.app) in Chrome or Chromium and enable **Show Design tab** in the **Settings** tab.
3. In the **Design** tab, load `keyboards/redragon/<kb>/keymaps/via/redragon_<kb>_via.json`.
4. In the **Configure** tab, authorize your keyboard.

CH555 keyboards also include a `via_isp` keymap (`BOOTLOADER = wch-isp`) that reclaims 10 KB of flash to enable tap-hold keys, one-shot keys, Grave Escape, Space Cadet, and Magic keycodes. Using `via_isp` requires replacing the stock Evision bootloader; see [WCH ISP Bootloader](docs/wch_isp_bootloader.md) for trade-offs and instructions.

### Settings Persistence

How settings are stored—and what survives a firmware reflash—depends on the microcontroller:

| Setting Type                         | CH555 (`default`)            | CH555 (`via` / `macro`)      | SH68F90A (`default` / `via`) |
| ------------------------------------ | ---------------------------- | ---------------------------- | ---------------------------- |
| Lighting and board-specific settings | Data flash (survives flash)  | Data flash (survives flash)  | Code flash (erased on flash) |
| QMK settings (`eeconfig`)            | RAM only (lost on power-off) | Code flash (erased on flash) | Code flash (erased on flash) |
| VIA keymaps and macros               | N/A                          | Code flash (erased on flash) | Code flash (erased on flash) |

- **Code flash store:** QMK's two-slot EEPROM store in code flash (~2 KB in `via` and `macro` keymaps; 496 bytes in the SH68F90A `default` keymaps) saves changes 2 seconds after the last edit (the LEDs blink briefly on CH555 boards when saving). The build checks that application code does not overlap the store. Old settings are erased only after the new copy is fully written, so power loss during a save preserves the previous state.
- **Saving layouts before reflashing:** Flashing a new firmware image erases the entire application region in code flash, resetting any VIA customizations or macros stored there. Always export your VIA layout in [usevia.app](https://usevia.app) before flashing a new build, then import it afterward.
- **Backing up code flash settings on SH68F90A:** Because SH68F90A keyboards also store lighting and Win Lock settings in code flash, you can carry them over when reflashing the **same keymap**: wait 2 seconds after your last change so it is saved, back up the running QMK flash (`python -I util/sinowealth_flash.py backup k668_qmk.bin`), and pass `--settings k668_qmk.bin` to `sinowealth_flash.py flash`. The backup and the new image must be for the same keymap—using a backup from a different keymap can leave multiple stores in flash or overlap application code. (Note that QMK's VIA code still resets dynamic keymaps and macros if the firmware build date changes, so use VIA's own save/load feature for layouts.)

### Lighting Controls and Modes

All supported keyboards use a custom hardware RGB driver controlled directly from the keyboard (lighting is not configurable through VIA). Lighting adjustments are saved automatically after 3 seconds on CH555 keyboards and after 2 seconds on SH68F90A keyboards. All key, side, and indicator LEDs turn off while the USB host is suspended.

#### Key Lighting Shortcuts

Keyboards with a standard 6-key navigation cluster (**Ins**–**PgDn**) use the shortcuts below; keyboards with a different layout list their lighting shortcuts in their own README.

| Setting    | Next Step   | Previous Step     |
| ---------- | ----------- | ----------------- |
| Mode       | **Fn+Ins**  | **Fn+Shift+Ins**  |
| Color      | **Fn+Home** | **Fn+Shift+Home** |
| Saturation | **Fn+PgUp** | **Fn+Shift+PgUp** |
| Brightness | **Fn+Del**  | **Fn+Shift+Del**  |
| Speed      | **Fn+End**  | **Fn+Shift+End**  |
| On / Off   | **Fn+PgDn** |                   |

#### Key Lighting Modes

| #   | Mode             | Description                                                                  |
| --- | ---------------- | ---------------------------------------------------------------------------- |
| 1   | Static           | Solid single color across all keys                                           |
| 2   | Rainbow          | Static rainbow gradient from left to right                                   |
| 3   | Reversed rainbow | Static rainbow gradient from right to left                                   |
| 4   | Wave (default)   | Animated rainbow wave moving left to right                                   |
| 5   | Reversed wave    | Animated rainbow wave moving right to left                                   |
| 6   | Color cycle      | All keys smoothly cycle through the color spectrum together                  |
| 7   | Breathing        | All keys fade in and out together                                            |
| 8   | Rainbow rows     | Static rainbow with a distinct color per key row                             |
| 9   | Wave rows        | Animated rainbow wave moving top to bottom across rows                       |
| 10  | Chevron          | Animated rainbow chevron (`>`) moving left to right                          |
| 11  | Out-in           | Animated rainbow moving from the left and right edges toward the center      |
| 12  | Raindrops        | Solid base color with random keys shifting to nearby hues                    |
| 13  | Reactive         | Keys light up when pressed and fade out                                      |
| 14  | Heatmap          | Keys light up when pressed, shifting color temperature with typing frequency |

#### Side Lighting Modes (K580 and K668)

Keyboards with side RGB strips (the [K580](keyboards/redragon/k580/) and [K668](keyboards/redragon/k668/)) control their side lighting independently from the key lighting using board-specific `Fn` shortcuts documented in each keyboard's README:

| #   | Mode              | Description                                           |
| --- | ----------------- | ----------------------------------------------------- |
| 1   | Static            | Solid single color across the side strips             |
| 2   | Rainbow (default) | Static rainbow gradient along the strips              |
| 3   | Reversed rainbow  | Static rainbow gradient in the opposite direction     |
| 4   | Wave              | Animated rainbow wave along the strips                |
| 5   | Reversed wave     | Animated rainbow wave in the opposite direction       |
| 6   | Color cycle       | Side strips cycle through the color spectrum together |
| 7   | Breathing         | Side strips fade in and out together                  |

## Known Limitations

- **Disabled QMK features:** Several QMK features are disabled in `config.h` and `rules.mk` to fit 8051 flash and RAM constraints. Enabling additional features may also require `#ifdef __SDCC` adaptations in QMK core files.
- **Unsupported keycodes shown in VIA:** VIA displays keycodes for features that are compiled out of these builds (such as mouse keys, or tap-hold and one-shot keys where disabled). Assigning them in VIA has no effect, except that when tap/one-shot support is disabled, `LT(layer, key)` and `MT(mod, key)` send only their basic keycode, `OSM(mod)` acts as a normal modifier, and `TT(layer)` acts as `TG(layer)`.
- **No QMK `rgb_matrix`:** QMK's `rgb_matrix` subsystem does not compile under SDCC. Keyboards use dedicated 8051 lighting drivers instead.
- **OS support for scripts:** `evision_dump.py`, `evision_flash.py`, `sinowealth_flash.py`, `wch_isp.py`, and `evision_wch_switch.py` support Linux and Windows only.

## Development

See the [MCS-51 Platform Development Guide](docs/platformdev_mcs51.md) for details on the SDCC compiler wrapper (`platforms/mcs51/sdcc_cc.py`), build options, SDCC language constraints and workarounds, memory layout, and porting to additional 8051 MCUs.

### Building with a Local Toolchain

Instead of using Docker (`util/mcs51_build.py`), you can install the required toolchain on Linux: **SDCC 4.6.5-r17322-96-g45cbaa261** from [mdmower/sdcc releases](https://github.com/mdmower/sdcc/releases) (the build requires a release from this fork), `clang`, `llvm-nm`, `binutils`, and the QMK CLI.

```sh
# Install system packages (Debian/Ubuntu)
sudo apt install binutils bzip2 clang curl llvm make python3 python3-venv python-is-python3 wget

# Install QMK CLI to ~/.local/bin
curl -fsSL https://install.qmk.fm | sh

# Install SDCC 4.6.5-r17322-96-g45cbaa261 to ~/.local/sdcc-4.6.5-r17322-96-g45cbaa261
wget -O /tmp/sdcc-4.6.5-r17322-96-g45cbaa261.tar.bz2 https://github.com/mdmower/sdcc/releases/download/4.6.5-r17322-96-g45cbaa261/sdcc-4.6.5-r17322-96-g45cbaa261-linux-amd64.tar.bz2
tar -xjf /tmp/sdcc-4.6.5-r17322-96-g45cbaa261.tar.bz2 -C ~/.local
echo 'export PATH="$HOME/.local/sdcc-4.6.5-r17322-96-g45cbaa261/bin:$HOME/.local/bin:$PATH"' >> ~/.bashrc
```

In a new shell from the repository root, build with `qmk compile`:

```sh
# Use the MCU chip ID for the USB serial number
qmk compile -kb redragon/k580 -km default

# Or specify a custom USB serial number (letters, digits, and . _ : -, up to 126 chars)
qmk compile -kb redragon/k580 -km default -e SERIAL_NUMBER=RDK580RGB00000000000
```

### Flash Layout and Bootloader Safety

#### CH555 Keyboards

| Address Range   | Contents                                                                                                                                                              |
| --------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `0x0000–0x27FF` | Evision OEM bootloader (USB `0c45:7687`). Never written by `util/evision_flash.py`.                                                                                   |
| `0x27C0–0x27FF` | Boot marker page (`AA 55 33 CC` at `0x27C0`). Written by the bootloader after a valid flash; erased to enter the bootloader.                                          |
| `0x2800–0xEFBF` | Application region (stock firmware or QMK). `via` and `macro` keymaps reserve `0xDF40–0xEFBF` for the code flash EEPROM store.                                        |
| `0xF000–0xF3FF` | 1 KB data flash. Used by QMK for persistent lighting and board settings; untouched by flashing and unused by stock firmware.                                          |
| `0xF400–0xFFFF` | WCH factory ISP bootloader (USB `4348:55e0`). See [WCH ISP Bootloader](docs/wch_isp_bootloader.md).                                                                   |

- **Bootloader recovery and Esc check:** `util/evision_oem_image.py` places a startup check at `0x2803` (before QMK initialization) and the forwarded interrupt vector table at `0x3000`. Holding **Esc** (`P0.0` / `P4.0` on all supported CH555 boards) while plugging in the keyboard erases the boot marker page and resets into the Evision bootloader even if QMK crashes later in startup.
- **No hardware write protection for the Evision bootloader:** On the CH555, a single `bCODE_WE` bit unlocks writes to all of code flash (`0x0000–0xEFFF`). Take care when modifying flash-writing code: corrupting `0x0000–0x27FF` breaks the Evision bootloader. The hardware recovery option (untested on these keyboards) requires holding pin `P1.5` low while plugging in the keyboard to enter the WCH ISP bootloader at `0xF400`.

#### SH68F90A Keyboards

| Address Range   | Contents                                                                                                                                           |
| --------------- | -------------------------------------------------------------------------------------------------------------------------------------------------- |
| `0x0000–0xEFFA` | Application region (stock firmware or QMK). The code flash EEPROM store ends at `0xEDFF` (`0xEA00–0xEDFF` in `default`, `0xDE00–0xEDFF` in `via`). |
| `0xEFFB–0xEFFF` | Bootloader start marker (`02` at `0xEFFB`) and relocated application reset vector (`0xEFFC–0xEFFD`).                                               |
| `0xF000–0xFFFF` | Sinowealth ISP bootloader (USB `0603:1020`). Never written by `util/sinowealth_flash.py`.                                                          |

- **Bootloader entry and recovery:** The Sinowealth ISP bootloader keeps a jump to itself at `0x0000` and only boots the application if `0xEFFB` holds `0x02`. It does not check any key press on its own; entering the bootloader from running firmware requires either the USB HID feature report sent by `sinowealth_flash.py` or QMK's Esc check in `keyboard_pre_init_kb()`. While `sinowealth_flash.py` refuses to flash an image that lacks the ISP jump sequence, flashing a broken image that crashes before `keyboard_pre_init_kb()` requires an ICP hardware programmer on the MCU's debug pins to recover.

### Adding a Redragon Keyboard

- **CH555 keyboards:** Include [keyboards/redragon/common-ch555/redragon_ch555.mk](keyboards/redragon/common-ch555/redragon_ch555.mk) at the top of the keyboard's `rules.mk`. See [keyboards/redragon/k552/](keyboards/redragon/k552/) for a minimal example.
- **SH68F90A keyboards:** Include [keyboards/redragon/common-sh68f90/redragon_sh68f90.mk](keyboards/redragon/common-sh68f90/redragon_sh68f90.mk) at the top of `rules.mk`. See [keyboards/redragon/k668/](keyboards/redragon/k668/) as a reference.

### History and Credits

The original commit history and author attributions are preserved in [mdmower/vial-qmk-8051](https://github.com/mdmower/vial-qmk-8051) (`k580-ch55x` branch). Rebasing onto current QMK `develop` required substantial rework into a cleaner commit series, with `Co-authored-by` trailers crediting the original authors:

- **vuhuycan** ([vuhuycan/qmk-8051](https://github.com/vuhuycan/qmk-8051)): Initial port of `vial-qmk` to the 8051 and SDCC, including the MCS-51 platform layer and CH555 USB stack.
- **TechnoClasher** ([RakeRaven/qmk-8051](https://github.com/RakeRaven/qmk-8051)): Redragon K580 keyboard definition, CH555 platform updates, and fixes for USB, NKRO, and lock indicator LEDs.
- **Glitch752** ([Glitch752/qmk-8051-vs11k28a](https://github.com/Glitch752/qmk-8051-vs11k28a)): Reverse engineering of the Evision OEM bootloader flashing protocol.
- **karstx** ([karstx/sinowisp](https://github.com/karstx/sinowisp), MIT): Documentation and implementation of the Sinowealth ISP bootloader protocol used as the basis for `util/sinowealth_flash.py`.
- **gashtaan** ([gashtaan/sinowealth-8051-dumper](https://github.com/gashtaan/sinowealth-8051-dumper)): Analysis of Sinowealth 8051 ISP bootloaders, including firmware enable/readback commands.
