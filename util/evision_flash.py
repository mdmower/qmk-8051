#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Evision OEM bootloader (0c45:7687) flasher for Redragon keyboards with an Evision CH555-family 8051
(VS11K33A or VS11K28A).

The bootloader jumps to the app (0x2800) only if code[0x27C0..0x27C3] == AA 55 33 CC. The app's "enter bootloader"
report (04 EE EE 00) erases the 64-byte page at 0x27C0 and resets, so the board then stays in the bootloader across
replugs until a flash completes. The bootloader writes the marker back only after the checksum matches. So any abort,
crash, or unplug mid-flash leaves the board in the bootloader; flashing can be retried.

Bootloader commands (SET_FEATURE, report ID 0, 64 B, on interface 1; GET_FEATURE returns
[cmd aa 55 xx][status x4][00 11 22 33], status FA FA FA FA = OK):
  01 aa 55                          hello
  02 aa 55                          erase marker page 0x27C0, then 0x2800-0xEFBF (64 B pages), blank-check
  03 aa 55 00 lo hi 00 00 nlo nhi   begin at addr (must be 0x2800), n 64-byte packets
  <n raw 64-byte packets>           programmed at 0x2800, 0x2840, ... (no upper bound in the bootloader!)
  04 aa 55 00 00 00 00 00 s0 s1 s2 s3   sum of bytes written; if it matches, writes the marker
  05 aa 55                          software reset (runs the app if the marker is present)

Safety:
  * Dry run by default: nothing is sent without --send.
  * Never addresses anything below 0x2800 (the bootloader enforces this too) and caps the image at 0x2800-0xEFBF
    (799 packets), the range erased by the bootloader. Writing beyond 0xEFBF would program unerased data flash, or the
    WCH factory bootloader, or wrap around to 0x0000.
  * Image checks: LJMP at 0x2800 and a 13-entry LJMP interrupt table at 0x3000 (where the bootloader forwards every
    interrupt), all targets inside the app range. Flashing is only allowed if the LJMP at 0x2800 points to an Esc check
    (Esc held at plug-in enters the bootloader), so that a flashed image that fails at startup can still be replaced, or
    if the image holds the stock firmware's bootloader entry (04 EE EE 00, sent by 'enter').
  * Checks device identity (VID:PID on USB interface 1) and the bootloader's hello fingerprint before erasing. Checks
    status after every command and never sends reset (05) unless the checksum is OK.
  * Refuses when more than one keyboard has an ID where the command could apply.

Linux (hidraw and sysfs) and Windows (hid.dll and SetupAPI, in hid_win.py). Python standard library only.

Usage:
  python3 -I util/evision_flash.py extract FULL64K.bin OUT.bin        # cut the app region out of a full dump
  python3 -I util/evision_flash.py check IMAGE.bin                    # validate an app image (no device access)
  python3 -I util/evision_flash.py status                             # current keyboard mode
  python3 -I util/evision_flash.py enter [--send]                     # app -> bootloader (commits to a flash)
  python3 -I util/evision_flash.py flash IMAGE.bin [--poll] [--send]  # bootloader: erase, write, verify, reset
                                                                      #   (--settings FILE: restore a backup)
  python3 -I util/evision_flash.py verify DUMP.bin IMAGE.bin          # compare a read-back dump to an image
  python3 -I util/evision_flash.py backup-settings OUT.bin [--send]   # QMK: save the code-flash EEPROM to a file

backup-settings is used to read QMK's EEPROM (settings and macros, kept in code flash) for later restore. This feature
is only available when REDRAGON_STORE_COMMANDS is enabled in a keymap. Two reads are performed and the output file is
only saved if both match.
  File: 16-byte header ("RDEE", format 1, 0, VID, PID, EEPROM size, store address, layout; 16-bit values little-endian),
  then the EEPROM data.

