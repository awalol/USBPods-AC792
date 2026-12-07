# AC7925BE LHDC 溢出：第二轮编码与发送调度优化

2026-12-07，接续 [PCM 溢出与编码开销](2026-12-07-ac7925be-lhdc-pcm-overflow.md)。工作区源码基线仍为 `0b25359`，本候选固件 HID 版本为 `AC7925BE-6`；目标硬件为 `ac792n_USBPods`／AC7925BE，构建使用 UAC1、LHDC V5、192 MHz Debug。没有刷写候选固件。

## 当前板端证据

使用 `python sdk/apps/USBPods/tools/probe_hid.py --watch 90` 只读观测当前连接的 EDGE 2。76 次状态读取成功，随后 Windows HID 对可选扫描报告返回 `WinError 31`，因此观测短于请求的 90 秒。首尾有效数据均为 `AC7925BE-5`、UAC1、96 kHz／24 位、LHDC 1 Mbps、`generation=1`、`busy=0`。在成功样本内 `packets` 从 55,988 增至 70,835，`overflow` 从 402,756 增至 587,142（增量 184,386 字节）。原始读取在 `tmp/lhdc-event-pump/baseline-hid.jsonl`。这确认当前运行固件持续丢弃旧 USB PCM；不是 A2DP `busy` 计数所代表的提交失败。

## 第二轮改动

- 编码任务第一次把 LHDC 载荷放入空队列时立即请求 `btstack` pump，而不再等下一次最多 5 ms 的周期定时器；原周期调度仍保留为重试及兜底，实际发送仍只在 `btstack` 中进行。timer 与 worker 请求以自旋锁合并；回调执行期间维持 queued 标记，结束后才允许排队下一次 pump。
- USB 与 LHDC 的采样率和位深都一致时，PCM 块统一从环形缓冲一次读取；将左右声道/主机音量处理移到解锁后的私有 PCM 块，保持 S16/S24 小端字节布局。先前只有双声道单位增益才能走直接拷贝分支，其他增益每个采样都逐个取锁。需要格式转换或重采样时保留原路径。
- 记录编码帧从入队到 `btstack` 取出的最大等待时间 `max queue`，配合前一轮的 `pcm-peak`、`late`、`q-full` 区分编码赶不上、发送 pump 延迟和 PCM 积压。HID report schema 未更改。固件报告字符串由 `AC7925BE-5` 更新到 `AC7925BE-6`，便于确认刷入的候选版本。

## 验证与下一步

- 三种组合均完成 Windows 链接：`UAC=1 LHDC=0`、`UAC=2 LHDC=1`、`UAC=1 LHDC=1`；当前共享的 `sdk/cpu/wl83/tools/sdk.elf` 最终为 `UAC=1 LHDC=1`。日志在 `tmp/lhdc-event-pump/build-uac*-lhdc*.log`。
- `test_bt.py` 新增发送 pump 合并、BT 队列投递失败后的定时兜底和 pump 回调在执行时遇到编码通知的用例。`test_lhdc.py` 覆盖 S16/S24、声道音量、主机音量、物理 ring 回绕及块处理结果等价；软件 FFT、模拟 WL83 FFT 均通过参考 C 解码器验证。`test_audio.py`、`test_protocol.py`、`test_usb_descriptors.py`、`test_sdk_abi.py` 和 `node sdk/apps/USBPods/tools/test_web.mjs` 均通过。日志位于 `tmp/lhdc-event-pump/final-*`。
- **板上比较仍未完成。** 当前设备仍运行 `AC7925BE-5`，且用户确认溢出仍出现；这不能证明第二轮改动后仍会溢出，因为候选 `AC7925BE-6` 尚未刷入。需在用户允许的维护窗口刷写并确认 HID 版本为 `-6`，固定同一 96 kHz／24 位／1 Mbps 音源，比较至少 10 分钟的 overflow/busy 增量，并用串口 `h` 读取 `max encode`、`late`、`pcm-peak`、`q-full`、`max queue`。当前 CH340 的 COM4 打开返回“Access denied”，需释放占用串口的程序后才能采集串口指标。

主机模拟和链接验证不代表板端成功。若 `-6` 上仍持续溢出且 `max encode` 高于 5 ms，需要评估计算预算与 1000 kbps／96 kHz 的目标是否可同时满足；若编码低于预算但 `max queue` 高或 `pcm-peak` 增长，则继续追踪 BT 调度或 USB 主机突发，避免把问题简单归因于编码器。
