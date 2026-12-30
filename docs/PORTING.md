# 移植指南：适配其他马自达车型与其他品牌盒子

本文说明如何把 **Mazda Wireless Bridge** 移植到：
1. **其他马自达车型**（不同屏幕分辨率 / 触控与旋钮差异）；
2. **其他汽车品牌或自定义蓝牙名称 / 图标**；
3. **其他固件版本或其他同平台（Boyi AX1800 / Ingenic X1600 / `192.168.18.9`）无线盒子**。

---

## 1. 适配其他马自达车型与分辨率

本固件在 **2023 Mazda CX-5（`1280×480` Mazda Connect 10.25" 宽屏，纯中控旋钮）** 上实车测试通过。

### 常见马自达车机屏幕分辨率

| 车型 / 车机世代 | CarPlay 常见分辨率 | 需要修改的参数 |
| :--- | :---: | :--- |
| **Mazda Connect Gen-2 10.25"**（CX-5 / Mazda3 / CX-30 / CX-50 / CX-9） | `1280 × 480` | **开箱即用**，无需修改分辨率 |
| **MZD Connect Gen-1 7" / 8"**（老款 CX-5 / Mazda3 / Mazda6 / MX-5） | `800 × 480` | 调整 `V4_W` 与左右分区坐标 |
| **新一代 12.3" 宽屏**（CX-60 / CX-90 / 新款 CX-50） | `1920 × 720` 或 `1280 × 480` | 若为 `1920 × 720`，按比例放大画布与图标 |

> **如何确认你车机的真实 CarPlay 分辨率？**
> 在浏览器打开 `http://192.168.18.9/` 导出诊断日志 ZIP，打开 `usr/data/log/sdDongle_0.log`，搜索 `Get HU screen w:` 或 `videoWidth:` 即可看到车机上报的精确宽高。

### 修改分辨率的步骤（以 `800×480` 为例）

1. 打开 [`src/mazda_render_v4.h`](../src/mazda_render_v4.h)：
   - 修改 `#define V4_W 800`、`#define V4_H 480`；
   - 调整 `v4_render_frame()` 中的横向坐标：
     - 左侧车标中心 `270` → 约 `165`（车标可缩小至 `128×128`）；
     - 竖向分隔线 `x = 492` → 约 `310`；
     - 右侧列表 `stage_x = 345.0f`、`stage_w = 420.0f`。
2. 同步修改 [`scripts/build_assets.swift`](../scripts/build_assets.swift) 中车标尺寸与文字宽度（如有需要）。
3. 重新运行 `swift scripts/build_assets.swift` + `zig cc` + `scripts/build_ota.py`。

> **提示**：如果你的车机同时支持**触控屏 + 旋钮**，旋钮交互会直接生效；若希望增加触控点击行选择，可以在 `my_sd_cmdHidMsgProcExt` 中解析 CarPlay 绝对坐标触摸 HID 报告（通常 `len >= 5` 的报告头包含 X/Y 坐标），映射到 `start_y + i * (row_h + gap)` 即可。

---

## 2. 自定义品牌图标、蓝牙名与文案

想移植到 Honda、Toyota、BMW、Subaru 或其他马自达专属命名（如 `CX30-wireless`、`MX5-wireless`）：

1. **替换车标 SVG**：把任意简洁的浅色/银色矢量徽标放到 `assets/my_brand.svg`。
2. **修改蓝牙与 Wi-Fi 热点名称**：
   - 在 [`src/mazda_name.c`](../src/mazda_name.c) 的 `strcat()` 钩子里，把 `"Mazda-wireless"` 改成你的名称（用于拦截 `sdsdk` 自动拼接的 4 位 MAC 后缀）；
   - 在 [`web/index.html`](../web/index.html) 中替换页面标题与内联 `<svg>` 徽标；
   - 生成资源与打包时传入相同名称：
     ```bash
     swift scripts/build_assets.swift --ssid "CX30-wireless" --logo "assets/my_brand.svg"
     python3 scripts/build_ota.py ... --ssid "CX30-wireless"
     ```
3. **修改界面语言（例如全英文 UI）**：
   - 在 [`scripts/build_assets.swift`](../scripts/build_assets.swift) 中将 `连接其他设备`、`等待新设备配对`、`未找到设备`、`再按移除` 改为 `Connect Other Device`、`Waiting for Pairing`、`Not Found`、`Press to Remove`；
   - 若仅需英文/拉丁字符，还可以去掉 GB2312 CJK 遍历循环，将字库体积从 `1.1 MB` 压缩到 `< 60 KB`！

