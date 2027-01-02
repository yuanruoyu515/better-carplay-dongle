<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/banner-dark.png" />
  <source media="(prefers-color-scheme: light)" srcset="docs/images/banner-light.png" />
  <img src="docs/images/banner-light.png" alt="Better CarPlay Dongle — 开源双协议 CarPlay & Android Auto 定制固件" width="100%" />
</picture>

# Better CarPlay Dongle

**把普通无线 CarPlay 盒子（Boyi / Suding AX1800 & AX1800M · Ingenic X1600）改造为「双协议 CarPlay + Android Auto + 现代简约纯黑多设备直连选单」的开源定制固件方案**

<p>
  <strong>简体中文</strong> &nbsp;|&nbsp; <a href="README.en.md">English</a>
</p>

[![Mazda Verified](https://img.shields.io/badge/Real%20Car%20Tested-2023%20Mazda%20CX--5%20(US)%20%E2%9C%93-30D158?style=flat-square&logo=mazda&logoColor=white)](profiles/mazda-cx5-2023-us/)
[![Lexus Verified](https://img.shields.io/badge/Real%20Car%20Tested-2021%20Lexus%20RX350%20Base%20(US)%20%E2%9C%93-30D158?style=flat-square)](profiles/lexus-rx350-2021-us/)
[![Jolion AA Tested](https://img.shields.io/badge/AA%20Car--Tested-2024%20GWM%20Haval%20Jolion%20Pro%20(AU)%20%E2%9C%93-30D158?style=flat-square)](profiles/gwm-haval-jolion-2024-au/)
[![Dual Protocol](https://img.shields.io/badge/Protocols-Wireless%20CarPlay%20%2B%20Android%20Auto-0A84FF?style=flat-square)](#核心特性)
[![Release](https://img.shields.io/badge/Release-v2.2.0%20(MZ20%20%2B%20RX4)-F5F5F7?style=flat-square)](#两套开箱即用成熟方案)
[![License](https://img.shields.io/badge/License-MIT-636366?style=flat-square)](LICENSE)

[两套成熟方案](#两套开箱即用成熟方案) · [雷克萨斯 RX350 方案](#方案一2021-美版-lexus-rx350-baserx4) · [马自达 CX-5 方案](#方案二2023-美版-mazda-cx-5mz20) · [网页后台](#现代简约暗黑网页管理后台) · [其他车型与品牌移植](#同品牌及其他品牌车型移植指南) · [技术架构](docs/ARCHITECTURE.md)

</div>

---

## 项目缘起

市面上一大批基于 **深圳博易 / 速鼎（Boyi `AX1800` NAND & `AX1800M` SPI NOR）+ 君正 Ingenic X1600 MIPS32r2** 的无线 CarPlay 适配器，硬件本身支持无线 CarPlay 与无线 Android Auto，但原厂固件在多机切换体验、界面质感与交互适配上仍有很大提升空间。

**Better CarPlay Dongle** 通过 **非破坏性 `LD_PRELOAD` 注入 + 设备端原生渲染/x264 编码 + 安全可回滚 OTA**，无需拆机或改内核，提供美观现代简约的车机选单、双协议多设备直连与离线暗黑网页后台。项目现已沉淀出 **两套均完成实车验证、可直接套用的成熟车型方案**，并附带两大品牌全系车型的完整移植指南。

> **免责声明**：本仓库及 GitHub Releases 仅提供开源源码、自编译开源插件/资源包、构建与刷写脚本及文档，**不包含任何厂商闭源固件或专有二进制文件**。刷写前请务必备份自己设备的原厂固件。

---

## 两套开箱即用成熟方案

在 [GitHub Releases (`v2.2.0`)](https://github.com/yuanruoyu515/better-carplay-dongle/releases) 中均提供 **免装编译器的预编译套件**（自备原厂备份包即可 1 分钟打包刷入），源码分别独立归档在 `profiles/` 下：

| 对比维度 | **2021 美版 Lexus RX350 Base (`20261008RX4`)** | **2023 美版 Mazda CX-5 (`202603131337MZ20`)** | **2024 澳版 GWM Haval Jolion Pro (`JL2`)** |
| :--- | :--- | :--- | :--- |
| **方案目录** | [`profiles/lexus-rx350-2021-us/`](profiles/lexus-rx350-2021-us/) | [`profiles/mazda-cx5-2023-us/`](profiles/mazda-cx5-2023-us/) | [`profiles/gwm-haval-jolion-2024-au/`](profiles/gwm-haval-jolion-2024-au/) |
| **实车验证状态** | **真车验证通过 ✓**（多轮实车 + 独立代码盲审） | **真车验证通过 ✓**（多轮实车 + 双轮独立盲审） | **Android Auto 实车验证通过 ✓**<br>CarPlay 尚未实车验证 |
| **车机屏幕** | 8 英寸 **`800 × 480 @ 30fps`**（Toyota `special_count=1`） | 10.25 英寸 **`1280 × 480`** Mazda Connect | 12.3 英寸 **`1920 × 720`**（Harman `GWMV2HH`） |
| **交互方式** | **直触屏 + Remote Touch 触摸板 + 方向键/按键**<br>直接点悬浮 **Lexus 车标** 回原车界面（无冗余文字） | **纯中控 Commander 旋钮**<br>顺/逆时针首尾循环遍历 | **直触屏**<br>点悬浮 **Haval 车标** 回原车界面 |
| **实测盒子硬件（底层）** | **Boyi/Suding `AX1800M` SPI NOR**（Ingenic X1600 + AIC8800D80，`custom:suding` / `dingdingchuangzhan-smartBox`，原厂默认热点 `smartBox-XXXX`，后台 `192.168.1.101`，刷后热点 `Lexus-wireless`） | **Boyi `AX1800` SPI NAND**（Ingenic X1600，Jemluse `CTT168-1` / 博易 `BY969D` 等，`custom:boyiC`，原厂后台 `192.168.18.9`，刷后热点 `Mazda-wireless`） | **Boyi/Suding `AX1800M` SPI NOR，拆分动态库版本 `202503272203CA`**（`custom:suding`，后台 `192.168.1.101` 或 `192.168.200.1`，刷后热点 `Haval-wireless`） |
| **OTA 刷写机制** | **纯应用层 USTAR `.tar`**（仅解压 `/usr/data/lib/`，0% 变砖风险） | **A/B 双分区 SquashFS 镜像**（100% 支持原厂回滚） | **纯应用层 USTAR `.tar`**（仅解压 `/usr/data/lib/`） |
| **核心能力** | 支持无线 CarPlay + Android Auto 双协议、统一 MRU 排序、原位再点秒撤、1.0s 长按删设备、**蓝牙与 CarPlay 双层实时设备名同步**、AA 断连自动回选单 | 支持无线 CarPlay + Android Auto 双协议、统一 MRU 排序、旋钮首尾循环、四层原位秒撤、1.2s 长按删设备、**蓝牙与 CarPlay 双层实时设备名同步**、AA 断连自动回选单、原车 GPS 透传 | 移植自 RX350 方案的双协议选单，Hook 地址运行时解析；CarPlay 实时设备名同步默认关闭、可选开启 |
| **同品牌移植指南** | **[雷克萨斯 / 丰田全系移植指南](docs/PORTING_LEXUS.md)** | **[马自达全系移植指南](docs/PORTING.md)** | [偏移对照表](profiles/gwm-haval-jolion-2024-au/OFFSETS_JOLION.md) |

---

## 方案一：2021 美版 Lexus RX350 Base（`RX4`）

专为 **2021 美版雷克萨斯 RX350 Base（8 寸触屏 + 中控 Remote Touch 触摸板）** 与 **AX1800M SPI NOR（`192.168.1.101`）** 打造：

<img src="docs/images/rx350-ui-states-zh.png" alt="2021 美版 Lexus RX350 Base 车机端 4 种交互状态" width="100%" />

- **支持极简悬浮车标直返原车**：纯黑底悬浮拉丝银 Lexus 徽标，零冗余说明文字；手指轻点车标呈现柔和毛玻璃按压反馈，松手直接返回雷克萨斯原车系统。
- **支持实时设备名同步**：同时接入蓝牙层远程名刷新（保留配对密钥）与 CarPlay 会话实时设备名读取，iPhone 与 Android 修改设备名后重连即自动更新。
- **支持零变砖应用层 `.tar` OTA**：仅写入 `/usr/data/lib/`，不动内核与只读 rootfs，完整构建与刷写说明见 **[profiles/lexus-rx350-2021-us/README.md](profiles/lexus-rx350-2021-us/README.md)**。

---

## 方案二：2023 美版 Mazda CX-5（`MZ20`）

专为 **2023 美版马自达 CX-5（10.25 寸 `1280×480` 宽屏，纯中控 Commander 旋钮）** 与 **Boyi AX1800 SPI NAND（`192.168.18.9`）** 打造：

<img src="docs/images/ui-states-zh.png" alt="2023 美版 Mazda CX-5 车机端 4 种交互状态" width="100%" />

- **支持无线 CarPlay + Android Auto 双协议直连**：完整支持 `cp_aa` 双协议，配合一次性 AA 启动与断连自动回选单，顺畅切换多台 iPhone 与 Android 手机。
- **支持纯旋钮流畅操控与实时设备名同步**：支持旋钮首尾循环遍历、原位再按四层秒撤、1.2 秒长按原地移除、蓝牙与 CarPlay 双层实时设备名同步，并完整保留原车 GPS 透传。
- **支持 A/B 安全分区回滚**：完整构建与刷写说明见 **[profiles/mazda-cx5-2023-us/README.md](profiles/mazda-cx5-2023-us/README.md)**。

---

## 现代简约暗黑网页管理后台

两套方案均内置零外部依赖、离线车内可用的现代简约暗黑管理后台，支持**中 / 英双语自动识别与右上角地球图标一键切换**（后台 IP 由**盒子硬件本身**决定，与车型无关：**`AX1800` NAND 盒子为 `http://192.168.18.9/`**，**`AX1800M` SPI NOR 盒子通常为 `http://192.168.1.101/`**，部分批次为 `http://192.168.200.1/`）：

<img src="docs/images/web-console-preview.png" alt="Better CarPlay Dongle 现代简约暗黑网页控制台" width="100%" />

- **支持一键强制回到主菜单**（`POST /cgi-bin/return_menu.cgi`，内置 `Host` 与同源校验）
- **支持运行模式切换**（`GET/POST /cgi-bin/config.cgi`）：采用三档分段直点切换，可在 **双协议选单（默认）**、**单模式 CarPlay**（直接复用已保存的 Apple 设备列表并屏蔽 Android，0 台已存 iPhone 时降级为极简单卡；雷克萨斯方案点击车标仍可返回原车）与 **单模式 Android Auto**（直接进入原生 Android Auto，切换前弹出确认提醒，随时可连热点在后台切回）间自由切换
- **支持开机延时自动连接上次设备**：提供 `关闭 / 5s / 10s / 15s / 20s / 30s` 档位自选，Row 0 右侧显示原位环形倒计时与居中秒数并在归零瞬间无缝切换为连接动画；延时期间任意车机旋钮、触屏或触摸板操作即刻取消本次自动连接
- **支持已保存设备管理**（原生 `<dialog>` 确认弹窗，最多记忆 8 台）
- **完整保留原厂设置**（音频流、音频延时、5 GHz 信道、启动延时、强制显示、后台模式、同步车机 GPS）
- **支持浏览器本地安全刷机**（自动预检固件头/校验和/MD5，支持 Safari / Chrome 与防锁屏）及 **一键导出诊断日志 ZIP**

---

## 同品牌及其他品牌车型移植指南

两套方案底层能力已完全对齐。如果你希望移植到**其他车型或任意其他汽车品牌**，**先按你手里盒子的硬件平台选起点目录**，再调整分辨率、车标与交互方式：

- 手里的盒子后台在 **`http://192.168.1.101/`（或 `192.168.200.1`，`AX1800M` SPI NOR）** → 以 [`profiles/lexus-rx350-2021-us/`](profiles/lexus-rx350-2021-us/) 为起点（自带触屏 + 触摸板 + 旋钮支持；刷机可通过 `RX350_HOST=192.168.200.1` 指定 IP）
- **拆分动态库的 `AX1800M` 版本**（`sdDongle` 仅约 75 KB，CarPlay 逻辑位于 `libSdCarplay.so`，如 `202503272203CA`）→ 以 [`profiles/gwm-haval-jolion-2024-au/`](profiles/gwm-haval-jolion-2024-au/) 为起点（运行时解析 Hook 地址；后台可能为 `192.168.200.1`）
- 手里的盒子后台在 **`http://192.168.18.9/`（`AX1800` SPI NAND）** → 以 [`profiles/mazda-cx5-2023-us/`](profiles/mazda-cx5-2023-us/) 为起点（若你的车机带触屏，可直接复用 `rx350_menu.c` 的触屏命中逻辑）

| 目标品牌 / 车系 | 覆盖范围 | 移植手册 |
| :--- | :--- | :--- |
| **雷克萨斯 & 丰田全系** | RX 12.3" / ES / NX / IS / UX / GX / LX、Camry / RAV4 / Highlander / Corolla / Sienna / Tundra；`800×480` / `1280×480` / `1280×720` / `1920×720`；Remote Touch 触摸板调参；AX1800M SPI NOR vs AX1800 NAND 区分 | **[docs/PORTING_LEXUS.md](docs/PORTING_LEXUS.md)** |
| **马自达全系 & 其他品牌** | Mazda3 / CX-30 / CX-50 / CX-60 / CX-90 / CX-9 / MX-5，以及 Honda / BMW / Subaru / Audi 等其他品牌；`1280×480` / `800×480` / `1920×720`；自定义车标/SSID/英文界面；其他 Boyi AX1800 盒子偏移核对 | **[docs/PORTING.md](docs/PORTING.md)** |
| **底层架构与逆向笔记** | x264 Baseline 热补丁、Toyota `special_count=1`、四层秒撤、双层实时设备名同步、AX1800M 三级 init 注入、64 MiB 内存治理 | **[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)** |

---

## 仓库目录结构

```text
better-carplay-dongle/
├── README.md                              # 简体中文首页（默认）
├── README.en.md                           # English documentation
├── common/
│   └── fw_resolve.h                       # 开机时自动定位原厂挂钩点，不依赖固件版本（三个方案共用）
├── profiles/
│   ├── lexus-rx350-2021-us/               # 成熟方案 1：2021 美版 Lexus RX350 Base (RX4 / AX1800M SPI NOR)
│   │   ├── README.md                      # 预编译包 & 源码编译速查
│   │   ├── src/                           # rx350_menu.c, rx350_render.h, rx350_name.c, launchers
│   │   ├── web/                           # 暗黑后台 + 动态 IP 安全 CGI
│   │   ├── scripts/                       # build_assets.swift, build_ota.py, flash_ota.py
│   │   └── assets/                        # Lexus 车标与 CarPlay/AA 图标
│   ├── gwm-haval-jolion-2024-au/          # 2024 澳版 GWM Haval Jolion Pro (JL2 / AX1800M SPI NOR，AA 实车验证)
│   │   ├── OFFSETS_JOLION.md              # 202503272203CA 偏移对照表（仅供参考）
│   │   └── src/ web/ scripts/ assets/     # 结构同 RX350 方案
│   └── mazda-cx5-2023-us/                 # 成熟方案 2：2023 美版 Mazda CX-5 (MZ20 / AX1800 SPI NAND)
│       ├── README.md                      # 预编译包 & 源码编译速查
│       ├── src/                           # mazda_menu.c, mazda_render_v4.h, mazda_name.c
│       ├── web/                           # 暗黑后台 + 安全 CGI
│       ├── scripts/                       # build_assets.swift, build_ota.py, flash_ota.py, find_offsets.py
│       └── assets/                        # Mazda 矢量车标与 CarPlay/AA 图标
└── docs/
    ├── PORTING_LEXUS.md                   # 雷克萨斯 / 丰田全系移植指南
    ├── PORTING.md                         # 马自达全系 & Boyi AX1800 移植指南
    ├── ARCHITECTURE.md                    # 双平台底层逆向与架构笔记
    └── images/                            # 车机实机渲染与网页控制台预览图
```

---

## 许可证

采用 [MIT License](LICENSE) 开源。仅用于个人自有硬件逆向研究与体验优化；请尊重各品牌商标与软件许可，切勿分发厂商闭源固件。

Author: **[@yuanruoyu515](https://github.com/yuanruoyu515)**
