#!/usr/bin/env python3
"""
Reproducible Boyi AX1800 / Ingenic X1600 OTA Firmware Packer.
Unpacks or reads your local stock factory firmware (never distributed in this repo),
injects libmazda_menu.so, libmazda_name.so, on-device assets, and the modern dark-mode
Web Admin, then produces a CRC-verified A/B OTA image.

Usage:
  python3 scripts/build_ota.py \
    --factory-ota factory/BY_202603131337_factory_original.bin \
    --rootfs factory/rootfs \
    --ximage factory/xImage \
    --version 202603131337MZ20 \
    --ssid Mazda-wireless \
    --out build/BY_202603131337MZ20_menu.bin
"""
import argparse
import hashlib
import os
import re
import shutil
import subprocess

BS_SIZE = 131072
MAX_ROOTFS_BYTES = 16 * 1024 * 1024  # mtd2 / mtd4 = 16 MiB on Boyi AX1800


def _build_cksum_table():
    tbl = []
    for i in range(256):
        c = i << 24
        for _ in range(8):
            c = (((c << 1) ^ 0x04C11DB7) & 0xFFFFFFFF) if (c & 0x80000000) else ((c << 1) & 0xFFFFFFFF)
        tbl.append(c)
    return tbl


CKSUM_TBL = _build_cksum_table()


def posix_cksum(data: bytes) -> int:
    crc = 0
    tbl = CKSUM_TBL
    for b in data:
        crc = ((crc << 8) & 0xFFFFFFFF) ^ tbl[((crc >> 24) ^ b) & 0xFF]
    n = len(data)
    while n > 0:
        b = n & 0xFF
        crc = ((crc << 8) & 0xFFFFFFFF) ^ tbl[((crc >> 24) ^ b) & 0xFF]
        n >>= 8
    return (~crc) & 0xFFFFFFFF


def compute_ota_img_crc(data: bytes) -> int:
    acc = 0
    for off in range(0, len(data), BS_SIZE):
        acc ^= posix_cksum(data[off : off + BS_SIZE])
    return acc


def parse_ota_header(ota_bytes: bytes) -> dict:
    hdr_end = ota_bytes.find(b"\x00", 0, 4096)
    hdr_text = ota_bytes[: hdr_end if hdr_end > 0 else 4096].decode("ascii", errors="replace")
    sections = {}
    cur = None
    for line in hdr_text.splitlines():
        line = line.strip()
        if line.startswith("img_type="):
            cur = line.split("=", 1)[1].strip()
            sections[cur] = {}
        elif "=" in line and cur:
            k, v = line.split("=", 1)
            sections[cur][k.strip()] = v.strip()
    return sections


