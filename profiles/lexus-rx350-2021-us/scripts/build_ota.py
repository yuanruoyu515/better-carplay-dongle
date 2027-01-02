#!/usr/bin/env python3
"""
Reproducible AX1800M / 2021 US Lexus RX350 Base Protocol OTA Packer (.tar).
Reads your local stock AX1800M protocol update tar (e.g. ax_202610081657.bin)
or extracted stock rootfs directory (never redistributed in this repository),
verifies factory binary MD5s, bundles librx350_name.so, librx350_menu.so,
launchers, 800x480 assets, and the modern dark-mode Web Admin into a reproducible
USTAR tar that extracts cleanly into /usr/data/lib/ via stock submition.cgi
(zero kernel/rootfs flash modification).

Usage (stock update tar):
  python3 scripts/build_ota.py \
    --stock-tar factory/ax_202610081657.bin \
    --mips-dir build/mips \
    --assets-dir build/assets \
    --web-dir web \
    --out build/RX350_20261008RX4_menu.bin

Usage (extracted stock rootfs directory):
  python3 scripts/build_ota.py --stock-dir /path/to/stock-rootfs ...
"""
import argparse
import hashlib
import os
import shutil
import tarfile
import tempfile
import zlib

FIXED_MTIME = 1760000000
MAX_JFFS2_EST_BYTES = 1850 * 1024  # Safe cap inside 3.4 MiB /usr/data JFFS2 partition

PINNED_STOCK_MD5 = {
    "sdDongle":       "e5bf9f9cc8d2704d41593494e8c20a8a",
    "libSdCommon.so": "19ec14add97c537e63d345e8ad1c0b0b",
}

STOCK_LIBS = [
    "libSdAuto.so",
    "libSdCommon.so",
    "libSdSampleRate.so",
    "libSdUtils.so",
]


def md5_file(path: str) -> str:
    return hashlib.md5(open(path, "rb").read()).hexdigest()


def verify_mips32_elf(path: str):
    hdr = open(path, "rb").read(20)
    assert hdr[:5] == b"\x7fELF\x01" and hdr[5] == 1 and int.from_bytes(hdr[18:20], "little") == 8, (
        f"{path} is NOT an ELF32 little-endian MIPS binary!"
    )


def estimate_jffs2_bytes(file_paths: list[str]) -> int:
    total = 0
    for p in file_paths:
        data = open(p, "rb").read()
        for off in range(0, len(data), 4096):
            chunk = data[off:off + 4096]
            total += min(len(chunk), len(zlib.compress(chunk, 6))) + 68
    return total


def safe_extract_stock_tar(stock_tar: str, dst_dir: str):
    with tarfile.open(stock_tar, "r:*") as tf:
        for m in tf.getmembers():
            norm = os.path.normpath(m.name).lstrip("/")
            if norm.startswith("..") or os.path.isabs(m.name):
                raise ValueError(f"Unsafe tar member path: {m.name}")
            if not m.isfile():
                continue
            base = os.path.basename(norm)
            if base in STOCK_LIBS or base == "sdDongle":
                src = tf.extractfile(m)
                if src is None:
                    continue
                out_path = os.path.join(dst_dir, base)
                with open(out_path, "wb") as f:
                    shutil.copyfileobj(src, f)
                os.chmod(out_path, 0o755)


LAUNCHER_MARKER = b"/usr/data/lib/orig/sdDongle"


def _resolve_in_root(stock_root_real: str, cand: str) -> str | None:
    """Resolve regular files or in-tree symlinks strictly inside stock_root_real."""
    if not os.path.exists(cand):
        return None
    real = os.path.realpath(cand)
    if not os.path.isfile(real):
        return None
    if os.path.commonpath([stock_root_real, real]) != stock_root_real:
        return None
    return real


def _is_custom_launcher(path: str) -> bool:
    data = open(path, "rb").read()
    return LAUNCHER_MARKER in data


