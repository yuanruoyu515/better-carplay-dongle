# 雷克萨斯 / 丰田同品牌移植指南（Lexus & Toyota Porting Guide）

本文以 **2021 美版 Lexus RX350 Base（`800×480` 8 英寸触屏 + Remote Touch 触摸板 + 博易/速鼎 AX1800M SPI NOR 盒子）** 为已验证基准，系统说明如何将该方案改配到 **其他雷克萨斯车型（RX 12.3" / ES / NX / IS / UX / GX / LX）**、**丰田同系车机（Camry / RAV4 / Highlander / Corolla / Sienna / Tundra）**，以及不同盒子硬件变体。

> 如果你要移植到 **马自达全系**，请参阅 **[docs/PORTING.md](PORTING.md)**。

---

## 1. 先确认你的车机屏幕分辨率与输入方式

雷克萨斯和丰田原厂有线 CarPlay 车机在 **分辨率** 和 **输入硬件** 上有明显世代差异。先将原厂盒子插车上跑一次，打开后台 `http://192.168.1.101/`（或 `192.168.18.9`）下载诊断日志 ZIP，打开 `usr/data/log/sdDongle_*.log` 搜索以下字段：

- `touch.width:` / `touch.height:` / `videoWidth:` → 确认真实 CarPlay 分辨率
- `hidType :` → 确认车机声明的输入设备类型：
  - `hidType 4`：直接电容触摸屏（Touchscreen）
  - `hidType 5`：中控间接触摸板（Lexus Remote Touch Touchpad）
  - `hidType 1`：旋钮 / 方向键（Knob / D-Pad）
  - `hidType 7`：方向盘多媒体/电话物理按键（Telephony/Media，本方案已严格过滤 1 字节报文防误触）
- `set Toyota Multimedia special h264 encoder count 1` → 丰田/雷克萨斯专有 H.264 规则（流开头只发一次 SPS/PPS，后续只发 IDR，本方案已原生遵循）

### 常见雷克萨斯 / 丰田车型对照表

| 车型 / 车机世代 | CarPlay 常见分辨率 | 输入硬件 | 适配改动量 |
| :--- | :---: | :--- | :--- |
| **RX350 / RX450h Base 8"（2020–2022）** | `800 × 480` | 触屏 (`4`) + Remote Touch (`5`) | **开箱即用**（本方案实车基准） |
| **IS / UX / NX / RC / ES 低配 7"–8"**（2019–2022） | `800 × 480` | 触屏 / Remote Touch 触摸板 | **基本开箱即用**；纯触摸板无触屏车机建议确认 Remote Touch 滑动阈值 |
| **Toyota Entune 3.0 / Audio Plus 7"–8"**（Camry / RAV4 / Corolla / Highlander / Sienna 2019–2022） | `800 × 480` | 纯电容触屏 (`4`) | **开箱即用**；只需替换 Toyota 车标与蓝牙名 |
| **RX / ES / NX / LS / LC 12.3" 宽屏**（2020–2022） | `1280 × 480` 或 `1920 × 720` | 触屏 (`4`) + Remote Touch (`5`) | 按下节修改 `RX_W` / `RX_H` 与左右分区坐标即可 |
| **新一代 Lexus Interface / Toyota Audio Multimedia 9.8" / 12.3" / 14"**（2022+ NX / 2023+ RX / Tundra / 新 Camry） | `1280 × 720` 或 `1920 × 720` | 纯高分触屏 (`4`) | 按比例放大画布与图标尺寸（参考下节参数） |

---

## 2. 适配其他分辨率（12.3" 宽屏 / 720p / 1920×720）

所有绘制与触摸命中检测共享同一套几何定义，集中在 [`profiles/lexus-rx350-2021-us/src/rx350_render.h`](../profiles/lexus-rx350-2021-us/src/rx350_render.h)，修改后**渲染位置与触屏热区自动同步，不会错位**：

| 分辨率 | `RX_W × RX_H` | 左侧车标中心 `cx` / `RX_LOGO_X,Y` | 分隔线 `x` | 右侧卡片 `stage_x` / `stage_w` / `row_h` | 备注 |
| :--- | :---: | :---: | :---: | :---: | :--- |
| **`800 × 480`**（默认） | `800 × 480` | `cx=134`, `(47, 156)` | `276` | `304` / `460` / `88`（3行）或 `78`（4行） | 2021 RX350 Base 实车基准 |
| **`1280 × 480`**（12.3" 超宽屏） | `1280 × 480` | `cx=260`, `(160, 148)` | `484` | `540` / `660` / `88`（3行）或 `78`（4行） | 可直接参考马自达 `1280×480` 视觉比例 |
| **`1280 × 720`**（16:9 宽屏） | `1280 × 720` | `cx=250`, `(140, 240)` | `470` | `530` / `670` / `112`（3行）或 `98`（4行） | 同步把 `build_assets.swift` 字体放大到 `28pt`、车标放大到 `220×160` |
| **`1920 × 720`**（新一代 14" / 12.3" 超宽） | `1920 × 720` | `cx=380`, `(260, 240)` | `700` | `780` / `1020` / `118`（3行）或 `102`（4行） | 同步将 `RX_OEM_CARD_*` 与字体/图标按 1.45× 放大 |

