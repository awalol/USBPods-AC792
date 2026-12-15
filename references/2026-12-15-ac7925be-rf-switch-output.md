# USBPods AC7925BE 内置天线切换失败跟进

## 旧固件板端复现

本报告跟进[网页天线切换](2026-12-15-ac7925be-rf-switch.md)。2026-12-15，用户反馈选择内置天线提示“请求失败 · command 59”。Windows HID 设备报告 `AC7925BE-S`、协议 3、UAC1，运行镜像具体提交未知。`dde60f1` 包含对应的初版切换逻辑。

通过 `sdk/apps/USBPods/tools/probe_hid.py` 的 `open_vendor()`、`send_command()` 和 `get_report()` 直接发送命令并读取报告 3、13。日志在 `tmp/rf-switch/readback59.jsonl` 和 `tmp/rf-switch/command59-repro.jsonl`。后一次操作期间耳机已连接，未播放音频。

| 操作 | 应答 | 报告 3 偏移 4 | 当前 / 已保存修订号 |
| --- | --- | --- | --- |
| 操作前 | 上一个命令 9 成功 | 1 外置 | 0 / 0 |
| 59, 1, 0 选择内置 | 5 失败 | 1 外置 | 0 / 0 |
| 59, 0, 0 恢复外置 | 0 成功 | 1 外置 | 0 / 0 |

## 输出校验

初版在 `gpio_direction_output()` 后立即用 `gpio_read()` 校验，任一步失败都返回 5 并尝试恢复原选择。`sdk/include_lib/driver/device/gpio.h` 将 `gpio_read()` 的有效场景限定为数字输入模式。`sdk/cpu/wl83/liba/cpu.a` 的 `gpio.c.o` 显示，输出操作写 `OUT` 并清除对应 `DIR` 位，而 `gpio_read()` 读取 `IN`。提取记录见 `tmp/rf-switch/gpio.ll`。旧协议只返回合并的失败码，无法据此确认失败瞬间的各寄存器值。

修复在 `bt.c` 使用 `JL_PORTA->DIR` 校验 PA14 处于输出模式，使用 `JL_PORTA->OUT` 校验锁存值。状态报告也采用该输出值。SDK 输出调用失败、方向错误或锁存值不符均继续返回失败，并尝试恢复原设置。报告表示控制器设定的输出，实际引脚电压和 FM8625H 射频通路需要另行测量。

## 修复版验证

```powershell
python sdk/apps/USBPods/tools/test_bt.py --ldac
python sdk/apps/USBPods/tools/test_protocol.py
& sdk/tools/utils/make.exe -C sdk UAC=1 LHDC=1 LDAC=1 DDR=0 -j4
```

四种编码组合的主机测试与协议测试通过，覆盖输入保持低电平而输出锁存为高、输出调用失败、方向错误及锁存值不匹配。Windows 目标 `ac792n_USBPods` 使用 UAC1、LDAC 和 LHDC、双硬件 FFT、DDR=0 及工作区 Release 配置，链接通过。日志为 `tmp/rf-switch/bt-output-latch.log`、`tmp/rf-switch/protocol-output-latch.log` 和 `tmp/rf-switch/build-output-latch.log`。

修复版尚未刷写。待确认选择内置后命令返回 0、报告值为 2、保存修订号同步，以及 PA14 实际高电平和射频通路切换。
