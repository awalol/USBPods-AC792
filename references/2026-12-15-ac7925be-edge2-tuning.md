# MOONDROP EDGE 2 调音与预设

2026-12-15，接续 [EDGE 2 独立控制页](2026-12-15-ac7925be-edge2-control.md)。目标为 USBPods AC7925BE、WL83 SDK、MOONDROP EDGE 2。主仓库功能 `401057e`、测试 `0f0e5a3`，网页子模块功能 `06220c4`、测试 `8111354`。

## 协议证据

使用上一份报告中同一份 `android-release.apk`，版本 `2.25.0c-260813ai`，versionCode `102034`。本地以 Androguard 对 DEX 做静态检查，摘录在 `tmp/edge2-eq-apk.log`、`tmp/edge2-eq-units.log`。`EqHandler.handleSetBluetrumPEQ` 接受段数、总增益及各段频率、Q、类型和增益。`MusicProcessingRepositoryImpl.setBluetrumBandGain` 从第 0 段开始，`V3MusicProcessingPlugin.setBluetrumSetGains` 每包最多七段。`BandInfo` 按 Q × 4096 和增益 × 60 编解码，`PreSetType.USER` 值为 63。

结合 [EncoDeck 的协议记录 §9.2](https://github.com/TIANLI0/EncoDeck/blob/0472cbdb0b7f39aec1052f1711cac0115a2bf5eb/docs/PROTOCOL_FINDINGS.md) 和 [Edge2Pods 的 EDGE 2 功能枚举](https://github.com/Konakonai/Edge2Pods/blob/ab3f799d2d899d78efdd922bc7201e2fef4994ea/EDGE2_PROTOCOL.md)，本实现使用 GAIA feature 5。命令 1 读预设列表，2 读当前编号，3 选择编号，4 读段数，5 读指定段范围，6 写入。Bluetrum 曲线包由首段、末段、两字节前级和每段七字节组成，每段依次为大端频率、Q、单字节类型、大端有符号增益。对 EDGE 2 的实际包布局仍需真机确认。

## 实现和使用

报告 3 偏移 38 为 1 时网页启用调音。命令 56 的动作 8、9、10 分别用于读调音、选预设、写曲线。报告 16 每次暂存最多七段，带会话和 token，完整上传后才由命令 56 提交。报告 15 返回 147 字节，含 token、地址、操作、预设列表、当前编号和曲线。写后逐字节比较，再选择 63 并回读编号。回读失败时保留网页草稿，重新读取可检查耳机实际状态。

在 `#edge2` 的「调音设置」选择耳机预设或编辑自定义 PEQ。「保存预设」把原厂编号或完整曲线写入当前站点的浏览器 `localStorage`，键为 `usbpods.edge2.presets.v1`。同名时显示「覆盖保存」。「加载预设」先填入编辑区，点击「应用到耳机」才提交。自定义曲线需匹配耳机回报的段数。实现上限为 14 段，编辑范围为频率 20–20000 Hz、Q 大于 0 且小于 16、各段 ±12 dB、前级 −24 至 +12 dB。原厂名称映射和滤波器在本机型上的实际效果待验证，页面用编号标注耳机预设。

## 验证

```powershell
& ./sdk/tools/utils/make.exe -C sdk DDR=0 UAC=1 LHDC=1 LDAC=1 -j8
python -X utf8 sdk/apps/USBPods/tools/test_protocol.py
python -X utf8 sdk/apps/USBPods/tools/test_usb_descriptors.py
node sdk/apps/USBPods/tools/test_web.mjs
pnpm --dir sdk/apps/USBPods/web test
pnpm --dir sdk/apps/USBPods/web build
python -X utf8 sdk/apps/USBPods/tools/probe_hid.py --watch 1
```

`ac792n_USBPods` 使用本地 Release 配置 `DDR=0 UAC=1 LHDC=1 LDAC=1` 编译链接成功，HID 标识 `AC7925BE-S`。`sdk.elf` SHA-256 为 `683306A0A0B833837E02F250B8E6923DBB68DCE3B74FC0280D6779B8201F3B5E`，日志在 `tmp/edge2-eq-build.log` 和 `tmp/edge2-eq-final.log`。主机 C 测试通过，覆盖八段分包、跨会话拒绝、原厂编号选择、回读不一致和两种 EP0 传输。网页生产构建与 43 项测试通过。浏览器离线演示把前级改为 −3.5 dB、首段改为 85 Hz，保存后刷新网页并加载，两个值均恢复，应用后显示模拟回读成功。

Windows 探测日志 `tmp/edge2-eq-hid.log` 显示未发现 `3654:7926` 厂商 HID 集合。本轮未刷写板卡，耳机固件未知。待实机验证预设编号、分段读写、重连后保留情况和听感。