def collect_stock_dir(stock_root: str, dst_dir: str):
    """Copy needed stock binaries from an extracted rootfs or flat folder deterministically."""
    if not os.path.isdir(stock_root):
        raise FileNotFoundError(f"--stock-dir is not an existing directory: {stock_root}")
    root_real = os.path.realpath(stock_root)
    wanted = list(STOCK_LIBS) + ["sdDongle"]

    # Prefer orig/sdDongle over modified /usr/data/lib/sdDongle; check coherent library dirs together.
    found: dict[str, str] = {}
    sd_candidates = (
        "usr/bin/sdDongle",
        "bin/sdDongle",
        "usr/data/lib/orig/sdDongle",
        "orig/sdDongle",
        "sdDongle",
    )
    for rel in sd_candidates:
        real = _resolve_in_root(root_real, os.path.join(root_real, rel))
        if real and not _is_custom_launcher(real):
            found["sdDongle"] = real
            break

    # Prefer a single directory containing ALL 4 stock libraries so versions cannot silently mix.
    for lib_dir_rel in ("usr/lib", "usr/xlib", "lib", ""):
        base_dir = os.path.join(root_real, lib_dir_rel) if lib_dir_rel else root_real
        resolved = {lib: _resolve_in_root(root_real, os.path.join(base_dir, lib)) for lib in STOCK_LIBS}
        if all(resolved.values()):
            for lib, real in resolved.items():
                found[lib] = real  # type: ignore[assignment]
            break

    missing = {n for n in wanted if n not in found}
    if missing:
        for dirpath, dirs, files in os.walk(root_real):
            dirs.sort()
            # Visit orig/ before sibling dirs if walking a /usr/data/lib dump
            if "orig" in dirs:
                dirs.remove("orig")
                dirs.insert(0, "orig")
            for base in sorted(files):
                if base not in missing:
                    continue
                real = _resolve_in_root(root_real, os.path.join(dirpath, base))
                if not real:
                    continue
                if base == "sdDongle" and _is_custom_launcher(real):
                    continue
                found[base] = real
                missing.remove(base)
            if not missing:
                break

    lib_dirs = {os.path.dirname(found[lib]) for lib in STOCK_LIBS if lib in found}
    if len(lib_dirs) > 1:
        raise RuntimeError(
            f"Refusing to mix stock libraries from multiple directories: {sorted(lib_dirs)}. "
            "Point --stock-dir at a single clean stock rootfs or flat protocol pack directory."
        )

    for name in wanted:
        if name not in found:
            continue
        src = found[name]
        out_path = os.path.join(dst_dir, name)
        shutil.copy2(src, out_path)
        os.chmod(out_path, 0o755)
        rel_src = os.path.relpath(src, root_real)
        print(f"  stock {name:18s} <- {rel_src} (md5={md5_file(out_path)})")


