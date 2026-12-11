# USB 96 kHz／24 bit DMA 越界定位与板端修复

日期：2026-12-11。本报告跟进 [首次控制器断言调查](2026-12-11-ac7925be-usb96-controller-assert.md)，补充用户授权自行刷机后取得的板端证据。首次报告中“尚未上板、根因未确定”的内容是当时状态，不能用作本轮结束状态。

硬件为 AC7925BE、8 MB DDR1／8 MB Flash，PC-facing 接口为 HUSB（USB1）EP3，UART 为 CH340 `COM7`、115200，耳机为 MOONDROP EDGE 2，耳机内部固件版本未读取。软件为 `ac792n_USBPods`、192 MHz Debug，SDK 启动标识为 `AC792N_SDK_BETA_V3.2.0_2026-12-01`。本轮所有固件均启用 `LHDC=1 LDAC=1 LDAC_HW_FFT=1 LHDC_HW_FFT=1`，HID 版本字符串仍为 `AC7925BE-8`，具体镜像通过构建时间和 SHA-256 区分。

## 直接证据：单包分配容纳不了两个 DMA 包槽

原 UAC Speaker DMA 分配为 `spk_get_max_frame_len()`，96 kHz／24 bit／立体声时为 576 字节。原代码启动日志：

```text
[00:00:01.323][Info]: [USB]usb1 slave, ep = 3, dma_size = 576, ep_buffer = 108bb0
```

诊断构建保留原来的端点最大包长、接收路径、编码器和重连实现，只把分配临时增大到 1600 字节，在原 576 字节之后填充 `0xa5`。UART 在打开 USB 96 kHz／24 bit 后记录：

```text
[00:00:55.083]USBPods: DMA guard changed base=108bb0 nominal=576 first=576 last=1151 count=576 csr=4003
```

这证明 RXCOUNT 仍为 576 时，原分配之外的第二个 576 字节区域也已被写入；并非仅从崩溃信息推测越界。HUSB EP3 的两个接收包槽需要 1152 字节，原分配只有一半。以该诊断分配继续播放，耳机重新建立 LDAC 96 kHz／24 bit、990 kbps 会话，并完成 45 秒测试。

证据在 `tmp/usb96-crash/candidate3-dma-audit-flash-uart.log`、`candidate3-96k24-hq-uart.log`、`candidate3-96k24-hq-hid.jsonl`。诊断固件的 ELF、map 和哈希分别保存在 `candidate3-dma-audit.elf`、`candidate3-dma-audit.map`、`candidate3-dma-audit-hashes.json`。临时守卫扫描和 1600 字节分配已从最终代码移除。

## 崩溃表现与 SRAM 覆写的关系

用户原日志为 `lmp_conn_tx_result()` 的 `bulk->offset == bulk->len` 断言，数值为 46862 和 294。首次调查已通过当前 `btctrler.a` 的 LLVM IR 定位断言；本轮没有屏蔽断言、替换控制器库或降低 USB 声明的格式能力。

两版未修正 DMA 分配的板端尝试都失败：

- 第一版只停止旧 PCM 流水线、阻止断开期间的媒体 pump。开流后大量输出 `stack_resume_fail!!!:22`，UART 停在 `do_detach`，HID 无法继续读取。WASAPI 在主机发送 35 秒并正常退出，不能算板端通过。日志为 `candidate1-96k24-hq-*`。
- 第二版同时改为异步准备 HCI 断开，断开本身迅速完成。但随后的重连在 8 秒分页超时后出现 `CPU0 exception_analyze, EMU_MSG = 0x10`、`pc_limit_err`，跳转地址为 `0x8fced34`。UART 为 `candidate2-96k24-hq-uart.log`，精确 ELF 为 `candidate2.elf`，符号化结果为 `candidate2-symbols.txt`。

