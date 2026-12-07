# AC7925BE 的 LHDC 硬件 FFT 缩放

继 [LHDC START 硬件 FFT 崩溃修复](2026-12-07-ac7925be-lhdc-start-fft-crash.md)后，AC7925BE 与 MOONDROP EDGE 2 在 96 kHz／24 位、1000 kbps 下启动成功，但报告 `FFT=software`。`LHDC=1` 已将 WL83 硬件路径编入固件，选择由编码器初始化时的自检决定。

## 板端定位和修复

在 `6cf8412` 的隔离构建上，通过临时 HID 探针采集 `hw_fft_run()` 的 120 和 240 点复数正向 FFT 原始输出。240 点输入的第 60 点为 `(268435456, -134217728)`，原始输出的第 0 点为 `(-268435392, -134217696)`。小振幅直流输入的输出与未除以点数的结果一致。大振幅直流输出为 `(0, 0)`。这些结果支持该路径为未归一化、带符号 29 位回绕输出，原自检在幅度估计前就已发生回绕。原始数据保存在 `tmp/lhdc-fft-selftest/raw-fft.jsonl`。

修复后的编码器根据每个 FFT 输入块的实部和虚部绝对值总和，自动确定送入硬件前的右移位数。在硬件输出端用 Q31 点数倒数完成归一化并补偿输入移位。自检使用同一条缩放路径，校验频点顺序、方向和比例，并保留软件回退。[硬件 FFT 适配](../sdk/apps/USBPods/third_party/lhdcv5/src/lhdcv5_fft.c)

## 验证

- `ac792n_USBPods` 的板端诊断构建为 `UAC=1 LHDC=1`、192 MHz、Debug。120 和 240 点自检均通过，HID 探针读到 Q31 倒数 `17895697` 和 `8947849`。实际 96 kHz／24 位、1000 kbps 会话的 `lhdcv5_enc_uses_hw_fft()` 返回真。20 秒内提交 4033 包，`busy` 和 `overflow` 增量为 0。临时探针只存在于隔离构建，结果在 `tmp/lhdc-fft-selftest/fixed-board-fft.jsonl` 和 `fixed-board-stream-summary.json`。
- 主机测试分别使用软件 FFT 和模拟未归一化、29 位回绕的 WL83 FFT，配合参考 C 解码器验证媒体载荷。模拟覆盖输入幅度约束、硬件选路和错误方向导致的软件回退。日志保存在 `tmp/lhdc-fft-selftest/host-software-fft.log` 与 `tmp/lhdc-fft-selftest/host-unscaled-fft.log`。
- 当前工作区以 `e91f269` 为基线。`sdk/tools/utils/make.exe -C sdk` 的 `UAC=1 LHDC=0`、`UAC=2 LHDC=1`、`UAC=1 LHDC=1` 构建均通过。通过 `sdk/tools/utils/make.exe -C sdk flash_ac792n_USBPods UAC=1 LHDC=1 -j10` 刷回无临时探针的正式代码，HID 确认设备恢复 96 kHz／24 位、1000 kbps 收流。固件下载和状态见 `tmp/lhdc-fft-selftest/final-flash-uac1-lhdc1.log` 和 `final-board-stream.log`。最终固件的 UART 日志未采集，硬件选路结果来自上面的等效诊断构建。
