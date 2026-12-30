# 2021 美版 Lexus RX350 Base 成熟落地方案 (`20261008RX2`)

面向 **2021 款美版雷克萨斯 RX350 Base（8 英寸 `800×480` 触屏 + 中控 Remote Touch 触摸板）** 与 **博易/速鼎 `AX1800M` SPI NOR 盒子**（Ingenic X1600 + AIC8800D80，`platform:AX1800M` / `custom:suding` / `dingdingchuangzhan-smartBox`，默认热点 `smartBox-XXXX`，默认后台 `192.168.1.101`，应用层 `.tar` OTA）的开箱即用方案，已完成多轮真车验证与独立盲审。

> 想适配其他雷克萨斯 / 丰田车型（12.3" 宽屏、ES / NX / IS / UX / Camry / RAV4 等）？参阅 **[雷克萨斯 / 丰田同品牌移植指南](../../docs/PORTING_LEXUS.md)**。

---

## 核心特性

- **零变砖应用层 `.tar` OTA**：所有定制文件仅解压至 `/usr/data/lib/`，完全不动 kernel 与只读 rootfs；原厂 `S32carplay_init` 内置 5 秒看门狗自动兜底，随时可一键回滚原厂 `ax_202610081657.bin`。
- **方案 A 极简悬浮车标交互**：左侧纯黑底悬浮拉丝银 Lexus 徽标 + `Lexus-wireless` 蓝牙标识（零冗余文字），**直接点击 Lexus 车标即可返回雷克萨斯原车界面**（按下时浮现柔和毛玻璃触控反馈）。
- **触屏 + Remote Touch 触摸板 + 按键全兼容**：
  - 8 寸电容触屏（`hidType 4`）：单击直连/原位再点秒撤、长按 1.0 秒弹出 `#FF453A` 原地防误删确认、点击 Lexus 车标回原车；
  - 中控 Remote Touch 触摸板（`hidType 5`）与 D-Pad（`hidType 1`）：滑动首尾循环选行、轻触/按压选中、长按 1.2 秒删设备、Back/Home 键回原车。
- **双层实时手机改名同步（iOS + Android 全覆盖）**：
  - `librx350_name.so` 修补 `sdsdk` `0x0040ebcc`（`beqz` → `b`），每次重连无条件触发 `HCI_Remote_Name_Request (0x0419)` 刷新蓝牙名，不破坏蓝牙配对密钥；
  - `librx350_menu.so` 挂钩 `AirPlayReceiverSessionStart (0x00472b90)`，无线 CarPlay 启动瞬间抓 iOS 真实 `clientName` 权威更新，且禁止蓝牙层旧的泛型 `iPhone` 反向覆盖。
- **Toyota/Lexus `special_count=1` 专有 H.264 规范**：流起始仅送一次 AVCC SPS/PPS + 运行时热补丁 `x264` Profile 为 `baseline`，零黑屏零断流。
- **Apple 暗黑风网页后台（`http://192.168.1.101/`）**：动态读取本机 IP 做 `Host` + `Origin` 防护、USTAR 校验和/路径穿越预检本地刷机、一键回主菜单、设备管理与日志导出。

---

## 方式一：使用 GitHub Release 预编译包（推荐，免装 Zig / Swift）

1. 从 [GitHub Releases](https://github.com/yuanruoyu515/better-carplay-dongle/releases) 下载 `lexus-rx350-2021-us-v2.0.0-20261008RX2.tar.gz` 并解压；
2. 将你自己盒子备份的原厂协议包放到 `factory/ax_202610081657.bin`；
3. 一键打包并刷写：

```bash
python3 scripts/build_ota.py \
  --stock-tar factory/ax_202610081657.bin \
  --mips-dir prebuilt/mips \
  --assets-dir prebuilt/assets \
  --web-dir web \
  --out build/RX350_20261008RX2_menu.bin

# 连上盒子 Wi-Fi（默认 smartBox-XXXX 或 Lexus-wireless，IP 192.168.1.101）
python3 scripts/flash_ota.py build/RX350_20261008RX2_menu.bin RX350_20261008RX2_menu
```

---

## 方式二：从源码完整构建（macOS）

前置依赖：`brew install zig llvm`

```bash
cd profiles/lexus-rx350-2021-us
mkdir -p build/mips build/assets

# 1) 生成 800x480 图标精灵与 4-bit 字库（支持 --ssid / --logo 自定义）
swift scripts/build_assets.swift \
  --ssid "Lexus-wireless" \
  --logo "assets/lexus_emblem.png" \
  --crop-ratio 0.60 \
  --out "build/assets"

# 2) 交叉编译 MIPS32r2 硬浮点动态库与安全启动器（GLIBC 2.17）
CFLAGS=(-target mipsel-linux-gnueabihf.2.17 -mcpu=mips32r2 -O2 -s -Wall -Wextra)
zig cc "${CFLAGS[@]}" -shared -fPIC src/rx350_name.c -ldl -o build/mips/librx350_name.so
zig cc "${CFLAGS[@]}" -shared -fPIC src/rx350_menu.c -lpthread -ldl -lm -o build/mips/librx350_menu.so
zig cc "${CFLAGS[@]}" src/sdsdk_launcher.c -o build/mips/sdsdk
zig cc "${CFLAGS[@]}" src/sddongle_launcher.c -o build/mips/sdDongle

# 3) 打包可复现 USTAR .tar OTA（需自备原厂协议包 factory/ax_202610081657.bin）
python3 scripts/build_ota.py \
  --stock-tar factory/ax_202610081657.bin \
  --mips-dir build/mips \
  --assets-dir build/assets \
  --web-dir web \
  --out build/RX350_20261008RX2_menu.bin

# 4) 离线刷写与随时无损回滚
python3 scripts/flash_ota.py build/RX350_20261008RX2_menu.bin RX350_20261008RX2_menu
# 回滚原厂：
# python3 scripts/flash_ota.py factory/ax_202610081657.bin ax_202610081657
```
