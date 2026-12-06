# USBPods 应用目录精简与构建验证

记录日期为 2026-12-07。目标硬件为 AC7925BE，验证基于 `d67f0be` 加上本次目录和构建入口调整。构建环境为 Windows、杰理 pi32v2 工具链（Clang 4.0.1）、GNU Make 4.1、Python 3.12.10 和 Node.js 26.13.0。

`sdk/apps/` 中的独立应用只保留 `USBPods`。`sdk/apps/common/` 提供 USBPods 编译所需的 SDK 公共模块。`sdk/Makefile` 的默认目标和 `all` 均构建 `ac792n_USBPods`，`clean` 转发至 USBPods 板级清理目标。

## Windows 构建

在仓库根目录执行以下命令，三种配置均成功编译并链接。

```powershell
& .\sdk\tools\utils\make.exe -C sdk -j4
& .\sdk\tools\utils\make.exe -C sdk -j4 all UAC=2 LHDC=1
& .\sdk\tools\utils\make.exe -C sdk -j4 UAC=1 LHDC=0
```

本地日志分别为 `tmp/usbpods-app-prune-uac1-lhdc1-default.log`、`tmp/usbpods-app-prune-uac2-lhdc1.log` 和 `tmp/usbpods-app-prune-uac1-lhdc0.log`。共享输出 `sdk/cpu/wl83/tools/sdk.elf` 和 `sdk.map` 最后由默认配置 `UAC=1 LHDC=1` 生成。`make -n clean` 确认清理目标转发至 `apps/USBPods/board/wl83`。

## 主机测试

```powershell
python .\sdk\apps\USBPods\tools\test_usb_descriptors.py
node .\sdk\apps\USBPods\tools\test_web.mjs
```

两项测试均通过，日志见 `tmp/usbpods-app-prune-host.log`。覆盖 USB 设备身份和产品字符串、网页协议数据解析、报文边界及 WebHID 和 WebUSB 封装。验证范围为 Windows 编译、链接与主机测试。既有板端结果见各功能的专项报告。
