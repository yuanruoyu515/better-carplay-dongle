# 2023 美版 Mazda CX-5 成熟落地方案 (`202603131337MZ20`)

面向 **2023 款美版马自达 CX-5（10.25 英寸 `1280×480` Mazda Connect 宽屏，纯中控 Commander 旋钮）** 与 **博易 `AX1800` SPI NAND 盒子**（Ingenic X1600，实测为 Jemluse `CTT168-1` / 博易 `BY969D` 同平台，`platform:AX1800` / `custom:boyiC`，默认后台 `192.168.18.9`，A/B 分区 SquashFS OTA）的开箱即用方案，已完成多轮真车验证与双轮独立盲审。

> 想适配其他马自达车型（Mazda3 / CX-30 / CX-50 / CX-60 / MX-5 等）？参阅 **[马自达同品牌移植指南](../../docs/PORTING.md)**。

---

## 核心特性

- **支持无线 CarPlay + 无线 Android Auto 双协议**：完整启用 `cp_aa` 双协议，配合一次性 `.next_boot_aa` 启动机制与断连自动回选单，多机切换顺畅稳定。
- **内置现代简约纯黑 `1280×480` 多设备选单**：支持统一 MRU 最近使用排序（CarPlay 与 Android Auto 合并置顶）、旋钮首尾循环、原位再按四层秒撤、1.2 秒长按原地移除、新设备独立配对模式。
- **支持定向蓝牙主动唤起与双层实时设备名同步**：按目标蓝牙 MAC 从口袋直接唤起指定手机，并将蓝牙 CoD 设为车载音频（`0x240420`）；同时支持蓝牙层重连自动刷新远程蓝牙名与 CarPlay 层直读 iOS 实时 `clientName`，手机改名后自动同步。
- **内置现代简约暗黑网页后台（`http://192.168.18.9/`）**：支持中/英双语自动识别与右上角地球图标一键切换、三档运行模式切换（双协议选单 / 单模式 CarPlay 复用已存 Apple 设备列表 / 单模式 Android Auto）、开机 5–30s 原位环形倒计时自动连接上次设备、128 KiB 头 + `hsqs` 魔数 + 整包 MD5 浏览器本地预检刷机、一键回主菜单、设备管理与原厂 7 项设置保留。
- **支持 A/B 分区安全回滚**：所有刷写仅写备用分区，随时可用原厂 `.bin` 无损回滚。

---

## 方式一：使用 GitHub Release 预编译包（推荐，免装 Zig / Swift）

1. 从 [GitHub Releases](https://github.com/yuanruoyu515/better-carplay-dongle/releases) 下载 `mazda-cx5-2023-us-v2.2.0-202603131337MZ20.tar.gz` 并解压；
2. 将你自己盒子备份的原厂固件放到 `factory/BY_202603131337.bin` 并解包：

```bash
dd if=factory/BY_202603131337.bin of=factory/xImage bs=1 skip=131072 count=3088448
dd if=factory/BY_202603131337.bin of=factory/rootfs.squashfs bs=1 skip=$((131072 + 3088448))
unsquashfs -d factory/rootfs factory/rootfs.squashfs

# 将预编译产物复制到 build/ 后直接打包 OTA
mkdir -p build
cp -R prebuilt/mips build/mips
cp -R prebuilt/v4_assets build/v4_assets

python3 scripts/build_ota.py \
  --factory-ota factory/BY_202603131337.bin \
  --rootfs factory/rootfs \
  --ximage factory/xImage \
  --version 202603131337MZ20 \
  --ssid Mazda-wireless \
  --out build/BY_202603131337MZ20_menu.bin

# 连上盒子 Wi-Fi（192.168.18.9）离线刷写
python3 scripts/flash_ota.py build/BY_202603131337MZ20_menu.bin BY_202603131337MZ20_menu
```

---

## 方式二：从源码完整构建（macOS / Linux）

前置依赖：macOS 为 `brew install zig squashfs llvm`；Linux 需要 Zig、squashfs-tools、Pillow、Inter / Noto Sans CJK 字体与 `rsvg-convert`（安装命令见 [`tools/build_assets.py`](../../tools/build_assets.py) 开头的注释）。

```bash
cd profiles/mazda-cx5-2023-us
mkdir -p build/mips

# 1) 生成 1280x480 图标精灵与 4-bit 字库（支持 --lang en / --no-cjk 自定义）
swift scripts/build_assets.swift --ssid "Mazda-wireless" --logo "assets/mazda_clean.svg"
# Linux：把上面的 `swift scripts/build_assets.swift` 换成 `python3 ../../tools/build_assets.py`，参数相同
# （使用 Inter / Noto Sans CJK 字体，字形与 macOS 版略有差异）

# 2) 交叉编译 MIPS32r2 硬浮点动态库（GLIBC 2.22）
zig cc -target mipsel-linux-gnueabihf.2.22 -mcpu=mips32r2 -shared -fPIC -O2 -s -Wall -Wextra \
  src/mazda_name.c -o build/mips/libmazda_name.so -ldl

zig cc -target mipsel-linux-gnueabihf.2.22 -mcpu=mips32r2 -shared -fPIC -O2 -s -Wall -Wextra \
  src/mazda_menu.c -o build/mips/libmazda_menu.so -lpthread -ldl -lm

# 3) 打包 CRC 自检通过的 A/B OTA 镜像并刷写
python3 scripts/build_ota.py \
  --factory-ota factory/BY_202603131337.bin \
  --rootfs factory/rootfs \
  --ximage factory/xImage \
  --version 202603131337MZ20 \
  --ssid Mazda-wireless \
  --out build/BY_202603131337MZ20_menu.bin

python3 scripts/flash_ota.py build/BY_202603131337MZ20_menu.bin BY_202603131337MZ20_menu
```
