# Offset map: Lexus `202610081657` -> Jolion pack `202503272203CA`

> **Reference only.** Since JL2 the sources contain none of these values: [`common/fw_resolve.h`](../../common/fw_resolve.h)
> finds every hook point at run time. This table is the proof of what it must find on `202503272203CA`, and a starting
> point if a future pack is not recognised. Names such as `EXPECTED_*` and `sd_resolve_addresses()` refer to JL1.

Every hook constant the Lexus profile hardcodes, re-found by disassembling the **stock `202503272203CA` rootfs**
(platform `AX1800M`, custom `suding`; ELF32 MIPS32r2 little-endian). All values are file offsets / virtual
addresses read straight from the stock binaries; nothing is guessed. Disassembly: `llvm-objdump -d`, symbols:
`llvm-nm -D`, section layout: `llvm-readelf -S/-l`.

## Architecture difference (why this is not a 1:1 renumbering)

The Lexus pack ships one monolithic **non-PIE** `sdDongle`, so the RX350 profile hardcodes absolute addresses.
The `202503272203CA` pack is split: `sdDongle` is a thin 75 KB non-PIE exe, and almost every hook target lives in
**PIC shared libraries** (`libSdCarplay.so`, `libAirPlay.so`, `libCoreUtils.so`, all `NEEDED` by `sdDongle`, so they
are mapped before `libjolion_menu.so`'s constructor runs). Their load bases are only known at run time, so
`jolion_menu.c` resolves them in `sd_resolve_addresses()`:

* exported symbols: `dlsym(RTLD_DEFAULT, ...)`;
* non-exported data (CFString objects, touch arrays): `dladdr()` base of `libSdCarplay.so` + the file offset below
  (anchored by checking that exported `cmdHidMsgProcExt` sits at exactly `+0x44d98`, otherwise FAIL-OPEN);
* PIC prologue stubs are built at run time with `t9` = the real function address so the replicated `lui gp / addiu gp /
  addu gp,gp,t9` prologue recomputes `gp` correctly (fixed-address stubs would be wrong for a PIC library).

`sdsdk` is stripped and monolithic non-PIE, so absolute addresses still work there (`libjolion_name.so`).
Libraries here have `p_vaddr == p_offset` for the first LOAD segment, so a "file offset" below is also the
unrelocated virtual address.

## Table

`Lexus addr` is in the Lexus `sdDongle`/`sdsdk`/lib it came from. `Proof` is real bytes from the stock Jolion
binaries (little-endian words, as in `rx350_menu.c`'s `EXPECTED_*`).

### sdDongle (non-PIE exe, base 0x400000)

| constant | lexus addr | jolion addr/value | how resolved | proof (bytes) | confidence |
|---|---|---|---|---|---|
| `ADDR_SD_GET_SCREEN_MODE` | `0x00419440` | `0x004062e0` (exported `_Z25getScreenModeFromInitModeP18AirPlayModeChanges`, size 0x68) | `llvm-nm -D`; `dlsym` at run time (const kept as fallback) | `8c830000 24020001 14620007 24050003` == Lexus `EXPECTED_SD_GSM0..3` byte-for-byte | high |
| `ADDR_SD_FAKE_AUTO_EXIT_LO` | `0x004189b4` | `0x0040593c` (`FakeAutoImpl::stopAutoExtProcesss`, W, size 0x130) | symbol table; function size equals Lexus (0x130) | prologue `3c1c0001 279c2cb4 0399e021 27bdffd8`; calls `switch_board_mode(1,3)` (`24040001` at +0x70) with return address `0x4059b0` inside range | high |
| `ADDR_SD_FAKE_AUTO_EXIT_HI` | `0x00418ae4` | `0x00405a6c` (LO + 0x130) | LO + symbol size | as above (`0x40593c+0x130`) | high |

### libSdCarplay.so (PIC)

| constant | lexus addr | jolion addr/value | how resolved | proof (bytes) | confidence |
|---|---|---|---|---|---|
| `ADDR_SD_CMD_HID_PROC_EXT` | `0x0042fff8` | `+0x00044d98` (exported `cmdHidMsgProcExt`, size 0x4b4) | `dlsym`; anchor check vs `dladdr` base | `3c1c0004 279cf338 0399e021 27bdff80` (HID0..3: `lui gp,0x4; addiu gp,gp,-0xcc8; addu gp,gp,t9; addiu sp,sp,-128`) | high |
| `ADDR_SD_REQUEST_UI` | `0x004270b4` | `+0x0003bf50` (exported `AirplayClientSendCmdRequestUI`, size 0x18c, `void(void)`) | `dlsym` | `3c1c0005 279c8180 0399e021` (PIC prologue) | high |
| `ADDR_SD_BORROW_FLAG` | `0x00566f20` | `+0x0007d144` (exported `screen_borrow_front_flag`, `.sbss`) | `dlsym` (`llvm-nm -D`: `B`) | `.sbss` 0x7d108..0x7d1c0 contains it | high |
| `ADDR_SD_BORROW_REF` | `0x00566f24` | `+0x0007d148` (exported `screen_borrow_count_ref`) | `dlsym` (adjacent to flag, same +4 as Lexus) | `.sbss` | high |
| `ADDR_SD_CFSTR_UUID` | `0x0051d974` | `+0x00063e74` | CFString object in `.rodata`, located by its CFString header word `00010756 7fffffff` followed by the ASCII text | `00010756 7fffffff 64697575 00000000` (CFString header, ASCII `uuid`, NUL); referenced as `addiu $5,$5,0x3e74` right before `CFDictionaryGetValue` in `cmdHidMsgProcExt` (0x415b8..0x415c4) | high |
| `ADDR_SD_CFSTR_HID_REPORT` | `0x0051dc70` | `+0x00064170` | same CFString layout, string `"hidReport"` | `00010756 7fffffff 52646968 726f7065` (CFString header, ASCII `hidReport`) | high |
| `ADDR_SD_IS_SCALE_Y` | `0x005675dc` | `+0x0007ddec` (`int32_t[3]`, `.bss`) | `cmdHidMsgProcExt` code: `-0x7fe4($gp)` = page `0x80000`, `addiu $2,$2,-0x2214` (0x41500) | `.bss` = 0x7d1c0..0x7e904 (zero-init, filled by stock code at run time). Order/spacing identical to Lexus (+0xc,+0x18,+0x28,+0x38,+0x44) | medium-high |
| `ADDR_SD_IS_SCALE_X` | `0x005675e8` | `+0x0007ddf8` (`int32_t[3]`) | `addiu ...,-0x2208` (0x4156c) | as above; stored `1` when `touch_w[i] != g_video_width` | medium-high |
| `ADDR_SD_TOUCH_H_ARR` | `0x005675f4` | `+0x0007de04` (`int16_t[3]`) | `addiu ...,-0x21fc` (0x413c4, 0x414d8), read with `lh` and compared to video height | as above | medium-high |
| `ADDR_SD_TOUCH_W_ARR` | `0x00567604` | `+0x0007de14` (`int16_t[3]`) | `addiu ...,-0x21ec` (0x41024, 0x447cc) | as above | medium-high |
| `ADDR_SD_TS_UUID_ARR` | `0x00567614` | `+0x0007de24` (`void*[3]` CFStringRef) | `addiu ...,-0x21dc` (0x41604): `sw $2,0($17)` stores a freshly created CFString | as above | medium-high |
| `ADDR_SD_TS_TYPE_ARR` | `0x00567620` | `+0x0007de30` (`int32_t[3]`) | `addiu ...,-0x21d0` (0x415dc) | as above | medium-high |

The six arrays are `.bss` (not initialised data): their *contents* (UUIDs, report type, native panel size) are filled
by the stock stack at run time from the head unit's HID descriptor and cannot be read from the file. Their
addresses follow from the code; the layout (6 arrays, same spacing and order as Lexus) is strong corroboration.

### libAirPlay.so (PIC)

| constant | lexus addr | jolion addr/value | how resolved | proof (bytes) | confidence |
|---|---|---|---|---|---|
| `ADDR_SD_AP_SESSION_START` | `0x00472b90` | `+0x00017430` (exported `AirPlayReceiverSessionStart`) | `dlsym` | `3c1c0003 279c5080 0399e021 8f998174` (AP0..3; 4th is `lw t9,-0x7e8c(gp)`, same shape as Lexus `8f9981b4`) | high (address) |
| session `+0xc0` clientDeviceID, `inStartInfo[0]` clientName | (struct layout, not address) | unverified | `lw $6,0xc0($16); lw $7,0xc4($16)` at 0x17c08 supports `+0xc0`; `startInfo[0]` carried over from Lexus | n/a | medium (hook is optional; if the layout differs it only affects live iOS name sync) |

### libCoreUtils.so (PIC), all exported

| constant | lexus addr | jolion addr/value | how resolved | proof (bytes) | confidence |
|---|---|---|---|---|---|
| `ADDR_SD_CF_DICT_GET_VAL` | `0x00490ac8` | `+0x00019e68` `CFDictionaryGetValue` | `dlsym` | `3c1c000b 279c4798` (PIC prologue) | high |
| `ADDR_SD_CF_DICT_GET_DATA` | `0x004a6740` | `+0x00030ad0` `CFDictionaryGetData` | `dlsym` | `3c1c000a 279cdb30` | high |
| `ADDR_SD_CF_STR_CMP` | `0x0049159c` | `+0x0001a93c` `CFStringCompare` | `dlsym` | `3c1c000b 279c3cc4` | high |
| `ADDR_SD_CF_STR_GET_CSTR` | `0x00491268` | `+0x0001a608` `CFStringGetCString` | `dlsym` | `3c1c000b 279c3ff8` | high |

### Prologue words (`EXPECTED_*`, new constants in `jolion_menu.c`)

| constant | lexus | jolion | note |
|---|---|---|---|
| `EXPECTED_SD_HID0..3` | `3c1c0014 279ccf68 0399e021 27bdff80` | `3c1c0004 279cf338 0399e021 27bdff80` | read from `libSdCarplay.so+0x44d98` |
| `EXPECTED_SD_GSM0..3` | `8c830000 24020001 14620007 24050003` | unchanged | read from `sdDongle+0x4062e0` |
| `EXPECTED_SD_AP0..3` | `3c1c0010 279ca3d0 0399e021 8f9981b4` | `3c1c0003 279c5080 0399e021 8f998174` | read from `libAirPlay.so+0x17430` |

### libSdCommon.so (return offsets after `prop_set_int("persist.sys.link.type", v)` inside `BtServicePrivate::msgProc`, W @ 0xc7c4)

| constant | lexus | jolion | how resolved | proof | confidence |
|---|---|---|---|---|---|
| `LIBSD_OFF_REJECT_LINK_SET` | `0x0000e010` (jalr at 0xe008) | `0x0000c918` (jalr at 0xc910) | Both rejects, "persist.suding.connect.type is set auto, so carplay can not start" (0xcbac, then `$5=1`) and "...set carplay, so auto can not start" (0xcf98, then `$5=0`), end with `b 0xcfbc` / delay `addiu $4,$4,0x3f6c` (`"persist.sys.link.type"`), and `0xcfbc: b 0xc910` with delay `lw $25,-0x7d34($gp)` (the same `prop_set_int` GOT slot used at 0xcc48 and 0xd088). `0xc910: jalr $25; nop` is the shared tail, return address `0xc918`. The fall-through into 0xc910 sets `"persist.allname.btname"` via a different callee; that call is filtered out because the hook keys on `key == "persist.sys.link.type"` | words at 0xc908: `8f9981ac 24843ddc 0320f809 00000000` (`lw $25`, `addiu $4,..,0x3ddc`, `jalr $25`, `nop`); string 0x13ddc `persist.allname.btname`, 0x13f6c `persist.sys.link.type` | high |
| `LIBSD_OFF_SWITCH_AA_SET` | `0x0000e0e8` (jalr at 0xe0e0) | `0x0000d094` (jalr at 0xd08c) | the path after "Current mode is carplay" / "switch android auto mode", with `$5 = 1` (0xd080) and `$4 = "persist.sys.link.type"` (0xd090 delay slot) | words at 0xd084: `8f84802c 8f9982cc 0320f809 24843f6c`; layout is `jalr+8`, same as Lexus | high |
| (not hooked) 0xcc54 | n/a | `jalr` at 0xcc4c, val 0, "Current mode is Android auto" / "#switch carplay mode" | present in this pack, no Lexus equivalent; left unhooked | n/a | informational |

### libsdvenc.so (profile patch, `rx_preflight_libsdvenc`)

| constant | lexus | jolion | how resolved | proof | confidence |
|---|---|---|---|---|---|
| `h264_soft_new_video_encoder_handle` | n/a | `+0x000824b0` (size 0x37c) | `dlsym` | prologue `3c1c0003 279c6de0` | high |
| `VENC_PROFILE_INSN_OFF` | `+0x1b8` (0x76f98-0x76de0) | `+0x1b8` (0x82668-0x824b0), unchanged | `lw $25,-0x7dc0($gp); jalr $25; addiu $5,$5,0x7f94` at 0x82660..0x82668 (the string pointer is the delay-slot arg of the profile-apply call) | word at 0x82668: `24a57f94` | high |
| `VENC_PROFILE_HIGH_INSN` | `24a5c7a8` | `24a57f94` (`"high"` at 0x87f94) | disassembly + `.rodata` string | as above | high |
| `VENC_PROFILE_BASELINE_INSN` | `24a5c794` | `24a57f80` (`"baseline"` at 0x87f80) | `.rodata` string, 0x14 bytes below `"high"` as in Lexus | `0x87f94-0x87f80 = 0x14` equals Lexus `0xc7a8-0xc794` | high |
| encoder struct: x264 handle `+1260`, SPS ptr `+1264`, SPS len `+1268`, `pic_in +864` | same | **unchanged** (verified) | `h264_soft_get_video_sps_pps` reads `0x4f0($4)` / `0x4f4($4)`; `new_..._handle` stores x264 handle at `0x4ec($16)`; `encode_video_frame` uses `0x360($16)` (pic_in), `0x370` (pts), `0x39c/0x3a0` (planes) | `lw $2,0x4f0($4)`, `sw $2,0x4ec($16)` | high |

### sdsdk (stripped non-PIE exe, base 0x400000), used by `jolion_name.c`

| constant | lexus addr | jolion addr/value | how resolved | proof (bytes) | confidence |
|---|---|---|---|---|---|
| `ADDR_SDSDK_COD_LI` | `0x0041847c` | `0x00417d90` | HCI Write_Class_of_Device (opcode 0x0c24): `lui $6,0x92d4; addiu $6,$6,0x0c24; li 4; li 0x24; jal 0x44cb18` immediately after the `li v0,8` + `sb v0,0x20(sp)` that builds CoD byte 0. Other `0x0c24` sites (0x417f54, 0x4646d0, 0x4647e0, 0x464844) do not match the `li 8 / 4 / 0x24` pattern | words at 0x417d84: `afa20014 24020003 afa20010 24020008 a3a20020 3c0692d4`; target word `24020008` (`EXPECTED_COD_INSN`) | high |
| `ADDR_SDSDK_NAME_SKIP` | `0x0040ebcc` | `0x0040ead4` | `lb $2,0x18($16)` (device name byte 0) -> `beqz $2,0x40eb54`; target 0x40eb54 enters the remote-name request path (`jal 0x418824`). Device struct: mac +0, name +0x18, cod +0x114 | words at 0x40eacc: `24630010 82020018 1040001f 00000000`; target `1040001f` (`EXPECTED_NAME_SKIP`), patched to `1000001f` | high |
| `ADDR_SDSDK_CANCEL_TIMER` | `0x00410814` | `0x00410648` | log string "delete auto conn timer." follows the body (0x410654) | prologue `27bdffe0 3c05004a 3c040049 24a5a15c` | high |
| `ADDR_SDSDK_AT_CC` | `0x004110d0` | `0x00410e88` | caller of `AT#CC` string xref (0x43ddfc -> `jal 0x410e88`) | prologue `27bdffd0 afb00028 afbf002c 0c104192 3c10004c` (5 words, `exp_cc`); the `jal` is `jal 0x410648` (cancel timer) | high |
| `exp_cc[3]` | `0c104205` (`jal 0x410814`) | `0c104192` (`jal 0x410648`) | decode: `(0x410648>>2) & 0x3ffffff = 0x104192` | as above | high |
| `s_cc` resume | `0x4110e4` (+0x14) | `0x00410e9c` (+0x14); cancel call via `t9 = 0x00410648` | rebuilt in `install_bt_connect_hooks` | n/a | high |
| `ADDR_SDSDK_HFP_AUTOCONN` | `0x004103ac` | `0x004102ac` | `hfp_auto_connect` timer callback: the timer-create function `0x44bc64` is called with `lui $2,0x41; addiu $2,$2,0x2ac` (callback) and the log "delete auto conn timer" family | prologue `27bdffd8 afb00018 3c10004c 8e020c44` (`exp_auto`, differs from Lexus `27bdff98 afb00058 3c10004c 8e021508`) | medium-high (identified by timer-registration + semantics, not by Lexus byte match) |
| `s_auto` resume | `0x4103bc` (+0x10) | `0x004102bc` (+0x10); next insn `afb1001c` | rebuilt | n/a | medium-high |
| `ADDR_SDSDK_CONNECT_MAC` | `0x00412fd0` | `0x00412d80` | called from 0x42ce20 with `(str,len)` right before logging "do_connect_device:%s"; first call is cancel_timer | prologue `27bdffc8 afb00020 00808025 afb10024` | high |
| `strcat` hook | n/a | unchanged (PLT 0x4a5770 `strcat`, 0x4a5ea0 `strcpy`) | sdsdk does `strcpy(dst+0x10, vendor_name)` then `strcat(dst+0x10, last-4-hex)`; hook compares `dst == "Haval-wireless"` and suppresses the 4-hex suffix | n/a | high |

## UNRESOLVED / unverified

* **No constant is UNRESOLVED.** Nothing in this table was left to a guess.
* Unverified (cannot be read from the file; needs a car or a dongle log, see `TODO(car-tune)` in the sources):
  * `AirPlayReceiverSessionStart` struct fields (`+0xc0` clientDeviceID, `startInfo[0]` clientName): only affects
    optional live iOS name sync;
  * that the dongle's running libraries are byte-identical to this rootfs. `build_ota.py` bundles only
    `sdDongle` and the 4 `STOCK_LIBS` (`libSdAuto.so`, `libSdCommon.so`, `libSdSampleRate.so`, `libSdUtils.so`) and pins
    the MD5s of `sdDongle` and `libSdCommon.so`. `libSdCarplay.so`, `libAirPlay.so` and `libCoreUtils.so` are **not**
    bundled: they run from the rootfs and are checked at run time (`sd_resolve_addresses()` anchor +
    `verify_trampoline_words()` prologues), which FAIL-OPEN to the factory UI on a mismatch. With `--stock-dir`,
    `build_ota.py` also pins the MD5 of `libSdCarplay.so`.
* `persist.sys.wifi.ssid` is not referenced by this firmware. The SSID follows the BT name (`persist.allname.btname`,
  `sd.db`); both are set to `Haval-wireless`, verify the AP name on the device.
