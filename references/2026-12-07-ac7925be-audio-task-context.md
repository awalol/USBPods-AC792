# USBPods AC7925BE 音频编码的任务上下文

本次检查针对 `ac792n_USBPods`，源码基线为 `3543bd6`，覆盖 UAC1、UAC2、SBC 和可选的 LHDC V5 Source。检查时工作区已将 `TCFG_SYS_CLK` 配置为 320 MHz 并开启 `CONFIG_RELEASE_ENABLE`。本次只追踪源码并核对既有板端记录，当前配置的实时耗时待实测。

## 当前执行路径

- UAC1 和 UAC2 都从扬声器 OUT 端点中断回调读取 PCM，并经 `uac_speaker_stream_write()` 调用 `usbpods_audio_rx()`。应用侧校验长度、更新计数并拷贝到 PCM 环形缓冲。[UAC1 端点注册](../sdk/apps/common/usb/device/uac1.c#L1495) · [UAC2 端点注册](../sdk/apps/common/usb/device/uac2.c#L1666) · [PCM 接收](../sdk/apps/USBPods/audio/audio.c#L128)
- 5 ms 系统计时器调用 `pump_tick()`。它向 `btstack` 投递 `Q_CALLBACK`，同一时间保留一次待处理或正在执行的 pump。`btstack` 执行 `usbpods_audio_pump()`，同步完成 PCM 音量处理、按需重采样、SBC 或 LHDC V5 编码、封包及 A2DP 媒体提交。SBC 和 LHDC 共用这个调度路径，应用未创建独立编码任务。[任务表](../sdk/apps/USBPods/app_main.c#L17) · [回调投递](../sdk/apps/USBPods/bt.c#L89) · [定时调度](../sdk/apps/USBPods/bt.c#L941) · [音频 pump](../sdk/apps/USBPods/audio/audio.c#L444)
- LHDC 每次 pump 最多处理两帧。`btstack` 也在处理连接与媒体控制，长时间编码会推迟该任务中的其他回调。现有 `max encode` 只测 LHDC 编码调用的耗时，完整 pump 的耗时还包括 PCM 处理、封包和发送提交。[LHDC pump](../sdk/apps/USBPods/audio/audio.c#L397) · [串口统计](../sdk/apps/USBPods/audio/audio.c#L557)

## 板端证据与改造判断

临时基准固件在 AC7925BE 上使用 `UAC=1 LHDC=1`，以 48 kHz、16 位、400 kbps 档编码 64 帧随机 PCM，测得平均 2.13 ms、最大 5.01 ms，每帧输入对应 5 ms。测量期间没有同时运行蓝牙媒体流。脚本及结果分别位于 `tmp/run-usbpods-lhdc-bench.py` 与 `tmp/usbpods-lhdc-bench-result.json`。[编码基准记录](2026-12-06-ac7925be-codec-follow-up.md#编码与媒体验证)

此前 `AC7925BE-4` 的 48 kHz、16 位播放短测记录了 EDGE 2 上 500、900 和 1000 kbps 档的发送情况，三个窗口的 `busy` 和 `overflow` 均无增长。后续 `AC7925BE-5` 验证了 USB 高采样率格式，待验证项仍包括连接耳机后的高采样率持续编码负载，以及本次关注的 `btstack` 调度延迟。[高码率板测](2026-12-07-ac7925be-lhdc-high-rates.md#板端验证) · [采样率和位深报告](2026-12-07-ac7925be-usb-bt-pcm-formats.md)

建议为 LHDC 增加数据驱动的编码任务，由该任务管理重采样器和编码器的生命周期，PCM 足够编码时唤醒。通过有界队列把编码帧交给 `btstack`，由 `btstack` 管理 A2DP 会话、封包、时间戳及发送重试。队列满时暂停生产，发送侧释放空间后唤醒编码任务。STOP、断连及格式切换时用会话代数丢弃旧帧，并保持 SDK START 的错误返回语义。SBC 可以先保留现有路径，待有调度数据后决定是否共用编码任务。

拆任务可以缩短 `btstack` 单次回调，但编码吞吐仍取决于实际 CPU 时间。改造前后应在真实播放中对比 96 kHz／24 位及重采样场景的每帧耗时、`btstack` 回调排队时间、PCM 积压及媒体背压。