> **64 MiB 内存提示（`1280×720` / `1920×720` 必读）**：
> `RX_W × RX_H × 4` 是 RGBA 画布内存（`800×480` 约 `1.5 MiB`，`1280×720` 约 `3.5 MiB`，`1920×720` 约 `5.3 MiB`）。本方案在空闲 12 秒和进入 CarPlay 时会自动释放画布与 `x264` 上下文；若目标分辨率 `>= 1280×720`，建议同时将 `rx350_menu.c` 中的 `FRAME_CACHE_CAP` 从 `24` 调低至 `16`，确保 64 MiB RAM 依然充裕。

---

## 3. 调优 Remote Touch 触摸板与无触屏老款雷克萨斯

部分老款雷克萨斯（如 2019–2020 ES / NX / UX / RC）**只有中控 Remote Touch 触摸板（`hidType 5`）而无屏幕触摸**，或者不同年款触摸板的逻辑坐标范围不同（有的报 `0..800`，有的报 `0..2048`）：

1. **先抓真实报码**：刷入固件后在车上滑动和按下触摸板，下载 `http://192.168.1.101/cgi-bin/minizip.cgi?logID=tp_test&`，打开解压后的 `usr/data/log/rx350_menu.log`，搜索 `HID_NON_TS`——前 40 条非触屏 HID 原始十六进制报码与 UUID 会自动记录在里面。
2. **调整滑动步进灵敏度**：在 [`src/rx350_menu.c`](../profiles/lexus-rx350-2021-us/src/rx350_menu.c) 的 `on_touchpad_event()` 中修改：
   - `const int STEP_TH = 120;`：若滑很远才切一行则调小（如 `60`–`80`）；若太灵敏一碰连跳两行则调大（如 `180`–`240`）。
3. **无触屏车机如何返回雷克萨斯原车界面**：
   - 中控台物理 `MENU` / `MAP` / `HOME` 键与触摸板旁的 `BACK` 键直接原生可用（`on_back_button` / `KNOB HOME` 也会调用 `AirplayClientSendCmdRequestUI` 返回原车）。
   - 如果你的老款车型没有触屏且希望在菜单上用触摸板也能选到“返回原车”，可保留触摸板旁的物理 `MENU`/`HOME` 键（最顺手），无需在屏幕加多余按钮。

---

## 4. 改配成丰田（Toyota）或自定义车标 / 蓝牙名 / 英文界面

1. **替换品牌车标**：把透明背景的 PNG 或 SVG 车标（例如 `toyota_emblem.png`）放到 `profiles/lexus-rx350-2021-us/assets/`；
   - 如果图片**只包含车标本身**（没有下方文字），生成资源时传 `--crop-ratio 1.0`；
   - 如果像 `lexus_emblem.png` 一样下方带品牌字样，传 `--crop-ratio 0.60` 自动裁掉下方文字并套用拉丝银金属渐变。
2. **修改蓝牙与 Wi-Fi 热点名称（例如 `Toyota-wireless`）**：
   - [`src/sdsdk_launcher.c`](../profiles/lexus-rx350-2021-us/src/sdsdk_launcher.c)：把 `persist.bt.vendor.name` 与 `persist.sys.wifi.ssid` 改为 `"Toyota-wireless"`（并将一次性标志 `.rx350_name_v1` 换个新名字如 `.rx350_name_v2` 以便清理旧 `sd.db`）；
   - [`src/rx350_name.c`](../profiles/lexus-rx350-2021-us/src/rx350_name.c)：把 `strcat()` 钩子里的 `"Lexus-wireless"` 同步改为 `"Toyota-wireless"`；
   - [`web/index.html`](../profiles/lexus-rx350-2021-us/web/index.html)：替换 `<title>` 与页面顶部徽标文字；
   - 重新运行 `swift scripts/build_assets.swift --ssid "Toyota-wireless" --logo "assets/toyota_emblem.png" --crop-ratio 1.0`。
3. **改全英文界面**：
   - 运行 [`scripts/build_assets.swift`](../profiles/lexus-rx350-2021-us/scripts/build_assets.swift) 时直接传入 `--lang en`（如需进一步节省约 500 KiB JFFS2 空间，可同时传入 `--no-cjk` 去掉 GB2312 中文字形；注意 `--no-cjk` 下含中文字符的手机名会以 `?` 占位显示）；
   - 网页后台已内置中 / 英双语自动识别与右上角地球图标切换，无需手动修改 HTML。

