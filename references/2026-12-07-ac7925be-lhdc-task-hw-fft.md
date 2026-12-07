# AC7925BE 的 LHDC 编码任务和 WL83 硬件 FFT

2026-12-07，目标为 `ac792n_USBPods`，源码基线 `3543bd6` 加本次改动。构建使用工作区的 320 MHz `TCFG_SYS_CLK` 和 `CONFIG_RELEASE_ENABLE`。本报告接续[音频任务审计](2026-12-07-ac7925be-audio-task-context.md)和[编码 FFT 审计](2026-12-07-ac7925be-lhdc-fft.md)。

## 编码与发送

`usbpods_lhdc` task 由信号量唤醒，从 PCM 环形缓冲读取数据、处理音量和重采样、调用 LHDC 编码器，再把编码载荷放进两项队列。USB 与蓝牙格式一致并且音量为单位增益时，直接以块为单位读取 PCM。队列满时等待 `btstack` 释放队列项，匹配采样率时达到一帧的 PCM 阈值才从 USB 接收回调唤醒任务。

`btstack` 保留 SDK START 的同步参数与错误返回。初始化成功后将编码器所有权交给 worker。`btstack` 的 5 ms 回调继续处理媒体头、序号、时间戳、发送和背压重试，SBC 使用原有同步编码路径。STOP 和断连使旧会话作废，USB 格式变化丢弃旧格式积压，在途编码完成时检查会话与格式代数后才提交载荷。[音频路径](../sdk/apps/USBPods/audio/audio.c)

## WL83 硬件 FFT

`LHDC=1` 链接 SDK `lib_lhdcv5_dec.a` 中的 `lhdc_v5_jieli_fft.o`，沿用其 `hw_Cfft_NP2_run` 的非二次幂复数 FFT 入口和 WL83 `hw_fft_wrap` 的 SRAM 缓冲与锁。120、240、480 点的配置索引分别为 7、9、11，当前 44.1 和 48 kHz 编码使用 120 点，96 kHz 使用 240 点。

编码器初始化用复数脉冲核对频点顺序、旋转方向与比例，再用大振幅直流输入检查饱和。通过后按测得比例归一到软件 FFT 的幅度，校验失败时使用原有软件 FFT。LHDC 启动日志中的 `FFT=WL83` 或 `FFT=software` 表示选用的变换路径。[硬件适配](../sdk/apps/USBPods/third_party/lhdcv5/src/lhdcv5_fft.c) · [SDK 驱动](../sdk/audio/cpu/wl83/audio_accelerator/hw_fft.c)

本次核对的 `lib_lhdcv5_dec.a` SHA-256 为 `95eab33ab50dc03c98834e4e159662ed21e0ff85e915e92cd2f85bdff001ffce`。可通过 `C:/JL/pi32/bin/llvm-nm.exe -A sdk/cpu/wl83/liba/media/lib_lhdcv5_dec.a` 检查 `hw_Cfft_NP2_run`，通过 `opt.exe -S` 检查对应归档对象的参数顺序和配置索引。提取的 IR 在 `tmp/lhdc-task-fft/lhdc_v5_jieli_fft.o.ll`。

## 验证

- Windows 下分别用 `sdk/tools/utils/make.exe -C sdk -j8` 构建 `UAC=1 LHDC=1`、`UAC=2 LHDC=1` 和 `UAC=1 LHDC=0`，均完成链接。两个 LHDC 构建的 ELF 都包含 `hw_Cfft_NP2_run`、`hw_fft_wrap`、`lv5e_fft` 和 `lhdc_task`，SBC-only 构建未链接这些符号。日志保存在 `tmp/lhdc-task-fft/build-uac*-lhdc*.log` 和相应的 `symbols-uac*-lhdc*.log`。
- `python sdk/apps/USBPods/tools/test_audio.py`、`test_bt.py`、`test_sdk_abi.py`、`test_protocol.py` 均通过。`test_lhdc.py` 分别在原软件 FFT 和 `--mock-wl83-fft` 下通过，命令末尾传入 `tmp/esp32-s31-codecs/esp-idf-v6.1-codecs/components/bt/host/bluedroid/external/lhdc-v5`，由参考 C 解码器验证产生的媒体载荷。96 kHz／24 位、1000 kbps 均解出 80 帧。测试还覆盖队列满、发送负返回后原包重试、格式切换、快速重新 START，以及 FFT 校验失败后的软件回退。
- 主机测试手动推进 worker 并模拟 WL83 的 FFT 输入输出。新固件未刷写到现有 AC7925BE。已连接的设备仍提供原固件 `AC7925BE-5` 的 HID 状态，日志为 `tmp/lhdc-task-fft/baseline-hid.log`。硬件自检能否通过、实际编码耗时和 EDGE 2 持续播放仍待在新固件上验证。
