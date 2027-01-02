# 技术架构与逆向工程笔记

本文记录 **Better CarPlay Dongle v2.0** 在同一君正 **Ingenic X1600 MIPS32r2** 芯片家族的两种主流无线 CarPlay 盒子变体上的关键逆向发现与工程实现细节：

- **平台 A — Boyi AX1800 SPI NAND（`192.168.18.9`）**：2023 美版 Mazda CX-5 (`202603131337MZ18`，`1280×480` 纯旋钮，A/B 双 16 MiB LZO SquashFS 分区）
- **平台 B — Boyi/Suding AX1800M SPI NOR（`192.168.1.101`）**：2021 美版 Lexus RX350 Base (`20261008RX2`，`800×480` 触屏 + Remote Touch 触摸板，应用层 `.tar` OTA 至 3.4 MiB JFFS2 `/usr/data`)

---

## 1. 解锁双协议与“一次性 AA 启动”机制

原厂 `S30custom_config` 在单协议 CarPlay 盒子上硬编码 `box_type=cp`；而在双协议出厂盒子上，双手机共存时则存在自动回连互抢、AA 断开后回不去选单的问题。

本项目的双协议调度架构在两个平台上完全统一：
1. **默认永远进 CarPlay 通道设备选单（`persist.sys.link.type = 0`）**：每次冷启动清理残留属性、创建蓝牙静默锁（`/tmp/.mazda_bt_idle` / `/tmp/.rx350_bt_idle`）并注入自定义菜单 `.so`。
2. **选中 iPhone（CarPlay）**：无需重启，定向蓝牙握手通过后 `sdDongle` 直接停止 `ScreenRecord` 并无缝切入实时无线 CarPlay；手动断开退回菜单时，`custom_sr_init()` 自动重载设备库并恢复静默待机。
3. **选中 Android（Android Auto）**：写入一次性标志 `/usr/data/.next_boot_aa`（内容为目标手机 12 位蓝牙 MAC），触发 `persist.sys.link.type = 1` 重启；下次启动读取并**立刻删除**该标志，把目标 MAC 写入 `/tmp/.{mazda,rx350}_target_mac` 并启动 live AA。即使中途断电或 AA 启动失败，下一次重启仍安全回到主菜单。

---

## 2. 设备端实时渲染与 H.264 编码实现

为了实现动态设备列表（中/英/日混合名称、实时移除、长按红框确认、12 辐加载动画），我们在盒子 MIPS32 CPU 上直接渲染并复用原厂 `/usr/lib/libsdvenc.so`（内嵌 `x264`）实时编码，核心底层实现细节如下：

1. **绕过 `libsdvenc.so` 未使用的未定义符号**
   - 原厂 `libsdvenc.so` 引用了未使用的 `g2d_RGB32ToYUV420Ext`，改用 `dlopen(..., RTLD_LAZY | RTLD_LOCAL)` 并导出桩函数 `int g2d_RGB32ToYUV420Ext(void) { return -1; }`。
2. **运行时热补丁 `x264` Profile：`"high"` → `"baseline"`**
   - `h264_soft_new_video_encoder_handle + 0x1b8` 默认传入 `"high"`（`0x24a5c7a8`），马自达与丰田/雷克萨斯车机解码器均会拒收并在 2 秒后断流。预检时将其精准补丁为同段只读字符串 `"baseline"`（`0x24a5c794`），写完立即 `mprotect` 恢复 `PROT_READ | PROT_EXEC` 并双清指令缓存。
3. **强制纯 IDR 帧 + 4 字节起始码规范化**
   - 每次编码强置 `pic_in.i_type = 1`（`X264_TYPE_IDR`），只接收 `ntype == 5` 关键帧，并统一规范化为 4 字节 `00 00 00 01`（避免原厂 `video_fake_push_frame_cb` 覆盖前 4 字节破坏 3 字节起始码 IDR 头）。
4. **安全封装发送缓冲（适配 `findH264StartCode`）**
   - 原厂扫描 SPS/PPS 时会向后多读缓冲区，每次送帧前拷贝到独立发送缓冲（原厂回调会原地加密）并在 `len` 之后零填充 `128` 字节。
5. **丰田 / 雷克萨斯 `special_count=1` 专有规则（RX350）**
   - 丰田/雷克萨斯车机要求仅在视频流起始发送**一次** AVCC SPS+PPS（`is_sps_pps=1`），之后所有帧均为纯 IDR（`is_sps_pps=0`），否则画面会闪烁或黑屏。

---

## 3. 定向蓝牙主动连接、四层秒撤与双层实时改名同步

- **定向主动回连（`sdsdk`）**：Hook `/usr/bin/sdsdk` 的 `AT#CC (0x004110d0)` 与 `hfp_auto_conn_cb (0x004103ac)`，当目标 MAC 文件存在时，先调用 `cancel_autoconn_timer (0x00410814)`，再直接调用原厂 `do_connect_device(mac12, 12) (0x00412fd0)` 主动从口袋唤起指定手机。
- **双层实时设备名同步（两套方案均已内置，iOS + Android 全覆盖）**：
  - **蓝牙层（`sdsdk` `0x0040ebcc`）**：原厂 `sdsdk` 在重连已配对设备时会检查 `sd.db` 缓存 `dev->name[0]`，非空就跳过 `HCI_Remote_Name_Request (0x0419)`。在 `libmazda_name.so` / `librx350_name.so` 中将 `0x0040ebcc` 的 `beqz $v0, 0x40ec4c`（`0x1040001f`）调整为无条件跳转 `b 0x40ec4c`（`0x1000001f`），每次重连异步刷新远程蓝牙名并写回 `sd.db`，全程保留蓝牙配对密钥。
  - **CarPlay 层（`sdDongle` `AirPlayReceiverSessionStart`：Mazda `0x00473930` / RX350 `0x00472b90`）**：挂钩 `AirPlayReceiverSessionStart` 读取 `inStartInfo->clientName`（`+0x0`）与 `inSession->clientDeviceID`（`+0xc0`）做权威更新，并阻止蓝牙层泛型 `"iPhone"` 反向覆盖真实设备名。
- **四层原位取消（打断连接与配对）**：写静默锁封死 `sdsdk` 回拨 + `BtServicePrivate::msgProc` 硬拦截并踢 `AT#CD/AT#P0` + `prop_set_int` 阻断 `link_type=1` + 后台三次调用 `hostapd_cli`/`wpa_cli disassociate` 踢掉在途 Wi-Fi 会话。
- **严防 Android Auto 被误判为 CarPlay**：严格只认 Apple 专属 `00000000DECAFADE` 与 `SIFF5A`，且已识别 `PROTO_AA` 时硬禁止覆盖为 `PROTO_CP`。

---

## 4. AX1800M SPI NOR 应用层注入与双输入架构（RX350）

相比 AX1800 NAND 整机重打包 SquashFS，**AX1800M SPI NOR（16 MiB Flash）** 采用了完全非破坏性的应用层 `.tar` 覆盖机制：

1. **利用原厂三级 init 钩子零动只读 rootfs**：
   - `S31load_bt_modules` 若发现 `/usr/data/lib/sdsdk` 存在则优先运行它 → 我们的 4.3 KB `sdsdk` 启动器设置 `LD_PRELOAD=/usr/data/lib/librx350_name.so` 后 `execv("/usr/bin/sdsdk")`（首次启动一次性清理 `/usr/data/sd/sd.db` 以使 `Lexus-wireless` 立即生效）。
   - `S32carplay_init` 将 `/usr/data/lib/sdDongle` 与 `*.so` 拷贝到 `/tmp/bin/`、`/tmp/lib/` 启动，并带 5 秒 `pidof sdDongle` 硬件级看门狗（若进程崩溃自动清空 `/usr/data/lib/*` 恢复原厂）→ 我们的 6.4 KB `sdDongle` 启动器 `execv("/usr/data/lib/orig/sdDongle")`，保持进程 `basename == "sdDongle"` 100% 兼容看门狗。
   - `S60swupdate` 启动原厂 `lighttpd` 后，我们的后台协程将暗黑版 Web 后台覆写至 `/tmp/shttpd`，先用 `lighttpd -tt` 预校验配置语法再切换，异常时自动回退 `/etc/lighttpd.conf`。
2. **双输入统一抽象（触屏 + Remote Touch 触摸板 + 物理键）**：
   - 在 `cmdHidMsgProcExt` 中优先按 `sdDongle` 原生 `ts_uuid_arr[]` 与缩放表解析 8 寸直触屏（`hidType 4`，过滤 `<11` 角落噪声），命中共享几何函数 `rx_hit_test()`：点右侧卡片连接/秒撤、长按 1.0 秒删设备、**直接点左侧悬浮 Lexus 车标调用 `AirplayClientSendCmdRequestUI (0x004270b4)` 返回雷克萨斯原车界面**；
   - 非触屏 HID 按报文长度精确分流：`len >= 5` 走 Remote Touch 间接触摸板（带 Report-ID 检测、防误触滑动步进、轻触/按压选中、1.2s 长按删设备），`len 2..4` 走旋钮/方向键，严格过滤 1 字节方向盘多媒体键（`hidType 7`）；同时自动记录前 40 条非触屏原始报码（`HID_NON_TS`）便于社区移植调参。
3. **JFFS2 闪存空间治理**：
   - `/usr/data` 总空间仅 3.4 MiB；`build_ota.py` 在打包时按 JFFS2 真实 4 KiB zlib 块压缩逐块估算占用并强制断言 `< 1850 KiB`（实际约 `1511 KiB`），且日志通过 0 字节软链 `/usr/data/log/rx350_menu.log -> /tmp/rx350_menu.log` 存放在 RAM tmpfs，零闪存磨损又可直接被 `minizip.cgi` 一键导出。

---

## 5. 64 MiB 内存治理、盲审加固与安全防护

两套方案均经过独立盲审与全链路加固：
- **自动释放 `x264` 与画布 RAM**：空闲 12 秒或进入实况后销毁 `x264` 与 RGBA 画布（归还约 10–12 MiB RAM），固定前 6–8 槽位保留空闲焦点 IDR 缓存。
- **全链路 Fail-Open 防砖**：预检所有资源边界，并由 `common/fw_resolve.h` 在开机时定位 `libsdvenc.so` 与全部挂钩点（未唯一匹配即回退）；`custom_sr_init` 同步初始化编码器并在失败时通过重定位原函数桩干净回退原厂 UI 与 HID。
- **AA 断连看门狗**：独立父进程线程监听 `FakeAuto` 退出点与 `sys.auto.connect.state`（12s / 20s 宽限期，首次冷启 60s），超时直接 `prop_set_int` + 写属性 + `sync()` + `reboot(RB_AUTOBOOT)` 避免大进程 `fork()` OOM。
- **Web 后台与 CGI 安全**：所有写操作 CGI 强制 `POST` + 动态/白名单 `HTTP_HOST` 与同源 `Origin` 校验；前端本地刷机预检 AX1800 头/MD5 或 USTAR 校验和/路径穿越，完整支持 Safari 与 Chrome 浏览器本地文件读取。