flash --settings restores a file created by backup-settings. The image is padded to 0xEFBF and the EEPROM data plus
header is placed in the store's first slot. The firmware only loads the slot if the backup's EEPROM size and layout
match its own.
"""
import sys, os, glob, argparse, array, hashlib, select, struct, time, importlib.util
if sys.platform != "win32":
    import fcntl

def _ioc(d, t, nr, size): return (d << 30) | (size << 16) | (t << 8) | nr
def HIDIOCSFEATURE(n): return _ioc(3, ord('H'), 0x06, n)
def HIDIOCGFEATURE(n): return _ioc(3, ord('H'), 0x07, n)

APP_VID, APP_PID = 0x320f, 0x5000
BOOT_VID, BOOT_PID = 0x0c45, 0x7687
QMK_IDS = {   # QMK redragon/<keyboard> (no Evision vendor interface)
    (0x5244, 0x0580): "K580",
    (0x5244, 0x0552): "K552",
    (0x5244, 0x0551): "K551",
    (0x5244, 0x0582): "K582",
    (0x5244, 0x0589): "K589",
}
APP_BASE = 0x2800
ERASE_END = 0xEFC0                       # bootloader erases pages 0xA0..0x3BE -> 0x2800..0xEFBF
PKT = 64
MAX_PACKETS = (ERASE_END - APP_BASE) // PKT   # 799
IVT_BASE, IVT_ENTRIES = 0x3000, 13       # bootloader ISRs at 0x03+8k forward to LJMP table at 0x3000+3k
STATUS_OK = b"\xfa\xfa\xfa\xfa"
HELLO_TAIL = b"\x00\x11\x22\x33"         # bootloader fingerprint in every GET_FEATURE reply
ENTER_REPORT = bytes([0x04, 0xee, 0xee]) + bytes(61)   # app: erase marker page 0x27C0 + reset
POLL_TIMEOUT = 15                        # flash --poll: seconds to wait for the bootloader
RAW_PAGE = 0xff60                        # QMK raw HID usage page (interface 1)
RAW_LEN = 32                             # raw HID report, no report ID
STORE_INFO, STORE_READ = 0x80, 0x81      # store commands (keyboards/redragon/common-ch555/redragon_ch555.c)
STORE_CHUNK = RAW_LEN - 4                # EEPROM bytes per STORE_READ reply
SETTINGS_MAGIC, SETTINGS_FORMAT = b"RDEE", 1
SETTINGS_HEADER = struct.Struct("<4sBBHHHHH")   # magic, format, 0, VID, PID, EEPROM size, store address, layout
# The Esc check of evision_oem_image.py (esc_check()) up to the opcode of its final LJMP to the app; the two
# target bytes follow. Its branches are relative, so the bytes do not depend on where the check is placed.
ESC_CHECK = bytes.fromhex(
    "c2afa8c1a9c2aac4abc575c1ff75c2ffd2c053c4fe43c501c280"
    "7e207f00dffedefa7d4020c0377f00dffeddf775a15575a1aa43"
    "b1087585277584c0758f80758e00e58630e6037586a675a15575"
    "a1aa53b1f775a15575a1aa43b11080fed2808bc58ac489c288c1"
    "02")

# The stock firmware's bootloader entry (04 EE EE 00 on interface 1, the command of 'enter'): checks EE EE 00, calls
# WCH's flash erase with page 0x27C0 (the boot marker), then sets bSW_RESET. The two bytes between the parts are the
# address of the erase routine. An image with it can enter the bootloader itself, so it needs no Esc check.
STOCK_ENTER = (bytes.fromhex("e0b4ee1ba3e0b4ee16a3e07012c2af7fc07e2712"),   # ... CLR EA; R7:R6 = 0x27C0; LCALL
               bytes.fromhex("75a15575a1aa43b110"))                          # SAFE_MOD 55 AA; GLOBAL_CFG |= bSW_RESET
ROM_ERASE = bytes.fromhex("7586a6")      # MOV ROM_CTRL,#0xA6 (erase), in the routine's first 64 bytes

def stock_enter(raw):
    """Return the address of the stock firmware's bootloader entry in the raw app image, or None."""
    head, tail = STOCK_ENTER
    i = raw.find(head)
    while i >= 0:
        call = i + len(head)
        if raw[call + 2:call + 2 + len(tail)] == tail:
            off = ((raw[call] << 8) | raw[call + 1]) - APP_BASE
            if 0 <= off < len(raw) and ROM_ERASE in raw[off:off + 64]:
                return APP_BASE + i
        i = raw.find(head, i + 1)
    return None

# --- image handling -------------------------------------------------------------------------------------
def ljmp_target(img, off):
    if off + 3 > len(img) or img[off] != 0x02:
        return None
    return (img[off + 1] << 8) | img[off + 2]

