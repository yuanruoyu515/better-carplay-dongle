# 2024 GWM Haval Jolion Pro (AU) profile (`JL1`)

Drop-in profile for the **Haval Jolion Pro 2024 (Australia)**: Harman `GWMV2HH` head unit, `1920x720` touchscreen,
on a Boyi / Suding **`AX1800M` SPI NOR** adapter (Ingenic X1600 + AIC8800D80, `platform:AX1800M` / `custom:suding`,
default hotspot `smartBox-XXXX`, default admin page `192.168.1.101` (some units serve it on `192.168.200.1`), app-layer `.tar` OTA). The dongle shows up as
**`CatDroid`** (Bluetooth name and Wi-Fi SSID).

> **Status: car-tested ✓ (2024 Haval Jolion Pro, AU).** Wireless Android Auto connects, projects, and **stays
> connected — the stock dual-protocol loop is gone** — the on-device menu and touch work, and disconnecting returns
> cleanly to the menu without a head-unit power cycle. One known issue: the **Bluetooth name renders garbled** on this
> pack (the Wi-Fi SSID is correct) — see `TODO(car-tune)`. Every hook offset is re-derived from the stock firmware (see
> [`OFFSETS_JOLION.md`](OFFSETS_JOLION.md)); remaining items that can only be settled in the car are marked
> `TODO(car-tune)` in the sources. Please report results for other `AX1800M` packs via a PR or issue.

Target protocol pack: stock `202503272203CA`. This profile is ported from the
[Lexus RX350 profile](../lexus-rx350-2021-us/) (pack `202610081657`); the on-device menu logic is the same, but this
pack splits `sdDongle` into shared libraries, so hook addresses are resolved at run time (see below).

## What you get over the stock adapter firmware

- A touch-friendly on-car device menu (CarPlay + Android Auto, saved devices sorted by most recent), rendered on the
  dongle at `1920x720` and encoded with the stock `libsdvenc` x264.
- Tap a saved device to connect, tap again to cancel, long-press 1 s to remove it in place, tap the logo to return to
  the car's own UI.
- Optional single-protocol modes (CarPlay only / Android Auto only) and a boot countdown that auto-connects the last
  device.
- Live device-name sync (Bluetooth remote name refresh, iOS `clientName`), Car Audio Class of Device, targeted
  Bluetooth reconnect.
- A dark-mode web admin at `http://192.168.1.101/` (English): modes, audio/Wi-Fi settings, saved devices, log export,
  local firmware update.
- Non-destructive: only files under `/usr/data/lib/` change. The rootfs and kernel are untouched, and the stock
  `S32carplay_init` 5 s watchdog removes the overlay if `sdDongle` crashes.

## Port notes (what differs from the RX350 profile)

| Area | RX350 | Jolion |
|---|---|---|
| Screen | 800x480 | 1920x720 (`jolion_render.h`: `RX_W/RX_H`, layout scaled 1.45x, frame cache 16) |
| Hook targets | absolute addresses in one non-PIE `sdDongle` | resolved at run time in `libSdCarplay.so` / `libAirPlay.so` / `libCoreUtils.so` (`dlsym` + load base + file offset); PIC prologue stubs built at run time |
| `sdsdk` / `libSdCommon.so` / `libsdvenc.so` | fixed offsets | re-found, see `OFFSETS_JOLION.md` |
| UI language | Chinese + English | English |
| Logo | Lexus emblem | `assets/haval_emblem.png` |
| Name | `Lexus-wireless` | `CatDroid` |

## Build

Prerequisites: macOS with `brew install zig llvm`, Xcode command-line tools (for `swift`), Python 3.9+.
You need your **own copy of the stock firmware files**: either the stock update tar, or the rootfs extracted from the
dongle's firmware (the stock libraries are in `usr/lib`, `sdDongle` in `usr/bin`). They are never redistributed here.

```bash
cd profiles/gwm-haval-jolion-2024-au
mkdir -p build/mips build/assets

# 1) 1920x720 icon sprites and 4-bit font atlas (English labels)
swift scripts/build_assets.swift \
  --ssid "CatDroid" \
  --logo "assets/haval_emblem.png" \
  --crop-ratio 1.0 \
  --out "build/assets"

# 2) Cross-compile MIPS32r2 hard-float hooks and launchers (glibc 2.17 ABI)
CFLAGS=(-target mipsel-linux-gnueabihf.2.17 -mcpu=mips32r2 -O2 -s -Wall -Wextra)
zig cc "${CFLAGS[@]}" -shared -fPIC src/jolion_name.c -ldl -o build/mips/libjolion_name.so
zig cc "${CFLAGS[@]}" -shared -fPIC src/jolion_menu.c -lpthread -ldl -lm -o build/mips/libjolion_menu.so
zig cc "${CFLAGS[@]}" src/sdsdk_launcher.c -o build/mips/sdsdk
zig cc "${CFLAGS[@]}" src/sddongle_launcher.c -o build/mips/sdDongle

# 3) Pack the reproducible USTAR .tar OTA (MD5-pins sdDongle and libSdCommon.so)
python3 scripts/build_ota.py \
  --stock-dir /path/to/stock-rootfs \
  --mips-dir build/mips \
  --assets-dir build/assets \
  --web-dir web \
  --out build/JOLION_JL1_menu.bin
# (or --stock-tar factory/ax_202503272203CA.bin if you have the update tar instead)

# 4) Flash over the dongle's hotspot; roll back by flashing the stock pack the same way
python3 scripts/flash_ota.py build/JOLION_JL1_menu.bin JOLION_JL1_menu
```

The packer checks the JFFS2 estimate against the 1850 KiB cap (this build is about 400 KiB).

## `TODO(car-tune)` checklist

1. **Touch mapping.** The Jolion is a direct touchscreen (`hidType 4`). The RX350 touch parser is reused unchanged;
   confirm in `/tmp/jolion_menu.log` that the screen is matched and taps land on the right row (`jolion_menu.c`,
   `my_sd_cmdHidMsgProcExt`).
2. **Video.** Confirm the car negotiates `1920x720`, accepts Baseline profile, and that the RX350 "SPS+PPS once" stream
   rule is harmless here (`custom_sr_thread`).
3. **Bluetooth name / SSID.** Car-tested result: the Wi-Fi SSID renders correctly, but the **Bluetooth name came out
   garbled** (not the configured name) on this `AX1800M` / `suding` pack — the name hook (`jolion_name.c`, resolved in
   `libSdCommon.so`) offset needs re-derivation for this pack. `persist.sys.wifi.ssid` is not read here; the SSID
   otherwise follows the Bluetooth name (`sdsdk_launcher.c`).
4. **AirPlay name sync.** Off by default. `AirPlayReceiverSessionStart` struct offsets are carried over and unverified;
   enable with `ap_name_sync=1` in `/usr/data/dongle_config.txt` once CarPlay is confirmed working (reads are fault-proof).

## Contributing

PRs welcome (new car findings, offset corrections for other `AX1800M` packs, translations). Keep profile files generic
to the model, and never commit device identifiers, Bluetooth/Wi-Fi MACs, home network names or factory firmware.
