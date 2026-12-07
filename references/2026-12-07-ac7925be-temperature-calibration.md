# AC7925BE 核心温度摄氏度显示与两点校准

本次以 USBPods 主仓库 `361444f`、网页子模块 `0f9b7a2` 及工作区内的 VTEMP 改动为基础，目标硬件为 AC7925BE（DS5Dongle 板级目标 `wl83`）。温度电压采集、杰理驱动版本和射频库证据见[上一份 VTEMP 记录](2026-12-07-ac7925be-core-temperature.md)。

## 计算与协议

杰理 ADC 文档给出了 VTEMP 通道和电压接口，SDK 射频库对 ADC 差值设有触发阈值。当前资料仍缺 AC7925BE 的 VTEMP 绝对温度参考点及完整换算曲线。[杰理 AC792 ADC 文档](https://doc.zh-jieli.com/AC792/zh-cn/wifi_video_master/module_example/peripherals/adc.html)

网页对每台设备使用两组用户实测的 `(毫伏, 摄氏度)` 参考点，按 `T = T1 + (V - V1) × (T2 - T1) / (V2 - V1)` 求线性估算值。两组电压和温度须分别不同，负温度可用。网页将区间外读数标为外推估算。估算依赖参考温度、采样误差和实际传感器曲线。表面测量与实际芯片结温之间的温差仍会影响估算准确性。

固件在 USB 启动前缓存现有 USB 序列号来源的前八个外置 Flash UUID 字节，填入 16 字节能力报告 12 的字节 8–15。浏览器以该标识为键将两组校准点存入本地存储，对 WebHID 与 WebUSB 使用同一键。全零或全 `0xff` 表示缺少可用标识。40 字节状态报告 3 继续在字节 24–25 回传传感器毫伏值。旧固件的报告仍可解码，演示模式使用独立的模拟校准数据。

## 验证

```powershell
& .\sdk\tools\utils\make.exe -C sdk UAC=2 LHDC=1 -j4
& .\sdk\tools\utils\make.exe -C sdk UAC=1 LHDC=1 -j4
python .\sdk\apps\USBPods\tools\test_protocol.py
node .\sdk\apps\USBPods\tools\test_web.mjs
python .\sdk\apps\USBPods\tools\test_usb_descriptors.py
pnpm --dir sdk/apps/USBPods/web test
pnpm --dir sdk/apps/USBPods/web build
```

- Windows `ac792n_USBPods` Release 模式的 UAC1 与 UAC2 固件在 `LHDC=1` 下均通过编译和链接。日志位于 `tmp/usbpods-core-temperature/celsius-build-uac1-lhdc1.log` 和 `celsius-build-uac2-lhdc1.log`，共享 ELF 和 map 最后为 UAC1 / LHDC=1。
- 固件主机测试和前端测试通过，覆盖设备标识编码、无效标识判断、负温度、反向斜率、交换参考点、插值及外推。
- Edge 使用模拟 WebHID 验证录入并采集两点、实时计算、超出校准区间提示、页面重载恢复、不同设备校准隔离、缺少标识和缺少读数时的回退，以及离线演示。脚本和日志位于 `tmp/usbpods-core-temperature/verify-celsius.mjs` 与 `verify-celsius.log`。
- 本次没有刷写设备。新固件回报的板端 VTEMP、可用 Flash UUID 和经实测温度校准后的误差仍待验证。
