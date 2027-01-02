# 2024 GWM Haval Jolion Pro (AU) profile (`JL2`)

Drop-in profile for the **Haval Jolion Pro 2024 (Australia)**: Harman `GWMV2HH` head unit, `1920x720` touchscreen,
on a Boyi / Suding **`AX1800M` SPI NOR** adapter (Ingenic X1600 + AIC8800D80, `platform:AX1800M` / `custom:suding`,
default hotspot `smartBox-XXXX`, default admin page `192.168.1.101` (some units serve it on `192.168.200.1`), app-layer `.tar` OTA). The dongle shows up as
**`Haval-wireless`** (Bluetooth name and Wi-Fi SSID).

> **Status: Android Auto car-tested (2024 Haval Jolion Pro, AU).** From the on-device menu, tapping a saved phone restarts
> the dongle into Android Auto, which connects and projects; the menu and touch work too. Android Auto only mode also works.
> CarPlay has not been car-tested. Items that can only be settled in the car are marked `TODO(car-tune)` in the sources.
>
> **Not yet car-tested:** the automatic return to the menu after Android Auto ends, the live status text, and any pack
> other than `202503272203CA`.

This profile is ported from the [Lexus RX350 profile](../lexus-rx350-2021-us/); the on-device menu logic is the same.

## Supported stock firmware

No firmware address is hardcoded. At start-up [`common/fw_resolve.h`](../../common/fw_resolve.h) finds each hook point by
exported name or by what the stock code does, so the same binaries run on any `AX1800M` protocol pack that still works
the same way inside.

| Protocol pack | Layout | Checked |
|---|---|---|
| `202503272203CA` | thin `sdDongle` + `libSd*.so` | dongle, emulator; Android Auto car-tested with the earlier JL1 build |
| `202507281513CA` | thin `sdDongle` + `libSd*.so` | emulator |
| `202610081657` | one large `sdDongle` | dongle, emulator |

On a pack it does not know, each hook point must be found exactly once. If a required one is missing, the factory UI runs
instead of the menu; if an optional one is missing, only that feature is off. `/tmp/jolion_menu.log` (in the log export)
says which, on the lines starting with `fw:`.

## What you get over the stock adapter firmware

- A touch-friendly on-car device menu (CarPlay + Android Auto, saved devices sorted by most recent), rendered on the
  dongle at `1920x720` and encoded with the stock `libsdvenc` x264.
- Tap a saved device to connect, tap again to cancel, long-press 1 s to remove it in place, tap the logo to return to
  the car's own UI.
- Live status next to the spinner while connecting (`Connecting…`, `Phone connected…`, `Starting Android Auto…`).
- Returns to the menu 12 to 30 s after Android Auto ends (longer if the phone is still on Bluetooth), plus the restart.
  The boot auto-connect is skipped that one time, so it does not go straight back into Android Auto.
- Optional single-protocol modes (CarPlay only / Android Auto only) and a boot countdown that auto-connects the last
  device.
- Live device-name sync (Bluetooth remote name refresh, iOS `clientName`), Car Audio Class of Device, targeted
  Bluetooth reconnect.
- A dark-mode web admin at `http://192.168.1.101/` (English): modes, audio/Wi-Fi settings, saved devices, log export,
  local firmware update.
- The web admin cannot be opened on the phone that is running wireless Android Auto: Android keeps that Wi-Fi link for
  Android Auto. Use another device, or open it from the device menu.
- Non-destructive: only files under `/usr/data/lib/` change. The rootfs and kernel are untouched, and the stock
  `S32carplay_init` 5 s watchdog removes the overlay if `sdDongle` crashes.

## Port notes (what differs from the RX350 profile)

| Area | RX350 | Jolion |
|---|---|---|
| Screen | 800x480 | 1920x720 (`jolion_render.h`: `RX_W/RX_H`, layout scaled 1.45x, frame cache 32, pre-encoded while idle) |
| UI language | Chinese + English | English |
| Logo | Lexus emblem | `assets/haval_emblem.png` |
| Name | `Lexus-wireless` | `Haval-wireless` |

