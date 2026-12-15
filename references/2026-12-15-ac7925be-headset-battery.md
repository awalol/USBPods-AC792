# AC7925BE 蓝牙耳机电量显示

2026-12-15，USBPods 主仓库基线 `8553e6d`，网页子模块基线 `a416539`。本文跟进[初版网页配置记录](2026-12-06-ac7925be-codecs-web-config.md)中的 HFP 支持范围。

## 电量来源

USBPods 在 `BT_STATUS_INIT_OK` 后调用 `bt_hfp_ag_buf_init(NULL, 0, 1)` 初始化 HFP AG，使用 `bt_set_disable_hfp_ag_flag(1)` 关闭 SDK 的通话功能。蓝牙任务按当前耳机地址读取 `hfp_ag_get_battery_level`。本次接入 SDK 的 `AT+IPHONEACCEV` 键 1，沿用 `upstream/src/btstack/btstack_hfp_battery.c` 的十档换算，原始值 0 至 9 对应 10% 至 100%。仅通过 `AT+BIEV` 上报的耳机、左右耳和充电盒独立电量尚未覆盖。

`sdk/cpu/wl83/liba/btstack.a` 的 SHA-256 为 `25a9e36f12d9bf624649d12a74e59104e3eddf943692a950fc943c33b3343e44`。用杰理 `llvm-ar.exe` 提取 `hfp_ag_profile.c.o`，再用 `opt.exe -S` 查看 `hfp_ag_conn_var_init` 和 `hfp_ag_data_packet_handler`。XAPL 握手可以提前置位支持标志，连接初始化时 SDK 只清除标志，旧电量可能留在复用的连接结构中。USBPods 构建脚本在该初始化函数中把电量字段置为 `0xff`。本地核对文件为 `tmp/battery-check/ag.ll` 和 `tmp/battery-check/ag-patched.ll`。

HID 和 WebUSB 共用 40 字节的报告 3。载荷偏移 8 表示电量百分比，`0xff` 表示未知。网页仅在耳机已连接时显示电量，0 至 100 以外的值显示为“电量未上报”。断开期间固件屏蔽读数。

## 验证

在 Windows 仓库根目录运行以下命令。

```powershell
& .\sdk\tools\utils\make.exe -C sdk UAC=1 LHDC=1 LDAC=1 DDR=0 -j4
python sdk/apps/USBPods/tools/test_sdk_abi.py
python sdk/apps/USBPods/tools/test_bt.py --ldac
python sdk/apps/USBPods/tools/test_protocol.py
node sdk/apps/USBPods/tools/test_web.mjs
pnpm --dir sdk/apps/USBPods/web test
pnpm --dir sdk/apps/USBPods/web build
```

`ac792n_USBPods` 在 AC7925BE 无 DDR、Release、UAC1、LDAC 和 LHDC V5 开启的配置下链接成功。`sdk.elf` 包含 HFP AG 服务记录和电量读取函数。主机蓝牙测试通过四种编码开关组合，覆盖无上报、最低档、满电、非法档位、HFP 通道关闭及主动断开。协议与网页测试通过，网页共 34 项。浏览器离线演示显示 80% 模拟电量，断开后隐藏。构建与蓝牙测试日志位于 `tmp/battery-check/build-uac1.log` 和 `tmp/battery-check/bt.log`。

尚待 AC7925BE 实机验证。烧录上述模式后，连接支持 IPHONEACCEV 的耳机，在网页概览核对 HFP AG 通道位 `0x80`、首次上报和后续电量变化。播放音乐并切换设备槽，确认新耳机上报前没有上一台的电量，检查音频连接和播放。记录耳机型号、固件版本和日志路径。