def load_image(path):
    """Load a raw app image based at 0x2800, validate it, return (padded bytes, info dict)."""
    raw = open(path, "rb").read()
    if len(raw) == 0x10000:
        raise SystemExit("%s is a full 64 KB image; cut the app region first with 'extract'" % path)
    errs = []
    if not raw:
        errs.append("empty image")
    n = (len(raw) + PKT - 1) // PKT
    if n > MAX_PACKETS:
        errs.append("image is %d bytes (%d packets); max is %d packets (0x%04x-0x%04x)"
                    % (len(raw), n, MAX_PACKETS, APP_BASE, ERASE_END - 1))
    end = APP_BASE + n * PKT
    sha = hashlib.sha256(raw).hexdigest()
    stock = stock_enter(raw)
    entry = ljmp_target(raw, 0)
    app = None
    if entry is None or not (APP_BASE <= entry < end):
        errs.append("no LJMP into the app at 0x2800 (got %s)" % raw[:3].hex(" "))
    elif stock is None:
        off = entry - APP_BASE
        if raw[off:off + len(ESC_CHECK)] == ESC_CHECK:
            app = ljmp_target(raw, off + len(ESC_CHECK) - 1)
        if app is None or not (APP_BASE <= app < end):
            errs.append("the LJMP at 0x2800 does not lead to the Esc check, and the image has no stock bootloader entry "
                        "(without either, a failing image can be "
                        "replaced only through the WCH factory ISP); add it with "
                        "util/evision_oem_image.py stock")
    for k in range(IVT_ENTRIES):
        a = IVT_BASE + 3 * k
        t = ljmp_target(raw, a - APP_BASE)
        if t is None or not (APP_BASE <= t < end):
            errs.append("interrupt table entry %d at 0x%04x is not an LJMP into the app (%s)"
                        % (k, a, raw[a - APP_BASE:a - APP_BASE + 3].hex(" ")))
    img = raw + bytes(n * PKT - len(raw))     # pad with 0x00 (the erased value on this chip)
    cks = sum(img)
    if cks >= 1 << 24:
        errs.append("checksum 0x%x does not fit 24 bits" % cks)
    if errs:
        raise SystemExit("image rejected:\n  " + "\n  ".join(errs))
    return img, {"path": path, "size": len(raw), "packets": n, "end": end - 1, "checksum": cks,
                 "sha256": sha, "stock": stock, "entry": entry, "app": app}

def print_image(info):
    print("image   : %s" % info["path"])
    print("sha256  : %s" % info["sha256"])
    print("range   : 0x%04x-0x%04x  (%d bytes, %d x 64 B packets)" % (APP_BASE, info["end"], info["size"],
                                                                    info["packets"]))
    print("checksum: 0x%06x" % info["checksum"])
    if info["stock"] is not None:
        print("stock   : 0x%04x: bootloader entry of the stock firmware (04 EE EE 00, 'enter')" % info["stock"])
    if info["app"] is not None:
        print("entry   : 0x%04x: Esc check (hold Esc at plug-in: bootloader), then 0x%04x"
              % (info["entry"], info["app"]))

# --- device discovery (sysfs only) ----------------------------------------------------------------------
def find_nodes(vid, pid):
    """Return [(node, iface1, devpath)] for hidraw nodes of vid:pid."""
    hits = []
    for ue in glob.glob("/sys/class/hidraw/hidraw*/device/uevent"):
        try:
            txt = open(ue).read().upper()
        except OSError:                           # node removed since the glob (e.g. QMK at Fn+Esc)
            continue
        if ("HID_ID=0003:0000%04X:0000%04X" % (vid, pid)) not in txt:
            continue
        devpath = os.path.realpath(os.path.dirname(ue))
        hits.append(("/dev/" + ue.split("/")[4], ":1.1/" in devpath, devpath))
    return sorted(hits)

def usb_dir(devpath):
    # devpath = .../1-2.2/1-2.2:1.1/0003:VVVV:PPPP.NNNN -> USB device dir is two levels up
    return os.path.dirname(os.path.dirname(devpath))

def usb_port(d):
    """USB port path (sysfs name, e.g. 1-2.2) and serial of a USB device dir: what tells two boards apart."""
    serial = usb_attrs(d)["serial"]
    return "USB %s%s" % (os.path.basename(d), ", serial %s" % serial if serial else "")

def iface1_node(vid, pid):
    """Return (node, USB device dir) of the keyboard with vid:pid on interface 1, or None. Exit if there are
    several: the keyboards share the stock and bootloader IDs."""
    hits = [(node, usb_dir(devpath)) for node, i1, devpath in find_nodes(vid, pid) if i1]
    if len(hits) > 1:
        raise SystemExit("%d keyboards with %04x:%04x found (%s); refusing. Unplug all but the one to use."
                         % (len(hits), vid, pid, "; ".join("%s at %s" % (n, usb_port(d)) for n, d in hits)))
    return hits[0] if hits else None

