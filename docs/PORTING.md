# 移植指南：马自达全系与其他同平台盒子（Mazda & Boyi AX1800 Porting Guide）

本仓库现已提供 **两套核心能力完全对齐、真车完整验证的成熟方案**。**任意品牌车型移植时，请先按你手里盒子的硬件平台选择基准目录**：

- **盒子后台在 `http://192.168.18.9/`（Boyi `AX1800` SPI NAND）**（马自达全系及使用该平台盒子的其他品牌）→ 以 [`profiles/mazda-cx5-2023-us/`](../profiles/mazda-cx5-2023-us/) 为起点，继续阅读本文。
- **盒子后台在 `http://192.168.1.101/`（Boyi/Suding `AX1800M` SPI NOR）**（雷克萨斯 / 丰田全系及使用该平台盒子的其他品牌）→ 以 [`profiles/lexus-rx350-2021-us/`](../profiles/lexus-rx350-2021-us/) 为起点，参阅 **[docs/PORTING_LEXUS.md](PORTING_LEXUS.md)**。

---

## 1. 适配其他马自达车型与分辨率

本方案在 **2023 美版 Mazda CX-5（`1280×480` Mazda Connect 10.25" 宽屏，纯中控旋钮）** 上实车测试通过（代码目录：[`profiles/mazda-cx5-2023-us/`](../profiles/mazda-cx5-2023-us/)）。

### 常见马自达车机屏幕分辨率

| 车型 / 车机世代 | CarPlay 常见分辨率 | 需要修改的参数 |
| :--- | :---: | :--- |
| **Mazda Connect Gen-2 10.25"**（CX-5 / Mazda3 / CX-30 / CX-50 / CX-9） | `1280 × 480` | **开箱即用**，无需修改分辨率 |
| **MZD Connect Gen-1 7" / 8"**（老款 CX-5 / Mazda3 / Mazda6 / MX-5） | `800 × 480` | 调整 `V4_W` 与左右分区坐标（或直接参考 `profiles/lexus-rx350-2021-us/src/rx350_render.h` 的 `800×480` 布局） |
| **新一代 12.3" 宽屏**（CX-60 / CX-90 / 新款 CX-50） | `1920 × 720` 或 `1280 × 480` | 若为 `1920 × 720`，按比例放大画布与图标 |

> **如何确认你车机的真实 CarPlay 分辨率？**
> 在浏览器打开 `http://192.168.18.9/` 导出诊断日志 ZIP，打开 `usr/data/log/sdDongle_0.log`，搜索 `Get HU screen w:` 或 `videoWidth:` 即可看到车机上报的精确宽高。

### 修改分辨率的步骤（以 `800×480` 为例）

1. 打开 [`profiles/mazda-cx5-2023-us/src/mazda_render_v4.h`](../profiles/mazda-cx5-2023-us/src/mazda_render_v4.h)：
   - 修改 `#define V4_W 800`、`#define V4_H 480`；
   - 调整 `v4_render_frame()` 中的横向坐标：
     - 左侧车标中心 `270` → 约 `134`–`165`（车标可缩小至 `128×128`）；
     - 竖向分隔线 `x = 492` → 约 `276`–`310`；
     - 右侧列表 `stage_x = 304.0f`、`stage_w = 460.0f`。
2. 同步修改 [`profiles/mazda-cx5-2023-us/scripts/build_assets.swift`](../profiles/mazda-cx5-2023-us/scripts/build_assets.swift) 中车标尺寸与文字宽度（如有需要）。
3. 重新运行 `swift scripts/build_assets.swift` + `zig cc` + `scripts/build_ota.py`。
   - Linux 用户：改用 [`tools/build_assets.py`](../tools/build_assets.py)，尺寸需在该脚本的 `PROFILES` 中修改（它不会读取 `build_assets.swift`）；在方案目录下运行 `python3 ../../tools/build_assets.py`，参数与 Swift 版相同。若复制出了新的方案目录，请加 `--profile mazda-cx5-2023-us` 指定尺寸预设。

> **触屏马自达车型提示（如 2024+ CX-5 / CX-50 支持 CarPlay 触控）**：
> 旋钮交互会直接开箱生效；如果你也想支持直接点击屏幕选设备，可以直接复用 [`profiles/lexus-rx350-2021-us/src/rx350_menu.c`](../profiles/lexus-rx350-2021-us/src/rx350_menu.c) 中经过实车验证的 `on_touchscreen_event()` 与 `rx_hit_test()` 触控解析逻辑。

---

## 2. 自定义品牌图标、蓝牙名与文案

想移植到其他马自达专属命名（如 `CX30-wireless`、`MX5-wireless`）或其他品牌：

1. **替换车标 SVG**：把任意简洁的浅色/银色矢量徽标放到 `profiles/mazda-cx5-2023-us/assets/my_brand.svg`。
2. **修改蓝牙与 Wi-Fi 热点名称**：
   - 在 [`profiles/mazda-cx5-2023-us/src/mazda_name.c`](../profiles/mazda-cx5-2023-us/src/mazda_name.c) 的 `strcat()` 钩子里，把 `"Mazda-wireless"` 改成你的名称（用于拦截 `sdsdk` 自动拼接的 4 位 MAC 后缀）；
   - 在 [`profiles/mazda-cx5-2023-us/web/index.html`](../profiles/mazda-cx5-2023-us/web/index.html) 中替换页面标题与内联 `<svg>` 徽标；
   - 生成资源与打包时传入相同名称：
     ```bash
     cd profiles/mazda-cx5-2023-us
     swift scripts/build_assets.swift --ssid "CX30-wireless" --logo "assets/my_brand.svg"
     python3 scripts/build_ota.py ... --ssid "CX30-wireless"
     ```
