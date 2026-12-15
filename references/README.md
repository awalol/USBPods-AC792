# 参考资料与调查报告

调查结论、故障分析和验证结果集中记录在本目录。较晚日期或明确标注为 follow-up 的报告记录后续状态，较早报告保留当时的历史结论。

## AC792 SDK

- [编译与开发流程常见问题](2026-12-06-ac792n-build-troubleshooting.md)：从仓库根 README 的编译错误和常见问题条目迁出的处理说明。

## USBPods AC7925BE

- [网页天线切换](2026-12-15-ac7925be-rf-switch.md) 记录 PA14 电平回读、v8 设置迁移、主机验证及待测射频通路。
- [内置天线切换失败跟进](2026-12-15-ac7925be-rf-switch-output.md) 记录命令 59 的板端复现、输出方向与锁存值校验及待测项。
- [网页蓝牙发射功率](2026-12-15-ac7925be-tx-power.md) 记录自动与 0–10 档控制、WL83 库接口、v7 设置迁移和主机验证。
- [最低发射功率板端回读](2026-12-15-ac7925be-tx-power-readback.md) 跟进网页选择 0 档后的 HID 设置、保存修订号及 LDAC 发送状态。
- [已连接链路发射功率更新](2026-12-15-ac7925be-tx-power-live-update.md) 跟进断电后才生效的用户板测、控制器空实现及按地址更新链路的修复。
- [发射功率运行时刷新修复](2026-12-15-ac7925be-tx-power-runtime-fix.md) 跟进用户确认重启后才生效的问题，记录 WL83 空实现、当前连接功率刷新及验证范围。
- [EDGE 2 实机读取超时](2026-12-15-ac7925be-edge2-rfcomm-address.md) 跟进通道事件地址顺序、板端复现与修复验证。
- [USBPods 杰理通用调音](2026-12-15-ac7925be-general-eq.md) 记录编码前的十段 EQ、独立预设、协议与主机验证。
- [MOONDROP EDGE 2 调音与预设](2026-12-15-ac7925be-edge2-tuning.md) 跟进独立控制页的 PEQ 分包读写、本地预设和演示验证。
- [MOONDROP EDGE 2 独立控制页](2026-12-15-ac7925be-edge2-control.md) 记录 GAIA 命令、RFCOMM 通道、网页回读与待做的板测。
- [蓝牙耳机电量显示](2026-12-15-ac7925be-headset-battery.md) 记录 HFP AG 电量档位、USB 状态报告与网页验证。
- [关闭 DDR 后的代码体积与 SRAM 布局](2026-12-15-ac7925be-ddr-off.md) 记录 Flash 执行、PCM 接收回调地址、文件系统及编码器占用和主机验证。
- [无 DDR 静态编码器与 LDAC 板测](2026-12-15-ac7925be-static-codecs.md) 跟进共享编码工作区、任务栈、烧录和 MOONDROP EDGE 2 播放验证。
- [PC09 短按和长按独立设置](2026-12-13-ac7925be-pc09-actions.md)：按键动作、v6 设置迁移、网页兼容及主机验证。
- [PC09 短按切换蓝牙连接](2026-12-14-ac7925be-pc09-toggle.md)：跟进短按动作 5 的语义变化及主机验证。
- [LDAC Source 软件编码与 WL83 FFT 模式](2026-12-11-ac7925be-ldac-source.md)：记录 AOSP 编码迁入、杰理解码库参考、可切换优化后端、静音浮点异常修复、构建与板端验证。
- [LDAC 码率参数与 LHDC 手动 FFT 模式](2026-12-11-ac7925be-codec-mode-controls.md)：上述 LDAC 报告的跟进，记录码率参数界面、LHDC 软件／硬件选择、v5 模式位兼容及控制读回验证。
- [编码模式与码率设置合并显示](2026-12-11-ac7925be-codec-settings-display.md)：编码模式控制报告的界面跟进，记录按实际编码或离线偏好显示设置分组，以及主机渲染与命令分发验证。
- [LDAC 与 LHDC 默认值及首选编码设置](2026-12-11-ac7925be-codec-defaults.md)：记录 LDAC 硬件 FFT、LHDC 400 kbps 默认设置，保存偏好优先显示及主机端迁移验证。
- [USB 96 kHz／24 bit 开流后控制器发送断言](2026-12-11-ac7925be-usb96-controller-assert.md)：LDAC 验证范围的后续调查，记录用户断言日志、SDK 发送完成函数定位、USB 格式重连保护、主机回归，以及尚未完成的板端根因验证。
- [USB 96 kHz／24 bit DMA 越界定位与板端修复](2026-12-11-ac7925be-usb96-dma-board-fix.md)：上述断言调查的板端后续，记录第二包槽覆写守卫区的直接证据、UAC1／UAC2 容量修复、异步断开准备，以及实际刷写和播放验证。

