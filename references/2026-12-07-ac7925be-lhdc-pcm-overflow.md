# AC7925BE 的 LHDC PCM 溢出与编码开销

2026-12-07，目标 `ac792n_USBPods`，源码基线 `0b25359`。接续 [LHDC 任务与硬件 FFT](2026-12-07-ac7925be-lhdc-task-hw-fft.md) 和 [FFT 缩放修复](2026-12-07-ac7925be-lhdc-hw-fft-scaling.md)。

## 观察与判断

用户提供的 AC7925BE 遥测：`samples/frame=480`、`packets=19521`、`overflow=302148`、`busy=0`、`generation=1`。约两分钟时的任务统计显示 `usbpods_lhdc=89.36%`、`btstack=2.53%`，并报告 `cpu0=39%`、`cpu1=57%`。按代码，480 对应 LHDC 的 96 kHz 编码帧，每帧预算 5 ms；该截图未给出 USB 输入位深、蓝牙码率、固件版本或 FFT 启动选路。

- `overflow` 是 USB RX 写入 PCM 环时为腾空间而丢弃的**旧 PCM 字节**，以完整立体声采样点为单位，跨会话累计；`busy` 是 A2DP 提交返回负值的次数，不覆盖发送计时器延迟、编码输出队列变满或 SDK 内部排队。
- 高任务占用和 PCM 溢出支持检查编码余量，但单次累计值无法区分持续算力不足、个别帧超时和发送调度抖动，也不能视为已测得的每帧耗时。若 USB 输入是 96 kHz／24 位／立体声，302148 字节约等于 525 ms 的累计 PCM 损失，并不代表一次连续停顿。

## 改动

- LHDC 降低热路径开销：S16/S24 显式读小端打包字节；按量化级别缓存原公式的 Q30 乘数和门限，重复尝试时不重新做浮点除法，逐谱线门限判断改用等价的 32 位比较；WL83 FFT 保留原 L1 幅度保护和补偿逻辑，用 32 位计算分量绝对值、64 位累计，并把舍入常量移出输出循环。保留硬件自检和软 FFT 回退；未改变协商码率、媒体封包或时间戳。
- LHDC PCM 环从 16 KiB 到 32 KiB，96 kHz／24 位／立体声的容量约从 28 ms 增至 57 ms。未增加启动预填，只有出现积压时才会多留存 PCM（最多约多 28 ms）；缓冲不能解决持续掉速。SBC 仍只用 16 KiB。LHDC 构建增加 16 KiB 静态音频缓冲和约 4 KiB 的编码器量化缓存。
- 串口按 `h` 或 Enter 显示 `backlog`、`pcm-peak=峰值/容量`、`max encode`、`budget`、`late`（仅编码调用墙钟时间超过帧预算的次数，含被抢占时间）和 `q-full`（编码载荷入队后占满两项队列的次数）。峰值和 LHDC 新计数在 START 时重置，原 `overflow` / `busy` 保持累计语义，HID 协议不变。单独一次 `q-full` 不表示丢包。

## 验证

- AC7925BE／192 MHz／Debug，保留工作区已启用的 RTOS 栈检查。Windows 下 `sdk/tools/utils/make.exe -C sdk -j8` 分别以 `UAC=1 LHDC=0`、`UAC=2 LHDC=1`、`UAC=1 LHDC=1` 完成链接；共享的 `sdk/cpu/wl83/tools/sdk.elf` 和 `sdk.map` 最后对应 `UAC=1 LHDC=1`。构建日志在 `tmp/lhdc-pcm-overflow/build-uac*-lhdc*.log`。
- `python sdk/apps/USBPods/tools/test_audio.py`、`test_protocol.py` 通过。 `test_lhdc.py` 分别以软件 FFT 和 `--mock-wl83-fft` 测试，两者均通过参考 C 解码器验证（解码器目录见 [前一报告](2026-12-07-ac7925be-lhdc-task-hw-fft.md#验证)）。同一主机测试中的 10 组编码载荷指纹，在两种 FFT 模式下均分别与基线编码器一致。对比脚本和日志：`tmp/lhdc-pcm-overflow/compare-encoder.py`、`before-*.log`、`after-*.log`。
- 主机模拟暂停处理 10 帧的 96 kHz／24 位输入，28,800 字节全部入队且最终全部发送，无 PCM 溢出。另验证超过环容量时按 6 字节边界计数丢弃，并覆盖物理环与 32 位计数器回绕及量化门限舍入。证据为同目录 `test-lhdc*.log`，不是实时时序测量。

本轮未刷写硬件。板上应以同一台 AC7925BE、同一耳机、同一 UAC 模式、码率、音量与音源做前后各至少 10 分钟的 96 kHz 连续播放。记录 START 的格式与 `FFT=WL83/software`，播放开始/结束的 HID `overflow` 和 `busy` 差值，以及期间串口 `h` 的 `pcm-peak`、`max encode`、`late`、`q-full`。重点看溢出增量是否为零，以及快满时主要在累积 `late` 还是 `q-full`；只有实际刷写测试后才能判断溢出和 CPU 开销的改善幅度。