def main():
    ap = argparse.ArgumentParser(description="Pack AX1800M / RX350 protocol OTA tar")
    src_grp = ap.add_mutually_exclusive_group(required=True)
    src_grp.add_argument("--stock-tar", help="Path to your stock AX1800M protocol .bin (tar archive)")
    src_grp.add_argument("--stock-dir", help="Path to an extracted stock rootfs directory (e.g. containing usr/bin/sdDongle and usr/lib/*.so)")
    ap.add_argument("--mips-dir", default="build/mips", help="Directory containing compiled MIPS binaries")
    ap.add_argument("--assets-dir", default="build/assets", help="Directory containing rx350_assets.bin & rx350_font.bin")
    ap.add_argument("--web-dir", default="web", help="Directory containing index.html, devices.cgi, return_menu.cgi, config.cgi")
    ap.add_argument("--out", default="build/RX350_20261008RX4_menu.bin", help="Output OTA tar path")
    ap.add_argument("--skip-md5", action="store_true", help=argparse.SUPPRESS)
    args = ap.parse_args()

    with tempfile.TemporaryDirectory(prefix="rx350_ota_") as tmp:
        stock_dir = os.path.join(tmp, "stock")
        stage_dir = os.path.join(tmp, "stage")
        os.makedirs(stock_dir, exist_ok=True)
        os.makedirs(os.path.join(stage_dir, "orig"), exist_ok=True)
        os.makedirs(os.path.join(stage_dir, "web"), exist_ok=True)

        if args.stock_tar:
            safe_extract_stock_tar(args.stock_tar, stock_dir)
        else:
            collect_stock_dir(args.stock_dir, stock_dir)

        for name in STOCK_LIBS + ["sdDongle"]:
            p = os.path.join(stock_dir, name)
            assert os.path.exists(p), f"Missing {name} inside {args.stock_tar or args.stock_dir}"
            verify_mips32_elf(p)

        # Hook points are found at run time (common/fw_resolve.h), so another pack is allowed, just not verified here
        known = all(md5_file(os.path.join(stock_dir, n)) == m for n, m in PINNED_STOCK_MD5.items())
        print("Stock pack 202610081657: checked" if known else
              "NOTE: this stock pack is not one the menu was checked on. If it is not recognised, the factory UI runs.")

        # A thin sdDongle also loads libSdCarplay.so and others from the dongle's read-only system: versions must match
        if b"libSdCarplay.so\0" in open(os.path.join(stock_dir, "sdDongle"), "rb").read():
            print("NOTE: this pack only contains part of the protocol software. Use it only on a dongle that came with "
                  "the same version.")

        # 1. Stock protocol libraries + pristine orig/sdDongle
        for lib in STOCK_LIBS:
            shutil.copy2(os.path.join(stock_dir, lib), os.path.join(stage_dir, lib))
            os.chmod(os.path.join(stage_dir, lib), 0o755)
        shutil.copy2(os.path.join(stock_dir, "sdDongle"), os.path.join(stage_dir, "orig", "sdDongle"))
        os.chmod(os.path.join(stage_dir, "orig", "sdDongle"), 0o755)

        # 2. Custom MIPS32r2 libraries & launchers
        for bin_name in ("librx350_name.so", "librx350_menu.so", "sdDongle", "sdsdk"):
            src = os.path.join(args.mips_dir, bin_name)
            assert os.path.exists(src), f"Missing compiled binary: {src}"
            verify_mips32_elf(src)
            dst = os.path.join(stage_dir, bin_name)
            shutil.copy2(src, dst)
            os.chmod(dst, 0o755)

        # 3. On-device 800x480 assets & font atlas
        for asset in ("rx350_assets.bin", "rx350_font.bin"):
            src = os.path.join(args.assets_dir, asset)
            assert os.path.exists(src), f"Missing asset file: {src}"
            dst = os.path.join(stage_dir, asset)
            shutil.copy2(src, dst)
            os.chmod(dst, 0o644)

        # 4. Minimalist Dark Mode Web Admin
        for web_file, mode in (("index.html", 0o644), ("devices.cgi", 0o755), ("return_menu.cgi", 0o755), ("config.cgi", 0o755)):
            src = os.path.join(args.web_dir, web_file)
            assert os.path.exists(src), f"Missing web file: {src}"
            dst = os.path.join(stage_dir, "web", web_file)
            shutil.copy2(src, dst)
            os.chmod(dst, mode)

        order = [
            "orig",
            "web",
            "libSdAuto.so",
            "libSdCommon.so",
            "libSdSampleRate.so",
            "libSdUtils.so",
            "librx350_name.so",
            "librx350_menu.so",
            "rx350_assets.bin",
            "rx350_font.bin",
            "orig/sdDongle",
            "sdDongle",
            "sdsdk",
            "web/index.html",
            "web/devices.cgi",
            "web/return_menu.cgi",
            "web/config.cgi",
        ]

        staged_files = [os.path.join(stage_dir, rel) for rel in order if os.path.isfile(os.path.join(stage_dir, rel))]
        jffs2_est = estimate_jffs2_bytes(staged_files)
        print(f"Estimated JFFS2 footprint (4KiB zlib): {jffs2_est / 1024:.1f} KiB (cap {MAX_JFFS2_EST_BYTES // 1024} KiB)")
        assert jffs2_est <= MAX_JFFS2_EST_BYTES, f"JFFS2 footprint {jffs2_est} exceeds cap {MAX_JFFS2_EST_BYTES}"

        os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
        with tarfile.open(args.out, "w", format=tarfile.USTAR_FORMAT) as tf:
            for rel in order:
                full = os.path.join(stage_dir, rel)
                ti = tf.gettarinfo(full, arcname=rel)
                ti.uid = 0
                ti.gid = 0
                ti.uname = "root"
                ti.gname = "root"
                ti.mtime = FIXED_MTIME
                if ti.isdir():
                    ti.mode = 0o755
                    tf.addfile(ti)
                else:
                    ti.mode = 0o644 if rel.endswith((".bin", ".html")) else 0o755
                    with open(full, "rb") as f:
                        tf.addfile(ti, f)

        size = os.path.getsize(args.out)
        digest = md5_file(args.out)
        print(f"Built {args.out}: {size} bytes ({size / (1024 * 1024):.2f} MiB), MD5={digest}")


if __name__ == "__main__":
    main()
