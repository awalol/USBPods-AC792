# USBPods AC7925BE 与 MOONDROP EDGE 2 控制

2026-12-15。目标为 AC7925BE、WL83 SDK 和 MOONDROP EDGE 2。主仓库功能提交 `9359404`，测试提交 `0fdd5af`，网页子模块功能 `dcecb36`、测试 `77e497d`。

## 协议依据

用户提供的 `android-release.apk` 包名为 `com.moondroplab.moondrop.moondrop_app`，版本 `2.25.0c-260813ai`，versionCode `102034`，SHA-256 为 `04756b49acfea523758d86101c96c1824b7b209ae3a8836c07837088e795d2d5`。本机用 Androguard 静态查看 DEX 中 `com.qualcomm.qti.gaiaclient.core.gaia.qtil.plugins.v3` 下的 `V3AncV2Plugin`、`V3VoicePlugin`、`V3SensorPlugin`、`V3OnebringtwoPlugin`、`V3CodecPlugin` 调用 `sendPacket` 时的常量和参数。类清单见 `tmp/edge2-apk.log`。APK 包含多个型号的插件，各项目的可用性需要耳机返回有效值。

通道、响应格式和五种模式取自 [Edge2Pods 的固件 1.2.5 测量记录](https://github.com/Konakonai/Edge2Pods/blob/ab3f799d2d899d78efdd922bc7201e2fef4994ea/EDGE2_PROTOCOL.md)。交叉核对了 [EncoDeck 的协议记录](https://github.com/TIANLI0/EncoDeck/blob/0472cbdb0b7f39aec1052f1711cac0115a2bf5eb/docs/PROTOCOL_FINDINGS.md)。这些外部测量的耳机固件版本与本机待测设备的版本分别记录。

板端复用已连接的加密经典蓝牙链路，要求 A2DP 已打开且设备名匹配 MOONDROP EDGE 2。RFCOMM 直接拨通通道 1。SDK `btstack.a` 的 `rfcomm_channel_dispatch` 传给逐通道回调的参数为 L2CAP CID，打开事件偏移 12 的 RFCOMM CID 用于发送和关闭。静态核查材料为 `tmp/edge2-abi/rfcomm.ll`、`l2cap.ll`、`btstack_main.ll`。这些内部接口需要在切换 SDK 时复核。

帧头为 `FF 04 00 N 00 1D`，之后是大端 `feature << 9 | type << 7 | command` 和 N 字节数据。请求类型为 0，响应为 2，错误为 3。下表均用十进制。

| 功能 | Feature | 读 / 写 | 数据 |
| --- | --- | --- | --- |
| 整机电量 | 13 | 1 / — | 请求类型 0，回包为类型和百分比 |
| 降噪 | 32 | 3 / 4 | 0 关闭、1 基础、2 通透、3 抗风噪、4 自适应 |
| 提示音 | 14 | 1 / 2 | 开关、音量、音色编号，修改单项时保留其余两项 |
| 佩戴检测 | 17 | 1 / 2 | 传感器开关，佩戴行为待实测 |
| 双设备连接 | 20 | 1 / 2 | 开关 |
| LDAC | 16 | 2 / 4 | 耳机端开关 |
| LHDC | 16 | 5 / 6 | 耳机端开关 |
| 耳机固件 | 0 | 5 / — | 版本文本 |

报告 3 偏移 31 的值为 0 时表示旧固件，1 表示支持控制接口，2 表示已连接匹配的耳机。网页在进入 `#edge2` 或手动刷新时发送报告 2 命令 `56, action, value`，动作 0 读取全部，1 至 7 依次修改模式、提示音开关、音量、佩戴、双设备、LDAC、LHDC。报告 13 确认请求受理，报告 14 共 36 字节，依次为版本、结果、小端 token、6 字节网页顺序的地址、8 个数值、提示音音色编号、16 字节版本文本和动作。数值 `FF` 表示未知。每次写入前先读目标字段，SET 发出约 200 ms 后主动查询确认。控制通道空闲约 10 秒后释放。

## 复现与验证

```powershell
& ./sdk/tools/utils/make.exe -C sdk DDR=0 UAC=1 LHDC=1 LDAC=1 -j8
python -X utf8 sdk/apps/USBPods/tools/test_protocol.py
python -X utf8 sdk/apps/USBPods/tools/test_bt.py --ldac
python -X utf8 sdk/apps/USBPods/tools/test_usb_descriptors.py
node sdk/apps/USBPods/tools/test_web.mjs
pnpm --dir sdk/apps/USBPods/web test
pnpm --dir sdk/apps/USBPods/web build
python -X utf8 sdk/apps/USBPods/tools/probe_hid.py --watch 1
```

`ac792n_USBPods` 在本机已有的 Release 配置下以 `DDR=0 UAC=1 LHDC=1 LDAC=1` 编译链接通过，版本标识 `AC7925BE-S`。`sdk/cpu/wl83/tools/sdk.elf` 的 SHA-256 为 `71DB4B8AEA7D3D6163E530BBED84DE7626DB7AE2E767C01082B6525D4CC30ADB`，日志见 `tmp/edge2-build.log`、`tmp/edge2-rebuild.log` 和 `tmp/edge2-final.log`。

主机测试通过，覆盖真实 C 状态机与模拟 SDK 回调、分片、无应答写入、提示音参数保留、回读不符、超时和过期打开事件。网页的 38 项测试与生产构建通过。浏览器离线演示在 `#edge2` 将自适应切换到抗风噪，提示音从 65% 改为 66%，刷新后两项一致。

Windows 探测结果见 `tmp/edge2-before.log`，未发现 `3654:7926` 厂商 HID 集合。本轮未烧录，实际耳机固件未知。待上板核对 RFCOMM 与 HFP/A2DP 并发、降噪听感及实体键切换后的刷新、其他开关的实际效果和重连行为。实测时先退出占用控制通道的手机应用，进入「EDGE 2」页读取版本和电量，再逐项变更、刷新并恢复原设置。