> **Linux 用户**：本文中的 `swift scripts/build_assets.swift` 均可换成 `python3 ../../tools/build_assets.py`（在方案目录下运行，参数相同；复制出的新方案目录请加 `--profile lexus-rx350-2021-us`）；调整字体或车标尺寸时，请修改 [`tools/build_assets.py`](../tools/build_assets.py) 中的 `PROFILES`，而不是 Swift 脚本。

---

## 5. 识别你的盒子硬件版本：AX1800M SPI NOR vs AX1800 SPI NAND

同一供应链（深圳博易 / 速鼎）在市面上主要有两种硬件方案，**刷机包格式完全不同，严禁混刷**：

| 识别特征 | **AX1800M SPI NOR（本雷克萨斯方案）** | **AX1800 SPI NAND（本马自达方案）** |
| :--- | :--- | :--- |
| **默认管理后台 IP** | `http://192.168.1.101/`（部分批次为 `192.168.200.1`，热点 `smartBox-XXXX`） | `http://192.168.18.9/`（热点 `CarPlay-XXXX`） |
| **`getversion.cgi` 特征** | `system_version:20260817...` + `protocol_version:20261008...` | `platform:AX1800` + `custom:boyiC` |
| **Flash 布局** | 16 MiB SPI NOR：只读 rootfs + **3.4 MiB JFFS2 `/usr/data`** | 128 MiB SPI NAND：双 A/B 16 MiB SquashFS 分区 |
| **OTA 格式** | **纯应用层 USTAR `.tar`**（`submition.cgi` 直接解压到 `/usr/data/lib/`） | 128 KiB 头 + `xImage` + `rootfs.squashfs` 整机镜像 |
| **防砖机制** | 原厂 `S32carplay_init` 5 秒 `pidof sdDongle` 看门狗自动清理 `/usr/data/lib/*` | A/B 双分区回滚 + 预检 Fail-Open |
| **如果你拿 AX1800 NAND 盒子装在雷克萨斯上** | — | 用 `profiles/mazda-cx5-2023-us/` 的打包框架，把 `rx350_render.h` + 触摸/触摸板 HID 钩子 + `AirPlayReceiverSessionStart` 移植过去即可 |

### 核对新版本 AX1800M 协议包的偏移

如果你的 AX1800M 盒子协议包日期不是 `ax_202610081657.bin`（`sdDongle` MD5 `e5bf9f9cc8d2704d41593494e8c20a8a`），打包脚本会在 MD5 校验阶段自动中止保护你。移植到新日期协议包时只需核对以下符号：

1. `sdDongle`（从你的原厂 `.tar` 解包，用 `llvm-nm -D` 和 `llvm-objdump -d` 查看）：
   - `cmdHidMsgProcExt`（前 4 条指令）、`getScreenModeFromInitMode`（前 4 条指令）
   - `AirPlayReceiverSessionStart`（前 4 条指令 + `inSession+0xc0` 的 `clientDeviceID`）
   - `AirplayClientSendCmdRequestUI`、`FakeAutoImpl::stopAutoExtProcesss` 地址区间、`ts_uuid_arr` / `ts_type_arr` 触摸数组
2. `libSdCommon.so`：`BtServicePrivate::msgProc` 内两处调用 `prop_set_int("persist.sys.link.type", ...)` 的返回偏移。
3. `/usr/bin/sdsdk` 与 `/usr/lib/libsdvenc.so`（位于只读 rootfs，AX1800M 多个批次完全一致）：
   - `sdsdk`：`0x0041847c`（CoD）、`0x0040ebcc`（远程蓝牙名刷新 `beqz -> b`）、`0x004110d0`（`AT#CC`）、`0x004103ac`（`hfp_autoconn`）、`0x00412fd0`（`do_connect_device`）。
   - `libsdvenc.so`：`h264_soft_new_video_encoder_handle + 0x1b8` 的 `"high" -> "baseline"` 指令。
4. 全部核对无误后，用 `--skip-md5` 打包并在纯供电 USB 口先验证开机日志（`rx350_menu.log` 显示全部 trampoline `installed` 且 `ACTIVE`）再上车。

---

## 6. AX1800M 安全与 JFFS2 空间检查清单

- [ ] 已备份你当前盒子的原厂协议包 `.bin`（可从后台升级接口或厂商 OTA 取得）
- [ ] `scripts/build_ota.py` 估算的 `JFFS2 footprint (4KiB zlib)` 严格 `< 1850 KiB`（为 `/usr/data` 3.4 MiB 分区留足擦写余量）
- [ ] 4 个自编译 MIPS 二进制（`librx350_name.so`、`librx350_menu.so`、`sdDongle`、`sdsdk`）均用 `mipsel-linux-gnueabihf.2.17` 零警告编译
- [ ] `orig/sdDongle` 保持文件名严格为 `sdDongle`（满足 `S32carplay_init` 的 `pidof sdDongle` 看门狗）
- [ ] 首次刷入重启后，先连接 `Lexus-wireless`（密码 `12345678`）查看 `minizip.cgi` 内的 `rx350_menu.log` 确认全部补丁生效后再上车实测
