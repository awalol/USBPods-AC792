# USB 96 kHz／24 bit 开流后控制器发送断言

日期：2026-12-11。项目为 USBPods AC7925BE，代码调查基线为 `812a74f1196fe45ee81df6b13cb27296aa0b1f17`。这是 [LDAC Source 报告](2026-12-11-ac7925be-ldac-source.md) 中尚未完成的 96 kHz 板端矩阵的后续调查；本报告不把主机测试或链接成功当作故障消除的板端证据。

## 用户现场与已确认的崩溃位置

用户报告在打开 USB 96 kHz／24 bit 后崩溃。原始附件已留存为 `tmp/usb96-crash/user-crash.log`，开头为：

```text
[00:00:06.619]start_enc_req_prob_cb
[00:00:06.623]file:/jks/workspace/wifi_video_sdk_all_export_gitlab/wifi_sdk/lib/btctrler/Classic/lmp_rxtx_v2.c, line:1114, task:IDLE0
[00:00:06.635]ASSERT-FAILD: bulk->offset == bulk->len 46862, 294
```

随后日志进入 uboot 和 DDR 初始化，表明发生了重启。开头没有包含此前的 USB alternate setting、时钟设置、编码器协商和断开／重连过程，不能从这份日志确定当时使用 LDAC、LHDC 还是 SBC，也不能确认当时的固件版本、UAC 模式或 FFT 后端。

用当前仓库的 `sdk/cpu/wl83/liba/btctrler.a` 提取并通过杰理 `opt.exe -S` 转为 LLVM IR，确认 `lmp_rxtx_v2.c` 第 1114 行对应内部函数 `lmp_conn_tx_result()`。它在发送完成标志置位时，检查发送队列头的 `bredr_tx_bulk.offset` 与 `len`；两者都是 16 位字段。本次分别为 46862 和 294，说明控制器看到的发送块状态不一致。尚不能据此区分内存覆写、失效队列项、完成事件与队列错配，或其他控制器时序问题。

`start_enc_req_prob_cb()` 的当前库实现会调用 `link_conn_set_sc_encrypt()` 或 `link_conn_set_encrypt()`。该日志只说明相邻的加密启动活动，不足以证明加密是根因；更不能把它误读成音频编码器 START 日志。`task:IDLE0` 也是断言时 SDK 返回的任务名，不能据此归因于空闲任务本身。

证据文件：

- `tmp/usb96-crash/lmp_rxtx_v2.c.o.ll` 与 `lmp_conn_tx_result.ll`。
- `tmp/usb96-crash/link_conn_set_encrypt.ll` 与 `link_conn_set_sc_encrypt.ll`。
- 控制器库 SHA-256：`db5a35e85a22dc0cc0c3217ca7a5a3742a0a5a65cc9adb0b50ca16f01f8debb9`。
- 用户日志 SHA-256：`c2f38678dc335e32d730ec11be111c32c34dad782f22f6e3312560b3710cd96c`。

以上为本地 SDK 工具产生的静态库分析，不是控制器运行轨迹，也尚未建立崩溃设备镜像与当前库的二进制一致性。

## 应用层发现与保护性修改

`bt.c` 中 USB 格式变化重连原先直接进入 `disconnect_peer('r')`，未像现有 LDAC／LHDC 设置变更路径一样，先通过 `a2dp_sbc_encoder_init(NULL)` 停止旧音频流水线。与此同时，5 ms 定时器和已排队的 media-ready 回调仍会执行 `usbpods_audio_pump()`。

本轮做两处局部修改：

1. USB 格式变化确认需要重连时，先停止旧编码器，再提交断开命令。
2. `pump_dispatch()` 在 `disconnecting` 期间跳过音频 pump，仍正常清除回调合并标志。

这保证应用在该重连路径中停止消费／编码旧会话 PCM，并且在异步断开期间不再通过这些回调提交媒体包。修改不涉及 `upstream/`、控制器库、USB 描述符或其他 SDK 应用。

**这是一项已验证的应用层保护，不是已证实的控制器断言根因修复。** 它不会直接修复控制器内部队列；若断言出现在首次建链且从未启动媒体，本修改也不能解释该场景。没有删除或绕过 SDK 的断言。

## 主机回归与构建

新增蓝牙回归检查：格式重连停止一次旧流水线，断开期间已排队的 pump 不执行媒体处理，重复格式通知不重复断开或停止。新测试使用基线 `HEAD:.../bt.c` 时在 `stops == previous_stops + 1` 处失败；修改后在 LHDC／LDAC 四种开关组合下通过。原代码失败记录为 `tmp/usb96-crash/host-bt-before-fix.log`。

通过的命令：

```powershell
python sdk/apps/USBPods/tools/test_bt.py --ldac
python sdk/apps/USBPods/tools/test_audio.py
python -X utf8 sdk/apps/USBPods/tools/test_uac_speaker_rx.py
python sdk/apps/USBPods/tools/test_ldac_audio.py --mock-wl83-fft
sdk/tools/utils/make.exe -C sdk UAC=2 LHDC=1 LDAC=1 LDAC_HW_FFT=1 LHDC_HW_FFT=1 -j8
```

日志位于 `tmp/usb96-crash/host-test_*.log` 和 `build-uac2-lhdc1-ldac1.log`。USB 接收脚本首次在 Windows 默认 GBK 解码源码时失败，随后用 `-X utf8` 运行通过，未修改脚本逻辑。主机测试运行实际应用状态机、USB 接收或编码源代码，但蓝牙控制器、硬件 FFT 和 SRC 仍为桩或模型，无法复现闭源控制器完成队列。

构建目标为 `ac792n_USBPods`，192 MHz Debug，`UAC=2 LHDC=1 LDAC=1 LDAC_HW_FFT=1 LHDC_HW_FFT=1`。`firmware` 目标编译、链接成功，更新共享路径 `sdk/cpu/wl83/tools/sdk.elf` 与 `sdk.map`。没有执行 flash／download，也未生成或验证更新后的下载镜像。

## 本轮板端观测与未完成验证

只读 HID 观测见 `tmp/usb96-crash/board-hid.jsonl`：设备报告 `AC7925BE-8`、UAC2、MOONDROP EDGE 2、USB 和蓝牙均为 48 kHz／24 bit，LDAC 990 kbps，实际后端为 WL83。耳机内部固件版本未读取。这是调查时仍在运行的现场状态，不能倒推崩溃时的设置，也不是本轮保护修改的上板结果。

两次只读采样的包计数从 55474 增至 127732，`busy=144`、`overflow=42978` 在这两次读数中相同。计数是累计值，不能说整次运行没有发生拥塞或 PCM 丢弃；媒体提交计数也不等于耳机解码或听感验证。

尝试以 115200 打开 `COM7` 时返回 `PermissionError(13)`／Windows error 5，串口被其他程序占用，因此没有采到新的 UART 日志。本轮没有更改设备模式或打断现有播放以强制复现。

后续还需：

- 释放串口后，从 96 kHz／24 bit 开流前开始采集完整日志，保留固件启动标识、USB 设置、A2DP 协商和断言前的事件。
- 区分首次在 96 kHz 建链与从 48 kHz 流切至 96 kHz 的情况；记录 UAC、codec、码率及软件／WL83 后端。
- 对候选修改进行同板同模式前后对照，确认控制器断言是否仍出现。必要时增加受 USBPods 应用开关保护的控制器队列诊断，而不是屏蔽断言。
- 完成 96 kHz／24 bit 的连续播放与切换测试，再单独记录上板结果。此前不能声称已修复本次崩溃。
