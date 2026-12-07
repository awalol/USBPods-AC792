# LHDC V5 码率切换自动重连

## 范围

在[原有码率设置](2026-12-06-ac7925be-lhdc-web-rate.md)基础上，修正网页更改 LHDC V5 目标码率后只保存设置、现有 A2DP 会话仍沿用旧目标的问题。LHDC SEP 在 AVDTP 会话创建时捕获目标值；现在设置值确实发生变化时，如果当前会话已配置 LHDC V5，固件会断开当前蓝牙连接并自动重连同一设备，使新 AVDTP 会话采用新目标。重连后沿用原播放状态。重复写入相同目标不会重连；SBC、未连接状态不触发断开；在自动断开期间点击网页的断开按钮可取消自动重连。若码率更改发生在 AVDTP 打开前，连接打开时固件会比较 SEP 的会话目标并在需要时重连。

网页提示自动重连期间播放会短暂停顿。耳机的最低码率能力仍可能使实际协商值不同于所选目标。

## 验证

- 硬件目标：AC7925BE USBPods；软件：WL83 SDK，USB 固件标识 `AC7925BE-5`；构建目标 `ac792n_USBPods`。
- Windows SDK 构建通过：`make.exe -C sdk ac792n_USBPods UAC=1 LHDC=0 -j8` 和 `make.exe -C sdk ac792n_USBPods UAC=1 LHDC=1 -j8`。输出为 `sdk/cpu/wl83/tools/sdk.elf` / `sdk.map`；两个构建都会覆盖共享输出。
- `python sdk/apps/USBPods/tools/test_bt.py`：SBC-only 与 LHDC-enabled 状态机分别运行；覆盖 LHDC 当前连接重连、同设备重拨、目标变更合并、播放状态恢复、手动取消自动重连、SBC/离线不重连。
- `python sdk/apps/USBPods/tools/test_lhdc.py`：通过，覆盖 LHDC SEP 目标被新会话捕获及不同码率编码。
- `python sdk/apps/USBPods/tools/test_protocol.py`：通过，覆盖设置写入、无效值、命令去重及目标字段。
- `node sdk/apps/USBPods/tools/test_web.mjs` 以及网页子模块的 `pnpm test`、`pnpm build` 通过。
- 板端回归未执行。后续可在 AC7925BE 上刷入 `UAC=1 LHDC=1` 固件，用支持 LHDC V5 的耳机持续播放 USB 音源，从 256 档切至 400 档（网页或 `python sdk/apps/USBPods/tools/probe_hid.py --command 51 2 0`），检查是否在不手动操作的情况下重连同一耳机、重新协商并恢复发送。主机状态机测试和成功链接不代表板端连接或播放已验证。

## 证据与限制

代码依据：`sdk/apps/USBPods/audio/lhdc_source.c` 中 SEP 注册时捕获的目标标记；连接重建由 `bt.c` 的 HCI 断开完成事件继续重拨，并在 A2DP 打开时校验会话捕获值。验证日志：`tmp/usbpods-lhdc-rate-reconnect-uac1-lhdc0-build.log`、`tmp/usbpods-lhdc-rate-reconnect-uac1-lhdc1-build.log`。未记录耳机型号、固件版本或实际板端断开/重连结果，故本报告不声称板端验证。
