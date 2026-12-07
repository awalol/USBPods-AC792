# 耳机连接后 LED 常亮

适用于 USBPods AC7925BE 板上的单颗 WS2812，数据线为 PD14，由 LEDC1 驱动。本次构建使用工作区中的 `AC7925BE-6` 固件源码。

## 原因与修复

[`bt.c` 的状态定时器](../sdk/apps/USBPods/bt.c)每 50 ms 更新一次指示灯。旧逻辑在 USB 音频和蓝牙编码器都启用时，让 LED 亮 10 个周期、灭 10 个周期，因此耳机连上并开始播放后会每秒慢闪一次。[`audio.c` 中的流状态](../sdk/apps/USBPods/audio/audio.c)由 `codec_active && usb_enabled` 决定。

移除音频流慢闪分支。A2DP Source 媒体通道建立后，播放、暂停和恢复播放均使用常亮。配对搜索仍快闪，蓝牙 ACL 已建立但媒体通道尚未就绪时继续显示连接中的槽位闪烁。

## 验证

- `python sdk/apps/USBPods/tools/test_bt.py`。加上回归断言后，旧逻辑在播放期间触发 `led_on` 断言失败。修复后，`LHDC=0` 和 `LHDC=1` 的主机桩测试均通过，覆盖配对快闪、媒体通道建立前闪烁和连接后播放前、播放中及暂停后的常亮。见 `tmp/usbpods-connected-led/test-bt-before.log` 和 `test-bt.log`。
- `python sdk/apps/USBPods/tools/test_status_led.py`。主机桩测试通过，覆盖相同状态不重复发送灯帧、升级时关灯以及禁止重新点亮。见 `tmp/usbpods-connected-led/test-status-led.log`。
- `sdk/tools/utils/make.exe -C sdk ac792n_USBPods UAC=1 LHDC=1 -j10`。AC7925BE Release 构建和链接通过，生成 `sdk/cpu/wl83/tools/sdk.elf` 和同目录的 `sdk.map`。见 `tmp/usbpods-connected-led/build-uac1-lhdc1.log`。

本次验证停在主机测试和固件链接。实际 WS2812 在连接、播放和暂停时的表现待刷入后观察。
