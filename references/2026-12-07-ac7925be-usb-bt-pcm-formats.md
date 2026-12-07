# USBPods AC7925BE 的 USB 与蓝牙采样率和位深

## 原因与实现

`AC7925BE-4` 的 USB 扬声器只向主机声明 48 kHz、16 位双声道，应用 PCM 入口也只接收该格式。LHDC V5 Source 的 AVDTP 能力、选频和编码初始化固定为 48 kHz、16 位。SBC 则由 WL83 SDK 读取耳机的能力，原生 Source 对端能力分支有 48 kHz 位时选 48 kHz，否则选 44.1 kHz。这些都是固件中的约束和策略。当时 EDGE 2 在 48 kHz 成功连接只证明了这一组参数可用。旧版本证据见 [LHDC V5 码率板端记录](2026-12-07-ac7925be-lhdc-high-rates.md)。

`AC7925BE-5` 的 UAC1 Type I 描述符与 UAC2 Clock Source RANGE 声明 44.1、48、96 kHz。两种位深通过独立的 USB alternate setting 提供，分别为 16 位和紧凑的 24 位双声道 PCM。固件默认使用 48 kHz／16 位，随后按主机的时钟或端点控制及 alternate setting 切换。USB 接收侧同步更新 PCM 格式，清空旧格式数据。

SBC 优先选对端能力中与 USB 一致的采样率，缺少匹配项时依次查找 48、44.1、32、16 kHz。其 PCM 输入为 16 位。LHDC V5 支持 44.1、48、96 kHz 以及 16、24 位，优先匹配 USB 选项，其次使用耳机支持的组合。USB 格式变更需要改动蓝牙参数时，固件会尝试重连原耳机并重新协商。输入输出采样率相同时直接供给编码器，采样率不同时走杰理 WL83 `audio_src_base_frame_resample`，并在编码入口按协商位深交付 PCM。44.1 kHz 的 LHDC V5 编码器将界面 256、500 kbps 档位分别映射到 240、480 kbps，并按 240 样本的实际帧时长检查 MTU。

USB 实际输入格式通过状态报告 3 的字节 12–15 返回，低 20 位为采样率，高位为位深，零表示 USB 流关闭。报告 13 的音频标志位 7 表示蓝牙端 24 位，旧报告可继续读取。网页与串口显示两端格式。

## 构建和主机验证

Windows 使用杰理 pi32v2 工具链，从仓库根使用 `sdk/tools/utils/make.exe -C sdk UAC=<1|2> LHDC=<0|1> -j8` 构建 `ac792n_USBPods`。四种组合均编译链接成功。最终共享输出为 `UAC=1 LHDC=1`，`CONFIG_RELEASE_ENABLE` 未启用。构建日志保存在 `tmp/usbpods-sample-rate/`。

运行 `sdk/apps/USBPods/tools/test_audio.py`、`test_bt.py`、`test_protocol.py`、`test_usb_descriptors.py`、`test_sdk_abi.py` 及 `node sdk/apps/USBPods/tools/test_web.mjs`。通过模拟覆盖 SBC 选频、USB S24 解包与 SBC 降位深、SRC 输出交接、格式切换触发重连，以及 HID/WebUSB 的报告解析。SRC 模拟验证调用与数据流。

`test_lhdc.py` 使用参考 ESP32-S31 解码器运行。解码器目录为 `tmp/esp32-s31-codecs/esp-idf-v6.1-codecs/components/bt/host/bluedroid/external/lhdc-v5`。参考解码器成功解出 44.1 kHz／24 位 240 kbps 和 96 kHz／24 位 256 kbps 各 80 帧，也通过 48 kHz／16 位的原有五档回归。见 `tmp/usbpods-sample-rate/host-lhdc.log`。

## AC7925BE 板端验证

在 AC7925BE 开发板和 Windows 上，WASAPI 独占模式对 UAC1、UAC2 的全部六种格式均返回 `S_OK`。使用短时测试音打开流并读取 HID 状态，确认 UAC1 读回 44.1 kHz／24 位、96 kHz／24 位，UAC2 读回 44.1 kHz／16 位、96 kHz／24 位。复现文件和日志在 `tmp/usbpods-sample-rate/`，对应 `final-uac1-44-24-hid.log`、`final-uac1-96-24-hid.log`、`uac2-44-16-hid.log` 和 `uac2-96-24-retry-hid.log`。用 `g++ tmp/usbpods-sample-rate/wasapi.cpp -o tmp/usbpods-sample-rate/wasapi.exe -lole32 -luuid` 编译验证程序，再运行 `verify-board.ps1`，传入日志名、采样率、位深和持续秒数。

单独刷入 `UAC=1 LHDC=1` 诊断构建，在板上调用相同的杰理硬件 SRC 初始化及 DMA 接口。四组输入输出采样率为 96→48、96→44.1、44.1→96、48→16 kHz，每组输入 30 批、每批 192 帧，使用一正一负的 S24 双声道常值。四组均通过输出帧数和尾部双声道值检查，96→48 kHz 输出恰为 2,880 帧。诊断期间 HID 计数用于携带结果，`packets=15` 表示四组通过，`busy=5460547` 是诊断完成标记，`overflow=2880` 是首组输出帧数。复现脚本为 `verify-hardware-src.py`，日志为 `board-hardware-src.log` 和 `flash-src-check.log`。诊断代码已移除并刷回普通的 `UAC=1 LHDC=1` 构建，刷机日志为 `flash-final-uac1.log`。

配对槽保留 MOONDROP EDGE 2，耳机固件版本未采集。本轮耳机未建立蓝牙连接，见 `final-edge2-connect.log`。实际 AVDTP 重协商、耳机端听感及高采样率持续编码负载仍待联机验证。Windows HID 曾间歇出现 `WinError 31`，重试后可正常读取。