第二版正常返回地址 `0x18059042`／`0x1805905a` 属于 `page_timeout_cb()`。当前库 IR 显示它从分页对象偏移 80 读取完成回调。现场对象地址 `0x108f2c` 加 80 为 `0x108f7c`，位于原 DMA 基址 `0x108bb0` 的第二包槽范围 `0x108df0..0x10902f` 内。这为回调指针被 USB 数据覆写提供了具体地址证据。

已验证的是原 DMA 边界之外存在写入，以及修正容量后本轮复现场景不再发生断言或 CPU 异常。原用户现场没有保存 `bulk` 地址及覆写前后内容，因此没有直接观测那一个原始 `bulk.offset` 字段的写入者；将用户的控制器断言与相同 SRAM 越界关联，是结合本轮内存与复测证据的归因，不是原现场的写入追踪。

## 正式修改与独立的断开调度问题

`sdk/apps/common/usb/device/uac1.c` 和 `uac2.c` 的 Speaker 注册，在 `USBPODS_WEB_CONFIG` 下额外预留一个最大包。最终 96 kHz／24 bit 分配为 1152 字节；若启用 `USB_EP_PROTECT`，同时满足原 1024 字节保护下限。USB0 的原 DMA 分配器仍会添加两份四字节 CRC 余量。其他应用保留原 SDK 的分配公式，`upstream/` 未修改。

板端过程还验证了需要修正的调度问题：普通 `bt_cmd_prepare_for_addr(..., USER_CTRL_DISCONNECTION_HCI, ...)` 并不只是入队。当前 SDK 的 `user_send_cmd_check_param()` 会反复调用 `l2cap_disconnect_all_channel()`，唤醒 `btstack`，并 `os_time_dly(3)` 等待，最多约 3 秒。原应用在 `btstack` 自身执行这个准备函数，阻塞了需要响应的任务；`stack_resume_fail!!!:22` 是任务队列投递失败码，不是蓝牙命令编号。

`bt.c` 最终保留：

- USB 格式确认需要重连时先停止旧音频流水线。
- `disconnecting` 期间跳过已排队的媒体 pump，仍清除合并标志。
- 把可能等待 L2CAP 的断开准备函数投递至 `app_core`，复制目标地址；结果由 `btstack` 的周期处理读取。
- 对已建 ACL 只提交 HCI 断开，对尚在分页的连接只提交取消分页；不连续提交两条断开操作。任务队列拒绝和准备函数失败会解除本地等待状态并保留错误码。

这项调度改动解决了应用的自等待问题；第二版仍失败、第三版修正 DMA 后成功的对照表明，它不能代替 DMA 容量修复。

## 主机回归

```powershell
python -X utf8 sdk/apps/USBPods/tools/test_uac_dma_capacity.py
python -X utf8 sdk/apps/USBPods/tools/test_bt.py --ldac
python -X utf8 sdk/apps/USBPods/tools/test_usb_descriptors.py
python -X utf8 sdk/apps/USBPods/tools/test_uac_speaker_rx.py
python -X utf8 sdk/apps/USBPods/tools/test_sdk_abi.py
python -X utf8 sdk/apps/USBPods/tools/test_protocol.py
```

均通过。DMA 回归编译实际 UAC1／UAC2 注册函数及最大包长函数，覆盖 USBPods／普通 SDK、保护开关、紧凑／四字节容器 S24、44.1／48／96 kHz、USB0 CRC 余量和重复注册。使用修改前 `HEAD` 的实际注册函数时，在 `requested[id] == needed` 处失败，日志为 `host-dma-before-fix.log`；修改后为 `host-dma-capacity.log`。

蓝牙测试覆盖 LHDC／LDAC 四种开关组合、异步执行上下文、分页／ACL 命令选择、复制地址、队列拒绝、准备函数失败、重复重连和断开期间 pump，日志为 `candidate2-host-bt.log`。其余最终回归为 `final-host-test_*.log`。首次调查中已运行的 `test_audio.py` 和 `test_ldac_audio.py --mock-wl83-fft` 也通过。以上使用 SDK／硬件模型，不是本节之后的板端结果。

## 已取得的 UAC2 长测结果

正式固件启动日志确认：

