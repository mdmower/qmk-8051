#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Install the SDCC release used to build MCS-51 keyboards in this tree (Linux x86-64).

  python3 -I util/mcs51_sdcc_install.py [--prefix DIR]     (DIR default: ~/.local)

This script fetches release SDCC_VER from github.com/mdmower/sdcc, checks it against SDCC_SHA256, and unpacks it into
DIR/sdcc-<version>. If that directory already contains the release, it skips the download.

Once the files are in place, it checks your PATH. If this release's sdcc is not first on PATH, it prints a line you can
add to your shell startup file. It also lets you know if clang, llvm-nm, or objcopy is missing.

Requires only the Python standard library.
"""
import argparse, hashlib, os, platform, shutil, subprocess, sys, tarfile, tempfile, urllib.request

# Keep SDCC_VER and SDCC_SHA256 in sync with util/mcs51_build.Dockerfile.
SDCC_VER = "4.6.5-r17322-96-g45cbaa261"
SDCC_SHA256 = "21ea69c017a3faa196e7b20a46575c2cd9e9825a39c122dbb861fde4f21a91dc"
SDCC_URL = "https://github.com/mdmower/sdcc/releases/download/%s/sdcc-%s-linux-amd64.tar.bz2" % (SDCC_VER, SDCC_VER)

def download(url, out):
    """Download url into out and return the SHA-256 hex digest."""
    h = hashlib.sha256()
    with urllib.request.urlopen(url, timeout=60) as r:
        total = int(r.headers.get("Content-Length") or 0)
        print("Downloading %s%s" % (url, " (%.1f MB)" % (total / 1e6) if total else ""), flush=True)
        done = 0
        while True:
            chunk = r.read(1 << 16)
            if not chunk:
                break
            h.update(chunk)
            out.write(chunk)
            done += len(chunk)
            if total and sys.stdout.isatty():
                print("\r%3d%%" % (done * 100 // total), end="", flush=True)
    if total and sys.stdout.isatty():
        print()
    return h.hexdigest()

def extract(archive, top, prefix):
    """Extract archive into prefix/top, verifying all members stay under top/."""
    with tarfile.open(fileobj=archive, mode="r:bz2") as t:
        members = t.getmembers()
        for m in members:
            parts = m.name.split("/")
            if parts[0] != top or ".." in parts or not (m.isfile() or m.isdir()):
                raise SystemExit("unexpected member in the archive: %s" % m.name)
        # Extract to a sibling temp dir and rename into place so an interrupted run never leaves a partial install.
        tmp = tempfile.mkdtemp(prefix=".sdcc-", dir=prefix)
        try:
            if hasattr(tarfile, "data_filter"):
                t.extractall(tmp, members, filter="data")
            else:
                t.extractall(tmp, members)
            os.rename(os.path.join(tmp, top), os.path.join(prefix, top))
        finally:
            shutil.rmtree(tmp, ignore_errors=True)

def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--prefix", default=os.path.join(os.path.expanduser("~"), ".local"),
                    help="directory to install sdcc-<version> in (default: ~/.local)")
    a = ap.parse_args()
    if not sys.platform.startswith("linux") or platform.machine() not in ("x86_64", "amd64"):
        raise SystemExit("This script installs the Linux x86-64 release of SDCC and runs only on Linux x86-64. "
                         "On Windows, run it in WSL, or build with util/mcs51_build.py (Docker).")
    top = "sdcc-" + SDCC_VER
    prefix = os.path.abspath(os.path.expanduser(a.prefix))
    dest = os.path.join(prefix, top)
    sdcc = os.path.join(dest, "bin", "sdcc")

    if os.path.isfile(sdcc):
        print("SDCC %s is already installed in %s" % (SDCC_VER, dest))
    elif os.path.exists(dest):
        raise SystemExit("%s exists but does not contain bin/sdcc; remove it and run this script again" % dest)
    else:
        os.makedirs(prefix, exist_ok=True)
        with tempfile.TemporaryFile() as f:
            got = download(SDCC_URL, f)
            if got != SDCC_SHA256:
                raise SystemExit("SHA-256 mismatch for %s: expected %s, got %s" % (SDCC_URL, SDCC_SHA256, got))
            f.seek(0)
            extract(f, top, prefix)
        print("Installed SDCC %s in %s" % (SDCC_VER, dest))

    # Match the check in platforms/mcs51/platform.mk: fork releases include "/mdmower-" in --version output.
    r = subprocess.run([sdcc, "--version"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if r.returncode or "/mdmower-" not in r.stdout:
        raise SystemExit("%s --version did not report a release of github.com/mdmower/sdcc:\n%s" % (sdcc, r.stdout))
    print(r.stdout.splitlines()[0])

    found = shutil.which("sdcc")
    if not found or os.path.realpath(found) != os.path.realpath(sdcc):
        home = os.path.expanduser("~")
        bindir = os.path.join(dest, "bin")
        if bindir.startswith(home + os.sep):
            bindir = "$HOME" + bindir[len(home):]
        if found:
            print("sdcc on PATH is %s, not this release." % found)
        print("Add this line to your shell's startup file (for example ~/.bashrc), then open a new shell:\n\n"
              "    export PATH=\"%s:$PATH\"\n" % bindir)

    missing = [tool for tool in ("clang", "llvm-nm", "objcopy") if not shutil.which(tool)]
    if missing:
        print("Missing from PATH: %s (Debian and Ubuntu: sudo apt install binutils clang llvm)" % ", ".join(missing))

if __name__ == "__main__":
    main()
