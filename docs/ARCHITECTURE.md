# 技术架构与逆向工程笔记

本文记录 **Mazda Wireless Bridge（`202603131337MZ17`）** 在 **Ingenic X1600 / Boyi AX1800（MIPS32r2 小端硬浮点，64 MiB RAM，16 MiB A/B LZO SquashFS）** 上的关键逆向发现与工程实现细节。

---

## 1. 解锁双协议与“一次性 AA 启动”机制

原厂 `S30custom_config` 将单协议 CarPlay 盒子硬编码为 `box_type=cp`。将其切换为 `box_type=cp_aa` 后，盒子同时具备无线 CarPlay 与无线 Android Auto 能力，但原生逻辑在双手机共存时会自动回连上次的通道。

本项目的双协议调度架构：
1. **默认永远进 CarPlay 通道设备选单（`persist.sys.link.type = 0`）**：每次冷启动由 `S30custom_config` 清理残留属性、创建 `/tmp/.mazda_bt_idle` 静默锁并启动带 `LD_PRELOAD=/usr/lib/libmazda_menu.so` 的 `sdDongle`。
2. **选中 iPhone（CarPlay）**：无需重启，定向蓝牙握手通过后 `sdDongle` 直接停止 `ScreenRecord` 并无缝切换为实时无线 CarPlay；手动断开 CarPlay 退回菜单时，`custom_sr_init()` 自动重载设备库并恢复静默待机。
3. **选中 Android（Android Auto）**：写下一次性标志 `/usr/data/.next_boot_aa`（内容为目标手机 12 位蓝牙 MAC），触发 `persist.sys.link.type = 1` 重启；下次启动时 `S30custom_config` 读取并**立刻删除**该一次性标志，把目标 MAC 写入 `/tmp/.mazda_target_mac` 并启动 live AA。即使断电或 AA 启动失败，下一次重启仍会安全回到 CarPlay 主菜单，绝不会死循环卡死。

---

## 2. 马自达 `1280×480` 设备端实时渲染与 H.264 编码踩坑实录

为了实现动态设备列表（中/英/日混合名称、实时移除、长按红框确认、12 辐 Apple 菊花动画），我们在盒子上直接渲染并复用原厂 `/usr/lib/libsdvenc.so`（内嵌 `x264`）实时编码，解决并验证了以下 4 个关键底层问题：

1. **绕过 `libsdvenc.so` 未使用的未定义符号**
   - 原厂 `libsdvenc.so` 引用了未使用的 `g2d_RGB32ToYUV420Ext`，`dlopen(..., RTLD_NOW)` 会报错。改用 `RTLD_LAZY | RTLD_LOCAL` 并在 `libmazda_menu.so` 导出桩函数 `int g2d_RGB32ToYUV420Ext(void) { return -1; }`。
2. **运行时热补丁 `x264` Profile：`"high"` → `"baseline"`**
   - `h264_soft_new_video_encoder_handle + 0x1b8` 默认调用 `x264_param_apply_profile("high")`，生成 High Profile（`0x64`）码流，**马自达 CX-5 车机 H.264 解码器直接拒收并在 2 秒后断开 USB**。
   - 预检时将该条 `addiu` 指令（`0x24a5c7a8`）精准补丁为指向同段只读字符串 `"baseline"` 的 `0x24a5c794`，补完立即 `mprotect` 恢复 `PROT_READ | PROT_EXEC` 并双清指令缓存。
3. **强制纯 IDR 帧 + 4 字节起始码规范化**
   - 每次调用 `x264_encoder_encode` 前强置 `pic_in.i_type = 1`（`X264_TYPE_IDR`），只接收 `ntype == 5` 的关键帧，确保乱序播放缓存帧永不花屏；
   - `x264` 在 SEI 后的 IDR Slice 默认输出 3 字节起始码 `00 00 01`，而原厂 `video_fake_push_frame_cb (0x00430508)` 会无条件覆盖 `buf[0..3] = len - 4`，从而破坏 IDR NAL 头字节！因此在缓存入队时统一将所有 IDR 规范化为精确的 4 字节 `00 00 00 01`。
