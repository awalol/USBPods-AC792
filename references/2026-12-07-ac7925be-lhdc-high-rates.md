# USBPods AC7925BE 的 LHDC V5 500、900 和 1000 kbps 档位

本次在 [256/400 kbps 网页码率设置](2026-12-06-ac7925be-lhdc-web-rate.md) 的基础上增加 500、900 和 1000 kbps。默认仍为 256 kbps。网页保留用户目标，蓝牙耳机重连时按对端声明的范围选档。编码器启动时再以 SDK 提供的媒体载荷大小检查单帧是否放得下，必要时在已接受的码率范围内选用较低档位。当前连接显示实际启用的编码档位。

AVDTP 最大码率字段将 `0x10`、`0x20`、`0x30`、`0x00` 分别映射到 400、500、900、1000 kbps。参考 ESP32-S31 仓库提交 `71071a783811799d2977e4e87f733acdc2220c29` 的 `a2dp_vendor_lhdcv5_constants.h`。本仓库的纯 C 编码器在 `lhdcv5_process.c` 中对初始化及码率变更实施 1,000,000 bps 上限，与该协商字段的最高档一致。

配置命令 51 保留 256/400 的档位 ID 1/2，使用 3/4/5 表示 500/900/1000。Feature report 13 的字节 62 返回保存的档位 ID，字节 63 返回固件开放的最高档位 ID。旧版 256/400 固件使用原有档位。VM 记录沿用 v3 格式且保留原有设置。当前移植的 PCM 格式为 48 kHz、16 位、双声道。

## 主机验证

从仓库根目录运行：

```powershell
python sdk/apps/USBPods/tools/test_lhdc.py tmp/esp32-s31-codecs/esp-idf-v6.1-codecs/components/bt/host/bluedroid/external/lhdc-v5
python sdk/apps/USBPods/tools/test_protocol.py
node sdk/apps/USBPods/tools/test_web.mjs
```

644 字节编码载荷预算下，参考 C 解码器成功解出各档的 80 帧。500 kbps 每帧 314 字节，每媒体包两帧。900 和 1000 kbps 每帧分别为 564 和 626 字节，每媒体包一帧。以上帧长另加每媒体包 2 字节 LHDC 包头。用 1000 kbps 目标测试对端限档，以及用 600 和 398 字节编码载荷模拟 900 和 500 kbps 的启动降档。USB 协议测试确认 1000 kbps 目标可保存并重新读出，网页协议测试覆盖旧固件的档位上限。

Windows `sdk/tools/utils/make.exe -C sdk` 验证了 `UAC=1 LHDC=1`、`UAC=2 LHDC=1` 和 `UAC=1 LHDC=0` 三种构建。最终输出为 `UAC=1 LHDC=1`。

## 板端验证

AC7925BE 开发板刷入 `AC7925BE-4`，目标 `ac792n_USBPods`，`UAC=1 LHDC=1`，`CONFIG_RELEASE_ENABLE` 未开启。耳机为 MOONDROP EDGE 2，耳机固件版本未采集。Windows HID 使用与网页相同的 Feature report 切换目标，每档等蓝牙断开后重连并读取播放状态。表中计数取约 20 秒播放窗口的首尾差，断开与重连期间的计数不纳入。

| 目标 | 板端报告的 LHDC V5 档位 | 播放样本数 | 发送包增量 | `busy` 增量 | `overflow` 增量 |
| --- | --- | ---: | ---: | ---: | ---: |
| 500 kbps | 500 kbps | 22 | 1998 | 0 | 0 |
| 900 kbps | 900 kbps | 21 | 3804 | 0 | 0 |
| 1000 kbps | 1000 kbps | 21 | 3813 | 0 | 0 |

刷机日志为 `tmp/usbpods-lhdc-high-flash.log`。采样复现命令为 `python tmp/run-usbpods-lhdc-high.py 3 4 5 2`，日志为 `tmp/usbpods-lhdc-high-observe-500.log`、`tmp/usbpods-lhdc-high-observe-900.log`、`tmp/usbpods-lhdc-high-observe-1000.log`。测试后恢复原有 400 kbps 目标并确认重连。板端证据来自发送侧计数和状态，配置链路以 HID 脚本验证。浏览器实际点选与耳机端听感未测。
