#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
"""The whole 1 MiB of the FM-1's flash, saved. Nothing is written.

felucca-bsp's fm1_rescue takes a backup before it does anything else, but it will not
start without M-VAVE's own V15 package: it checks that file's hash and size before it
ever opens the device, and V16 cannot stand in (rescue/PROVENANCE.md says why; so does
fm1_rescue_check.py). That file is in the kit now - rescue/FM-1-V15.fwsc, whose sha256
is the one fm1_rescue.py pins - so its check-and-backup run is available too. What it
still will not do is read a newer flash part. The backup needs no package at all, so
this is that part on its own: inquiry, the flash loader, the chip check, one read, one
file.

It is the precaution the community gives before a first flash, and it is also the only
way to get a copy of what this unit is running now.

  python3 -m venv ~/fm1-rescue && ~/fm1-rescue/bin/pip install pyusb libusb-package
  sudo ~/fm1-rescue/bin/python tools/fm1_dump.py --loader rescue/wl82loader.bin

THE TWO FLASH PARTS. Every FM-1 up to about autumn 2026 has a 1 MiB Puya P25Q80,
JEDEC 85 60 14. Units made since then have a UCUN UC25HQ80, JEDEC B3 60 14 - the same
size, the same plain SPI NOR commands, a different maker's byte. felucca-bsp's
fm1_rescue.py takes only 85 60 14 and stops on anything else, BEFORE it reads the
flash, so on a newer unit it reports the id and then leaves you with no backup. That
is the one thing this tool exists to avoid: it takes either part, says which it found,
and reads. Reading is the same 0x03 on both. Anything else it refuses, because an
unknown part may not be 1 MiB and this reads a fixed megabyte.

GETTING INTO UPDATE MODE. The chip's own UBOOT1.00 (USB 4C4A:8057, "WL82"), not the
firmware's. On fm1-base and its family - which is what AMB-1 is - REC held at power-on
gets there (base/device/main_fm1.c), and so does the SysEx soft key F0 22 24 35 7D F7
sent to the running firmware over USB-MIDI. OCT- and OCT+ at power-on is the panel
CALIBRATION on this family, not update mode; it is SLOOP's gesture, and earlier notes
here had it wrong.

sudo is because macOS claims the device as a disk and has to give it up. There is no
--write, and there is no code in this file that writes to flash.
"""
import argparse
import importlib.util
import os
import sys
import time

#  The two 1 MiB parts an FM-1 is built with. Both are plain SPI NOR and read the same
#  way; only the maker's byte differs.
PARTS = {0x856014: "Puya P25Q80 (units up to about autumn 2026)",
         0xB36014: "UCUN UC25HQ80 (the newer units)"}

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(os.path.dirname(HERE), "base", "bsp", "tools", "fm1_rescue.py")

spec = importlib.util.spec_from_file_location("fm1_rescue", TOOL)
r = importlib.util.module_from_spec(spec)
spec.loader.exec_module(r)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", help="where to write it (default: rescue/fm1-dump-DATE.bin)")
    ap.add_argument("--loader", help="a local wl82loader.bin instead of downloading it")
    ap.add_argument("--wait", type=float, default=300, help="seconds to wait for the FM-1")
    args = ap.parse_args()
    try:
        loader = r.get_loader(args.loader)
        if os.geteuid() != 0:
            raise r.Fail("run it with sudo: macOS has to give the device up")
        try:
            import usb.core
            import usb.util
        except ImportError:
            raise r.Fail("pyusb is missing: ~/fm1-rescue/bin/pip install pyusb libusb-package")
        out = args.out or os.path.join(os.path.dirname(HERE), "rescue",
                                       time.strftime("fm1-dump-%Y%m%d-%H%M%S.bin"))
        bot = r.open_device(usb, args.wait)
        dev = r.Uboot(bot)
        vendor, product = dev.inquiry()
        print(f"  device: {vendor} {product}")
        if vendor != "WL82":
            raise r.Fail(f"not a WL82 UBOOT ({vendor!r})")
        dev.start_loader(loader)
        key, typ, fid = dev.chip()
        print(f"  chip key {key:04X}, flash type {typ}, id {fid:06X}  {PARTS.get(fid, '(unknown part)')}")
        if key != 0x980F or typ != 3:
            raise r.Fail(f"not the FM-1's chip (expected key 980F, type 3); nothing read")
        if fid not in PARTS:
            raise r.Fail(f"flash id {fid:06X} is neither of the two FM-1 parts "
                         f"({', '.join(f'{k:06X} {v}' for k, v in PARTS.items())}); "
                         f"nothing read. Send this line before going further.")
        print("  reading the whole flash ...")
        t0 = time.time()
        data = dev.read(0, r.FLASH_SIZE)
        with open(out, "wb") as f:
            f.write(data)
        print(f"  saved {len(data)} bytes to {out} ({time.time() - t0:.1f} s)")
        print("  nothing was written.")
        return 0
    except r.Fail as e:
        print(f"fm1_dump: {e}")
        return 1


if __name__ == "__main__":
    sys.exit(main())
