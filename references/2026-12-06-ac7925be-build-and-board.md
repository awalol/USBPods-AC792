# AC7925BE USBPods 板级配置与构建记录

记录日期：2026-12-06。应用路径为 `sdk/apps/USBPods`。

## 板级配置来源

USBPods 板级文件从 `C:/Users/awalol/Code/DS5Dongle_AC7925B/sdk/apps/ds5dongle/board/wl83` 的当时工作副本复制，包括 `board.c`、`board_config.h`、`chip_cfg.h` 和 `board_ac7925b_dongle.h`。此次移植没有修改 DS5Dongle 工程。

| 项目 | 当前配置 |
| --- | --- |
| 芯片 | AC7925BE |
| DDR / 外置 Flash | 各 8 MB |
| 晶振 / 系统时钟 | 24 MHz / 192 MHz |
| 调试 UART0 | PB00 TX、PB01 RX、115200 |
| 按键 | PC09，低电平按下 |
| 状态灯 | 一颗 WS2812，DIN 为 PD14，由 LEDC1 驱动 |
| FM8625H 天线切换 | PA14，默认输出 0 |
| PC USB | HUSB，USB ID 1 |

USB 应用配置使用双声道 Speaker 与 Consumer HID，移除了 DualSense 四声道、麦克风和自定义 HID。其他电源、DDR、Flash 和 RF 校准配置沿用来源板级工程。

## 构建入口

Windows 构建记录使用 `C:/JL/pi32/bin` 中的杰理 pi32v2/r3 工具链和 SDK 自带 Make。默认目标为 `ac792n_USBPods`，UAC 默认为 1，LHDC 默认为启用。

```powershell
& .\sdk\tools\utils\make.exe -C sdk -j4
& .\sdk\tools\utils\make.exe -C sdk UAC=2 -j4
& .\sdk\tools\utils\make.exe -C sdk UAC=1 -j4
& .\sdk\tools\utils\make.exe -C sdk UAC=1 LHDC=0 -j4
```

下载由独立目标启动：

```powershell
& .\sdk\tools\utils\make.exe -C sdk flash_ac792n_USBPods UAC=1
```

固件输出为 `sdk/cpu/wl83/tools/sdk.elf`，链接映射为同目录的 `sdk.map`。SDK 多个应用共用这两个输出路径，因此切换构建目标会覆盖前一应用的输出。

应用板级目录也提供 `make firmware UAC=1` 和 `make flash UAC=1` 入口。Linux 配置继承 SDK 的 `/opt/jieli/pi32v2/bin` 工具链路径。该移植记录只包含 Windows 构建结果，没有 Linux 构建验证。

## 音频输入格式

应用的 USB Speaker 输入固定为 48 kHz、16-bit、双声道。SBC 按协商采样率做重采样，LHDC V5 使用 48 kHz 编码输入。UAC1 与 UAC2 通过独立构建选项选择。

VM 地址覆盖问题和修复验证单独记录在 [VM 地址覆盖与修复记录](2026-12-06-ac7925be-vm-layout-follow-up.md)。
