<div align="center">

<img src="docs/images/banner-better-carplay-dongle-v2.png" alt="Better CarPlay Dongle — 开源双协议 CarPlay & Android Auto 定制固件（马自达 CX-5 + 雷克萨斯 RX350 双实车方案）" width="100%" />

# Better CarPlay Dongle

**把普通无线 CarPlay 盒子（Boyi / Suding AX1800 & AX1800M · Ingenic X1600）逆向改造为「双协议 CarPlay + Android Auto + 原生 Apple 风格多设备直连选单」的开源定制固件方案**

<p>
  <strong>简体中文</strong> &nbsp;|&nbsp; <a href="README.en.md">English</a>
</p>

[![Mazda Verified](https://img.shields.io/badge/Real%20Car%20Tested-2023%20Mazda%20CX--5%20(US)%20%E2%9C%93-30D158?style=flat-square&logo=mazda&logoColor=white)](profiles/mazda-cx5-2023-us/)
[![Lexus Verified](https://img.shields.io/badge/Real%20Car%20Tested-2021%20Lexus%20RX350%20Base%20(US)%20%E2%9C%93-30D158?style=flat-square)](profiles/lexus-rx350-2021-us/)
[![Dual Protocol](https://img.shields.io/badge/Protocols-Wireless%20CarPlay%20%2B%20Android%20Auto-0A84FF?style=flat-square)](#核心特性)
[![Release](https://img.shields.io/badge/Release-v2.0.0%20(MZ17%20%2B%20RX2)-F5F5F7?style=flat-square)](#两套开箱即用成熟方案)
[![License](https://img.shields.io/badge/License-MIT-636366?style=flat-square)](LICENSE)

[两套成熟方案](#两套开箱即用成熟方案) · [雷克萨斯 RX350 方案](#方案一2021-美版-lexus-rx350-baserx2) · [马自达 CX-5 方案](#方案二2023-美版-mazda-cx-5mz17) · [网页后台](#apple-暗黑风网页管理后台) · [同品牌移植指南](#同品牌其他车型移植指南) · [技术架构](docs/ARCHITECTURE.md)

</div>

---

## 项目缘起

市面上一大批基于 **深圳博易 / 速鼎（Boyi `AX1800` NAND & `AX1800M` SPI NOR）+ 君正 Ingenic X1600 MIPS32r2** 的无线 CarPlay 适配器：

- 硬件本身支持无线 CarPlay 与无线 Android Auto，却经常被锁定成单协议，或在苹果 / 安卓双机切换时互相抢连、断开 Android Auto 后回不去选单；
- 原厂等待界面简陋，且在雷克萨斯/丰田车机上轻触一下就会发 `requestUI` 把界面踢回原车；在马自达纯旋钮车机上又缺少顺手的直连设备列表；
- 手机修改蓝牙名后，原厂 `sdsdk` 因 `sd.db` 缓存与 iOS 蓝牙隐私机制永远显示旧名字。

**Better CarPlay Dongle** 通过 **非破坏性 `LD_PRELOAD` 注入 + 设备端原生渲染/x264 编码 + 安全可回滚 OTA**，不拆机、不焊串口、不动内核，现已沉淀出 **两套均完成实车验证、可直接套用的成熟车型方案**，并附带两大品牌全系车型的完整移植指南。

> **免责声明**：本仓库及 GitHub Releases 仅提供开源源码、自编译开源插件/资源包、构建与刷写脚本及文档，**不包含任何厂商闭源固件或专有二进制文件**。刷写前请务必备份自己设备的原厂固件。

---

## 两套开箱即用成熟方案

在 [GitHub Releases (`v2.0.0`)](https://github.com/yuanruoyu515/better-carplay-dongle/releases) 中均提供 **免装编译器的预编译套件**（自备原厂备份包即可 1 分钟打包刷入），源码分别独立归档在 `profiles/` 下：

| 对比维度 | **2021 美版 Lexus RX350 Base (`20261008RX2`)** | **2023 美版 Mazda CX-5 (`202603131337MZ17`)** |
| :--- | :--- | :--- |
| **方案目录** | [`profiles/lexus-rx350-2021-us/`](profiles/lexus-rx350-2021-us/) | [`profiles/mazda-cx5-2023-us/`](profiles/mazda-cx5-2023-us/) |
| **实车验证状态** | **真车验证完美 ✓**（多轮实车 + 独立代码盲审） | **真车验证完美 ✓**（多轮实车 + 双轮独立盲审） |
| **车机屏幕** | 8 英寸 **`800 × 480 @ 30fps`**（Toyota `special_count=1`） | 10.25 英寸 **`1280 × 480`** Mazda Connect |
| **交互方式** | **直触屏 + Remote Touch 触摸板 + 方向键/按键**<br>直接点悬浮 **Lexus 车标** 回原车界面（无冗余文字） | **纯中控 Commander 旋钮**<br>顺/逆时针首尾循环遍历 |
| **实测盒子硬件（底层）** | **Boyi/Suding `AX1800M` SPI NOR**（Ingenic X1600 + AIC8800D80，`custom:suding` / `dingdingchuangzhan-smartBox`，原厂默认热点 `smartBox-XXXX`，后台 `192.168.1.101`，刷后热点 `Lexus-wireless`） | **Boyi `AX1800` SPI NAND**（Ingenic X1600，Jemluse `CTT168-1` / 博易 `BY969D` 等，`custom:boyiC`，原厂后台 `192.168.18.9`，刷后热点 `Mazda-wireless`） |
| **OTA 刷写机制** | **纯应用层 USTAR `.tar`**（仅解压 `/usr/data/lib/`，0% 变砖风险） | **A/B 双分区 SquashFS 镜像**（100% 支持原厂回滚） |
| **特色能力** | 统一 MRU 排序、原位秒撤、1.0s 长按删设备、**双层实时手机改名同步**（`sdsdk` HCI `0x0419` + `AirPlayReceiverSessionStart`）、AA 断连看门狗 | 解锁 `cp_aa` 双协议、统一 MRU 排序、旋钮首尾循环、四层原位秒撤、1.2s 长按删设备、AA 断连看门狗、原车 GPS 透传 |
| **同品牌移植指南** | **[雷克萨斯 / 丰田全系移植指南](docs/PORTING_LEXUS.md)** | **[马自达全系移植指南](docs/PORTING.md)** |

---

## 方案一：2021 美版 Lexus RX350 Base（`RX2`）

专为 **2021 美版雷克萨斯 RX350 Base（8 寸触屏 + 中控 Remote Touch 触摸板）** 与 **AX1800M SPI NOR（`192.168.1.101`）** 打造：

<img src="docs/images/rx350-ui-states-zh.png" alt="2021 美版 Lexus RX350 Base 车机端 4 种交互状态" width="100%" />

- **极简悬浮车标即原车入口**：去掉所有多余说明文字，左侧纯黑底悬浮拉丝银 Lexus 徽标，手指轻点车标浮现柔和毛玻璃反馈，松手直接返回雷克萨斯原车系统。
- **彻底解决手机改名不更新**：蓝牙层强制刷新 `HCI_Remote_Name_Request`（不破坏蓝牙配对密钥）+ CarPlay 层直读 `AirPlayReceiverSessionStart` 实时 `clientName`，iPhone 与 Android 改名后重连一次自动同步。
- **零变砖应用层 `.tar` OTA**：不刷内核、不动只读 rootfs，完整构建与刷写说明见 **[profiles/lexus-rx350-2021-us/README.md](profiles/lexus-rx350-2021-us/README.md)**。

---

## 方案二：2023 美版 Mazda CX-5（`MZ17`）

专为 **2023 美版马自达 CX-5（10.25 寸 `1280×480` 宽屏，纯中控 Commander 旋钮）** 与 **Boyi AX1800 SPI NAND（`192.168.18.9`）** 打造：

<img src="docs/images/ui-states-zh.png" alt="2023 美版 Mazda CX-5 车机端 4 种交互状态" width="100%" />

- **解锁单协议盒子的无线 Android Auto**：将出厂 `box_type=cp` 解锁为 `cp_aa`，采用一次性 `.next_boot_aa` 启动 + AA 断连看门狗，完美兼顾多台 iPhone 与 Android 手机。
- **为纯旋钮深度打磨**：旋钮首尾循环、四层原位秒撤（`AT#CD` + `AT#P0` + `sdsdk` 静默锁 + `wpa_cli` 踢 Wi-Fi）、1.2 秒长按 `#FF453A` 原地移除、原车 GPS 透传零丢失。
- **A/B 安全分区回滚**：完整构建与刷写说明见 **[profiles/mazda-cx5-2023-us/README.md](profiles/mazda-cx5-2023-us/README.md)**。

---

## Apple 暗黑风网页管理后台

两套方案均内置零外部依赖、离线车内可用的 Apple 暗黑风管理后台（后台 IP 由**盒子硬件本身**决定，与车型无关：**`AX1800` NAND 盒子为 `http://192.168.18.9/`**，**`AX1800M` SPI NOR 盒子为 `http://192.168.1.101/`**）：

<img src="docs/images/web-console-preview.png" alt="Better CarPlay Dongle 暗黑风网页控制台" width="100%" />

- **一键强制回到主菜单**（`POST /cgi-bin/return_menu.cgi`，带 `Host` + 同源校验）
- **已保存设备管理**（原生 `<dialog>` 确认弹窗，最多记忆 8 台）
- **完整保留原厂设置**（音频流、音频延时、5 GHz 信道、启动延时、强制显示、后台模式、同步车机 GPS）
- **浏览器本地安全刷机**（自动预检固件头/校验和/MD5，兼容 Safari 与 Screen Wake Lock）与 **一键导出诊断日志 ZIP**

---

## 同品牌其他车型移植指南

如果你是同品牌其他车型（不同屏幕比例、触控/旋钮/触摸板差异）或想换其他品牌车标，直接查阅对应的详细移植手册：

| 目标品牌 / 车系 | 覆盖范围 | 移植手册 |
| :--- | :--- | :--- |
| **雷克萨斯 & 丰田全系** | RX 12.3" / ES / NX / IS / UX / GX / LX、Camry / RAV4 / Highlander / Corolla / Sienna / Tundra；`800×480` / `1280×480` / `1280×720` / `1920×720`；Remote Touch 触摸板调参；AX1800M SPI NOR vs AX1800 NAND 区分 | **[docs/PORTING_LEXUS.md](docs/PORTING_LEXUS.md)** |
| **马自达全系** | Mazda3 / CX-30 / CX-50 / CX-60 / CX-90 / CX-9 / MX-5；`1280×480` / `800×480` / `1920×720`；自定义车标/SSID/英文界面；其他 Boyi AX1800 盒子偏移核对 | **[docs/PORTING.md](docs/PORTING.md)** |
| **底层架构与逆向笔记** | x264 Baseline 热补丁、Toyota `special_count=1`、四层秒撤、双层实时改名同步、AX1800M 三级 init 注入、64 MiB 内存治理 | **[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)** |

---

## 仓库目录结构

```text
better-carplay-dongle/
├── README.md                              # 简体中文首页（默认）
├── README.en.md                           # English documentation
├── profiles/
│   ├── lexus-rx350-2021-us/               # 成熟方案 1：2021 美版 Lexus RX350 Base (RX2 / AX1800M SPI NOR)
│   │   ├── README.md                      # 预编译包 & 源码编译速查
│   │   ├── src/                           # rx350_menu.c, rx350_render.h, rx350_name.c, launchers
│   │   ├── web/                           # 暗黑后台 + 动态 IP 安全 CGI
│   │   ├── scripts/                       # build_assets.swift, build_ota.py, flash_ota.py
│   │   └── assets/                        # Lexus 车标与 CarPlay/AA 图标
│   └── mazda-cx5-2023-us/                 # 成熟方案 2：2023 美版 Mazda CX-5 (MZ17 / AX1800 SPI NAND)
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