def main():
    ap = argparse.ArgumentParser(description="Build Better CarPlay Dongle (Boyi AX1800) OTA image")
    ap.add_argument("--factory-ota", required=True, help="Path to your stock factory OTA .bin (used for CRC self-test)")
    ap.add_argument("--rootfs", required=True, help="Path to unpacked stock rootfs directory")
    ap.add_argument("--ximage", required=True, help="Path to stock xImage kernel extracted from factory OTA")
    ap.add_argument("--libs-dir", default="build/mips", help="Directory containing compiled libmazda_menu.so & libmazda_name.so")
    ap.add_argument("--assets-dir", default="build/v4_assets", help="Directory containing mazda_assets_v4.bin & mazda_font_v4.bin")
    ap.add_argument("--web-dir", default="web", help="Directory containing index.html, return_menu.cgi, devices.cgi")
    ap.add_argument("--version", default="202603131337MZ20", help="Custom firmware version tag")
    ap.add_argument("--factory-version", default="202603131337C", help="Stock version string in S30custom_config & config.ini")
    ap.add_argument("--ssid", default="Mazda-wireless", help="Custom Bluetooth & Wi-Fi hotspot name")
    ap.add_argument("--out", default="build/BY_202603131337MZ20_menu.bin", help="Output OTA .bin path")
    args = ap.parse_args()

    # 0. Self-test OTA CRC algorithm against your pristine factory backup
    orig_data = open(args.factory_ota, "rb").read()
    sections = parse_ota_header(orig_data)
    orig_ksize = int(sections["kernel"]["img_size"])
    orig_kcrc = int(sections["kernel"]["img_crc"])
    orig_rcrc = int(sections["rootfs"]["img_crc"])
    orig_payload = orig_data[BS_SIZE:]
    orig_kernel = orig_payload[:orig_ksize]
    orig_rootfs = orig_payload[orig_ksize:]
    assert compute_ota_img_crc(orig_kernel) == orig_kcrc, "Kernel CRC self-test failed!"
    assert compute_ota_img_crc(orig_rootfs) == orig_rcrc, "Rootfs CRC self-test failed!"
    assert open(args.ximage, "rb").read() == orig_kernel, "xImage mismatch with factory original!"
    print(f"OTA CRC self-test PASSED bit-exact for BOTH kernel ({orig_kcrc}) and rootfs ({orig_rcrc})!")

    # 1. Fresh staging copy of pristine factory rootfs
    stage_dir = "build/stage"
    stage_root = os.path.join(stage_dir, "rootfs")
    squash_out = os.path.join(stage_dir, "rootfs.squashfs")
    if os.path.exists(stage_dir):
        shutil.rmtree(stage_dir)
    os.makedirs(stage_dir, exist_ok=True)
    subprocess.run(["cp", "-a", args.rootfs, stage_root], check=True)

    # 2. Restore critical permissions stripped by non-root unsquashfs
    os.chmod(os.path.join(stage_root, "bin/busybox"), 0o4755)
    os.chmod(os.path.join(stage_root, "tmp"), 0o1777)

    # 3. Create /data -> /usr/data compatibility symlink if absent
    data_link = os.path.join(stage_root, "data")
    if not os.path.lexists(data_link):
        os.symlink("/usr/data", data_link)

    # 4. Install MIPS32r2 shared libraries (verify ELF32 little-endian MIPS e_machine==8)
    for so_name in ("libmazda_name.so", "libmazda_menu.so"):
        src = os.path.join(args.libs_dir, so_name)
        hdr = open(src, "rb").read(20)
        assert hdr[:5] == b"\x7fELF\x01" and hdr[5] == 1 and int.from_bytes(hdr[18:20], "little") == 8, (
            f"{so_name} is not ELF32 MIPS LE!"
        )
        dst = os.path.join(stage_root, "usr/lib", so_name)
        shutil.copy2(src, dst)
        os.chmod(dst, 0o755)

    # 5. Install on-device RGBA assets & glyph atlas
    for fname in ("mazda_assets_v4.bin", "mazda_font_v4.bin"):
        src = os.path.join(args.assets_dir, fname)
        dst = os.path.join(stage_root, "etc", fname)
        shutil.copy2(src, dst)
        os.chmod(dst, 0o644)

    # 6. Install redesigned Dark Mode Web Admin & POST-guarded CGIs
    shutil.copy2(os.path.join(args.web_dir, "index.html"), os.path.join(stage_root, "etc/shttpd/index.html"))
    os.chmod(os.path.join(stage_root, "etc/shttpd/index.html"), 0o644)
    for cgi in ("return_menu.cgi", "devices.cgi", "config.cgi"):
        src = os.path.join(args.web_dir, cgi)
        dst = os.path.join(stage_root, "etc/shttpd/cgi-bin", cgi)
        shutil.copy2(src, dst)
        os.chmod(dst, 0o755)

    # 7. Patch S22property_service: clear stale persist.suding.connect.type on boot
    s22_path = os.path.join(stage_root, "etc/init.d/S22property_service")
    s22 = open(s22_path, "r").read().replace("\r\n", "\n")
    assert "property_service &" in s22, "S22 property_service & not found!"
    s22 = s22.replace("property_service &", "rm -f /usr/data/property/persist.suding.connect.type\n\t\tproperty_service &", 1)
    open(s22_path, "w", newline="\n").write(s22)
    os.chmod(s22_path, 0o755)

    # 8. Patch S30custom_config: unlock dual cp_aa + one-shot targeted AA boot flag
    s30_path = os.path.join(stage_root, "etc/init.d/S30custom_config")
    s30 = open(s30_path, "r").read().replace("\r\n", "\n")
    old_s30_ver = f'setprop sys.system.version "{args.factory_version}"\n\t\tlink_type=`getprop persist.sys.link.type`'
    assert s30.count(old_s30_ver) == 1, f"S30 version/link_type block mismatch (expected {args.factory_version})!"
    s30 = s30.replace(
        old_s30_ver,
        f'setprop sys.system.version "{args.version}"\n'
        '\t\tsetprop persist.suding.wireless.carplay.force.display 1\n'
        '\t\tsetprop persist.sys.cp.showui 1\n'
        '\t\tsetprop persist.sys.bt.connect.timeout.ms 20000',
        1,
    )
    assert "box_type=cp\n" in s30, "S30 box_type=cp not found!"
    s30 = s30.replace("box_type=cp\n", "box_type=cp_aa\n", 1)
    old_cpaa = (
        'if [ $box_type == "cp_aa" ];then\n'
        '\t\t\techo "cp_aa"\n'
        '\t\t\tif [ "$show_ui" = "" ];then\n'
        '\t\t\t\tsetprop persist.sys.cp.showui 1\n'
        '\t\t\tfi\n'
        '\t\t\tif [ "$link_type" = "" ];then\n'
        '\t\t\t\tsetprop persist.sys.link.type 0\n'
        '\t\t\tfi'
    )
    new_cpaa = (
        'if [ $box_type == "cp_aa" ];then\n'
        '\t\t\techo "cp_aa"\n'
        '\t\t\tOP_MODE="menu"\n'
        '\t\t\tif [ -f /usr/data/dongle_config.txt ];then\n'
        '\t\t\t\tOP_MODE=`sed -n "s/^mode=\\([a-z_]*\\)$/\\1/p" /usr/data/dongle_config.txt | head -n 1`\n'
        '\t\t\tfi\n'
        '\t\t\tif [ "$OP_MODE" = "aa_only" ];then\n'
        '\t\t\t\trm -f /usr/data/.next_boot_aa /tmp/.mazda_target_mac /tmp/.mazda_bt_idle\n'
        '\t\t\t\tsync\n'
        '\t\t\t\tsetprop persist.sys.link.type 1\n'
        '\t\t\t\tsetprop persist.suding.connect.type auto\n'
        '\t\t\telif [ -f /usr/data/.next_boot_aa ];then\n'
        '\t\t\t\tTARGET_MAC=`cat /usr/data/.next_boot_aa | tr -cd "0-9A-Fa-f"`\n'
        '\t\t\t\trm -f /usr/data/.next_boot_aa\n'
        '\t\t\t\tsync\n'
        '\t\t\t\tmkdir -p /usr/data/log 2>/dev/null\n'
        '\t\t\t\techo "[boot] S30 consumed .next_boot_aa=[$TARGET_MAC]" >> /usr/data/log/aa_wd_history.log 2>/dev/null\n'
        '\t\t\t\tif [ "${#TARGET_MAC}" = "12" ];then\n'
        '\t\t\t\t\techo "$TARGET_MAC" > /tmp/.mazda_target_mac\n'
        '\t\t\t\telse\n'
        '\t\t\t\t\trm -f /tmp/.mazda_target_mac\n'
        '\t\t\t\tfi\n'
        '\t\t\t\trm -f /tmp/.mazda_bt_idle\n'
        '\t\t\t\tsetprop persist.sys.link.type 1\n'
        '\t\t\t\tsetprop persist.suding.connect.type auto\n'
        '\t\t\telse\n'
        '\t\t\t\trm -f /tmp/.mazda_target_mac\n'
        '\t\t\t\ttouch /tmp/.mazda_bt_idle\n'
        '\t\t\t\tsetprop persist.sys.link.type 0\n'
        '\t\t\tfi'
    )
    assert old_cpaa in s30, "S30 cp_aa block not found!"
    s30 = s30.replace(old_cpaa, new_cpaa, 1)
    open(s30_path, "w", newline="\n").write(s30)
    os.chmod(s30_path, 0o755)

    # 9. Patch S31load_bt_modules: custom BT/Wi-Fi SSID + preload libmazda_name.so on sdsdk
    s31_path = os.path.join(stage_root, "etc/init.d/S31load_bt_modules")
    s31 = open(s31_path, "r").read().replace("\r\n", "\n")
    assert s31.count("\tstart)\n") == 1, "S31 start) mismatch!"
    s31 = s31.replace(
        "\tstart)\n",
        "\tstart)\n"
        f'\t\tsetprop persist.bt.vendor.name "{args.ssid}"\n'
        f'\t\tsetprop persist.product.name "{args.ssid}"\n'
        "\t\tif [ ! -f /usr/data/.renamed_mazda_wireless_v1 ];then\n"
        "\t\t\trm -f /usr/data/sd/sd.db\n"
        "\t\t\ttouch /usr/data/.renamed_mazda_wireless_v1\n"
        "\t\t\tsync\n"
        "\t\tfi\n",
        1,
    )
    assert s31.count("/usr/bin/sdsdk") >= 1, "S31 /usr/bin/sdsdk not found!"
    s31 = s31.replace("/usr/bin/sdsdk", "LD_PRELOAD=/usr/lib/libmazda_name.so /usr/bin/sdsdk")
    open(s31_path, "w", newline="\n").write(s31)
    os.chmod(s31_path, 0o755)

    # 10. Patch S32carplay_init: preload libmazda_menu.so on ALL sdDongle launch branches
    s32_path = os.path.join(stage_root, "etc/init.d/S32carplay_init")
    s32 = open(s32_path, "r").read().replace("\r\n", "\n")
    assert s32.count("\t\t\t/usr/data/bin/sdDongle&") == 1, "S32 /usr/data/bin/sdDongle& mismatch!"
    assert s32.count("\t\t\tsdDongle &") == 1, "S32 sdDongle & mismatch!"
    assert s32.count("\t\tsdDongle &>") == 1, "S32 sdDongle &> mismatch!"
    s32 = s32.replace("\t\t\t/usr/data/bin/sdDongle&", "\t\t\tLD_PRELOAD=/usr/lib/libmazda_menu.so /usr/data/bin/sdDongle&", 1)
    s32 = s32.replace("\t\t\tsdDongle &", "\t\t\tLD_PRELOAD=/usr/lib/libmazda_menu.so sdDongle &", 1)
    s32 = s32.replace("\t\tsdDongle &>", "\t\tLD_PRELOAD=/usr/lib/libmazda_menu.so sdDongle &>", 1)
    open(s32_path, "w", newline="\n").write(s32)
    os.chmod(s32_path, 0o755)

    # 11. Update /etc/config.ini version label
    cfg_path = os.path.join(stage_root, "etc/config.ini")
    cfg = open(cfg_path, "r").read()
    assert args.factory_version in cfg, f"config.ini version {args.factory_version} not found!"
    cfg = cfg.replace(args.factory_version, args.version)
    open(cfg_path, "w", newline="\n").write(cfg)

    # 12. Build LZO SquashFS (exact factory flags)
    subprocess.run([
        "mksquashfs", stage_root, squash_out,
        "-comp", "lzo", "-b", "131072",
        "-all-root", "-no-xattrs", "-noappend"
    ], check=True)

    rootfs_bytes = open(squash_out, "rb").read()
    assert len(rootfs_bytes) <= MAX_ROOTFS_BYTES, f"Rootfs too big: {len(rootfs_bytes)} > {MAX_ROOTFS_BYTES}"
    print(f"SquashFS size: {len(rootfs_bytes):,} bytes ({len(rootfs_bytes)/1048576:.2f} MiB / 16.00 MiB max)")

    # 13. Build Boyi AX1800 OTA header (128 KiB padded)
    payload = orig_kernel + rootfs_bytes
    header_text = (
        "ota_version=0\n"
        "\n"
        "img_type=kernel\n"
        "img_name=xImage\n"
        f"img_size={len(orig_kernel)}\n"
        f"img_md5={hashlib.md5(orig_kernel).hexdigest()}\n"
        f"img_crc={compute_ota_img_crc(orig_kernel)}\n"
        "\n"
        "img_type=rootfs\n"
        "img_name=rootfs.squashfs\n"
        f"img_size={len(rootfs_bytes)}\n"
        f"img_md5={hashlib.md5(rootfs_bytes).hexdigest()}\n"
        f"img_crc={compute_ota_img_crc(rootfs_bytes)}\n"
        "\n"
        "check_img=1\n"
        "\n"
        f"bs_size={BS_SIZE}\n"
        f"ota_img_packet_md5={hashlib.md5(payload).hexdigest()}\n"
        "\n"
    ).encode("ascii")
    assert len(header_text) < BS_SIZE
    header_block = header_text + b"\x00" * (BS_SIZE - len(header_text))

    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    full_ota = header_block + payload
    with open(args.out, "wb") as f:
        f.write(full_ota)

    print("=== Generated OTA Header ===")
    print(header_text.decode("ascii").strip())
    print(
        f"Wrote {args.out}: {len(full_ota):,} bytes, "
        f"MD5={hashlib.md5(full_ota).hexdigest()}, "
        f"SHA256={hashlib.sha256(full_ota).hexdigest()}"
    )


if __name__ == "__main__":
    main()