3. **修改界面语言（例如全英文 UI）**：
   - 运行 `swift scripts/build_assets.swift --lang en` 即可生成英文车机选单；若仅需英文/拉丁字符，可额外传入 `--no-cjk` 去掉 GB2312 中文字形，将字库压缩到 `< 70 KB`（注意：`--no-cjk` 模式下含中文字符的手机名会以 `?` 占位显示）；
   - 网页后台已内置中 / 英双语自动识别与右上角地球图标切换，无需手动修改 HTML。

---

## 3. 适配不同固件版本或其他 Boyi / AX1800 盒子

### 第一步：判断你的盒子属于哪一种 AX1800 变体

连接盒子 Wi-Fi 热点，在终端执行只读探测：

```bash
curl --noproxy '*' -s http://192.168.18.9/cgi-bin/getversion.cgi
# 如果后台在 192.168.1.101，说明是 AX1800M SPI NOR 变体，请转到 docs/PORTING_LEXUS.md！
```

如果返回包含 `platform:AX1800`、`custom:boyiC`（或其它 `boyi*` 代号）、后台在 `192.168.18.9`，则属于本马自达方案的 **AX1800 SPI NAND A/B 分区平台**。

> **严禁跨平台盲刷**：不要把 AX1800 NAND 整机镜像刷到 AX1800M SPI NOR 盒子上，也不要刷到 Carlinkit（i.MX6 / ARM）、Ottocast（Allwinner / Qualcomm）等非 Ingenic X1600 盒子上。

### 第二步：安全备份原厂固件

在动手修改前，务必先保存你的**原厂完整 OTA `.bin`** 以及 MD5/SHA-256 校验值。本项目所有刷写均只写入备用 A/B 分区，保留原厂 `.bin` 后随时可通过 `scripts/flash_ota.py` 完整回滚。

### 第三步：核对二进制符号与指令偏移

不同日期的原厂固件，`sdDongle`、`sdsdk`、`libsdvenc.so`、`libSdCommon.so` 的函数地址可能略有变化。运行仓库内置的探测工具：

```bash
python3 profiles/mazda-cx5-2023-us/scripts/find_offsets.py /path/to/your/unpacked/rootfs
```

重点核对以下 4 个文件里的常量（内置的 **Fail-Open 安全预检**会在指令不匹配时自动回退原厂 UI，不会把盒子锁死）：

| 目标文件 | 需要核对的符号 / 补丁点 | 在本仓库中的定义位置 |
| :--- | :--- | :--- |
| `/usr/bin/sdDongle` | `cmdHidMsgProcExt`（前 4 条指令）、`getScreenModeFromInitMode`（前 4 条指令）、`AirPlayReceiverSessionStart`（前 4 条指令）、`FakeAuto` 退出地址范围、`screen_borrow_front_flag` | `profiles/mazda-cx5-2023-us/src/mazda_menu.c` 顶部 `#define ADDR_SD_*` 与 `EXPECTED_SD_*` |
| `/usr/bin/sdsdk` | CoD `li v0, 0x08`（`0x24020008` → `0x24020020`）、远程蓝牙名刷新（`0x0040ebcc` `beqz` → `b`）、`cancel_autoconn_timer`、`do_connect_device`、`AT#CC`、`hfp_auto_conn_cb` | `profiles/mazda-cx5-2023-us/src/mazda_name.c` 顶部 `#define ADDR_SDSDK_*` |
| `/usr/lib/libsdvenc.so` | `h264_soft_new_video_encoder_handle` 内部传入 `"high"` 字符串的 `addiu` 指令（改为指向 `"baseline"`） | `profiles/mazda-cx5-2023-us/src/mazda_menu.c` `v4_preflight_libsdvenc()` |
| `/usr/lib/libSdCommon.so` | `BtServicePrivate::msgProc` 内调用 `prop_set_int("persist.sys.link.type", ...)` 的两处返回偏移 | `profiles/mazda-cx5-2023-us/src/mazda_menu.c` `LIBSD_OFF_REJECT_LINK_SET` / `LIBSD_OFF_SWITCH_AA_SET` |

### 第四步：检查 init 脚本差异

核对解包后 `etc/init.d/` 下的 `S22property_service`、`S30custom_config`、`S31load_bt_modules`、`S32carplay_init`。`scripts/build_ota.py` 对每一处补丁都做了严格 `assert`，任一脚本行格式不同都会在打包阶段立即报错提示，绝不会静默产出残缺镜像。

---

## 4. 安全与防砖检查清单

- [ ] 已备份并校验你当前盒子的原厂 OTA `.bin`
- [ ] `scripts/build_ota.py` 的 kernel 与 rootfs `OTA CRC self-test` 均打印 `PASSED`
- [ ] 生成的 SquashFS 严格小于 `16.00 MiB`（`mtd2` / `mtd4` 分区上限）
- [ ] 两个 `.so` 均为 `ELF 32-bit LSB MIPS32r2 hard-float`，`GLIBC` 最高符号版本 `<= 2.22`
- [ ] 首次跨版本刷写时，建议将盒子插在**纯供电 USB 口或电脑 USB 口**
- [ ] 所有实车测试均在驻车安全状态下进行
