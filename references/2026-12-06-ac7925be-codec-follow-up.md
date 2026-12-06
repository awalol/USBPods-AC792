# AC7925BE USBPods 音频 codec 移植与验证状态

记录日期：2026-12-06。应用路径为 `sdk/apps/USBPods`。本报告记录 README 后续阶段报告的 LHDC V5 Source 移植和验证状态。

## 与早期审计报告的关系

[codec、网页配置与持久化报告](2026-12-06-ac7925be-codecs-web-config.md)记录的是 LHDC V5 Source 移植前的状态。当时结论为 SDK 没有可直接使用的 LHDC V5 Source 注册与发送路径。后续应用增加了独立 Source 端点和发送实现，早期报告保留为历史记录。

## 当前支持范围

| Codec | 应用状态 |
| --- | --- |
| SBC | 支持，使用 SDK Source SEP、编码器和媒体发送器 |
| LHDC V5 | 默认构建启用，USBPods 增加 Source 端点、协商和媒体发送路径 |
| AAC-LC | 未移植发送端 |
| AAC-ELD | 未移植发送端 |
| LDAC | 未移植发送端 |

UAC1 与 UAC2 是独立构建选项，运行中不能切换。USB 音频输入固定为 48 kHz、16-bit、双声道。双向绝对音量同步、USB CDC、自适应 USB/蓝牙时钟漂移补偿、AirPods AACP、phone relay 和 HFP 未实现。

## LHDC V5 Source 路径

编码器源码位于 `sdk/apps/USBPods/third_party/lhdcv5`，来源仓库固定在提交 `3f9d1980fa9c57cdfb78792f9455a7dbac50edda`。USBPods 构建时以 SDK `btstack.a` 为输入生成应用私有副本，由 `sdk/apps/USBPods/tools/extend_lhdc_btstack.py` 为 Source 注册和发送增加所需钩子。

当前实现接受 48 kHz、16-bit、双声道端点。Auto 模式可优先尝试匹配的 LHDC V5 端点，缺少端点或配置被拒绝时回退 SBC。选择 SBC 或禁用 LHDC 时跳过 LHDC 协商。

应用侧相关实现位于 `audio/lhdc_source.c`、`audio/audio.c`、`audio/codec.c` 和 `board/wl83/Makefile`。SDK 库布局变化时，扩展脚本会停止构建并要求重新审计。

## 编码与媒体验证

- 主机测试使用真实 C 编码器检查 LHDC 端点选择、媒体头和发送重试，入口为 `sdk/apps/USBPods/tools/test_lhdc.py`。
- 主机参考解码器从 40 个媒体包解出 80 个双声道 PCM 帧。
- AC7925BE 上对 64 帧随机 PCM 的编码耗时测量为平均 2.13 ms，最高 5.01 ms，每帧对应 5 ms 输入。该测量没有同时运行蓝牙媒体流。
- MOONDROP EDGE 2 的上板记录报告实际协商到 LHDC V5。256 kbps 采样期间约每秒发送 100 个包，未出现 busy 或 overflow 增长。400 kbps 时发送阻塞和 PCM overflow 持续增长。

上述吞吐结论仅对应记录中的设备和采样过程。编码耗时测试没有覆盖并行蓝牙发送，不能单独证明长期播放稳定性。

## 验证边界

README 中记录 Windows 工具链完成 UAC1、UAC2 编译与链接。UAC1 有板端验证记录，UAC2 耳机播放、Android WebUSB、长时间播放时钟漂移和其他耳机上的 LHDC 行为仍需单独验证。双槽切换、断电重连、实际音量及 LEDC 数据时序也没有在该轮记录中全部验证。

主机测试使用模拟 SDK 音频发送接口，除 `test_lhdc.py` 的 C 编码器外，不能替代闭源 SBC 编码器、蓝牙控制器、USB 硬件或真实耳机回归。

## 相关报告

- [A2DP Source 连接故障修复](2026-12-06-ac7925be-a2dp-source-fix.md)
- [codec、网页配置与持久化报告](2026-12-06-ac7925be-codecs-web-config.md)
- [构建与板级配置记录](2026-12-06-ac7925be-build-and-board.md)
