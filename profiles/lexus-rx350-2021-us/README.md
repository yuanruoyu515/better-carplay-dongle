# 2021 美版 Lexus RX350 Base 成熟落地方案 (`20261008RX4`)

面向 **2021 款美版雷克萨斯 RX350 Base（8 英寸 `800×480` 触屏 + 中控 Remote Touch 触摸板）** 与 **博易/速鼎 `AX1800M` SPI NOR 盒子**（Ingenic X1600 + AIC8800D80，`platform:AX1800M` / `custom:suding` / `dingdingchuangzhan-smartBox`，默认热点 `smartBox-XXXX`，默认后台 `192.168.1.101`，应用层 `.tar` OTA）的开箱即用方案，已完成多轮真车验证与独立盲审。

> 想适配其他雷克萨斯 / 丰田车型（12.3" 宽屏、ES / NX / IS / UX / Camry / RAV4 等）？参阅 **[雷克萨斯 / 丰田同品牌移植指南](../../docs/PORTING_LEXUS.md)**。

---

## 核心特性

- **支持零变砖应用层 `.tar` OTA**：所有定制文件仅解压至 `/usr/data/lib/`，不动 kernel 与只读 rootfs；原厂 `S32carplay_init` 内置 5 秒看门狗自动兜底，随时可一键回滚原厂 `ax_202610081657.bin`。
- **支持现代简约悬浮车标交互**：左侧纯黑底悬浮拉丝银 Lexus 徽标 + `Lexus-wireless` 蓝牙标识（零冗余文字），**直接点击 Lexus 车标即可返回雷克萨斯原车界面**（按下时呈现柔和毛玻璃触控反馈）。
- **支持触屏 + Remote Touch 触摸板 + 按键全方式操控**：
  - 8 寸电容触屏（`hidType 4`）：单击直连/原位再点秒撤、长按 1.0 秒进入原地移除确认、点击 Lexus 车标回原车；
  - 中控 Remote Touch 触摸板（`hidType 5`）与 D-Pad（`hidType 1`）：滑动首尾循环选行、轻触/按压选中、长按 1.2 秒删设备、Back/Home 键回原车。
- **支持双层实时设备名同步（iOS + Android 全覆盖）**：
  - 蓝牙层支持每次重连自动刷新远程蓝牙名（`HCI_Remote_Name_Request`），保留蓝牙配对密钥；
  - CarPlay 层支持启动时直接同步 iOS 实时 `clientName`，保持列表名称始终最新。
- **支持 Toyota/Lexus `special_count=1` 专有 H.264 输出规范**：流起始仅送一次 AVCC SPS/PPS + Baseline Profile 实时编码，画面稳定流畅。
- **内置现代简约暗黑网页后台（`http://192.168.1.101/`，部分批次为 `192.168.200.1`）**：支持中/英双语自动识别与右上角地球图标一键切换、三档运行模式切换（双协议选单 / 单模式 CarPlay 复用已存 Apple 设备列表 / 单模式 Android Auto）、开机 5–30s 原位环形倒计时自动连接上次设备、动态 IP 校验、USTAR 预检本地刷机、一键回主菜单、设备管理与日志导出。

---

## 方式一：使用 GitHub Release 预编译包（推荐，免装 Zig / Swift）

1. 从 [GitHub Releases](https://github.com/yuanruoyu515/better-carplay-dongle/releases) 下载 `lexus-rx350-2021-us-v2.2.0-20261008RX4.tar.gz` 并解压；
2. 将你自己盒子备份的原厂协议包放到 `factory/ax_202610081657.bin`；
3. 一键打包并刷写：

```bash
python3 scripts/build_ota.py \
  --stock-tar factory/ax_202610081657.bin \
  --mips-dir prebuilt/mips \
  --assets-dir prebuilt/assets \
  --web-dir web \
  --out build/RX350_20261008RX4_menu.bin

# 连上盒子 Wi-Fi（默认 smartBox-XXXX 或 Lexus-wireless，IP 192.168.1.101）
python3 scripts/flash_ota.py build/RX350_20261008RX4_menu.bin RX350_20261008RX4_menu
```

---

## 方式二：从源码完整构建（macOS / Linux）

前置依赖：macOS 为 `brew install zig llvm`；Linux 需要 Zig、Pillow 与 Inter / Noto Sans CJK 字体（安装命令见 [`tools/build_assets.py`](../../tools/build_assets.py) 开头的注释）。

```bash
cd profiles/lexus-rx350-2021-us
mkdir -p build/mips build/assets

# 1) 生成 800x480 图标精灵与 4-bit 字库（支持 --ssid / --logo / --lang en / --no-cjk 自定义）
swift scripts/build_assets.swift \
  --ssid "Lexus-wireless" \
  --logo "assets/lexus_emblem.png" \
  --crop-ratio 0.60 \
  --out "build/assets"
# Linux：把上面的 `swift scripts/build_assets.swift` 换成 `python3 ../../tools/build_assets.py`，参数相同
# （使用 Inter / Noto Sans CJK 字体，字形与 macOS 版略有差异）

# 2) 交叉编译 MIPS32r2 硬浮点动态库与安全启动器（GLIBC 2.17）
CFLAGS=(-target mipsel-linux-gnueabihf.2.17 -mcpu=mips32r2 -O2 -s -Wall -Wextra)
zig cc "${CFLAGS[@]}" -shared -fPIC src/rx350_name.c -ldl -o build/mips/librx350_name.so
zig cc "${CFLAGS[@]}" -shared -fPIC src/rx350_menu.c -lpthread -ldl -lm -o build/mips/librx350_menu.so
zig cc "${CFLAGS[@]}" src/sdsdk_launcher.c -o build/mips/sdsdk
zig cc "${CFLAGS[@]}" src/sddongle_launcher.c -o build/mips/sdDongle

# 3) 打包可复现 USTAR .tar OTA（支持 --stock-tar 或已解包的 --stock-dir 目录）
python3 scripts/build_ota.py \
  --stock-tar factory/ax_202610081657.bin \
  --mips-dir build/mips \
  --assets-dir build/assets \
  --web-dir web \
  --out build/RX350_20261008RX4_menu.bin

# 4) 离线刷写与随时无损回滚（若盒子后台为 192.168.200.1，加 RX350_HOST=192.168.200.1）
python3 scripts/flash_ota.py build/RX350_20261008RX4_menu.bin RX350_20261008RX4_menu
# 回滚原厂：
# python3 scripts/flash_ota.py factory/ax_202610081657.bin ax_202610081657
```
