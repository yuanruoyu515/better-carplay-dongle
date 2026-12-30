<div align="center">

<img src="docs/images/hero-banner.png" alt="Mazda Wireless Bridge — Custom Dual-Protocol CarPlay & Android Auto Firmware" width="100%" />

# Mazda Wireless Bridge

**把单协议无线 CarPlay 盒子（Boyi AX1800 / Ingenic X1600）逆向改造为「双协议 CarPlay + Android Auto + 原生 Apple 风格多设备直连选单」的开源定制固件方案**

[![Real Car Verified](https://img.shields.io/badge/Real%20Car%20Tested-2023%20Mazda%20CX--5%20%E2%9C%93-30D158?style=flat-square&logo=mazda&logoColor=white)](#真车实测验证2023-mazda-cx-5)
[![Dual Protocol](https://img.shields.io/badge/Protocols-Wireless%20CarPlay%20%2B%20Android%20Auto-0A84FF?style=flat-square)](#核心特性)
[![Platform](https://img.shields.io/badge/Platform-Ingenic%20X1600%20MIPS32r2%20%2F%20Boyi%20AX1800-1C1C1E?style=flat-square)](#适用硬件与移植扩展)
[![Firmware](https://img.shields.io/badge/Verified%20Build-202603131337MZ17-F5F5F7?style=flat-square)](#快速构建与刷写)
[![License](https://img.shields.io/badge/License-MIT-636366?style=flat-square)](LICENSE)

[核心特性](#核心特性) · [真车实测](#真车实测验证2023-mazda-cx-5) · [界面预览](#车机界面与交互状态) · [网页后台](#apple-暗黑风网页管理后台) · [构建与刷写](#快速构建与刷写) · [移植到其他马自达/盒子](docs/PORTING.md) · [技术架构](docs/ARCHITECTURE.md)

</div>

---

## 项目缘起

市面上一大批基于 **深圳博易（Boyi `AX1800` / `boyiC` / `192.168.18.9`）+ 君正 Ingenic X1600 MIPS32r2** 的无线 CarPlay 适配器（例如 Jemluse、Vnilrgle BY969C/D 等）：

- 出厂硬件本身同时具备无线 CarPlay 与无线 Android Auto 能力，却在启动脚本里被写死成 `box_type=cp`；
- 原厂等待界面简陋，没有面向马自达中控旋钮优化，且在苹果 / 安卓双机切换时经常互相抢连、必须手动点两次蓝牙甚至拔插重启；
- Android Auto 断开后不会自动回到选单，另一台 iPhone 也无法接管。

本项目通过 **`LD_PRELOAD` 非破坏性注入 + 设备端原生渲染/编码 + A/B 分区安全 OTA**，在不修改内核、不拆机焊串口、**100% 支持一键回滚原厂固件**的前提下，把普通无线 CarPlay 盒子升级为一套真正顺手的车载双协议桥接系统。

> **免责声明**：本仓库仅提供开源源码、构建脚本与逆向文档，**不包含任何厂商闭源固件或专有二进制文件**。请在充分备份自己设备的原厂固件后再进行研究与刷写。

---

## 真车实测验证（2023 Mazda CX-5）

所有核心链路均在 **2023 款马自达 CX-5（10.25 英寸 `1280×480` Mazda Connect 车机，纯中控旋钮操作）** 上完成多轮实车验证，表现稳定完美：

| 测试项 | 实车结果 | 说明 |
| :--- | :---: | :--- |
| **点火自动抢屏进选单** | **通过** | 主线程 Hook `getScreenModeFromInitMode`，冷启动自动弹出纯黑设备选单，无需手动点 CarPlay |
| **中控旋钮交互（含首尾循环）** | **通过** | 顺/逆时针首尾循环遍历，连续快旋零黑屏、零卡死 |
| **CarPlay + Android Auto 双协议直连** | **通过** | 实测多台 iPhone（无线 CarPlay）与 Honor（无线 Android Auto）均无需掏手机，旋钮点选直接从口袋主动唤起 |
| **统一 MRU 最近使用排序** | **通过** | 不再区分 CarPlay / Android Auto，最近连接过的设备自动置顶，列表实时自动记忆 |
| **原位再按秒撤（打断连接 / 配对）** | **通过** | 手滑点错设备或配对模式时原位再短按一次，四层联动（`AT#CD` + `AT#P0` + 锁 `sdsdk` 回拨 + `wpa_cli` 踢 Wi-Fi）彻底截停 |
| **1.2 秒长按原地移除设备** | **通过** | 长按任意已保存设备弹出克制 `#FF453A` 警示与「再按移除」，5s 超时或旋转旋钮自动取消 |
| **新设备配对防旧机抢连** | **通过** | 进入 `+ 连接其他设备` 后自动屏蔽列表中已有手机的蓝牙抢连，专等新机；断开后新机立刻出现在列表 |
| **Android Auto 断开自动回选单** | **通过** | 独立父进程看门狗（12s / 20s 宽限期）在 AA 真正断开后自动重置并切回设备选单 |
| **原车 GPS 透传与音频同步** | **通过** | 完整保留原厂 iAP2 GNSS 透传（`get_cargps:0`）与音频延时调节 |
| **蓝牙名称与 Android 车载图标** | **通过** | 蓝牙与 5 GHz Wi-Fi 统一命名为 `Mazda-wireless`，补丁 CoD 为 `0x240420`（车载音频），安卓端正确显示汽车图标 |
| **64 MiB 内存稳定 & 安全回滚** | **通过** | 空闲 12s / 进入实况自动释放 `x264` 与画布约 12 MB RAM；双轮独立代码盲审清零 Critical/High 风险；支持原厂 A/B 一键回滚 |

---

## 车机界面与交互状态

界面遵循纯黑 OLED 极简美学与 Apple 交互规范（克制的无彩色层级、`#FF453A` 仅用于破坏性操作），由盒子端 CPU 实时渲染并通过原厂 `libsdvenc.so`（动态热补丁为 **Baseline Profile 3.1** 以兼容马自达解码器）编码为纯 IDR 帧缓存输出：

<img src="docs/images/ui-states-showcase.png" alt="4 Core On-Device UI States" width="100%" />

### 旋钮操作速查

- **旋转旋钮**：在已保存的最近 3 台设备与 `+ 连接其他设备` 之间切换（支持**首尾循环**）。
- **短按选中**：主动向该设备的蓝牙 MAC 发起定向连接（iPhone 走 CarPlay，Android 走一次性 AA 启动）。
- **连接 / 配对中再短按原行**：立即**取消连接 / 退出配对**并恢复彻底静默待机（防手滑后悔药）。
- **长按任意已保存设备 1.2 秒**：原地亮起红色 `再按移除`，5 秒内再短按即可删除，旋转旋钮自动取消。

---

## Apple 暗黑风网页管理后台

连接 `Mazda-wireless` 热点后访问 `http://192.168.18.9/`，即可打开完全零外部依赖（离线车内可用）的纯黑管理控制台：

<img src="docs/images/web-admin-preview.png" alt="Apple Dark Mode Web Admin Console" width="100%" />

- **一键强制回到主菜单**：顶部醒目按钮调用 `POST /cgi-bin/return_menu.cgi`（带 `Host` 白名单与同源校验），一键重置通道并重启进入车机选单。
- **已保存设备管理**：直接查看全部历史记录（最多 8 台），支持原生 `<dialog>` 确认弹窗移除设备。
- **完整保留原厂 7 项设置**：音频流模式（CD/DVD）、音频延时（400–1000ms）、5 GHz 热点频段、启动延时、强制显示、后台模式、同步车机 GPS。
- **浏览器本地安全刷机（`.bin`）**：上传前在浏览器端自动校验 AX1800 128 KiB 头部、分区顺序、`hsqs` SquashFS 魔数与整包 `ota_img_packet_md5`，同时调用 Screen Wake Lock 防止手机锁屏中断。
- **一键导出诊断日志 ZIP** 与 **恢复出厂设置**。

---

## 系统架构一览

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

    Dongle <-->|"USB CarPlay / iAP2 + HID Rotary + GPS"| HU["2023 Mazda CX-5 Head Unit"]
```

完整逆向细节（x264 Baseline 热补丁、H.264 4 字节起始码规范化、`findH264StartCode` 越界零填充规避、四层取消联动、内存释放与双轮盲审加固）请参阅 **[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)**。

---

## 适用硬件与移植扩展

本项目不仅适用于 **2023 Mazda CX-5 + Jemluse（Boyi AX1800）**，也专门整理了移植指南和自动符号查找工具，方便社区适配到**其他马自达车型**及**其他同平台无线盒子**：

| 适配维度 | 支持方式 | 参考文档 |
| :--- | :--- | :--- |
| **其他马自达车型**（Mazda3 / CX-30 / CX-50 / CX-60 / CX-9 / MX-5） | 调整 `src/mazda_render_v4.h` 画布分辨率（`800×480` / `1280×480` / `1920×720`）即可复用全部逻辑 | [PORTING.md §1](docs/PORTING.md#1-适配其他马自达车型与分辨率) |
| **其他汽车品牌** | 替换 `assets/mazda_clean.svg` 与 `--ssid` 参数重新生成资源包 | [PORTING.md §2](docs/PORTING.md#2-自定义品牌图标蓝牙名与文案) |
| **其他 Boyi AX1800 / `192.168.18.9` 盒子**（Jemluse、Vnilrgle BY969C/D 等） | 运行 `scripts/find_offsets.py` 核对 `sdDongle` / `sdsdk` / `libsdvenc.so` 偏移 | [PORTING.md §3](docs/PORTING.md#3-适配不同固件版本或其他-boyi--ax1800-盒子) |

---

## 快速构建与刷写

### 环境依赖（macOS）

```bash
brew install zig squashfs llvm
```

### 1. 准备你自己的原厂固件备份

将自己盒子的原厂固件包放到 `factory/factory_original.bin`（本仓库不包含原厂闭源固件），并解包出内核与文件系统：

```bash
mkdir -p factory
# 1) 提取前 128 KiB 头部确认 kernel 大小（以 3088448 字节为例）
head -c 512 factory/factory_original.bin
dd if=factory/factory_original.bin of=factory/xImage bs=1 skip=131072 count=3088448
dd if=factory/factory_original.bin of=factory/rootfs.squashfs bs=1 skip=$((131072 + 3088448))
unsquashfs -d factory/rootfs factory/rootfs.squashfs

# 2) 检查符号与指令偏移是否匹配本仓库默认目标（202603131337C）
python3 scripts/find_offsets.py factory/rootfs
```

### 2. 编译 MIPS32r2 动态库、资源包并打包 OTA

```bash
mkdir -p build/mips

# 1) 生成车机 UI 资源与字体图集（可按需自定义 --ssid 和 --logo）
swift scripts/build_assets.swift --ssid "Mazda-wireless" --logo "assets/mazda_clean.svg"

# 2) 交叉编译 MIPS32r2 Hard-Float 共享库（GLIBC 2.22 兼容）
zig cc -target mipsel-linux-gnueabihf.2.22 -mcpu=mips32r2 -shared -fPIC -O2 -s -Wall -Wextra \
  src/mazda_name.c -o build/mips/libmazda_name.so -ldl

zig cc -target mipsel-linux-gnueabihf.2.22 -mcpu=mips32r2 -shared -fPIC -O2 -s -Wall -Wextra \
  src/mazda_menu.c -o build/mips/libmazda_menu.so -lpthread -ldl -lm

# 3) 打包带 bit-exact CRC 自检的 A/B OTA 镜像
python3 scripts/build_ota.py \
  --factory-ota factory/factory_original.bin \
  --rootfs factory/rootfs \
  --ximage factory/xImage \
  --version 202603131337MZ17 \
  --ssid Mazda-wireless \
  --out build/BY_202603131337MZ17_menu.bin
```

### 3. 刷入盒子（离线可用）与一键回滚

将盒子插在纯供电 USB 口或电脑 USB 口，Mac 连上盒子 Wi-Fi 热点后执行：

```bash
python3 scripts/flash_ota.py build/BY_202603131337MZ17_menu.bin BY_202603131337MZ17_menu
```

重启约 15 秒后校验版本号：

```bash
curl --noproxy '*' -s http://192.168.18.9/cgi-bin/getversion.cgi | head -n 5
```

如需**无损回滚原厂固件**，只需用同一个脚本刷回你的原厂备份包：

```bash
python3 scripts/flash_ota.py factory/factory_original.bin BY_factory_rollback
```

---

## 目录结构

```text
mazda-wireless-bridge/
├── src/
│   ├── mazda_menu.c          # sdDongle LD_PRELOAD：选单状态机、HID、定向 BT/Wi-Fi 拦截、x264 编码、AA 看门狗
│   ├── mazda_render_v4.h     # 设备端 RGBA SDF 渲染器与 UTF-8 4-bit 字体/精灵混合器
│   └── mazda_name.c          # sdsdk LD_PRELOAD：纯净蓝牙/Wi-Fi 名、车载 CoD 补丁、定向 MAC 回连
├── web/
│   ├── index.html            # 零依赖 Apple 暗黑风管理后台（含本地 OTA 头部/MD5 校验）
│   ├── return_menu.cgi       # 强制回到主菜单 CGI（POST + Host/Origin 校验）
│   └── devices.cgi           # 已保存设备查询与移除 CGI
├── scripts/
│   ├── build_assets.swift    # macOS 图标与字体图集生成器
│   ├── build_ota.py          # 可复现 AX1800 OTA 打包器（含 CRC 自检与 MIPS ELF 校验）
│   ├── flash_ota.py          # 离线分块 OTA 刷写工具
│   └── find_offsets.py       # 跨版本/跨盒子符号偏移探测助手
├── assets/                   # 马自达银标 SVG 与协议图标
└── docs/
    ├── ARCHITECTURE.md       # 逆向工程与系统架构详述
    ├── PORTING.md            # 其他马自达车型与其他盒子移植指南
    └── images/               # README 视觉预览图
```

---

## 许可证与致谢

- 代码与文档采用 [MIT License](LICENSE) 开源。
- 仅用于个人自有硬件的逆向学习与体验优化；请尊重各品牌商标与软件许可，切勿直接分发厂商闭源固件。
- Author: **[@yuanruoyu515](https://github.com/yuanruoyu515)**
