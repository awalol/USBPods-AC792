# AC7925BE USBPods VM 地址覆盖与修复记录

记录日期：2026-12-06。应用路径为 `sdk/apps/USBPods`。本报告整理首次加入网页配置和应用设置后的 VM 地址问题，以及后续固定地址和重刷验证。

## 故障表现

首次新增设置代码后刷机，原有设备槽和设置未保留。此前下载器日志显示程序末尾和 VM 起点都在 `0x88000`。程序增大后，`VM_ADR=0` 的自动布局把 VM 起点移到 `0x8A000`，而旧 VM 所在 `0x88000/0x89000` 扇区已被新程序占用。

下载配置中的 `VM_OPT=1` 和下载器显示的 `ERASE MODE=NONE` 没有避免程序覆盖旧 VM 区域。旧设备槽无法从该设备读回，需要重新配对。

## 修复配置

USBPods 在应用下载配置和 loader 下载配置中固定使用以下区域：

```text
VM_ADR=0x700000
VM_LEN=0xFD000
VM_OPT=1
```

本板外置 Flash 容量为 8 MB。VM 区域终点为 `0x7FD000`，BTIF `0x7FD000–0x7FE000` 和 USER `0x7FE000–0x7FF000` 保留原位置。其他 SDK 应用继续使用原配置。

`sdk/apps/USBPods/tools/test_vm_layout.py` 检查预处理后的应用与 loader 两份 INI 配置，覆盖最终下载参数。

## 验证记录

固定 VM 地址后，在设备上保存 SBC 偏好，进入下载模式并重刷 UAC1 固件。设备重启后仍读到已保存偏好，VM revision 与 saved revision 均为 `0/0`。随后恢复 Auto 偏好，最终记录为 revision/saved revision `1/1`。

这证明该次设备重刷后偏好记录得以恢复。首次自动 VM 地址布局造成的数据丢失无法通过当前设备恢复。

## 证据位置

- 下载配置：`sdk/cpu/wl83/tools/isd_config_rule.c` 与 `sdk/cpu/wl83/tools/isd_config_rule_loader.c`
- 布局检查：`sdk/apps/USBPods/tools/test_vm_layout.py`
- 主机与板端记录：`references/2026-12-06-ac7925be-codecs-web-config.md` 中 VM 段落及对应 `tmp/usbpods-web-hid-fixed-vm-*.log` 日志

本次文档整理未重新刷写设备，也未重新运行 VM 布局测试。
