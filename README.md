<div align="center">

<img src="docs/images/banner-better-carplay-dongle.png" alt="Better CarPlay Dongle — Open-Source Dual-Protocol CarPlay & Android Auto Custom Firmware" width="100%" />

# Better CarPlay Dongle

**Turn an off-the-shelf Boyi AX1800 / Ingenic X1600 single-protocol wireless CarPlay adapter into a fast, dual-protocol Wireless CarPlay + Android Auto bridge with a native Apple-style OLED device selector and dark-mode Web Console.**

<p>
  <strong>English</strong> &nbsp;|&nbsp; <a href="README.zh-CN.md">简体中文</a>
</p>

[![Real Car Verified](https://img.shields.io/badge/Real%20Car%20Tested-2023%20Mazda%20CX--5%20%E2%9C%93-30D158?style=flat-square&logo=mazda&logoColor=white)](#real-car-verification-2023-mazda-cx-5)
[![Dual Protocol](https://img.shields.io/badge/Protocols-Wireless%20CarPlay%20%2B%20Android%20Auto-0A84FF?style=flat-square)](#key-features)
[![Platform](https://img.shields.io/badge/Platform-Ingenic%20X1600%20MIPS32r2%20%2F%20Boyi%20AX1800-1C1C1E?style=flat-square)](#porting-to-other-cars--dongles)
[![Verified Build](https://img.shields.io/badge/Verified%20Build-202603131337MZ17-F5F5F7?style=flat-square)](#quick-start-build--flash)
[![License](https://img.shields.io/badge/License-MIT-636366?style=flat-square)](LICENSE)

[Real-Car Verification](#real-car-verification-2023-mazda-cx-5) · [On-Device UI](#on-device-ui--interactions) · [Web Console](#apple-dark-mode-web-console) · [Architecture](#system-architecture) · [Build & Flash](#quick-start-build--flash) · [Porting Guide](docs/PORTING.md) · [Technical Deep Dive](docs/ARCHITECTURE.md)

</div>

---

## Why This Project Exists

Many budget wireless CarPlay dongles sold under different brands (Jemluse, Vnilrgle BY969C/D, generic `192.168.18.9` `boyiC` / `AX1800` units) share the same **Shenzhen Boyi AX1800 / Ingenic X1600 MIPS32r2** hardware platform:

- The hardware already supports **both Wireless CarPlay and Wireless Android Auto**, yet stock CarPlay-only units lock `box_type=cp` in boot scripts.
- Stock waiting screens are bare-bones, poorly suited for rotary-knob head units like Mazda Connect, and frustrating when switching between an iPhone and an Android phone (auto-reconnect hijacks, double Bluetooth taps, or physically unplugging the dongle).
- Once Android Auto disconnects, the dongle stays stuck in AA mode and cannot return to a device picker or accept an iPhone.

**Better CarPlay Dongle** solves all of this cleanly through **non-destructive `LD_PRELOAD` hooks + an on-device renderer/x264 encoder + A/B partition OTA** — no kernel rebuilds, no soldering/UART required, and **100% reversible back to stock factory firmware**.

> **Disclaimer**: This repository contains only open-source code, build scripts, and documentation. **No proprietary vendor firmware or binary blobs are redistributed.** Always back up your own dongle's factory OTA image before flashing.

---

## Real-Car Verification (2023 Mazda CX-5)

Every feature below has been thoroughly tested on real hardware (**Jemluse / Boyi AX1800** on a **2023 Mazda CX-5** with the 10.25" `1280×480` Mazda Connect display and Commander Rotary Knob) and runs rock-solid in daily driving:

| Test Case | Real-Car Result | Details |
| :--- | :---: | :--- |
| **Auto Force-Display on Ignition** | **Verified ✓** | Main-thread `getScreenModeFromInitMode` hook opens the pure-black selector automatically at cold boot |
| **Commander Rotary Knob (Circular Wrap)** | **Verified ✓** | Smooth wrap-around from bottom back to top (and top to bottom); zero freezes under rapid twisting |
| **Dual Wireless CarPlay + Android Auto** | **Verified ✓** | Tested with multiple iPhones (CarPlay) and Honor Android (AA); select a phone on the screen to wake it straight from your pocket |
| **Unified MRU Device Sorting** | **Verified ✓** | Most recently used phone rises to row 1 regardless of CarPlay vs Android Auto; automatically remembers up to 8 devices |
| **In-Place Instant Cancel** | **Verified ✓** | Misclicked a phone or pairing mode? Press the spinning row again — 4-layer teardown (`AT#CD` + `AT#P0` + `sdsdk` idle lock + `wpa_cli disassociate`) stops it immediately |
| **1.2s Long-Press Inline Delete** | **Verified ✓** | Hold the knob for 1.2s to reveal a restrained `#FF453A` confirm state (`再按移除`); twist knob or wait 5s to cancel safely |
| **Isolated New-Device Pairing** | **Verified ✓** | `+ Connect Other Device` blocks already-saved pocket phones from hijacking pairing; newly paired phones appear immediately after disconnect |
| **Android Auto Disconnect Auto-Return** | **Verified ✓** | Dedicated parent watchdog (12s / 20s grace) cleanly returns to the selector menu after AA disconnects |
| **Native Car GPS & Audio Passthrough** | **Verified ✓** | Preserves factory iAP2 car GNSS passthrough (`get_cargps:0`) and configurable audio latency |
| **Clean SSID & Android Car Icon** | **Verified ✓** | Unified Bluetooth & 5 GHz Wi-Fi name (`Mazda-wireless`, customizable) + Car Audio CoD patch (`0x240420`) so Android shows a Car icon |
| **64 MiB RAM Stability & Safe Rollback** | **Verified ✓** | Auto-frees ~12 MiB (`x264` + canvas) after 12s idle or on live CarPlay; dual independent code audits with 0 Critical/High issues; A/B stock rollback verified |

---

## On-Device UI & Interactions

Designed with pure-black OLED restraint and crisp typography, frames are rendered on the dongle's MIPS32 CPU and encoded via the onboard `libsdvenc.so` (runtime-patched from `high` to **Baseline Profile 3.1** for Mazda's H.264 decoder) into a self-contained IDR cache:

<img src="docs/images/ui-states-en.png" alt="4 Core On-Device UI States" width="100%" />

### Rotary Knob Controls

- **Turn knob**: Cycle through your 3 most recent devices and `+ 连接其他设备` (**circular wrap-around**).
- **Short press**: Actively dials that specific phone's Bluetooth MAC (iPhone launches CarPlay; Android triggers one-shot AA boot).
- **Press active spinning row again**: **Instant cancel** — aborts connection or pairing and locks BT back into quiet idle.
- **Hold 1.2 seconds on a saved device**: Enters inline `#FF453A` removal confirmation; press once within 5s to remove, or turn knob to cancel.

---

## Apple Dark Mode Web Console

Connect to the dongle's Wi-Fi hotspot (`Mazda-wireless`) and open `http://192.168.18.9/` — 100% self-contained with zero external CDN dependencies so it works completely offline inside your car:

<img src="docs/images/web-console-preview.png" alt="Better CarPlay Dongle Apple Dark Mode Web Console" width="100%" />

- **One-Tap Force Return to Menu**: Calls `POST /cgi-bin/return_menu.cgi` (with `Host` whitelist + same-origin CSRF guard) to reset protocol state and reboot cleanly into the device picker.
- **Saved Device Manager**: Lists all remembered devices (up to 8) with native `<dialog>` removal confirmations.
- **All 7 Stock Settings Preserved**: Audio stream mode (CD/DVD), audio delay (400–1000 ms), 5 GHz Wi-Fi channel, startup delay, force display, background mode, and car GPS sync.
- **Verified Local `.bin` OTA Flasher**: Pre-validates the 128 KiB AX1800 header, partition order, `hsqs` SquashFS magic, and full `ota_img_packet_md5` in the browser before uploading, with Screen Wake Lock to keep iOS awake.
- **One-Click Diagnostic Log ZIP Export** & **Factory Reset**.

---

## System Architecture

```mermaid
flowchart LR
    Phone["iPhone (CarPlay) / Android (AA)"] <-->|"BT + 5 GHz Wi-Fi"| Dongle

    subgraph Dongle["Boyi AX1800 Dongle (Ingenic X1600 · MIPS32r2 · 64 MiB RAM)"]
        direction TB
        SDSDK["/usr/bin/sdsdk<br/>+ LD_PRELOAD libmazda_name.so"]
        SD["/usr/bin/sdDongle<br/>+ LD_PRELOAD libmazda_menu.so"]
        VENC["libsdvenc.so (x264)<br/>Runtime patch: high -> baseline"]
        WEB["lighttpd (192.168.18.9)<br/>Apple Dark UI + POST CGIs"]
        DB["/usr/data/mazda_devices.txt<br/>MRU Device DB"]

        SDSDK <-->|"AT#P0/P1/CC/CD + /tmp/.mazda_target_mac"| SD
        SD -->|"1280x480 RGBA -> I420 -> IDR Cache"| VENC
        SD <--> DB
        WEB <--> DB
    end

    Dongle <-->|"USB CarPlay / iAP2 + HID Rotary + GPS"| HU["Mazda Connect / Car Head Unit"]
```

For full reverse-engineering details (x264 Baseline patch, 4-byte Annex-B IDR normalization, `findH264StartCode` OOB zero-padding, 4-layer cancel kill switch, 64 MiB RAM management, and audit hardening), see **[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)**.

---

## Porting to Other Cars & Dongles

The 2023 Mazda CX-5 (`1280×480`) is the reference verified build, and the codebase is structured so you can adapt it to other Mazda models, other car brands, or other **Boyi AX1800 / Ingenic X1600 (`192.168.18.9`)** dongles:

| Adaptation | How To Customize | Reference |
| :--- | :--- | :--- |
| **Other Mazda models** (Mazda3, CX-30, CX-50, CX-60, CX-9, MX-5) | `1280×480` works out of the box; for `800×480` / `1920×720`, adjust canvas coordinates in `src/mazda_render_v4.h` | [docs/PORTING.md §1](docs/PORTING.md#1-适配其他马自达车型与分辨率) |
| **Other car brands / custom SSID / English UI** | Swap `assets/mazda_clean.svg`, pass `--ssid` & `--logo` to `scripts/build_assets.swift`, or edit UI labels | [docs/PORTING.md §2](docs/PORTING.md#2-自定义品牌图标蓝牙名与文案) |
| **Other Boyi AX1800 / `192.168.18.9` dongles** | Run `scripts/find_offsets.py <unpacked_rootfs>` to inspect `sdDongle`, `sdsdk`, `libsdvenc.so`, and `libSdCommon.so` offsets | [docs/PORTING.md §3](docs/PORTING.md#3-适配不同固件版本或其他-boyi--ax1800-盒子) |

---

## Quick Start: Build & Flash

### Prerequisites (macOS)

```bash
brew install zig squashfs llvm
```

### 1. Prepare Your Stock Factory Firmware Backup

Place your dongle's stock OTA backup at `factory/factory_original.bin` and unpack its kernel and SquashFS rootfs:

```bash
mkdir -p factory
# Inspect the 128 KiB header for kernel img_size (3088448 bytes on BY_202603131337)
head -c 512 factory/factory_original.bin
dd if=factory/factory_original.bin of=factory/xImage bs=1 skip=131072 count=3088448
dd if=factory/factory_original.bin of=factory/rootfs.squashfs bs=1 skip=$((131072 + 3088448))
unsquashfs -d factory/rootfs factory/rootfs.squashfs

# Verify symbol addresses & compatibility
python3 scripts/find_offsets.py factory/rootfs
```

### 2. Compile MIPS32r2 Libraries, Assets & OTA Package

```bash
mkdir -p build/mips

# 1) Build on-device RGBA sprites & glyph atlas (customizable --ssid / --logo)
swift scripts/build_assets.swift --ssid "Mazda-wireless" --logo "assets/mazda_clean.svg"

# 2) Cross-compile MIPS32r2 hard-float libraries (GLIBC 2.22 compatible)
zig cc -target mipsel-linux-gnueabihf.2.22 -mcpu=mips32r2 -shared -fPIC -O2 -s -Wall -Wextra \
  src/mazda_name.c -o build/mips/libmazda_name.so -ldl

zig cc -target mipsel-linux-gnueabihf.2.22 -mcpu=mips32r2 -shared -fPIC -O2 -s -Wall -Wextra \
  src/mazda_menu.c -o build/mips/libmazda_menu.so -lpthread -ldl -lm

# 3) Pack A/B OTA image with bit-exact CRC self-test & ELF validation
python3 scripts/build_ota.py \
  --factory-ota factory/factory_original.bin \
  --rootfs factory/rootfs \
  --ximage factory/xImage \
  --version 202603131337MZ17 \
  --ssid Mazda-wireless \
  --out build/BY_202603131337MZ17_menu.bin
```

### 3. Flash Offline & Rollback Anytime

Power the dongle from a USB charger or your Mac, join its Wi-Fi hotspot (`192.168.18.9`), and run:

```bash
python3 scripts/flash_ota.py build/BY_202603131337MZ17_menu.bin BY_202603131337MZ17_menu
```

Verify the booted version ~15 seconds after reboot:

```bash
curl --noproxy '*' -s http://192.168.18.9/cgi-bin/getversion.cgi | head -n 5
```

To **roll back cleanly to stock factory firmware** at any time:

```bash
python3 scripts/flash_ota.py factory/factory_original.bin BY_factory_rollback
```

---

## Repository Structure

```text
better-carplay-dongle/
├── README.md                 # English documentation (default)
├── README.zh-CN.md           # 简体中文文档
├── src/
│   ├── mazda_menu.c          # sdDongle LD_PRELOAD: MRU menu, HID rotary, 4-layer cancel, x264 IDR cache, AA watchdog
│   ├── mazda_render_v4.h     # On-device RGBA SDF renderer & UTF-8 4-bit glyph/sprite blitter
│   └── mazda_name.c          # sdsdk LD_PRELOAD: clean SSID, Car Audio CoD patch, targeted BT MAC connect
├── web/
│   ├── index.html            # Zero-dependency Apple Dark Mode Web Console (with local OTA validator)
│   ├── return_menu.cgi       # POST + Host/Origin guarded Return-to-Menu CGI
│   └── devices.cgi           # Saved device list & removal CGI
├── scripts/
│   ├── build_assets.swift    # macOS sprite & glyph atlas builder
│   ├── build_ota.py          # Reproducible AX1800 OTA packer with CRC self-test
│   ├── flash_ota.py          # Offline chunked OTA flasher
│   └── find_offsets.py       # Symbol & offset discovery helper for porting
├── assets/                   # Vector emblem & protocol icons
└── docs/
    ├── ARCHITECTURE.md       # Deep reverse-engineering & systems notes
    ├── PORTING.md            # Porting guide for other Mazda models & AX1800 dongles
    └── images/               # Visual previews
```

---

## License

Released under the [MIT License](LICENSE). Built for personal hardware research and UX improvement; please respect all trademarks and software licenses and never redistribute closed-source vendor firmware.

Author: **[@yuanruoyu515](https://github.com/yuanruoyu515)**
