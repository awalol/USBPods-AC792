# macOS USB Audio 回环录制与错误后坏包隔离

这是[单包读取与短丢包补偿](2026-12-09-ac7925be-macos-uac-packet-loss-follow-up.md)的后续。用户确认旧版仍有爆音。测试基线为 `e312d63` 加前一轮 UAC 改动；硬件为 AC7925BE USBPods（`3654:7926`），主机为 macOS 27.2.1（26B131）。上板均为 `ac792n_USBPods UAC=1 LHDC=1`。这轮回环测试未连接蓝牙耳机：macOS 以 High-Speed、UAC1 Alt 2、48 kHz／24 位立体声向 USBPods 播放。

## 数字回环证据

- macOS 播放低幅、双声道相同的 733 Hz 正弦（`tmp/macos-uac-follow-up/quiet-733.wav`）。只在实验固件中，把 SDK 从 USB DMA 读出的、尚未经过插值的 PCM 连同 SOF 和设备时间保存在 32 包环形缓冲中。触发后冻结缓冲，再经 WebUSB 读回并生成 WAV（`capture.py`、`play.swift`，同目录）。WAV 在 SOF 缺口处插入零样本用于保留时间轴；原始包的长度和内容以 `.bin` 为准。
- 三次普通的 SOF 跳帧（`hs-gap-{1,2,3}.{bin,json,wav}`）各相隔 2,000 µs，包长仍为 288 字节，充分拟合原正弦。相对于连续无缺口的相位偏差分别为 −1.6780、−1.6774、−1.6779 rad，与丢失 48 个采样帧所预期的 −1.6776 rad 一致：这是确实缺了 1 ms 音频，不是单纯 IRQ 晚到。
- 另一次相同的 SOF 跳帧后，却收到一个包长**仍为 288 字节**的坏包（`hs-spike-1.{bin,json,wav}`）。正常包中每个 24 位样本的低字节为 0；坏包有一个多余前导字节，后面的字节串按 +1 偏移解析后重新拟合测试正弦。原始解析峰值为 **8,388,353 / 8,388,608**，按偏移 +1 解析后峰值为 **51,200**，与正常音频一致（`spike-alignment.txt`）。上一版只检查状态和长度，未隔离后继坏包，因而会把近满幅的错位 PCM 交给下游。
- 开启 DataError 后继包隔离后，再次抓到同型的 288 字节错位包，实验录制器标记为 `quarantined=true`（`hs-quarantine-spike-1.{bin,json,wav}`）。回环记录位于隔离之前，所以该 WAV 仍含原始坏包；标记和累计计数说明该包没有被提交给编码器。两次复测都无需耳机，也不存在蓝牙发送参与。

## 修复与验证

- USBPods 的 UAC1/UAC2 路径拒绝含 `DataError`、`OverRun` 或 `IncompRx` 的包。HUSB 对这些错误后的第一个成功读出的包也作一次隔离，即使 RXCOUNT 和状态都恢复正常；随后按原有短缺包算法最多补齐 2 ms。不尝试按 PCM 内容猜测字节偏移，不修改蓝牙链路或 USB 描述符。直接录制在交付固件中撤除，只保留 HID/WebUSB Report 9 的计数，不可读回 PCM。
- `python3 sdk/apps/USBPods/tools/test_uac_speaker_rx.py`：注入上述三种 RX 错误和长度正常的后继坏包，验证坏数据不进入输出、隔离不超出一个成功包、PCM 回到正常发送，含 16/24 位、44.1/48/96 kHz 缓冲边界。 `test_protocol.py` 验证诊断 Report 9 的 121 字节边界。日志见 `tmp/macos-uac-follow-up/test-*.log`。
- 使用 OrbStack `debian-x64` 内的杰理 pi32v2 链接 `UAC=1 LHDC=1` 和 `UAC=2 LHDC=0`（`build-uac*-final.log`）。最终共享产物为 UAC1/LHDC1。按前序报告的升级模式和 USB 转接流程刷写，指定临时下载脚本 `tmp/macos-uac-follow-up/flash-final.sh`；`flash-overrun-quarantine.log` 显示 `Device online` 和 `Download completed`。随后 macOS 重新枚举 USBPods，HID 版本字段仍为 `AC7925BE-6`。
- 最终固件播放 95 秒同一测试音（`overrun-quarantine-player.log`、`overrun-quarantine-test.jsonl`）：板端接受 95,095 包，观察到 1 次 DataError，对应隔离 1 个后继包；计数中送往音频流的包边界没有大幅样本跳变，最高边界差为 72,448，WebUSB 查询无超时。最终这次实板测试没有再触发 OverRun 或 IncompRx，这两个分支由宿主故障注入覆盖。
- 回环实验可临时应用 `tmp/macos-uac-follow-up/lab-capture.patch` 并在干净的构建目录以 `EXT_CFLAGS='-D__SHELL__ -DUSBPODS_UAC_CAPTURE=1'` 构建；修改仅用于录制自生成的测试音。测试后不保留该固件在板上。

尚未确定最初触发 HUSB DataError 的原因，未做总线电气/协议抓包。修复隔离的是已观察到的错位包，不能宣称已消除 USB 底层错误、超出补偿范围的长缺包或所有可能的听感异常。Windows 和 UAC2 的实板听感未复测。
