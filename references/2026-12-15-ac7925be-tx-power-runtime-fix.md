# USBPods AC7925BE 发射功率运行时刷新修复

## 关联记录与板测反馈

本报告跟进[网页发射功率实现](2026-12-15-ac7925be-tx-power.md)和[最低功率板端回读](2026-12-15-ac7925be-tx-power-readback.md)。

2026-12-15，用户确认先前版本运行时修改功率未生效，断电重启后才生效。此前板端 HID 回读仅确认设置和保存修订号，未验证射频输出。本轮以用户反馈作为故障现象，未重新执行射频测量。

适用硬件为 AC7925BE / WL83。受影响实现为主仓库 `fa75e0e`，网页使用命令 58。设置记录为 v7，USB 协议为 3。

## 原因

此前代码调用 `bredr_set_fix_pwr()` 更新全局固定功率，再依赖它内部的 `bredr_link_reset_power()` 刷新连接。

对实际 SDK 库提取 LLVM IR 后发现，`bredr_link.c.o` 的 `bredr_link_reset_power()` 函数体直接返回。因此原路径可以保存固定档位，却未主动刷新已建立 ACL 的发送参数。

控制器新建 EDR 连接时，`edr_link_create()` 会调用 `bredr_pwr_set()`，后者读取全局固定功率。这与用户观察到的重启后生效相符。

库内还提供 `lmp_set_fix_power(u8 *addr, u8 level)`。它通过 `lmp_conn_for_address()` 按原生地址查找连接，再以绝对功率模式调用 `bredr_pwr_set(link, 0, level)`。`bredr_pwr_set()` 除了更新连接状态，还写入控制帧的 volatile 发送参数。

本轮检查的 `sdk/cpu/wl83/liba/btctrler.a` SHA-256 为 `db5a35e85a22dc0cc0c3217ca7a5a3742a0a5a65cc9adb0b50ca16f01f8debb9`。

## 修复

应用内增加 `apply_tx_power()`，先调用公开接口更新全局固定限制，再对已建立、未拆除的耳机连接调用库内按地址接口。接口声明仅位于 USBPods 应用。

固定档位直接使用 0–10。切回自动时全局限制恢复为 255，当前连接先使用 10 档，与 SDK 新建连接的起始值一致。255 仅作为全局自动哨兵，不传入绝对档位接口。

同值设置在已连接时也刷新链路，使用户能够重新应用当前档位。离线设置保存全局参数，拆除连接期间避免触碰旧连接。正在发起连接且尚未进入拆除状态时命令返回 `USBPODS_BUSY`，防止连接已经分配但应用尚未收到成功事件时遗漏刷新。

清除应用设置也使用该路径恢复自动功率。网页协议、设置布局和配对记录结构沿用先前实现。

## 验证

```powershell
python sdk/apps/USBPods/tools/test_bt.py --ldac
python sdk/apps/USBPods/tools/test_sdk_abi.py
& sdk/tools/utils/make.exe -C sdk UAC=1 LHDC=1 LDAC=1 DDR=0 -j4
```

主机状态机测试覆盖四种 LDAC/LHDC 开关组合，通过播放中 0 档、中间档、恢复自动、非法参数及拆除期间设置验证。测试将全局固定设置和当前连接功率独立建模，单独调用 `bredr_set_fix_pwr()` 无法满足新断言。ABI 检查验证按地址函数的参数及其绝对档位调用。

日志为 `tmp/tx-power/bt-dynamic.log` 和 `tmp/tx-power/build-dynamic.log`。库提取文件位于 `tmp/tx-power/`，包含 `bredr_link.ll`、`lmp.ll` 和 `edr_link.ll`。

Windows 目标为 `ac792n_USBPods`，构建模式为 UAC1、LHDC=1、LDAC=1、两种硬件 FFT 开启、DDR=0，沿用工作区 Release 设置。共享输出为 `sdk/cpu/wl83/tools/sdk.elf` 和 `sdk.map`。

本轮未烧录。修复后的运行时射频生效、功率变化范围与播放稳定性仍待板测。状态报告继续表示目标设置，无法单凭回读确认射频输出。