def usb_devices(vid, pid):
    """Return the sysfs dirs of USB devices vid:pid (any firmware; no hidraw access needed)."""
    hits = []
    for d in glob.glob("/sys/bus/usb/devices/*"):
        try:
            if (int(open(d + "/idVendor").read(), 16), int(open(d + "/idProduct").read(), 16)) == (vid, pid):
                hits.append(d)
        except (OSError, ValueError):
            pass
    return sorted(hits)

def usb_attrs(d):
    out = {}
    for k in ("idVendor", "idProduct", "bcdDevice", "manufacturer", "product", "serial"):
        try:
            out[k] = open(os.path.join(d, k)).read().strip()
        except OSError:
            out[k] = None
    return out

def usb_strings(devpath):
    return usb_attrs(usb_dir(devpath))

def mode():
    if find_nodes(BOOT_VID, BOOT_PID):
        return "bootloader"
    if find_nodes(APP_VID, APP_PID):
        return "app"
    if any(usb_devices(vid, pid) for vid, pid in QMK_IDS):
        return "QMK"
    return None

def wait_for(vid, pid, timeout):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        hit = iface1_node(vid, pid)
        if hit:
            return hit
        time.sleep(0.25)
    return None

def wait_usb_at(d, ids, timeout):
    """Wait until the USB device dir d has one of the (vid, pid) ids (works for non-Evision firmware too).
    A reset board enumerates again at the same port, so another board with the same ID does not count.
    Return the id."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            got = (int(open(d + "/idVendor").read(), 16), int(open(d + "/idProduct").read(), 16))
        except (OSError, ValueError):             # not enumerated (yet)
            got = None
        if got in ids:
            return got
        time.sleep(0.25)
    return None

def wait_access(node, timeout):
    """Wait until udev has set the permissions of a new hidraw node."""
    deadline = time.monotonic() + timeout
    while not os.access(node, os.R_OK | os.W_OK):
        if time.monotonic() >= deadline:
            return False
        time.sleep(0.1)
    return True

# --- bootloader transport -------------------------------------------------------------------------------
def cmd_report(cmd, extra=b""):
    r = bytearray(PKT)
    r[0], r[1], r[2] = cmd, 0xaa, 0x55
    r[3:3 + len(extra)] = extra
    return bytes(r)

def set_feature(fd, data):
    buf = array.array("B", b"\x00" + data)      # report ID 0 (kernel strips it): 64-byte SET_REPORT
    fcntl.ioctl(fd, HIDIOCSFEATURE(len(buf)), buf, True)

def get_feature(fd):
    buf = array.array("B", bytes(PKT + 1))       # 65: report ID 0 + 64 data bytes
    fcntl.ioctl(fd, HIDIOCGFEATURE(len(buf)), buf, True)
    return bytes(buf[1:])

def open_node(node):
    return os.open(node, os.O_RDWR)

def close_node(fd):
    os.close(fd)

def write_report(fd, data):
    os.write(fd, data)

def read_report(fd, timeout):
    """One input report (report ID first if the device uses them), or None if none arrives within timeout s."""
    rl, _, _ = select.select([fd], [], [], timeout)
    return os.read(fd, PKT) if rl else None

def report_page(devpath):
    """Usage page at the start of a HID interface's report descriptor (sysfs), or None."""
    try:
        d = open(os.path.join(devpath, "report_descriptor"), "rb").read(3)
    except OSError:
        return None
    if d[:1] == b"\x06" and len(d) == 3:
        return d[1] | d[2] << 8
    if d[:1] == b"\x05" and len(d) >= 2:
        return d[1]
    return None

# --- Windows: the same functions on hid.dll and SetupAPI ------------------------------------------------------
if sys.platform == "win32":
    _spec = importlib.util.spec_from_file_location(
        "hid_win", os.path.join(os.path.dirname(os.path.abspath(__file__)), "hid_win.py"))
    _win = importlib.util.module_from_spec(_spec)
    _spec.loader.exec_module(_win)
    for _name in ("find_nodes", "usb_dir", "usb_port", "usb_attrs", "usb_devices", "wait_usb_at", "wait_access",
                  "set_feature", "get_feature", "open_node", "close_node", "write_report", "read_report"):
        globals()[_name] = getattr(_win, _name)
    report_page = lambda dev: RAW_PAGE   # find_nodes marks interface 1 of a QMK ID only for its 0xFF60 collection