```text
[00:00:01.324][Info]: [USB]usb1 slave, ep = 3, dma_size = 1152, ep_buffer = 108bb0
```

固件在 AC7925BE 上刷写成功，下载日志含 `Device online`、`Download completed`、`ERASE MODE : NONE`。镜像标识见 `final-uac2-hashes.json`，精确 ELF、map、app.bin 分别留存为 `final-uac2.elf`、`final-uac2.map`、`final-uac2-app.bin`。

通过以下命令在 Windows WASAPI 独占模式发送低幅度双声道混合测试音，明确请求 96 kHz／24 bit；没有把共享模式音频重采样当作该格式的验证：

```powershell
g++ tmp/usb96-crash/play_exclusive.cpp -O2 -o tmp/usb96-crash/play_exclusive.exe -lole32 -luuid
python -X utf8 tmp/usb96-crash/run_board.py --name final-uac2-96k24-hq-180s --seconds 180
```

主机输出 `DONE elapsed_ms=180000 buffers=18002 event_timeouts=0`。同一期间的 UART 没有断言、异常或重启；HID 取得 292 个实际 USB／蓝牙均为 96 kHz／24 bit、LDAC 990 kbps、WL83 后端的活跃采样，覆盖主机开始后的 4.219–179.500 秒。最初约 4 秒是格式重连，不能当作耳机已持续收流的时间。有效窗口媒体提交计数从 9250 增至 42071。

但该 HQ 长测不是无丢弃结果：`busy` 从 0 增至 102，PCM `overflow` 从 0 增至 122562 字节，UART 记录最大队列等待约 273241 μs、PCM 峰值 32766／32768 字节。这里的 `overflow` 是应用丢弃旧 PCM 的累计计数，和本次物理 DMA 越界是不同概念。不能声称 990 kbps 全程无丢音；本轮未取得耳机录音或人工听感结果。日志为 `final-uac2-96k24-hq-180s-{uart.log,hid.jsonl,audio-0.log,summary.json}`。

## 格式切换与 UAC1 验证

UAC2 两组切换均在同一块板上保持 LDAC HQ／WL83 设置，逐轮使用独占模式开流，结束后关闭测试流：

```powershell
python -X utf8 tmp/usb96-crash/run_board.py --name final-uac2-rate-switch --rate 96000 --alternate-rate 48000 --seconds 18 --cycles 6
python -X utf8 tmp/usb96-crash/run_board.py --name final-uac2-depth-switch --rate 96000 --alternate-bits 16 --seconds 18 --cycles 4
```

六轮采样率测试顺序为 96／48／96／48／96／48 kHz，位深均为 24 bit。四轮位深测试保持 96 kHz，顺序为 24／16／24／16 bit。每轮都取得匹配的实际 USB 和蓝牙 PCM 格式及增长的媒体包计数，未出现断言、CPU 异常、重启或 `stack_resume_fail`，活跃采样期间 `busy` 和 PCM `overflow` 增量均为 0。两组共十轮各 18 秒的主机开流窗口，中间的关闭和约 4 秒重连间隙不算连续蓝牙播放。

UART、HID、每轮主机播放日志及汇总均以 `final-uac2-rate-switch-*`、`final-uac2-depth-switch-*` 为前缀保存在 `tmp/usb96-crash/`。

随后构建并刷入 `UAC=1`，同样通过 UART `U` 进入升级模式。`final-uac1-flash.log` 确认下载成功并保留 VM；`final-uac1-flash-uart.log` 确认 DMA 分配为 1152 字节。测试命令为：

```powershell
python -X utf8 tmp/usb96-crash/run_board.py --name final-uac1-96k24-hq --seconds 45
```

WASAPI 输出 `DONE elapsed_ms=45016 buffers=4502 event_timeouts=0`。取得 66 个 USB／蓝牙均为 96 kHz／24 bit、LDAC 990 kbps、WL83 后端的活跃采样，覆盖 5.407–44.750 秒，包计数从 109 增至 7502，`busy=0`、PCM `overflow=0`；UART 无断言、异常、重启或队列恢复失败。证据为 `final-uac1-96k24-hq-*`，精确固件为 `final-uac1.elf`、`final-uac1.map` 和 `final-uac1-hashes.json`。

