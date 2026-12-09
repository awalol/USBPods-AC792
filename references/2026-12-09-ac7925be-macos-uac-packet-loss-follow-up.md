# AC7925BE macOS USB Audio 丢包补偿与板端复测

## 现场与证据

- AC7925BE USBPods（应用 VID/PID `3654:7926`）、MOONDROP EDGE 2、macOS 27.2.1 (26B131，Darwin 27.2.0)。出问题的格式为 High-Speed UAC1 Alt 2、48 kHz／24 位立体声，每 1 ms 一个 288 字节包。蓝牙使用 LHDC V5 500 kbps。用户在 Windows 未听到同样的问题。
- 阅读并回退了[首次调查](2026-12-09-ac7925be-macos-uac-rx-pops.md)对应的未提交改动，工作基线为 `e312d63`。保留原报告，旧补丁与构建产物存到 `tmp/macos-uac/`；不回退 Web 子模块中归属不明的 lockfile。
- 回退源码时，板上还运行首次调查的诊断固件。HID Report 9 的 USB OUT 统计为 33 次 `DataError`、3 次控制器 overrun；同次 Report 13 `busy=0`、`overflow=0`（`tmp/macos-uac/before-report9.log`）。用连续 440 Hz 低幅正弦播放时，从第一次到第四次读数，`rx_sof_skip` 由 665 升至 669，`rx_gap_gt1500` 同样增加 4，`DataError` 不变（`tmp/macos-uac/gemini-tone.log`）。这是板端包间隔证据，不等同于 USB 总线抓包，也未与可闻爆音逐次对齐。
- 核对 `cpu.a(usb.c.o)` 的 IR（`tmp/usb-audit/usb.ll`）：基线以端点最大包长作为 `usb_g_iso_read()` 的累计读取长度，并以空目的指针读取。SDK 的常规单缓冲分支在返回前释放 FIFO，可能读多轮；给实际包长和非空目的指针时，正常路径先复制后释放。本报告不把基线的多读路径直接定为 macOS 爆音的唯一根因。

## 修改

- UAC1/UAC2 共用 USBPods 专用的单包接收逻辑，保留 SDK 的实际读包/释放顺序；不改 USB 描述符、USB 速度、采样率控制、蓝牙发送或环形缓冲。共享 SDK 的新路径仅在 `USBPODS_WEB_CONFIG` 下启用。
- 发现错误、超长或不完整的 PCM 帧时，不把坏包送给编码器。对明确丢失的包记录短缺；HUSB 上若没有错误中断，只在 SOF 帧差和单调时间都符合 1–2 个缺包时才推断丢包。按当前频率和位深，在上一包末帧与下一包首帧间插入最多 2 ms 的线性插值，避免把缺口两侧直接拼起来。流重开或 USB reset 清空历史；长时间停发不拿陈旧数据补齐。这个措施降低短缺包的可闻冲击，并不恢复原采样，也不能解决产生控制器报错或长时间缺包的上游原因。
- 第一版用应用代码复制 DMA 后直接写 RXCSR 确认数据包，已弃用：冷启动且未播放时 HID/WebUSB 正常，一开始播放，HID 和 WebUSB 请求就超时（`flash-uac1-lhdc1-direct.log`、`macos-latest-control.log`、`post-flash-streaming.log`）。第二版复用 `usb_g_iso_read()` 处理正常包，仅对有包或有错误且不能消费的情况做一次清理；第一版挂起的具体寄存器原因未证实。

## 验证与复现

- `python3 sdk/apps/USBPods/tools/test_uac_speaker_rx.py` 通过。覆盖模拟 DMA 释放后覆写、错误位清理、按包读取、24 位和 16 位缺包插值、44.1 kHz 可变包长、96 kHz 最大包、SOF/微秒计数回绕和误补偿防护。这是主机故障注入，不是控制器仿真或板端丢包注入。
- `test_audio.py`、`test_lhdc.py`、`test_protocol.py`、`test_status_led.py`、`test_vm_layout.py` 通过。既有 `test_bt.py` 的测试桩缺 `TCFG_RF_SWITCH_INTERNAL`，`test_usb_descriptors.py` 的测试桩缺 `get_norflash_uuid`，未在本轮修改。
- 使用 OrbStack `debian-x64` 的杰理 pi32v2 工具链，`ac792n_USBPods UAC=1 LHDC=1` 和 `UAC=2 LHDC=0` 均链接成功，日志为 `tmp/macos-uac/build-uac*-lhdc*.log`。共享输出最终为 UAC1/LHDC1。
- 仅 UAC1/LHDC1 上板。通过 HID 进入杰理下载模式，等 `WL83UBOOT1.00`（`4c4a:2942`）枚举，再执行 `orbctl usb attach 00120000 -m debian-x64`。从工作区根目录执行：

  ```sh
  orb -m debian-x64 make -C sdk flash_ac792n_USBPods UAC=1 LHDC=1 -j4 \
    OPT="$PWD/tmp/usb-audit/opt-wrap.sh" \
    RUN_POST_SCRIPT="bash $PWD/tmp/macos-uac/flash-uac1-lhdc1.sh"
  ```

  工具链和下载器路径只在 `tmp/` 覆盖，仓库的 `download.c` 未变更。日志 `tmp/macos-uac/flash-uac1-lhdc1.log` 返回 `Device online` / `Download completed`；重启后 macOS 重新识别应用 VID/PID。旧诊断 Report 9 的标记已消失，HID 版本字段仍为 `AC7925BE-6`。
- 由 macOS `afplay` 播放 `tmp/macos-uac/quiet-440.wav` 并轮询 `probe_live.py`。第二版上板在 48 kHz／24 位及 LHDC V5 500 kbps 下，HID 可查询，发送计数持续增长，采样时 `busy=0`、`overflow=0`（`tmp/macos-uac/post-flash-sdk-reader.log`）。
- 第二版额外连续播放 3 分钟低幅 440 Hz PCM 测试音，USB 仍枚举为 UAC1、48 kHz／24 位；LHDC `packets` 从 3,662 增至 21,699，六次播放中采样 `busy=0`、`overflow=0`（`tmp/macos-uac/post-flash-sdk-reader-soak.log`）。此版本中的 Report 9 是零值，因此不能从它确认控制器 DataError/overrun 统计；本轮也没有 USB 总线抓包。
- 未取得耳机端录音或独立人工听感 A/B，也没有将 USB 总线事件与爆音逐一对应。持续播放与计数稳定只验证链路持续工作，不能单独证明爆音已消除。请在耳机侧确认听感；Windows、UAC2 板端及 44.1/96 kHz 听感仍待回归。
