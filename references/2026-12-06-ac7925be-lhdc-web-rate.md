# LHDC V5 网页码率设置

## 范围

为 USBPods AC7925BE 增加可持久化的 LHDC V5 目标码率：256 和 400 kbps。此选项只影响本应用的 LHDC V5 A2DP Source；SBC-only build 不提供命令或网页选项。码率更改在下次 A2DP 建链协商时生效，不会中途重设当前编码器。网页单独显示目标值和 A2DP 已协商的实际码率。

目标码率由本机 AVDTP Source SEP 在该连接创建时快照。对端声明最低码率为 400 kbps 时，即使目标是 256 kbps，本机也选择满足其下限的 400 kbps；对端允许 256 kbps 时，保存的目标决定请求 256 或 400 kbps。这里的“目标”不是保证耳机必须采用的实际码率。
最小/最大值字段参照 [ESP32-S31 参考仓库的 LHDC V5 常量](https://github.com/WillyBilly06/ESP32-S31-A2DP-Codecs/blob/71071a783811799d2977e4e87f733acdc2220c29/esp-idf-v6.1-codecs/components/bt/host/bluedroid/stack/include/stack/a2dp_vendor_lhdcv5_constants.h)。

## 实现

- Web 配置协议沿用 8 字节命令，新增命令 51，`value=1` 为 256 kbps，`value=2` 为 400 kbps。Feature report 13 的空闲字节 62 返回目标码率枚举；实际码率仍来自已协商状态。
- VM 记录从版本 2 升到 3，复用原保留字节，长度及 CRC 字段偏移保持不变。有效 v2 记录保留已有槽位和设置，迁移后默认为 256 kbps；版本 1 槽位记录也沿原路径迁移。
- 当前已开始的 AVDTP 会话保留创建时的目标快照，重新连接读取新值。LHDC 编码器使用既有 256/400 kbps preset。
- 网页码率行只在固件声明 LHDC 支持且返回有效目标字段时出现；偏好设置区显示已保存目标，不把目标值伪装成实际协商值。

## 验证证据

硬件/软件：USBPods AC7925BE 开发板，MOONDROP EDGE 2（耳机固件版本未采集），WL83 SDK，固件报告 `AC7925BE-3`，UAC1、LHDC=1、`CONFIG_RELEASE_ENABLE` 未打开。主机验证调用仓库内的脚本。

- `python sdk/apps/USBPods/tools/test_protocol.py`：通过 v1/v2 VM 迁移、CRC、设置命令、报告字段及保存验证。
- `python sdk/apps/USBPods/tools/test_lhdc.py`：实际 C 编码器分别编码 256/400 kbps 测试音，各 80 帧、40 个包；host decoder 选项也通过。编码载荷字节数分别为 12,960 和 20,160。测试覆盖耳机 400 kbps 最低能力、同一会话偏好快照、backpressure、SBC fallback 和 STOP。
- `node sdk/apps/USBPods/tools/test_web.mjs`：通过页面协议解析、未知/旧固件字段兼容与传输帧验证。
- 音频、BT、SDK ABI、VM 布局和 USB descriptor 主机测试通过。
- 构建通过：`make -C sdk UAC=1 LHDC=0 -j8`、`UAC=2 LHDC=1 -j8`、`UAC=1 LHDC=1 -j8`。最终默认构建为 UAC1 + LHDC1。
- 板端：刷入本次固件后，HID `probe_hid.py --command 51 2 0` 将目标从 256 改为 400，报告 revision 1→2 并确认保存；当前连接的实际码率仍是 256 kbps。等耳机断开后重新连接，报告实际 LHDC V5 400 kbps、48 kHz、双声道。400 档连续播放状态 12 个样本（约 11 秒），发送包 +1102，`busy` 和 `overflow` 均未增长。日志：`tmp/usbpods-web-lhdc-rate-set400.log`、`tmp/usbpods-web-lhdc-rate-connected400-retry.log`；刷机日志：`tmp/usbpods-web-lhdc-rate-flash.log`。
- 通过保留 VM 的同固件重刷并重启，目标仍为 400，开机重连后实际为 400。随后用 `--command 51 1 0` 切回默认目标，重连后实际为 256，播放状态 9 个样本（约 8 秒），发送包 +801，`busy` 和 `overflow` 均未增长。日志：`tmp/usbpods-web-lhdc-rate-reboot400.log`、`tmp/usbpods-web-lhdc-rate-set256.log`、`tmp/usbpods-web-lhdc-rate-connected256.log`。
- 断开未完成就发送 CONNECT 时，板端返回忙；断开过程期间 USB PCM 仍在输入，溢出计数有增长。上面的播放统计仅比较同一次连接中已在播放的样本，未将断开阶段计入，也不是长时射频稳定性结论。

## 边界

本实现只开放经既有封包预算和板端 400 kbps 路径验证的 256/400 kbps。500/900 kbps 编码器档位尚未通过 AC7925BE 的包长、链路压力和持续播放验证，因此网页未提供。板端验证使用 USB HID 命令路径，未对真实浏览器 UI 做手动端到端点选验证。源码、测试、构建或报告不证明 500/900 kbps 可用。