def expect_ok(fd, cmd, timeout, what):
    """Poll GET_FEATURE until it echoes cmd with status OK. Exit (board stays in bootloader) otherwise."""
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        try:
            r = get_feature(fd)
        except OSError as e:                      # busy (e.g. erasing): control transfer NAKs/times out
            last = "GET_FEATURE error: %s" % e
            time.sleep(0.5)
            continue
        last = r[:12].hex(" ")
        if r[0] == cmd and r[1:3] == b"\xaa\x55" and r[8:12] == HELLO_TAIL:
            if r[4:8] == STATUS_OK:
                print("  %-8s ok   (%s)" % (what, last), flush=True)
                return r
            raise SystemExit("ABORT: %s returned status %s (reply %s). Board stays in bootloader; safe to retry."
                             % (what, r[4:8].hex(" "), last))
        time.sleep(0.2)
    raise SystemExit("ABORT: no OK status for %s within %ds (last: %s). Board stays in bootloader; safe to retry."
                     % (what, timeout, last))

# --- subcommands ----------------------------------------------------------------------------------------
def do_extract(a):
    d = open(a.full, "rb").read()
    if len(d) != 0x10000:
        raise SystemExit("expected a full 64 KB image")
    region = d[APP_BASE:ERASE_END]
    last = max((i for i, b in enumerate(region) if b), default=-1)
    n = (last + PKT) // PKT
    out = region[:n * PKT]
    open(a.out, "wb").write(out)
    print("wrote %s: 0x%04x-0x%04x (%d bytes); 0x%04x-0x%04x is all 0x00 (erased) in the source"
          % (a.out, APP_BASE, APP_BASE + len(out) - 1, len(out), APP_BASE + len(out), ERASE_END - 1))
    _, info = load_image(a.out)
    print_image(info)

def do_check(a):
    _, info = load_image(a.image)
    print_image(info)
    print("OK: passes all image checks.")

def do_status(a):
    for vid, pid, label in ((APP_VID, APP_PID, "app"), (BOOT_VID, BOOT_PID, "OEM bootloader")):
        for node, i1, devpath in find_nodes(vid, pid):
            s = usb_strings(devpath)
            print("%-15s %04x:%04x  %s  iface1=%s  %s  bcdDevice=%s  %r / %r"
                  % (label, vid, pid, node, i1, usb_port(usb_dir(devpath)), s["bcdDevice"], s["manufacturer"],
                     s["product"]))
    for (vid, pid), kb in QMK_IDS.items():
        for d in usb_devices(vid, pid):
            s = usb_attrs(d)
            print("%-15s %04x:%04x  %s  bcdDevice=%s  %r / %r"
                  % ("QMK " + kb, vid, pid, usb_port(d), s["bcdDevice"], s["manufacturer"], s["product"]))
    m = mode()
    print("mode: %s" % (m or "keyboard not found"))

def do_enter(a):
    hit = iface1_node(APP_VID, APP_PID)
    if not hit:
        raise SystemExit("app-mode keyboard %04x:%04x (interface 1) not found; mode=%s" % (APP_VID, APP_PID, mode()))
    node, dev = hit
    other = iface1_node(BOOT_VID, BOOT_PID)
    if other:
        raise SystemExit("a keyboard is already in the bootloader (%s at %s): flash it or unplug it first. Two "
                         "keyboards in the bootloader cannot be told apart." % (other[0], usb_port(other[1])))
    print("device : %04x:%04x  node %s (interface 1, %s)" % (APP_VID, APP_PID, node, usb_port(dev)))
    print("report : %s ... (64 B output report)" % ENTER_REPORT[:4].hex(" "))
    print("effect : app erases the boot marker page 0x27C0 and resets into the OEM bootloader (%04x:%04x).\n"
          "         The keyboard will NOT type again, even after a replug, until a flash completes."
          % (BOOT_VID, BOOT_PID))
    if not a.send:
        print("\nDRY-RUN. Nothing sent. Re-run with --send to transmit."); return
    fd = open_node(node)
    try:
        write_report(fd, ENTER_REPORT)
    finally:
        close_node(fd)
    print("sent; waiting for bootloader ...", flush=True)
    if not wait_for(BOOT_VID, BOOT_PID, 15):
        raise SystemExit("bootloader did not appear within 15 s; run 'status'")
    do_status(a)