---

## 3. 适配不同固件版本或其他 Boyi / AX1800 盒子

### 第一步：判断你的盒子是否属于同一硬件平台

连接盒子 Wi-Fi 热点，在终端执行只读探测：

```bash
curl --noproxy '*' -s http://192.168.18.9/cgi-bin/getversion.cgi
```

如果返回内容包含以下特征，说明极有可能属于同一硬件平台（博易 AX1800 / Ingenic X1600 MIPS32r2）：

- 管理后台地址为 `http://192.168.18.9/`
- `platform:AX1800`
- `custom:boyiC`（或其它 `boyi*` 客户代号）
- 版本号形如 `YYYYMMDDHHMMC`

> **严禁跨平台盲刷**：如果你的盒子是 Carlinkit（i.MX6 / ARM）、Ottocast（Allwinner / Qualcomm）或其他非 Ingenic X1600 平台，**绝对不要刷入本项目的二进制或 OTA 包**。

### 第二步：安全备份原厂固件

在动手修改前，务必先保存你的**原厂完整 OTA `.bin`** 以及 MD5/SHA-256 校验值。本项目所有刷写均只写入备用 A/B 分区，保留原厂 `.bin` 后随时可通过 `scripts/flash_ota.py` 完整回滚。

### 第三步：核对二进制符号与指令偏移

不同日期的原厂固件，`sdDongle`、`sdsdk`、`libsdvenc.so`、`libSdCommon.so` 的函数地址可能略有变化。运行仓库内置的探测工具：

```bash
python3 scripts/find_offsets.py /path/to/your/unpacked/rootfs
```

重点核对以下 4 个文件里的常量（内置的 **Fail-Open 安全预检**会在指令不匹配时自动回退原厂 UI，不会把盒子锁死）：

| 目标文件 | 需要核对的符号 / 补丁点 | 在本仓库中的定义位置 |
| :--- | :--- | :--- |
| `/usr/bin/sdDongle` | `cmdHidMsgProcExt`（前 4 条指令）、`getScreenModeFromInitMode`（前 4 条指令）、`FakeAuto` 退出地址范围、`screen_borrow_front_flag` | `src/mazda_menu.c` 顶部 `#define ADDR_SD_*` 与 `EXPECTED_SD_*` |
| `/usr/bin/sdsdk` | CoD `li v0, 0x08`（`0x24020008` → `0x24020020`）、`cancel_autoconn_timer`、`do_connect_device`、`AT#CC`、`hfp_auto_conn_cb` | `src/mazda_name.c` 顶部 `#define ADDR_SDSDK_*` |
| `/usr/lib/libsdvenc.so` | `h264_soft_new_video_encoder_handle` 内部传入 `"high"` 字符串的 `addiu` 指令（改为指向 `"baseline"`） | `src/mazda_menu.c` `v4_preflight_libsdvenc()` |
| `/usr/lib/libSdCommon.so` | `BtServicePrivate::msgProc` 内调用 `prop_set_int("persist.sys.link.type", ...)` 的两处返回偏移 | `src/mazda_menu.c` `LIBSD_OFF_REJECT_LINK_SET` / `LIBSD_OFF_SWITCH_AA_SET` |

### 第四步：检查 init 脚本差异

核对解包后 `etc/init.d/` 下的：
- `S22property_service`
- `S30custom_config`（确认 `box_type=cp` 与原厂版本号字符串，打包时通过 `--factory-version` 传入）
- `S31load_bt_modules`
- `S32carplay_init`

`scripts/build_ota.py` 对每一处补丁都做了严格 `assert`，只要任一脚本行格式不同就会在打包阶段立即报错提示，绝不会静默产出残缺镜像。

---

## 4. 安全与防砖检查清单

- [ ] 已备份并校验你当前盒子的原厂 OTA `.bin`
- [ ] `scripts/build_ota.py` 的 kernel 与 rootfs `OTA CRC self-test` 均打印 `PASSED`
- [ ] 生成的 SquashFS 严格小于 `16.00 MiB`（`mtd2` / `mtd4` 分区上限）
- [ ] 两个 `.so` 均为 `ELF 32-bit LSB MIPS32r2 hard-float`，`GLIBC` 最高符号版本 `<= 2.22`
- [ ] 首次跨版本刷写时，建议将盒子插在**纯供电 USB 口或电脑 USB 口**（避免旧版本占满 64 MiB RAM）
- [ ] 所有实车测试均在驻车安全状态下进行