## 最终固件与复现入口

已再次刷回 `UAC=2 LHDC=1 LDAC=1 LDAC_HW_FFT=1 LHDC_HW_FFT=1`，刷写记录为 `final-restored-uac2-flash.log`、`final-restored-uac2-flash-uart.log`。本轮不是停留在测试用 UAC1 或 DMA 守卫诊断固件上。最终共享输出仍位于 `sdk/cpu/wl83/tools/`：

- `sdk.elf` SHA-256：`9e919ce8441b117aa2f6edcdc848591d9d542a8296bd6b867802414c12cc8209`。
- `app.bin` SHA-256：`e97c4af256cba174c71d15752f48f0cf739fec0a61204ac8f366812e869f661d`。
- `jl_isd.fw` SHA-256：`449d73db9603476e6c1b00afeac86bf6f63bcec33a5dd3507032725c0be15ad7`。

上述哈希来自 `final-restored-uac2-hashes.json`；与第一次正式 UAC2 长测镜像的构建时间不同，应用逻辑相同。最终镜像还进行了独立的 30 秒 96 kHz／24 bit 复测，记录前缀为 `final-restored-uac2-96k24-*`。

最终 30 秒的 WASAPI 输出为 `DONE elapsed_ms=30000 buffers=3002 event_timeouts=0`；49 个匹配 USB／蓝牙 96 kHz／24 bit、LDAC HQ／WL83 的活跃样本覆盖 0.609–29.594 秒，包计数从 104 增至 5538，`busy=0`、PCM `overflow=0`，UART 无断言、异常或重启。

结束核对取得 10 个连续有效 HID 样本，确认 UAC2、耳机仍连接、测试音已停止、没有连接或断开进行中。原槽 1、LDAC 首选、LDAC／LHDC WL83 模式、LDAC HQ、LHDC 500 kbps 设置均与刷机前读数相同，revision 与 saved revision 均为 0。见 `final-idle-hid.jsonl`、`final-idle-uart.log`、`final-manifest.json`，源码差异留存为 `final-source.patch`；UART 已关闭，`COM7` 已释放。最初单次结束 HID 读取曾失败，随后这 10 次核对全部成功；瞬时 HID 失败原因未在本轮定位，不能声称整次调试没有任何控制传输失败。

进入刷机模式和复现步骤：

1. 打开 `COM7`、115200，发送单个大写 `U`；关闭串口或由采集脚本继续只读记录。
2. 运行 `sdk/tools/utils/make.exe -C sdk flash_ac792n_USBPods UAC=2 LHDC=1 LDAC=1 LDAC_HW_FFT=1 LHDC_HW_FFT=1 -j8`。从 `UAC=1` 切换时，先不带 `flash_ac792n_USBPods` 构建 UAC2，再进入升级模式，避免全量重编译耗尽升级窗口。
3. 检查下载日志中的 `Download completed`，并用 `probe_hid.py` 读取实际 UAC 模式和原耳机槽。
4. 使用 `run_board.py` 同时采集 UART／HID 并启动独占格式播放器。脚本要求出现匹配格式的蓝牙流和增长的提交计数；不会仅因主机音频程序正常结束就判定板端成功。

一次第二版刷写曾因升级窗口结束返回 `Device Offline`；构建脚本末尾仍返回 0，因此本轮按下载日志内容判断实际刷写成败。重新发送 `U` 后下载成功，失败日志 `candidate2-flash.log` 保留，没有把它记为成功刷写。

本轮修复和复测覆盖 DMA 越界引发的崩溃与重连调度；尚未验证满幅音乐、耳机实际解码输出或无损听感，也没有把 990 kbps 长测中的拥塞计数当成已经消除。其他 SDK 应用的原分配行为仅通过主机回归检查，未做其他应用的上板测试。