## Build

Prerequisites: Python 3.9+ and Zig, on either:
- **macOS**: `brew install zig llvm`, Xcode command-line tools (for `swift`);
- **Linux**: Zig (distro package, or `pip install ziglang` and use `python3 -m ziglang cc`), plus Pillow and the Inter and
  Noto Sans CJK fonts for `scripts/build_assets.py` (package names are in its header).

You need your **own copy of the stock firmware files**: either the stock update tar, or the rootfs extracted from the
dongle's firmware (the stock libraries are in `usr/lib`, `sdDongle` in `usr/bin`). They are never redistributed here.

```bash
cd profiles/gwm-haval-jolion-2024-au
mkdir -p build/mips build/assets

# 1) 1920x720 icon sprites and 4-bit font atlas (English labels)
swift scripts/build_assets.swift \
  --ssid "Haval-wireless" \
  --logo "assets/haval_emblem.png" \
  --crop-ratio 1.0 \
  --out "build/assets"
# Linux equivalent (same file format; uses Inter instead of the macOS system font, so text looks slightly different):
#   python3 scripts/build_assets.py --ssid "Haval-wireless" --out build/assets

# 2) Cross-compile MIPS32r2 hard-float hooks and launchers (glibc 2.17 ABI)
CFLAGS=(-target mipsel-linux-gnueabihf.2.17 -mcpu=mips32r2 -O2 -s -Wall -Wextra -I../../common)
zig cc "${CFLAGS[@]}" -shared -fPIC src/jolion_name.c -ldl -o build/mips/libjolion_name.so
zig cc "${CFLAGS[@]}" -shared -fPIC src/jolion_menu.c -lpthread -ldl -lm -o build/mips/libjolion_menu.so
zig cc "${CFLAGS[@]}" src/sdsdk_launcher.c -o build/mips/sdsdk
zig cc "${CFLAGS[@]}" src/sddongle_launcher.c -o build/mips/sdDongle

# 3) Pack the reproducible USTAR .tar OTA. Pick ONE source for the stock protocol files:
#      --stock-tar FILE   a stock update tar, e.g. factory/ax_202610081657.bin
#      --stock-dir DIR    a rootfs extracted from the dongle
#      --device-fw        include no stock files: run the firmware built into the dongle, whatever its version
python3 scripts/build_ota.py \
  --stock-tar factory/ax_202610081657.bin \
  --mips-dir build/mips \
  --assets-dir build/assets \
  --web-dir web \
  --out build/JOLION_JL2_menu.bin

# 4) Flash over the dongle's hotspot; roll back by flashing the stock pack the same way
python3 scripts/flash_ota.py build/JOLION_JL2_menu.bin JOLION_JL2_menu
```

The packer checks the JFFS2 estimate against the 1850 KiB cap (about 240 KiB with `--device-fw`, 440 KiB with
`202503272203CA`, 1120 KiB with `202610081657`).

## `TODO(car-tune)` checklist

1. **Bluetooth name.** An earlier car test reported a garbled Bluetooth name (the Wi-Fi SSID was fine). Not reproduced in
   later dongle logs: `sdsdk` sets and reads back the configured name correctly and all `jolion_name.c` hooks install.
   `persist.sys.wifi.ssid` is not read here; the SSID follows the Bluetooth name (`sdsdk_launcher.c`).
2. **CarPlay.** Not car-tested yet (Android Auto is).
3. **AirPlay name sync.** Off by default. `AirPlayReceiverSessionStart` struct offsets are carried over and unverified;
   enable with `ap_name_sync=1` in `/usr/data/dongle_config.txt` once CarPlay is confirmed working (reads are fault-proof).

## Contributing

PRs welcome (new car findings, results on other `AX1800M` packs, translations). Keep profile files generic
to the model, and never commit device identifiers, Bluetooth/Wi-Fi MACs, home network names or factory firmware.
