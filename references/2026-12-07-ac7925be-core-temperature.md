# AC7925BE 核心温度传感器网页读数

## 硬件与证据

- 硬件为 USBPods 的 AC7925BE（DS5Dongle 板级目标 `wl83`）。本次基于主仓库 `30c37c6` 和网页子模块 `50d5d8a` 修改，SDK ADC 头文件版本标记为 `INCLUDE_DRIVER-$f5c3180`。
- [杰理 AC792 ADC 文档](https://doc.zh-jieli.com/AC792/zh-cn/wifi_video_master/module_example/peripherals/adc.html)列出了 10 位 ADC 的 `ADC_PMU_CH_VTEMP` 通道、扫描队列和毫伏换算接口。仓库内 `doc/硬件资料/datasheet/AC7925B Datasheet V1.5.pdf` 第 5 页列出了片上温度传感器。这两份资料都缺少 VTEMP 到绝对摄氏温度的转换参数。
- SDK `wl_rf_common.a` 的 `wl_hw_init.c.o` 以 `adc_get_value(ADC_PMU_CH_VTEMP)` 读取 ADC，使用多次采样的差值判断是否执行 Wi-Fi 射频重校准。`cpu.a` 的 `efuse.c.o` 中，`efuse_get_vtemp()` 读取的是一个 7 位 eFuse 字段。现有证据不足以确定该字段的单位、参考温度或校准方式。相关 IR 位于 `tmp/usbpods-core-temperature/wl_hw_init.ll` 和 `tmp/usbpods-core-temperature/efuse.ll`。

## 固件与网页

USBPods 把 VTEMP 加入 SDK ADC 扫描队列，每秒在应用任务中用 SDK 的 `adc_value_to_voltage()` 换算并缓存毫伏值。USB 请求直接读取缓存。

WebHID 和 WebUSB 共用 40 字节状态报告 3。新字段占原先为零的字节 24–25，小端无符号整数，单位为 mV。零表示暂无有效样本，旧固件的零值在新网页上也显示为「暂无读数」。网页「概览」随现有每秒轮询更新「杰理核心温度」卡片，并标明读数为片上温度传感器电压。显示绝对温度仍需 AC7925BE 的校准资料或受控温度下的实测校准。

## 验证

```powershell
& .\sdk\tools\utils\make.exe -C sdk UAC=1 LHDC=1 -j4
& .\sdk\tools\utils\make.exe -C sdk UAC=2 LHDC=1 -j4
python .\sdk\apps\USBPods\tools\test_protocol.py
python .\sdk\apps\USBPods\tools\test_usb_descriptors.py
node .\sdk\apps\USBPods\tools\test_web.mjs
pnpm --dir sdk/apps/USBPods/web test
pnpm --dir sdk/apps/USBPods/web build
python .\sdk\apps\USBPods\tools\probe_hid.py --watch 2
```

- Windows 固件目标 `ac792n_USBPods` 以当前工作区的 Release 配置编译链接，UAC1 和 UAC2 均启用 LHDC。构建日志见 `tmp/usbpods-core-temperature/build-uac1-lhdc1.log` 和 `build-uac2-lhdc1.log`，共享 ELF 和 map 最后留在 UAC1 / LHDC=1 模式。
- 主机协议测试覆盖初始占位采样、有效毫伏值、失效参考电压和 USB 请求读取缓存。网页单测覆盖小端解码与旧报告的零值回退。USB 描述符验证和网页生产构建通过。
- Edge 对生产构建的浏览器检查通过。离线演示显示 `628 mV`，模拟 WebHID 从旧固件的零值切换到有效样本后，卡片随轮询从「暂无读数」变为 `625 mV`。复现脚本和日志为 `tmp/usbpods-core-temperature/verify-web.mjs` 和 `verify-web.log`。
- 已连接设备的旧固件 `AC7925BE-5`（UAC1 / LHDC）在播放时通过 Windows HID 返回两次零值，探针均解码为 `null`，见 `tmp/usbpods-core-temperature/board-baseline.log`。本次没有刷写设备，新固件的 VTEMP 实测值及其随板温变化的表现待上板验证。
