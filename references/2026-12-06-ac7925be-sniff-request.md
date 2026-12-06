# USBPods 静默时反复收到 LMP_SNIFF_REQ

日期：2026-12-06

## 结论

用户提供的日志每约 5.03 秒出现一次 `LMP_SNIFF_REQ`，随后约 4 ms 出现 `sniff_disable lp:0x1`。结合当前 USBPods 启动代码和 WL83 控制器静态库的 LLVM IR，最符合证据的解释是耳机在 ACL 链路空闲时发起 Sniff 请求，控制器收到请求后检查本地链路策略，发现 Sniff 未获允许并拒绝。耳机随后重试，因此日志重复。

`LMP_SNIFF_REQ` 是控制器对收到的 LMP Sniff 请求所打的日志。它本身不能证明 USBPods 固件主动每 5 秒发出请求。日志时间差表示重试周期约 5 秒，成因在本次源码中没有追到耳机端实现，故重试定时策略属于基于观察的推断。

## 源码证据

- `sdk/apps/USBPods/bt.c` 的 `usbpods_bt_init()` 在 `btstack_init()` 前调用 `lmp_set_sniff_disable()`。
- 同文件的 `source_role_enable()` 调用 `lmp_set_sniff_establish_by_remote(1)`。控制器 IR 显示该接口只写 `sniff_establish_by_remote` 标志，不会打开链路策略中的 Sniff 位。这是允许远端发起 Sniff 的另一项控制。
- `sdk/cpu/wl83/liba/btctrler.a` 中 `lmp_set_sniff_disable()` 对 `hci_param` 的默认策略值清除掩码 `0x4`。配套的 `lmp_set_sniff_enable()` 才会设置该位。
- 同一静态库的 `lmp_rx_sniff_standby()` 检查该 ACL 的 `link_policy` 是否包含 `0x4`。未设置时返回拒绝条件，并打印 `sniff_disable lp:0x%x`。`lmp_normal_command_process()` 收到 Sniff 命令后会先打印 `LMP_SNIFF_REQ`，随后执行此策略检查。
- `lp:0x1` 是日志函数输出的该连接 `link_policy` 数值。结合当前检查逻辑，它表明策略中没有 `0x4` Sniff 位。单凭此值不应把它误读为 Sniff 已开启。
- 此 USBPods 目标关闭 TWS，应用 Makefile 链接控制器静态库，没有链接通用示例中的 `sniff.c` 定时进入流程。因而示例里的 5 秒 sniff 检查定时器不解释这组日志。

## 静默时出现的原因

没有可发送的 A2DP 媒体数据时，ACL 链路变得空闲，耳机可能尝试进入 Sniff 低功耗模式。USBPods 明确关闭了控制器默认 Sniff 策略，所以控制器拒绝该请求。音频静默是触发时机，重复日志反映对端周期性重试，不代表应用层在重复发送媒体或主动建立 Sniff。

本次只做了源码和静态库审计，没有修改固件，也没有获得用户这段日志对应的板端运行日志上下文。静默期间耳机是否仍维持 A2DP 媒体通道、具体耳机型号和固件构建模式均未从所给日志确认。

## 复核记录

硬件目标为 AC7925BE USBPods，构建使用当前仓库 WL83 SDK，控制器库文件为 `sdk/cpu/wl83/liba/btctrler.a`，SHA-256 为 `DB5A35E85A22DC0CC0C3217CA7A5A3742A0A5A65CC9ADB0B50CA16F01F8DEBB9`。当前静态库 IR 通过杰理工具链的 `llvm-ar.exe` 与 `opt.exe` 从 `lmp.c.o` 提取，临时文件保存在 `tmp/usbpods-sniff-audit/`。

可重复源码审计步骤如下，在仓库根目录执行：

```powershell
New-Item -ItemType Directory -Force tmp/usbpods-sniff-audit
Push-Location tmp/usbpods-sniff-audit
& C:/JL/pi32/bin/llvm-ar.exe x ../../sdk/cpu/wl83/liba/btctrler.a lmp.c.o
& C:/JL/pi32/bin/opt.exe -S lmp.c.o -o lmp.c.ll
Pop-Location
rg -n 'sniff_disable lp|LMP_SNIFF_REQ|lmp_set_sniff_disable|lmp_set_sniff_enable|lmp_rx_sniff_standby|lmp_normal_command_process' tmp/usbpods-sniff-audit/lmp.c.ll
```

该静态分析确认了策略位检查及日志调用关系，不等于新固件构建验证或板端抓包验证。

## 处理方向

如果产品希望静默时耳机通过 Sniff 降低功耗，应在不破坏目标连接策略的前提下移除应用启动时的 Sniff 禁用，或在控制器初始化后启用对应策略位，并实际验证目标耳机与音频恢复行为。只需消除反复拒绝日志时，应先确认是否有意禁止低功耗，再决定是否接受耳机 Sniff 请求。`lmp_set_sniff_establish_by_remote(1)` 单独使用不足以达到该目的。
