# AC7925BE-6 的 LHDC 板端溢出复测

这是 [第二轮编码与发送调度优化](2026-12-07-ac7925be-lhdc-event-pump.md) 的上板后续记录。设备为 AC7925BE 和 MOONDROP EDGE 2，刷入 `ac792n_USBPods` 的 `UAC=1 LHDC=1`、192 MHz Debug 构建，HID 版本为 `AC7925BE-6`。HID 确认 USB 和蓝牙均为 96 kHz／24 位，LHDC 1 Mbps，每帧 480 样本。

## 刷写与播放

- 由 HID 发送进入升级器命令后运行 `sdk/tools/utils/make.exe -C sdk flash_ac792n_USBPods UAC=1 LHDC=1 -j10`。日志 `tmp/lhdc-event-pump/flash-uac1-lhdc1.log` 显示 `Device online`、`Download completed` 和重启，重启后读回版本 `AC7925BE-6`。第一次未进入升级器时下载程序返回 `Device Offline`，不能用 make 退出码代替下载回执。
- 用 `python tmp/lhdc-event-pump/probe-stream.py --version AC7925BE-6 --watch 180` 读实际设备。179 秒有效窗口内同一代数，提交包数 5,900 → 41,701，`overflow=0`、`busy=0`。原始数据为同目录的 `stream-v6-180s.jsonl`。
- 用 `python tmp/lhdc-event-pump/play-stress.py --seconds 180` 向 USBPods Audio 播放固定种子的低幅度双声道混合音调/噪声，WaveOut 以 96 kHz／24 位打开并报告播放完成（180.047 秒，见 `stress-v6-180s.log`）；这段播放跨越两份 HID 采样日志，中间有采样间隔，不能当成独立、逐秒完整覆盖的 A/B 测试。后续同一会话的 `stream-v6-420s.jsonl` 也未见 `overflow` 或 `busy` 增长。用户确认目前播放没有问题。
- 未测耳机声学输出或端到端延迟，未采集新版本的 UART 编码耗时与队列峰值；HID 媒体包计数是 SDK 提交计数，不是耳机收包计数。

## PCM 缓冲与延迟

32 KiB 是容量，不是启动预填阈值。START 清空队列，匹配输入达到一帧 PCM 就可唤醒 worker；在此板测格式下 480 / 96,000 = 5 ms。编码完成后由事件请求发送，不需要等环形缓冲填满。持续积压时才可能把排队延迟拉长：输入为每秒 576,000 字节时，16 KiB 可容纳约 28.4 ms，32 KiB 约 56.9 ms，额外容纳约 28.4 ms 的旧 PCM，而不是固定增加 28.4 ms 的端到端延迟。
