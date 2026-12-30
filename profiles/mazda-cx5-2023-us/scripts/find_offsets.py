#!/usr/bin/env python3
"""
Porting helper: inspect an unpacked Boyi AX1800 / Ingenic X1600 rootfs to verify
whether the binary addresses in src/mazda_menu.c and src/mazda_name.c match your
dongle's firmware version, and locate symbols if you are porting to a different build.

Usage:
  python3 scripts/find_offsets.py /path/to/unpacked/rootfs
"""
import os
import re
import shutil
import subprocess
import sys


def find_objdump():
    for cand in (
        "/opt/homebrew/opt/llvm@22/bin/llvm-objdump",
        "/opt/homebrew/opt/llvm/bin/llvm-objdump",
        shutil.which("llvm-objdump"),
        shutil.which("mipsel-linux-gnu-objdump"),
        shutil.which("objdump"),
    ):
        if cand and os.path.exists(cand):
            return cand
    return None


def find_nm():
    for cand in (
        "/opt/homebrew/opt/llvm@22/bin/llvm-nm",
        "/opt/homebrew/opt/llvm/bin/llvm-nm",
        shutil.which("llvm-nm"),
        shutil.which("nm"),
    ):
        if cand and os.path.exists(cand):
            return cand
    return None


def main():
    if len(sys.argv) < 2:
        print(f"Usage: {sys.argv[0]} <unpacked_rootfs_dir>")
        sys.exit(1)

    rootfs = sys.argv[1]
    sd_dongle = os.path.join(rootfs, "usr/bin/sdDongle")
    sdsdk = os.path.join(rootfs, "usr/bin/sdsdk")
    libsdvenc = os.path.join(rootfs, "usr/lib/libsdvenc.so")
    libsdcommon = os.path.join(rootfs, "usr/lib/libSdCommon.so")
    cfg = os.path.join(rootfs, "etc/config.ini")

    for p in (sd_dongle, sdsdk, libsdvenc, libsdcommon):
        if not os.path.exists(p):
            print(f"[MISSING] {p} — this rootfs may not be a Boyi AX1800 / Suding image.")
            sys.exit(1)

    print("=== Firmware Info (/etc/config.ini) ===")
    if os.path.exists(cfg):
        print(open(cfg, "r", errors="replace").read().strip())

    # Check ELF arch
    hdr = open(sd_dongle, "rb").read(20)
    is_mips_le = (hdr[:5] == b"\x7fELF\x01" and hdr[5] == 1 and int.from_bytes(hdr[18:20], "little") == 8)
    print(f"\nArchitecture: {'ELF32 MIPS Little-Endian (COMPATIBLE)' if is_mips_le else 'UNEXPECTED ARCH'}")

    nm = find_nm()
    objdump = find_objdump()
    if not nm or not objdump:
        print("\nInstall LLVM (`brew install llvm`) for automatic symbol & instruction inspection.")
        sys.exit(0)

    print("\n=== sdDongle Key Symbols ===")
    out = subprocess.check_output([nm, "-D", sd_dongle], text=True, errors="replace")
    for sym in ("cmdHidMsgProcExt", "getScreenModeFromInitMode", "CFDictionaryGetData"):
        hits = [l for l in out.splitlines() if sym in l]
        for h in hits[:3]:
            print(" ", h)

    print("\n=== libsdvenc.so Profile Patch Check ===")
    out = subprocess.check_output([nm, "-D", libsdvenc], text=True, errors="replace")
    for sym in ("h264_soft_new_video_encoder_handle", "x264_encoder_encode"):
        for l in out.splitlines():
            if sym in l:
                print(" ", l)
    data = open(libsdvenc, "rb").read()
    has_baseline = b"baseline\x00" in data
    has_high = b"high\x00" in data
    print(f"  contains 'baseline' string: {has_baseline}, 'high' string: {has_high}")

    print("\n=== libSdCommon.so BtServicePrivate::msgProc ===")
    out = subprocess.check_output([nm, "-D", libsdcommon], text=True, errors="replace")
    for l in out.splitlines():
        if "BtServicePrivate7msgProc" in l or "send_command" in l:
            print(" ", l)

    print("\n=== sdsdk CoD (0x240408 -> 0x240420) & Targeted Connect Hints ===")
    sdata = open(sdsdk, "rb").read()
    print(f"  AT#CC present: {b'AT#CC' in sdata}, DECAFADE present: {b'00000000DECAFADE' in sdata}")
    print("\nNext step: compare the addresses above with src/mazda_menu.c and src/mazda_name.c,")
    print("and verify the 4-instruction prologues via `llvm-objdump -d --start-address=<addr>`.")


if __name__ == "__main__":
    main()
