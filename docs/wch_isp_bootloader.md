# WCH ISP Bootloader (CH555 Keyboards)

CH555-family microcontrollers (Evision VS11K28A and VS11K33A) include a factory WCH ISP bootloader at `0xF400`, above the application and data flash regions. By default, supported CH555 keyboards keep the stock Evision bootloader at `0x0000–0x27FF` and load QMK at `0x2800`. Flashing through the WCH ISP bootloader instead allows QMK to start at `0x0000`, reclaiming 10 KB of code flash (`0x0000–0x27FF`) so additional QMK features (such as tap-hold and one-shot keys in the `via_isp` keymap) can be enabled.

## Trade-offs and Requirements

Before switching bootloaders, consider the following limitations:

- **Linux and Windows only:** macOS is not supported. On Windows, the WCH bootloader is not a HID device, so `util/wch_isp.py` and `util/evision_wch_switch.py` require a one-time WinUSB driver installation with administrator privileges (see below).
- **Overwrites the stock Evision bootloader:** Flashing an image linked at `0x0000` erases the Evision bootloader at `0x0000–0x27FF`. Restoring the stock bootloader and firmware requires the full 64 KB flash dump saved before switching.
- **Requires a USB replug on every flash on the K580RGB:** On the K580RGB's VS11K33A chip, the WCH bootloader cannot read flash (for verification) when entered via a software jump. On every flash, `util/wch_isp.py` erases the flash, prompts you to unplug and reconnect the keyboard so it boots directly into the WCH bootloader, and then writes and verifies the image. (On the K582RGB's VS11K28A, flashing completes in a single session without replugging.)
- **Tested hardware:** Switching to the WCH bootloader and restoring stock firmware have been tested on the K580RGB and K582RGB.
- **Second keyboard required:** Keep a spare keyboard plugged in, as your target keyboard cannot type while in the bootloader.

Before running the scripts:

- **Linux:** Install the WCH ISP udev rule:
    ```sh
    sudo cp util/udev/70-wch-isp.rules /etc/udev/rules.d/
    sudo udevadm control --reload && sudo udevadm trigger
    ```
- **Windows:** Windows does not have a built-in driver for the WCH bootloader (`4348:55e0`). Install the WinUSB driver using one of the two options below; both require administrator privileges.
    - **[qmk_driver_installer](https://github.com/qmk/qmk_driver_installer/releases)** (last released in 2017): Can be run even before the keyboard is at the bootloader. Download `qmk_driver_installer.exe` and run the command below (replacing `path\to`) from the repository root in an administrator PowerShell window. This installs or replaces drivers for all 15 bootloaders listed in `util/drivers.txt`, not just the WCH bootloader.
        ```powershell
        & "path\to\qmk_driver_installer.exe" --all --force util\drivers.txt
        ```
    - **[Zadig](https://zadig.akeo.ie/)**: This option requires the keyboard to already be at the WCH bootloader. Open Zadig and select **Options → List All Devices**. Find the device with USB ID `4348 55E0` (the bootloader has no product string, so identify it by USB ID), select **WinUSB**, and click **Install Driver**.

      During the initial switch (section 2), the keyboard first enters the WCH bootloader at step 3; if the script stops at step 4 because the driver is missing, leave the keyboard in the bootloader, install the driver, and re-run the same command.

## 1. Build a WCH ISP Firmware Image

Each CH555 keyboard includes a `via_isp` keymap preconfigured with `BOOTLOADER = wch-isp` and extra QMK features enabled (tap-hold keys, one-shot keys, Grave Escape, Space Cadet, and Magic keycodes). With `wch-isp`, the application region spans `0x0000–0xEFFF`, and `via_isp` reserves `0xDF80–0xEFFF` for its code-flash EEPROM store.

Build the `via_isp` keymap:

```sh
# Replace k580 with your keyboard directory (k551, k552, k580, k582, or k589)
python3 -I util/mcs51_build.py redragon/k580 via_isp
```

To build a custom keymap for the WCH bootloader, add `BOOTLOADER = wch-isp` to your keymap's `rules.mk` (or pass `-e BOOTLOADER=wch-isp` to `qmk compile`).

The build validates the output image with `util/wch_isp.py check`. The flash scripts verify the target bootloader before writing: `util/wch_isp.py` rejects images built for the Evision bootloader, and `util/evision_flash.py` rejects images built for `wch-isp`.

## 2. Switch from the Evision Bootloader to WCH ISP

While the keyboard is running its **stock firmware**, run `util/evision_wch_switch.py`:

```sh
# Replace k580 and 5244:0580 with your keyboard's name and QMK USB ID
python3 -I util/evision_wch_switch.py redragon_k580_via_isp.bin k580_full.bin --expect 5244:0580
```

The script performs four steps automatically:

1. Reads a verified 64 KB backup of the entire flash (including the Evision bootloader) to `k580_full.bin` via `util/evision_dump.py`. **Keep this file safe—it is the only copy of your keyboard's Evision bootloader.**
2. Reboots the keyboard from stock firmware into the Evision bootloader.
3. Flashes a small stepping-stone binary (`util/evision_wch_stone.bin`) through the Evision bootloader to jump into the WCH bootloader at `0xF400` with `P1.5` pulled low.
4. Flashes `redragon_k580_via_isp.bin` through the WCH bootloader (`4348:55e0`) via `util/wch_isp.py` (prompting for a USB replug if required by the chip).

If any step is interrupted, re-run the exact same command. As long as `k580_full.bin` exists from the first run, the script detects whether the keyboard is currently in stock firmware, the Evision bootloader, or the WCH bootloader and resumes from that point.

## 3. Flash Subsequent Updates

Once running a `wch-isp` build, pressing **Fn+Esc** (or holding **Esc** while plugging in the keyboard) enters the WCH bootloader (`4348:55e0`) directly. Flash updated builds with `qmk flash` or `util/wch_isp.py`:

```sh
python3 -I util/wch_isp.py flash redragon_k580_via_isp.bin --expect 5244:0580 --poll
```

With `--poll`, you can start the command first and then press **Fn+Esc**. If a flash is interrupted after the erase step, the first page of flash remains erased (`00 00`), causing the chip to boot straight into the WCH bootloader on every plug-in until a flash succeeds.

## 4. Restore the Evision Bootloader and Stock Firmware

To return to the original Evision bootloader and stock firmware, enter the WCH bootloader (**Fn+Esc**) and flash the full 64 KB dump created during step 2:

```sh
python3 -I util/wch_isp.py flash k580_full.bin --expect 320f:5000
```

This restores `0x0000–0xEFFF` (the Evision bootloader, the boot marker at `0x27C0`, and the stock firmware). Data flash (`0xF000–0xF3FF`) is not touched; press **Fn+Ctrl+Backspace** in QMK before restoring if you want to clear QMK's saved lighting settings first.