- [网页不能从本地文件打开设备](2026-12-06-usbpods-web-open-device.md)：记录双击 `index.html` 后 JavaScript 模块被浏览器 CORS 策略拦截的原因、页面提示修复和本地 HTTP 验证。
- [A2DP Source 连接故障修复](2026-12-06-ac7925be-a2dp-source-fix.md)：记录最初的 SBC Source 建链问题、SDK 接口审计及 EDGE 2 上板证据。
- [codec、网页配置与持久化报告](2026-12-06-ac7925be-codecs-web-config.md)：记录当时的 codec 能力审计、网页协议、首次 VM 地址覆盖和 Windows HID 验证。该报告是 LHDC Source 移植前的历史状态。
- [构建与板级配置记录](2026-12-06-ac7925be-build-and-board.md)：记录板级配置来源、构建入口及共享输出文件的注意事项。
- [静默时反复收到 LMP_SNIFF_REQ](2026-12-06-ac7925be-sniff-request.md)：记录耳机 Sniff 请求被控制器策略拒绝的源码审计及验证边界。
- [VM 地址覆盖与修复记录](2026-12-06-ac7925be-vm-layout-follow-up.md)：记录首次 VM 数据丢失原因、固定地址配置和重刷后的持久化验证。
- [音频 codec 移植与验证状态](2026-12-06-ac7925be-codec-follow-up.md)：记录 README 后续阶段报告的 LHDC V5 Source 移植、性能测量、当前支持范围及验证边界。
- [LHDC V5 网页码率设置](2026-12-06-ac7925be-lhdc-web-rate.md)：记录 USBPods 网页 256/400 kbps 目标设置、持久化迁移、AVDTP 选档及本轮验证边界。
- [LHDC V5 码率切换自动重连](2026-12-07-ac7925be-lhdc-rate-reconnect.md)：记录目标码率变更触发当前 LHDC 会话自动重连的修复、主机验证和板端验证边界。
- [LHDC V5 扩展至 1000 kbps](2026-12-07-ac7925be-lhdc-high-rates.md)：记录 500、900 和 1000 kbps 的协议映射、主机解码和 EDGE 2 板端结果。
- [USB 与蓝牙采样率和位深](2026-12-07-ac7925be-usb-bt-pcm-formats.md)：记录原 48 kHz／16 位限制、USB 和蓝牙格式协商，以及杰理硬件 SRC 板端验证。
- [音频编码的任务上下文](2026-12-07-ac7925be-audio-task-context.md)记录 UAC 接收、SBC 与 LHDC 编码的执行位置，以及拆分编码和媒体发送任务的依据。
- [应用目录精简与构建验证](2026-12-07-usbpods-app-prune.md)记录移除 SDK 示例应用后的 Windows 构建和主机测试结果。
- [杰理核心温度传感器网页读数](2026-12-07-ac7925be-core-temperature.md)记录 VTEMP 采样、网页协议和摄氏度校准的验证边界。
- [核心温度摄氏度显示与两点校准](2026-12-07-ac7925be-temperature-calibration.md)记录 VTEMP 读数之后新增的摄氏度估算及其验证。
- [LHDC V5 编码 FFT](2026-12-07-ac7925be-lhdc-fft.md)记录 USBPods 的软件 FFT、杰理解码库的硬件 FFT 符号和接入验证边界。
- [LHDC 编码任务和 WL83 硬件 FFT](2026-12-07-ac7925be-lhdc-task-hw-fft.md)记录独立编码任务、硬件 FFT 接入、软件回退及验证结果。
- [LHDC 任务注册](2026-12-07-ac7925be-lhdc-task-registration.md)记录任务表配置和 `task_create()` 启动路径。
- [LHDC START 硬件 FFT 崩溃](2026-12-07-ac7925be-lhdc-start-fft-crash.md)记录解码库配置段未进入刷机镜像的定位、修复和验证。
- [LHDC 硬件 FFT 缩放](2026-12-07-ac7925be-lhdc-hw-fft-scaling.md)记录 WL83 输出回绕、FFT 缩放补偿和板端硬件选路。
- [LHDC PCM 溢出与编码开销](2026-12-07-ac7925be-lhdc-pcm-overflow.md)记录溢出计数语义、编码优化、缓冲和主机验证，以及待上板对比的指标。
- [LHDC 溢出第二轮编码与发送调度优化](2026-12-07-ac7925be-lhdc-event-pump.md)记录旧固件持续溢出的 HID 观测、事件驱动 A2DP pump 和批量音量处理，以及尚待刷入验证的 AC7925BE-6 候选固件。
- [AC7925BE-6 的 LHDC 板端溢出复测](2026-12-07-ac7925be-lhdc-v6-board.md)记录刷写、96 kHz／24 位／1 Mbps 播放验证，以及缓冲容量与延迟的区别。
- [耳机连接后 LED 常亮](2026-12-07-ac7925be-connected-led.md)记录旧固件慢闪的原因、状态规则调整和主机验证。
- [macOS USB Audio 爆音的首次调查（历史记录）](2026-12-09-ac7925be-macos-uac-rx-pops.md)：记录此前的 SDK 接收路径假设和未完成的板端验证；该修复未保留。
- [macOS USB Audio 丢包补偿与板端复测](2026-12-09-ac7925be-macos-uac-packet-loss-follow-up.md)：记录 USB OUT 现场观测、单包接收与短丢包补偿，以及本轮刷写和播放验证范围。
- [macOS USB Audio 回环录制与错误后坏包隔离](2026-12-09-ac7925be-macos-uac-rx-byte-slip.md)：记录一字节错位的原始 PCM 证据、修复前后的对照和板端验证。
