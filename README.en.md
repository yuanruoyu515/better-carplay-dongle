<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/banner-dark.png" />
  <source media="(prefers-color-scheme: light)" srcset="docs/images/banner-light.png" />
  <img src="docs/images/banner-light.png" alt="Better CarPlay Dongle — Open-Source Dual-Protocol CarPlay & Android Auto Custom Firmware" width="100%" />
</picture>

# Better CarPlay Dongle

**Turn off-the-shelf Boyi / Suding wireless CarPlay adapters (`AX1800` NAND & `AX1800M` SPI NOR · Ingenic X1600) into fast, dual-protocol Wireless CarPlay + Android Auto bridges with modern minimalist OLED device selectors and dark-mode Web Consoles.**

<p>
  <a href="README.md">简体中文</a> &nbsp;|&nbsp; <strong>English</strong>
</p>

[![Mazda Verified](https://img.shields.io/badge/Real%20Car%20Tested-2023%20Mazda%20CX--5%20(US)%20%E2%9C%93-30D158?style=flat-square&logo=mazda&logoColor=white)](profiles/mazda-cx5-2023-us/)
[![Lexus Verified](https://img.shields.io/badge/Real%20Car%20Tested-2021%20Lexus%20RX350%20Base%20(US)%20%E2%9C%93-30D158?style=flat-square)](profiles/lexus-rx350-2021-us/)
[![Jolion AA Tested](https://img.shields.io/badge/AA%20Car--Tested-2024%20GWM%20Haval%20Jolion%20Pro%20(AU)%20%E2%9C%93-30D158?style=flat-square)](profiles/gwm-haval-jolion-2024-au/)
[![Dual Protocol](https://img.shields.io/badge/Protocols-Wireless%20CarPlay%20%2B%20Android%20Auto-0A84FF?style=flat-square)](#two-production-ready-drop-in-profiles)
[![Release](https://img.shields.io/badge/Release-v2.2.0%20(MZ20%20%2B%20RX4)-F5F5F7?style=flat-square)](#two-production-ready-drop-in-profiles)
[![License](https://img.shields.io/badge/License-MIT-636366?style=flat-square)](LICENSE)

[Drop-In Profiles](#two-production-ready-drop-in-profiles) · [Lexus RX350 (`RX4`)](#profile-1-2021-us-lexus-rx350-base-rx4) · [Mazda CX-5 (`MZ20`)](#profile-2-2023-us-mazda-cx-5-mz20) · [Web Console](#minimalist-dark-mode-web-console) · [Porting Guides](#porting-to-other-models--car-brands) · [Architecture](docs/ARCHITECTURE.md)

</div>

---

## Overview

Many budget wireless CarPlay adapters share the **Shenzhen Boyi / Suding Ingenic X1600 MIPS32r2** hardware family (`AX1800` SPI NAND at `192.168.18.9` and `AX1800M` SPI NOR at `192.168.1.101`). **Better CarPlay Dongle** upgrades these adapters through **non-destructive `LD_PRELOAD` hooks + on-device RGBA/x264 rendering + reversible OTA** — delivering a clean, modern minimalist OLED device selector, seamless dual-protocol switching, and an offline dark-mode Web Console.

The project now ships **two mature, real-car-verified drop-in vehicle profiles** along with comprehensive brand porting guides for both **Lexus/Toyota** and **Mazda**.

> **Disclaimer**: This repository and its GitHub Releases contain only open-source source code, our own compiled plugins/assets, packer/flasher scripts, and documentation. **No proprietary vendor firmware or binary blobs are redistributed.** Always back up your dongle's stock firmware first.

---

## Two Production-Ready Drop-In Profiles

Prebuilt release kits (no Zig or Swift toolchain required — just supply your own stock backup and pack/flash in 1 minute) are published under [GitHub Releases (`v2.2.0`)](https://github.com/yuanruoyu515/better-carplay-dongle/releases):

| Comparison | **2021 US Lexus RX350 Base (`20261008RX4`)** | **2023 US Mazda CX-5 (`202603131337MZ20`)** | **2024 AU GWM Haval Jolion Pro (`20250327JL1`)** |
| :--- | :--- | :--- | :--- |
| **Profile Directory** | [`profiles/lexus-rx350-2021-us/`](profiles/lexus-rx350-2021-us/) | [`profiles/mazda-cx5-2023-us/`](profiles/mazda-cx5-2023-us/) | [`profiles/gwm-haval-jolion-2024-au/`](profiles/gwm-haval-jolion-2024-au/) |
| **Real-Car Status** | **Real-Car Verified ✓** (+ independent blind audit) | **Real-Car Verified ✓** (+ dual independent blind audits) | **Android Auto car-tested ✓**<br>CarPlay not yet car-tested |
| **Head Unit Display** | 8" **`800 × 480 @ 30fps`** (Toyota `special_count=1`) | 10.25" **`1280 × 480`** Mazda Connect | 12.3" **`1920 × 720`** (Harman `GWMV2HH`) |
| **Input Ergonomics** | **Direct Touchscreen + Remote Touch Touchpad + D-Pad**<br>Tap floating **Lexus emblem** directly to return to OEM Home | **Commander Rotary Knob**<br>Circular wrap-around navigation | **Direct Touchscreen**<br>Tap the floating **Haval emblem** to return to the OEM UI |
| **Tested Dongle Hardware** | **Boyi/Suding `AX1800M` SPI NOR** (Ingenic X1600 + AIC8800D80, `custom:suding` / `dingdingchuangzhan-smartBox`, stock SSID `smartBox-XXXX`, stock IP `192.168.1.101`, flashed SSID `Lexus-wireless`) | **Boyi `AX1800` SPI NAND** (Ingenic X1600, e.g. Jemluse `CTT168-1` / Boyi `BY969D`, `custom:boyiC`, stock IP `192.168.18.9`, flashed SSID `Mazda-wireless`) | **Boyi/Suding `AX1800M` SPI NOR, split-library build `202503272203CA`** (`custom:suding`, IP `192.168.1.101` or `192.168.200.1`, flashed SSID `Haval-wireless`) |
| **OTA Safety** | **App-layer USTAR `.tar`** into `/usr/data/lib/` (0% brick risk) | **A/B SquashFS partition OTA** (100% stock rollback) | **App-layer USTAR `.tar`** into `/usr/data/lib/` |
| **Key Capabilities** | Full Wireless CarPlay + Android Auto support, unified MRU sorting, press-again instant cancel, 1.0s long-press remove, **dual-layer live device name sync (Bluetooth + CarPlay)**, automatic return to menu after AA disconnect | Full Wireless CarPlay + Android Auto support, unified MRU sorting, circular knob wrap, 4-layer instant cancel, 1.2s long-press remove, **dual-layer live device name sync (Bluetooth + CarPlay)**, automatic return after AA disconnect, car GPS passthrough | Dual-protocol menu ported from the RX350 profile, hooks resolved at run time; live CarPlay name sync is opt-in |
| **Brand Porting Guide** | **[Lexus & Toyota Porting Guide](docs/PORTING_LEXUS.md)** | **[Mazda Porting Guide](docs/PORTING.md)** | [Offset map](profiles/gwm-haval-jolion-2024-au/OFFSETS_JOLION.md) |

---

## Profile 1: 2021 US Lexus RX350 Base (`RX4`)

Built for the **2021 US Lexus RX350 Base** (8" capacitive touchscreen + center console Remote Touch touchpad) on **AX1800M SPI NOR (`192.168.1.101`)**:

<img src="docs/images/rx350-ui-states-en.png" alt="2021 US Lexus RX350 Base On-Device UI States" width="100%" />

- **Tap floating Lexus emblem to return OEM**: Zero extra text labels — a brushed-platinum Lexus L floats on pure black and reveals a soft frosted press surface when tapped, returning cleanly to the Lexus OEM head unit.
- **Supports live device name sync**: Refreshes Bluetooth remote names on reconnect (preserving link keys) and reads live CarPlay session `clientName` so renamed iPhones and Android phones stay up to date automatically.
- **Supports zero-brick app-layer `.tar` OTA**: Extracts cleanly into `/usr/data/lib/` without touching kernel or rootfs; full steps in **[profiles/lexus-rx350-2021-us/README.md](profiles/lexus-rx350-2021-us/README.md)**.

---

## Profile 2: 2023 US Mazda CX-5 (`MZ20`)

Built for the **2023 US Mazda CX-5** (10.25" `1280×480` Mazda Connect + Commander Rotary Knob) on **Boyi AX1800 SPI NAND (`192.168.18.9`)**:

<img src="docs/images/ui-states-en.png" alt="2023 US Mazda CX-5 On-Device UI States" width="100%" />

- **Supports Wireless CarPlay + Android Auto**: Full `cp_aa` dual-protocol support with one-shot AA boot handoff and automatic return to menu after AA disconnects.
- **Supports full rotary-knob ergonomics & live device name sync**: Circular wrap-around navigation, 4-layer press-again instant cancel, 1.2s long-press inline removal, dual-layer Bluetooth + CarPlay live device name sync, and native car GPS passthrough.
- **Supports reversible A/B OTA**: Full quick-start & build steps in **[profiles/mazda-cx5-2023-us/README.md](profiles/mazda-cx5-2023-us/README.md)**.

---

## Minimalist Dark Mode Web Console

Both profiles include a zero-CDN, offline-ready minimalist dark-mode Web Console with **automatic Chinese / English language detection and a top-right globe menu switcher** (the Admin IP is determined by the **dongle hardware platform**, not the car brand: **`http://192.168.18.9/` on `AX1800` NAND dongles**, **`http://192.168.1.101/` on `AX1800M` SPI NOR dongles** — some `AX1800M` units serve it on `http://192.168.200.1/`):

<img src="docs/images/web-console-preview.png" alt="Better CarPlay Dongle Minimalist Dark Mode Web Console" width="100%" />

- **Supports One-Tap Return to Menu** (`POST /cgi-bin/return_menu.cgi` with Host + same-origin guards)
- **Supports Operating Mode Switching** (`GET/POST /cgi-bin/config.cgi`): 3-segment mode switcher between **Dual-Protocol Menu (default)**, **Single-Mode CarPlay** (reuses your saved Apple devices list while hiding and blocking Android Auto, falling back to a single CarPlay card when 0 iPhones are saved; tapping the Lexus emblem still returns to OEM Home on RX350), and **Single-Mode Android Auto** (boots directly into native Android Auto with an explicit confirmation prompt and Web Console switch-back)
- **Supports Configurable Auto-Connect Delay**: choose `Off / 5s / 10s / 15s / 20s / 30s` boot delay with a co-located radial countdown ring and centered tabular second on Row 0 that transitions in-place to the connecting spinner; any knob, touchscreen, or touchpad interaction cancels the countdown immediately
- **Supports Saved Device Management** (up to 8 devices with native `<dialog>` confirmations)
- **Preserves All Stock Settings** + **Supports Client-Side Verified `.bin` OTA Flashing** (header/checksum/MD5 pre-validation, Safari & Chrome support, Screen Wake Lock) + **One-Click Diagnostic Log ZIP Export**

---

## Porting to Other Models & Car Brands

Both profiles now share complete core feature parity (dual protocol, live device name sync, MRU sorting, instant cancel, inline delete, AA auto-return, and dark Web Console). When adapting to **another car brand**, **first choose your starting profile by your dongle's hardware platform**:

- Dongle Admin IP is **`http://192.168.1.101/` (or `192.168.200.1`, `AX1800M` SPI NOR)** → Start from [`profiles/lexus-rx350-2021-us/`](profiles/lexus-rx350-2021-us/) (includes touchscreen + touchpad + rotary support; set `RX350_HOST=192.168.200.1` when flashing `192.168.200.1` units)
- Split-library `AX1800M` builds (small ~75 KB `sdDongle`, CarPlay code in `libSdCarplay.so`, e.g. `202503272203CA`) → Start from [`profiles/gwm-haval-jolion-2024-au/`](profiles/gwm-haval-jolion-2024-au/) (hooks resolved at run time; admin IP may be `192.168.200.1`)
- Dongle Admin IP is **`http://192.168.18.9/` (`AX1800` SPI NAND)** → Start from [`profiles/mazda-cx5-2023-us/`](profiles/mazda-cx5-2023-us/) (reuse `rx350_menu.c`'s touch handler if your head unit has a touchscreen)

| Brand Family | Covered Models & Topics | Guide |
| :--- | :--- | :--- |
| **Lexus & Toyota Family** | RX 12.3", ES, NX, IS, UX, GX, LX, Camry, RAV4, Highlander, Corolla, Sienna, Tundra; `800×480` / `1280×480` / `1280×720` / `1920×720`; Remote Touch tuning; AX1800M SPI NOR vs AX1800 NAND | **[docs/PORTING_LEXUS.md](docs/PORTING_LEXUS.md)** |
| **Mazda Family & Other Brands** | Mazda3, CX-30, CX-50, CX-60, CX-90, CX-9, MX-5, plus Honda/BMW/Subaru/Audi; `1280×480` / `800×480` / `1920×720`; custom logos/SSIDs/English UI; offset discovery on other Boyi AX1800 builds | **[docs/PORTING.md](docs/PORTING.md)** |
| **Architecture & RE Deep Dive** | x264 Baseline patch, Toyota `special_count=1`, 4-layer cancel, dual-layer live name sync, AX1800M init hooks, 64 MiB RAM governance | **[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)** |

---

## License

Released under the [MIT License](LICENSE). Built for personal hardware research and UX improvement; please respect all trademarks and software licenses and never redistribute closed-source vendor firmware.

Author: **[@yuanruoyu515](https://github.com/yuanruoyu515)**
