# USBPods AC7925BE 已连接链路功率更新

## 板测反馈与影响

2026-12-15，用户反馈网页修改功率后需要断电重启才生效。这是[发射功率实现报告](2026-12-15-ac7925be-tx-power.md)与[最低档回读报告](2026-12-15-ac7925be-tx-power-readback.md)的跟进。此前回读确认的是应用设置和保存状态，未确认射频硬件实时应用。

适用软件为当前 USBPods AC7925BE / WL83 应用和随仓库提供的控制器库，库文件为 `sdk/cpu/wl83/liba/btctrler.a`，SHA-256 为 `db5a35e85a22dc0cc0c3217ca7a5a3742a0a5a65cc9adb0b50ca16f01f8debb9`。用户反馈未提供耳机型号、测量方法和运行镜像的提交号。

## 库检查

使用 `llvm-ar.exe` 提取对象后，通过杰理 `opt.exe -S` 检查 LLVM IR，临时文件保存在 `tmp/tx-power/`。

- `RF.c.o` 的 `bredr_set_fix_pwr()` 写入全局固定档位，随后调用 `bredr_link_reset_power()`。
- `bredr_link.c.o` 的 `bredr_link_reset_power()` 仅有 `ret void`，无法刷新现有连接。
- `lmp.c.o` 的 `lmp_set_fix_power(u8 *addr, u8 level)` 按原生地址查找 LMP 连接，调用 `bredr_pwr_set(link, 0, level)`。
- `edr_link.c.o` 的 `bredr_pwr_set()` 更新链路功率参数和控制帧寄存器。它在全局固定档为 255 时允许正常功率调整，否则使用全局固定档覆盖结果。
- `edr_link_create()` 使用最高档作为新连接的起始值，随后由上述全局参数决定是否覆盖。

以上解释了全局参数保存成功、重建控制器链路后生效与已连接时未立即生效的差异。

## 修复与自动模式

固件增加 `apply_tx_power()`，先调用 `bredr_set_fix_pwr()` 设置全局策略，再对存在且未进入断开的耳机连接调用 `lmp_set_fix_power()`。切回自动时，全局策略设为 255，当前连接以最高档 10 刷新，后续允许正常 LMP 功率控制。断开期间仅更新全局策略，下一次连接使用最新值。正在发起连接时返回忙，避免更新已分配但尚未向应用报告的链路。

网页自动模式通过命令 58、value 255 释放固定功率限制。应用未额外调用 `set_bt_enhanced_power_control(1)`。`device_manager.c.o` 中该接口修改本地功能字节 7 的 bit 2，库初始功能字节为 `0x87`，该位初始已置位。实际协商的功能和耳机是否发送功率控制请求仍需板端日志确认。

## 验证

以下命令通过。

```powershell
python sdk/apps/USBPods/tools/test_bt.py --ldac
python sdk/apps/USBPods/tools/test_sdk_abi.py
& sdk/tools/utils/make.exe -C sdk UAC=1 LHDC=1 LDAC=1 DDR=0 -j4
```

Bluetooth 主机测试覆盖四种 LDAC/LHDC 组合，新增现有连接 0 → 7 → 自动的调用验证、非法档位拒绝、连接建立期间忙返回和断开期间只更新全局策略。ABI 测试验证内部接口的函数签名、地址查找和绝对功率调用。

构建目标为 `ac792n_USBPods`，UAC1、LDAC=1、LHDC=1、两个硬件 FFT 后端开启、DDR=0，沿用工作区 Release 配置。日志为 `tmp/tx-power/bt-dynamic.log` 与 `tmp/tx-power/build-dynamic.log`。共享输出为 `sdk/cpu/wl83/tools/sdk.elf` 和 `sdk/cpu/wl83/tools/sdk.map`。

本轮修复尚未烧录和完成射频板测，运行时实际功率变化、耳机功率请求和各档位 dBm 均未验证。