def do_flash(a):
    ids = [a.expect] if a.expect else [(APP_VID, APP_PID)] + list(QMK_IDS)
    names = " or ".join("%04x:%04x" % i for i in ids)
    img, info = load_image(a.image)
    print_image(info)
    if a.settings:
        img, info = add_settings(img, info, a.settings, ids)
    hit = iface1_node(BOOT_VID, BOOT_PID)
    if hit:
        print("device  : %04x:%04x  node %s (interface 1, %s)" % (BOOT_VID, BOOT_PID, hit[0], usb_port(hit[1])))
    elif a.poll:
        print("device  : bootloader not present yet (mode=%s); with --send the tool waits up to %d s for it"
              % (mode(), POLL_TIMEOUT))
    else:
        print("device  : bootloader NOT present (mode=%s); run 'enter' (stock), or press Fn+Esc or hold Esc at "
              "plug-in (QMK) first" % mode())
    begin = cmd_report(0x03, bytes([0x00, APP_BASE & 0xff, APP_BASE >> 8, 0x00, 0x00,
                                    info["packets"] & 0xff, info["packets"] >> 8]))
    finish = cmd_report(0x04, bytes(5) + info["checksum"].to_bytes(4, "little"))
    print("plan    : 01 hello -> 02 erase 0x2800-0xEFBF (~7 s) -> %s"
          % begin[:10].hex(" "))
    print("          -> %d data packets (%.0f ms apart) -> %s -> 05 reset (only if status OK) -> %s"
          % (info["packets"], a.gap * 1000, finish[:12].hex(" "), names))
    if not a.send:
        print("\nDRY-RUN. Nothing sent. Re-run with --send to flash."); return
    if not hit and a.poll:
        print("waiting : up to %d s for the bootloader %04x:%04x; press Fn+Esc (QMK) ..."
              % (POLL_TIMEOUT, BOOT_VID, BOOT_PID), flush=True)
        hit = wait_for(BOOT_VID, BOOT_PID, POLL_TIMEOUT)
        if hit:
            print("device  : %04x:%04x  node %s (interface 1, %s)" % (BOOT_VID, BOOT_PID, hit[0],
                                                                       usb_port(hit[1])))
    if not hit:
        raise SystemExit("bootloader not present")
    node, dev = hit
    if not wait_access(node, 5):                  # udev applies the rule to a new node after sysfs lists it
        raise SystemExit("no read/write access to %s (Linux: is the udev rule for %04x:%04x installed?)"
                         % (node, BOOT_VID, BOOT_PID))
    fd = open_node(node)
    try:
        try:
            set_feature(fd, cmd_report(0x01)); time.sleep(0.1)
            expect_ok(fd, 0x01, 5, "hello")
            set_feature(fd, cmd_report(0x02)); time.sleep(7.5)
            expect_ok(fd, 0x02, 30, "erase")
            set_feature(fd, begin); time.sleep(0.1)
            expect_ok(fd, 0x03, 5, "begin")
            for i in range(info["packets"]):
                set_feature(fd, img[i * PKT:(i + 1) * PKT])
                time.sleep(a.gap)
                if (i + 1) % 100 == 0 or i + 1 == info["packets"]:
                    print("  data     %d/%d" % (i + 1, info["packets"]), flush=True)
            time.sleep(0.5)
            set_feature(fd, finish); time.sleep(1.0)
            expect_ok(fd, 0x04, 10, "checksum")
        except OSError as e:
            raise SystemExit("ABORT: %s. Board stays in bootloader; safe to retry." % e)
        try:
            set_feature(fd, cmd_report(0x05))
        except OSError as e:
            raise SystemExit("checksum OK (boot marker written), but the reset failed: %s. Replug the board to "
                             "start the new firmware." % e)
    finally:
        close_node(fd)
    print("reset sent; waiting for %s at %s ..." % (names, usb_port(dev)), flush=True)
    got = wait_usb_at(dev, ids, 30)
    if not got:
        raise SystemExit("%s did not appear at %s within 30 s; run 'status'" % (names, usb_port(dev)))
    print("%04x:%04x enumerated" % got)
    do_status(a)

def do_verify(a):
    dump = open(a.dump, "rb").read()
    img, info = load_image(a.image)
    base = 0 if len(dump) == 0x10000 else APP_BASE
    lo = APP_BASE - base
    got = dump[lo:lo + (ERASE_END - APP_BASE)]
    want = img + bytes((ERASE_END - APP_BASE) - len(img))
    if len(got) != len(want):
        raise SystemExit("dump too short: need 0x%04x-0x%04x" % (APP_BASE, ERASE_END - 1))
    bad = [i for i in range(len(want)) if got[i] != want[i]]
    if bad:
        raise SystemExit("MISMATCH: %d bytes differ, first at 0x%04x" % (len(bad), APP_BASE + bad[0]))
    print("MATCH: 0x%04x-0x%04x identical to %s" % (APP_BASE, ERASE_END - 1, a.image))

