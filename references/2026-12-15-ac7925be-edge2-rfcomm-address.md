# EDGE 2 实机读取超时

2026-12-15。接续 [EDGE 2 独立控制页](2026-12-15-ac7925be-edge2-control.md) 和 [调音与预设](2026-12-15-ac7925be-edge2-tuning.md)。排查时主仓库 `6c33719`，Web `bf63a4a`。

## 板端复现

Windows HID `3654:7926` 报告设备为 AC7925BE-S，协议 3，UAC1，连接 MOONDROP EDGE 2。板端原固件的精确提交与耳机固件版本未知。LDAC 正在以 48 kHz、24 位、990 kbps 播放，报告 3 偏移 31 为 2，HFP 电量 70%。命令 56 已受理。按 token 计时，调音读取报告 15 在 5.047 秒后返回 5，状态报告 14 在 5.125 秒后返回 5，状态字段全为 `FF`。见 `tmp/edge2-live-timing.log`。两者都符合 `OPENING` 阶段 100 次 50 ms 计时的超时特征。

## 地址顺序

WL83 `sdk/cpu/wl83/liba/btstack.a` 内的 `rfcomm_emit_channel_opened` 和 `rfcomm_emit_channel_closed` 调用 `bt_flip_addr` 将远端地址分别写到事件偏移 3、4。此版本 `utils.c.o` 的 `bt_flip_addr` 直接复制六字节。本地 `tmp/edge2-abi/utils.ll` 第 417 行及修复前 ELF 的 `0x0800ceca` 均可确认。早期测试手工构造了反序事件，遗漏了此差异。

旧客户端会拒绝与实际对端同序的打开事件，主动释放刚建立的通道，并继续等待到超时。修复后直接比较 SDK 原生地址，在生成 USB 报告时才转换为网页顺序。主机回归覆盖原生打开与关闭、不同地址、过期打开和重连后调音读取。

## 复测

```powershell
python -X utf8 sdk/apps/USBPods/tools/test_protocol.py
python -X utf8 sdk/apps/USBPods/tools/test_bt.py --ldac
node sdk/apps/USBPods/tools/test_web.mjs
sdk/tools/utils/make.exe -C sdk DDR=0 UAC=1 LHDC=1 LDAC=1 -j8
python -X utf8 sdk/apps/USBPods/tools/probe_hid.py --edge2-read --watch 0
```

修复 `40531a3` 和回归测试 `4296f05` 通过上述协议、蓝牙及网页主机验证。`ac792n_USBPods` 使用本地 Release 配置完成链接，日志见 `tmp/edge2-address-build.log`，`sdk.elf` 的 SHA-256 为 `B10F6F3327EB0D3D863023F8640FD19ACEF65A63133BA392BE7DD572B9F1751B`。

原固件后续探测还在报告 13 及通用报告预读时出现 `WinError 31`，见 `tmp/edge2-address-before.log` 与 `tmp/edge2-address-retry.log`。专项探测跳过通用预读，遇到该错误最多重试两次只读操作。此 USB 错误与 RFCOMM 超时的关联尚未确定。

本轮仅在原固件上复现故障。更新固件后应在同一副耳机上核对两份报告的 `result` 均为 0、降噪模式与预设列表有效，并在通道空闲关闭后再次读取。
