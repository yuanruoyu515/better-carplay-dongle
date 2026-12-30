<div align="center">

<img src="docs/images/banner-better-carplay-dongle-v2.png" alt="Better CarPlay Dongle — Open-Source Dual-Protocol CarPlay & Android Auto Custom Firmware (Mazda CX-5 + Lexus RX350)" width="100%" />

# Better CarPlay Dongle

**Turn off-the-shelf Boyi / Suding wireless CarPlay adapters (`AX1800` NAND & `AX1800M` SPI NOR · Ingenic X1600) into fast, dual-protocol Wireless CarPlay + Android Auto bridges with native Apple-style OLED device selectors and dark-mode Web Consoles.**

<p>
  <a href="README.md">简体中文</a> &nbsp;|&nbsp; <strong>English</strong>
</p>

[![Mazda Verified](https://img.shields.io/badge/Real%20Car%20Tested-2023%20Mazda%20CX--5%20(US)%20%E2%9C%93-30D158?style=flat-square&logo=mazda&logoColor=white)](profiles/mazda-cx5-2023-us/)
[![Lexus Verified](https://img.shields.io/badge/Real%20Car%20Tested-2021%20Lexus%20RX350%20Base%20(US)%20%E2%9C%93-30D158?style=flat-square)](profiles/lexus-rx350-2021-us/)
[![Dual Protocol](https://img.shields.io/badge/Protocols-Wireless%20CarPlay%20%2B%20Android%20Auto-0A84FF?style=flat-square)](#two-production-ready-drop-in-profiles)
[![Release](https://img.shields.io/badge/Release-v2.0.0%20(MZ17%20%2B%20RX2)-F5F5F7?style=flat-square)](#two-production-ready-drop-in-profiles)
[![License](https://img.shields.io/badge/License-MIT-636366?style=flat-square)](LICENSE)

[Drop-In Profiles](#two-production-ready-drop-in-profiles) · [Lexus RX350 (`RX2`)](#profile-1-2021-us-lexus-rx350-base-rx2) · [Mazda CX-5 (`MZ17`)](#profile-2-2023-us-mazda-cx-5-mz17) · [Web Console](#apple-dark-mode-web-console) · [Brand Porting Guides](#porting-to-other-models-in-the-same-brand) · [Architecture](docs/ARCHITECTURE.md)

</div>

---

## Why This Project Exists

Many budget wireless CarPlay adapters share the **Shenzhen Boyi / Suding Ingenic X1600 MIPS32r2** hardware family (`AX1800` SPI NAND at `192.168.18.9` and `AX1800M` SPI NOR at `192.168.1.101`):

- Stock units either lock out Wireless Android Auto (`box_type=cp`), hijack connections when multiple phones are in the car, or trap you after Android Auto disconnects.
- Stock waiting screens are bare-bones, kick you back to the Lexus OEM screen on a single touch, lack clean Mazda rotary-knob ergonomics, and permanently cache stale phone Bluetooth names inside `sdsdk`'s `sd.db`.

**Better CarPlay Dongle** fixes all of this via **non-destructive `LD_PRELOAD` hooks + on-device RGBA/x264 rendering + reversible OTA**, and now ships **two mature, real-car-verified drop-in vehicle profiles** plus comprehensive brand porting guides for both **Lexus/Toyota** and **Mazda**.

> **Disclaimer**: This repository and its GitHub Releases contain only open-source source code, our own compiled plugins/assets, packer/flasher scripts, and documentation. **No proprietary vendor firmware or binary blobs are redistributed.** Always back up your dongle's stock firmware first.

---

## Two Production-Ready Drop-In Profiles

Prebuilt release kits (no Zig or Swift toolchain required — just supply your own stock backup and pack/flash in 1 minute) are published under [GitHub Releases (`v2.0.0`)](https://github.com/yuanruoyu515/better-carplay-dongle/releases):

| Comparison | **2021 US Lexus RX350 Base (`20261008RX2`)** | **2023 US Mazda CX-5 (`202603131337MZ17`)** |
| :--- | :--- | :--- |
| **Profile Directory** | [`profiles/lexus-rx350-2021-us/`](profiles/lexus-rx350-2021-us/) | [`profiles/mazda-cx5-2023-us/`](profiles/mazda-cx5-2023-us/) |
| **Real-Car Status** | **Real-Car Verified ✓** (+ independent blind audit) | **Real-Car Verified ✓** (+ dual independent blind audits) |
| **Head Unit Display** | 8" **`800 × 480 @ 30fps`** (Toyota `special_count=1`) | 10.25" **`1280 × 480`** Mazda Connect |
| **Input Ergonomics** | **Direct Touchscreen + Remote Touch Touchpad + D-Pad**<br>Tap floating **Lexus emblem** directly to return to OEM Home | **Commander Rotary Knob**<br>Circular wrap-around navigation |
| **Tested Dongle Hardware** | **Boyi/Suding `AX1800M` SPI NOR** (Ingenic X1600 + AIC8800D80, `custom:suding` / `dingdingchuangzhan-smartBox`, stock SSID `smartBox-XXXX`, stock IP `192.168.1.101`, flashed SSID `Lexus-wireless`) | **Boyi `AX1800` SPI NAND** (Ingenic X1600, e.g. Jemluse `CTT168-1` / Boyi `BY969D`, `custom:boyiC`, stock IP `192.168.18.9`, flashed SSID `Mazda-wireless`) |
| **OTA Safety** | **App-layer USTAR `.tar`** into `/usr/data/lib/` (0% brick risk) | **A/B SquashFS partition OTA** (100% stock rollback) |
| **Highlights** | Unified MRU sorting, instant cancel, 1.0s long-press delete, **dual-layer live phone rename sync** (`sdsdk` HCI `0x0419` + `AirPlayReceiverSessionStart`), AA watchdog | Unlocks `cp_aa` dual protocol, unified MRU sorting, circular knob wrap, 4-layer cancel, 1.2s long-press delete, AA watchdog, car GPS passthrough |
| **Brand Porting Guide** | **[Lexus & Toyota Porting Guide](docs/PORTING_LEXUS.md)** | **[Mazda Porting Guide](docs/PORTING.md)** |

---

## Profile 1: 2021 US Lexus RX350 Base (`RX2`)

Built for the **2021 US Lexus RX350 Base** (8" capacitive touchscreen + center console Remote Touch touchpad) on **AX1800M SPI NOR (`192.168.1.101`)**:

<img src="docs/images/rx350-ui-states-en.png" alt="2021 US Lexus RX350 Base On-Device UI States" width="100%" />

- **Tap the floating Lexus emblem to return OEM**: Zero extra text labels — a brushed-platinum Lexus L floats on pure black and reveals a soft frosted press surface when tapped, returning cleanly to the Lexus OEM head unit.
- **Dual-layer live phone rename sync**: Patches `sdsdk` (`0x0040ebcc`) to always issue asynchronous `HCI_Remote_Name_Request` (`0x0419`) without breaking BT link keys, AND hooks `AirPlayReceiverSessionStart` (`0x00472b90`) to capture iOS's live `clientName` authoritatively.
- **Zero-brick app-layer `.tar` OTA**: Full quick-start & build steps in **[profiles/lexus-rx350-2021-us/README.md](profiles/lexus-rx350-2021-us/README.md)**.

---

## Profile 2: 2023 US Mazda CX-5 (`MZ17`)

Built for the **2023 US Mazda CX-5** (10.25" `1280×480` Mazda Connect + Commander Rotary Knob) on **Boyi AX1800 SPI NAND (`192.168.18.9`)**:

<img src="docs/images/ui-states-en.png" alt="2023 US Mazda CX-5 On-Device UI States" width="100%" />

- **Unlocks Wireless Android Auto on CarPlay-only AX1800 units**: Flips `box_type=cp` → `cp_aa` with one-shot `.next_boot_aa` handoff and a dedicated AA disconnect watchdog.
- **Tailored for rotary-only driving**: Circular knob wrap-around, 4-layer instant cancel (`AT#CD` + `AT#P0` + `sdsdk` idle lock + `wpa_cli disassociate`), 1.2s long-press `#FF453A` removal, and native car GPS passthrough.
- **Reversible A/B OTA**: Full quick-start & build steps in **[profiles/mazda-cx5-2023-us/README.md](profiles/mazda-cx5-2023-us/README.md)**.

---

## Apple Dark Mode Web Console

Both profiles include a zero-CDN, offline-ready Apple dark-mode Web Console (the Admin IP is determined by the **dongle hardware platform**, not the car brand: **`http://192.168.18.9/` on `AX1800` NAND dongles**, **`http://192.168.1.101/` on `AX1800M` SPI NOR dongles**):

<img src="docs/images/web-console-preview.png" alt="Better CarPlay Dongle Apple Dark Mode Web Console" width="100%" />

- **One-Tap Return to Menu** (`POST /cgi-bin/return_menu.cgi` with Host + same-origin guards)
- **Saved Device Manager** (up to 8 devices with native `<dialog>` confirmations)
- **All Stock Settings Preserved** + **Client-Side Verified `.bin` OTA Flasher** (header/checksum/MD5 pre-validation + Safari fix + Wake Lock) + **One-Click Diagnostic Log ZIP Export**

---

## Porting to Other Models in the Same Brand

| Brand Family | Covered Models & Topics | Guide |
| :--- | :--- | :--- |
| **Lexus & Toyota Family** | RX 12.3", ES, NX, IS, UX, GX, LX, Camry, RAV4, Highlander, Corolla, Sienna, Tundra; `800×480` / `1280×480` / `1280×720` / `1920×720`; Remote Touch tuning; AX1800M SPI NOR vs AX1800 NAND | **[docs/PORTING_LEXUS.md](docs/PORTING_LEXUS.md)** |
| **Mazda Family** | Mazda3, CX-30, CX-50, CX-60, CX-90, CX-9, MX-5; `1280×480` / `800×480` / `1920×720`; custom logos/SSIDs/English UI; offset discovery on other Boyi AX1800 builds | **[docs/PORTING.md](docs/PORTING.md)** |
| **Architecture & RE Deep Dive** | x264 Baseline patch, Toyota `special_count=1`, 4-layer cancel, dual-layer live name sync, AX1800M init hooks, 64 MiB RAM governance | **[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)** |

---

## License

Released under the [MIT License](LICENSE). Built for personal hardware research and UX improvement; please respect all trademarks and software licenses and never redistribute closed-source vendor firmware.

Author: **[@yuanruoyu515](https://github.com/yuanruoyu515)**