def raw_node():
    """Return (node, USB device dir, (vid, pid)) of the QMK keyboard's raw HID interface. Exit if there is none or
    several."""
    hits = [(node, usb_dir(devpath), ids) for ids in QMK_IDS for node, i1, devpath in find_nodes(*ids)
            if i1 and report_page(devpath) == RAW_PAGE]
    if len(hits) > 1:
        raise SystemExit("%d QMK keyboards with raw HID found (%s); refusing. Unplug all but the one to use."
                         % (len(hits), "; ".join("%s at %s" % (n, usb_port(d)) for n, d, _ in hits)))
    if not hits:
        raise SystemExit("no QMK keyboard with a raw HID interface found (mode=%s)" % mode())
    return hits[0]

def store_command(fd, req):
    """Send a 32-byte store command; return the 32-byte reply whose bytes 0-3 match (byte 0 0xFF: refused).
    Other input reports are skipped."""
    write_report(fd, b"\x00" + req)              # report ID 0: not sent, the device has no report IDs
    deadline = time.monotonic() + 1.0
    while time.monotonic() < deadline:
        r = read_report(fd, max(0, deadline - time.monotonic()))
        if r is None:
            break
        if len(r) == RAW_LEN + 1:                 # Windows: report ID 0 first
            r = r[1:]
        if len(r) == RAW_LEN and r[0] == 0xff:
            return r
        if len(r) == RAW_LEN and r[0] == req[0] and (req[0] != STORE_READ or r[1:4] == req[1:4]):
            return r
    raise SystemExit("no reply to store command 0x%02x within 1 s (only keymaps with REDRAGON_STORE_COMMANDS "
                     "answer the store commands)" % req[0])

def read_store(fd, size):
    data = bytearray()
    for off in range(0, size, STORE_CHUNK):
        n = min(STORE_CHUNK, size - off)
        r = store_command(fd, bytes([STORE_READ, off & 0xff, off >> 8, n]) + bytes(RAW_LEN - 4))
        if r[0] != STORE_READ:
            raise SystemExit("the keyboard refused to read %d bytes at offset %d" % (n, off))
        data += r[4:4 + n]
    return bytes(data)

def do_backup_settings(a):
    node, dev, (vid, pid) = raw_node()
    print("device : %04x:%04x  node %s (raw HID, %s)" % (vid, pid, node, usb_port(dev)))
    print("plan   : store info (0x%02x), then the EEPROM in %d-byte reads (0x%02x), twice; nothing is written to "
          "the keyboard" % (STORE_INFO, STORE_CHUNK, STORE_READ))
    if not a.send:
        print("\nDRY-RUN. Nothing sent. Re-run with --send to read."); return
    fd = open_node(node)
    try:
        r = store_command(fd, bytes([STORE_INFO]) + bytes(RAW_LEN - 1))
        if r[0] != STORE_INFO:
            raise SystemExit("the firmware does not answer the store commands (only keymaps with "
                             "REDRAGON_STORE_COMMANDS do)")
        fmt, size, addr, layout = r[1], r[2] | r[3] << 8, r[4] | r[5] << 8, r[6] | r[7] << 8
        if fmt != 1 or not size or size % PKT or addr % PKT or addr + 2 * (size + PKT) != ERASE_END:
            raise SystemExit("unexpected store info: %s" % r[:8].hex(" "))
        print("store  : EEPROM %d bytes, store 0x%04x-0x%04x, layout 0x%04x" % (size, addr, ERASE_END - 1, layout))
        first = read_store(fd, size)
        second = read_store(fd, size)
    finally:
        close_node(fd)
    if first != second:
        raise SystemExit("the two reads differ (the EEPROM changed during the backup); nothing written. Retry.")
    with open(a.out, "wb") as f:
        f.write(SETTINGS_HEADER.pack(SETTINGS_MAGIC, SETTINGS_FORMAT, 0, vid, pid, size, addr, layout) + first)
    print("wrote  : %s (%d bytes; EEPROM sha256 %s)" % (a.out, SETTINGS_HEADER.size + size,
                                                        hashlib.sha256(first).hexdigest()))

def store_sum(data):
    """Sum of a slot's data as eeprom_ch555_code_flash.c computes it: rotate left by 1, then add, 16 bits."""
    s = 0
    for b in data:
        s = ((s << 1 | s >> 15) + b) & 0xffff
    return s