4. **规避原厂 `findH264StartCode (0x0042c178)` 越界读 Bug**
   - 原厂扫描 SPS/PPS 时的循环上界存在越界缺陷，会向后多读堆内存导致 PPS 损坏。每次送帧前先拷贝到独立发送缓冲（原厂回调会原地加密！），并在 `len` 之后零填充 `128` 字节。

---

## 3. 定向蓝牙主动连接与四层取消防漏机制

- **定向主动回连（`src/mazda_name.c`）**：Hook `/usr/bin/sdsdk` 的 `AT#CC (0x004110d0)` 与 `hfp_auto_conn_cb (0x004103ac)`，当 `/tmp/.mazda_target_mac` 存在时，先调用 `cancel_autoconn_timer (0x00410814)`，再直接调用原厂 `do_connect_device(mac12, 12) (0x00412fd0)` 主动从口袋唤起指定手机。
- **四层原位取消（打断连接与配对）**：
  1. 立即写入 `/tmp/.mazda_bt_idle` 锁死 `sdsdk` 侧 `AT#CC` 与 `hfp_autoconn` 自主回拨；
  2. `BtServicePrivate::msgProc` 在 `ST_IDLE` 状态下硬拦截所有在途 `JH/SA/UU(DECAFADE)/SI/AA` 报文并去重踢 `AT#CD + AT#P0`；
  3. `prop_set_int` 在 `ST_IDLE` 状态下禁止 `persist.sys.link.type = 1` 触发 AA 重启；
  4. 取消线程在 `0ms / +550ms / +1450ms` 调用 `wpa_cli -p /var/run/hostapd/ -i wlan0 disassociate` 踢掉已拿到 5 GHz Wi-Fi 凭证的在途 CarPlay/AA 会话。
- **严防 Android Auto 被误判为 CarPlay**：严格只认 Apple 专属的 `00000000DECAFADE` 或 `SIFF5A`（iAP2 Sync 头），绝不匹配通用 `SI` RFCOMM 数据包，且 `g_aa_mode == 1` 或已识别 `PROTO_AA` 时硬禁止覆盖为 `PROTO_CP`。

---

## 4. 64 MiB 内存治理、闪存保护与安全加固

经过两轮独立代码盲审后落地的稳定性加固：

- **自动释放 `x264` 与画布内存**：菜单空闲 12 秒或进入实时 CarPlay 时自动销毁 `x264` 上下文并释放 `2.4 MiB` RGBA 画布（归还约 **12 MiB RAM**），仅保留固定在前 8 槽位的空闲焦点 IDR 缓存；下次操作若命中缓存零开销，未命中则按需重建。
- **零闪存日志磨损**：全部调试日志写入 RAM tmpfs（`/tmp/mazda_menu.log`）并做 64 KiB 双文件轮转，不再直写 UBIFS `/usr/data/log`。
- **全链路 Fail-Open 防砖**：启动时先校验资源/字库全量边界、验证 `libsdvenc.so` 偏移并原子预检两条 trampoline；任何校验失败或运行期编码器初始化失败均自动解除蓝牙锁、回退原厂 UI。
- **AA 断连看门狗**：在 `link_type == 1` 进程中运行独立父进程线程，监听 `FakeAuto` 退出点与 `sys.auto.connect.state`（12s 断连宽限期，蓝牙重连时自动延至 20s；首次连接超时 60s），超时后直接 `prop_set_int` + 写属性文件 + `sync()` + `reboot(RB_AUTOBOOT)` 避免大进程 `fork()` OOM。
- **Web 后台与 CGI 防护**：`return_menu.cgi` 与 `devices.cgi` 写操作仅接受 `POST` 且校验 `HTTP_HOST`（仅允许 `192.168.18.9`）与同源 `Origin`；前端本地刷机预检 128 KiB 头部、分区顺序、`hsqs` 魔数与整包 `ota_img_packet_md5`。