def add_settings(img, info, path, ids):
    """Return (image padded to 0xEFBF with the backup in the store's first slot, info) for flash --settings."""
    raw = open(path, "rb").read()
    if len(raw) < SETTINGS_HEADER.size:
        raise SystemExit("%s is not a settings backup (too short)" % path)
    magic, fmt, _, vid, pid, size, addr, layout = SETTINGS_HEADER.unpack_from(raw)
    data = raw[SETTINGS_HEADER.size:]
    if magic != SETTINGS_MAGIC or fmt != SETTINGS_FORMAT:
        raise SystemExit("%s is not a settings backup of format %d" % (path, SETTINGS_FORMAT))
    if (not size or size % PKT or len(data) != size or addr % PKT or addr + 2 * (size + PKT) != ERASE_END):
        raise SystemExit("%s: inconsistent size %d, store address 0x%04x or data length %d"
                         % (path, size, addr, len(data)))
    if (vid, pid) not in ids:
        raise SystemExit("%s is a backup of %04x:%04x; the flash expects %s"
                         % (path, vid, pid, " or ".join("%04x:%04x" % i for i in ids)))
    if info["end"] >= addr:
        raise SystemExit("the image reaches 0x%04x, into the store at 0x%04x" % (info["end"], addr))
    header = bytearray(PKT)
    header[0:6] = b"QE" + (1).to_bytes(2, "little") + store_sum(data).to_bytes(2, "little")
    header[7:10] = layout.to_bytes(2, "little") + bytes([size // PKT])
    header[6] = (0xff - sum(header[:PKT - 1])) & 0xff        # byte 6 is still 0 here, so the sum leaves it out
    header[PKT - 1] = 0xa5
    full = bytearray(img) + bytes(ERASE_END - APP_BASE - len(img))
    full[addr - APP_BASE:addr - APP_BASE + size + PKT] = data + header
    full = bytes(full)
    info = dict(info, packets=MAX_PACKETS, end=ERASE_END - 1, checksum=sum(full))
    print("settings: %s: %04x:%04x, EEPROM %d bytes (sha256 %s), layout 0x%04x -> slot at 0x%04x-0x%04x"
          % (path, vid, pid, size, hashlib.sha256(data).hexdigest()[:16], layout, addr, addr + size + PKT - 1))
    print("          image padded to 0x%04x: %d x 64 B packets, checksum 0x%06x"
          % (ERASE_END - 1, MAX_PACKETS, info["checksum"]))
    return full, info

def usb_id(s):
    """argparse type for --expect: VID:PID in hex."""
    try:
        vid, pid = (int(x, 16) for x in s.split(":"))
        if 0 <= vid <= 0xffff and 0 <= pid <= 0xffff:
            return vid, pid
    except ValueError:
        pass
    raise argparse.ArgumentTypeError("%r is not VID:PID in hex (e.g. 5244:0552)" % s)

def gap_seconds(s):
    """argparse type for --gap: 0 to 1 s."""
    v = float(s)
    if not 0 <= v <= 1:
        raise argparse.ArgumentTypeError("%s is not between 0 and 1 s" % s)
    return v

def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("extract"); p.add_argument("full"); p.add_argument("out"); p.set_defaults(fn=do_extract)
    p = sub.add_parser("check"); p.add_argument("image"); p.set_defaults(fn=do_check)
    p = sub.add_parser("status"); p.set_defaults(fn=do_status)
    p = sub.add_parser("enter"); p.add_argument("--send", action="store_true"); p.set_defaults(fn=do_enter)
    p = sub.add_parser("flash"); p.add_argument("image"); p.add_argument("--send", action="store_true")
    p.add_argument("--poll", action="store_true",
                   help="wait up to %d s for the bootloader to appear (start the command, then press Fn+Esc)"
                        % POLL_TIMEOUT)
    p.add_argument("--gap", type=gap_seconds, default=0.03,
                   help="seconds between data packets, 0 to 1 (vendor tool ~0.031)")
    p.add_argument("--settings", metavar="FILE",
                   help="put a backup-settings file into the image's code-flash EEPROM (pads the image to 0x%04x)"
                        % (ERASE_END - 1))
    p.add_argument("--expect", type=usb_id,
                   help="VID:PID the flashed firmware enumerates as (default: stock %04x:%04x or QMK %s)"
                        % (APP_VID, APP_PID, " or ".join("%04x:%04x" % i for i in QMK_IDS)))
    p.set_defaults(fn=do_flash)
    p = sub.add_parser("verify"); p.add_argument("dump"); p.add_argument("image"); p.set_defaults(fn=do_verify)
    p = sub.add_parser("backup-settings"); p.add_argument("out"); p.add_argument("--send", action="store_true")
    p.set_defaults(fn=do_backup_settings)
    a = ap.parse_args()
    a.fn(a)

if __name__ == "__main__":
    main()
