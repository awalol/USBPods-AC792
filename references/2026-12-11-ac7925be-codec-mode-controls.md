# AC7925BE LDAC 码率参数与 LHDC 手动 FFT 模式

2026-12-11。这是 [LDAC Source 迁入](2026-12-11-ac7925be-ldac-source.md) 之后的界面和模式控制跟进。目标 `ac792n_USBPods`，AC7925BE／192 MHz／8 MB DDR1 与 Flash；固件版本 `AC7925BE-8`，最终构建 `UAC=2 LHDC=1 LDAC=1 LHDC_HW_FFT=1 LDAC_HW_FFT=1`。耳机槽为 MOONDROP EDGE 2，本轮耳机未连接，耳机固件版本未知。

## 界面行为

LDAC 原先将两种采样率的码率用斜杠并列，选项的采样率含义不直观。现在按钮按当前 LDAC 输出采样率显示具体 kbps；未协商 LDAC 时使用 USB 输入采样率，无输入时显示 48 kHz 档位，并明确标注这个采样率。下面的表格同时保留其他采样率的参数：

| 档位 | 44.1 kHz | 48／96 kHz |
| --- | --- | --- |
| HQ（默认） | 909 kbps | 990 kbps |
| SQ | 606 kbps | 660 kbps |
| MQ | 303 kbps | 330 kbps |

LHDC V5 同步提供“软件编码／硬件 FFT 优化”选择，默认硬件 FFT，保持此前初始化时自动使用硬件的行为。LDAC 默认仍为软件。两者都显示请求模式和实际后端；硬件校验失败使用软件。软件／硬件模式指 FFT 后端，编码器仍包含软件处理，不声明全硬件 codec 编码。

新版页面在旧固件未发布 LHDC 模式能力时不显示新切换控件，避免发送不存在的命令；LDAC 的参数说明仍可与 AC7925BE-7 的已有 LDAC 控制使用。

## 固件控制与设置兼容

新增命令 `54`（`USBPODS_CMD_LHDC_MODE`），值 `0` 为软件，`1` 为硬件 FFT。命令通过原有 btstack 队列执行。当前 LHDC 会话模式改变时，先停止旧 PCM 编码和队列，再断开并重连同一耳机；重复相同值、离线或其他 codec 会话只保存设置。等待断开期间的后续模式更新被下一次 START 读取。

第三方 LHDC API 新增 `lhdcv5_enc_set_hw_fft_enabled()`，在 init／re-init 前选择后端。软件模式跳过硬件 FFT 自检与实际调用；硬件模式保留原自检和失败回退。每个编码器自己的频域工作区记录选择，USB 格式 epoch 重置后重新应用该会话模式，避免返回默认硬件。`usbpods_lhdc_active_mode()` 向网页报告实际后端，0 inactive、1 软件、2 硬件。

设置 v5 将原 v4 mode byte（offset 90）改为 `encoder_modes`：bit 0 是 LDAC 硬件请求，bit 1 是 LHDC 硬件请求。记录仍为 96 字节，CRC 仍在 offset 92，LDAC quality 仍在 offset 91。v4 的原 LDAC 位保留，新增 LHDC 位按已编译硬件能力默认；v1／v2／v3 迁移沿用此前规则。切换一个协议的模式不覆盖另一个协议。软件专用构建载入先前的硬件模式设置时转为软件，不清除设备槽或其他 codec 参数。

40 字节 status 的 offset 23／26／27 分别添加 LHDC 实际后端／请求模式／后端支持位图。原 LDAC offset 19–22、核心温度 offset 24–25、码率 offset 28–29 保留，HID／WebUSB 报告长度不变。

新增 `LHDC_HW_FFT=0/1` 构建选项，默认 1；`LDAC_HW_FFT=0/1` 沿用。构建 stamp 包含两个 FFT 选项，切换时重编译相关对象。

## 验证

主机测试使用实际应用／编码器源，FFT、SDK 蓝牙和调度用主机模型。通过：

```powershell
python sdk/apps/USBPods/tools/test_lhdc.py
python sdk/apps/USBPods/tools/test_lhdc.py --mock-wl83-fft
python sdk/apps/USBPods/tools/test_bt.py --ldac
python sdk/apps/USBPods/tools/test_ldac_audio.py --mock-wl83-fft
python sdk/apps/USBPods/tools/test_ldac_settings.py
python sdk/apps/USBPods/tools/test_protocol.py
python sdk/apps/USBPods/tools/test_audio.py
python sdk/apps/USBPods/tools/test_sdk_abi.py
python sdk/apps/USBPods/tools/test_vm_layout.py
node sdk/apps/USBPods/tools/test_web.mjs
pnpm --dir sdk/apps/USBPods/web test
pnpm --dir sdk/apps/USBPods/web build
```

LHDC 主机测试验证强制软件时 init／编码不调用硬件、强制硬件启用实际模型路径、错误方向自检失败时仍正常软件编码并报告软件；原 worker 生命周期、采样率、位深和最高 1 Mbps 用例继续通过。BT 测试覆盖模式重连、同值去重、HCI 顺序、真实 peer 保留及两协议独立设置。设置测试覆盖 v4→v5 和两个 FFT 软件专用构建。网页 4 个测试文件共 17 项通过，新增 LDAC 三采样率码率映射及 LHDC 状态偏移／旧报告兼容检查。

Windows pi32v2／r3／mfprev1／O2／LTO 构建通过：

| 模式 | 日志 |
| --- | --- |
| UAC1，两个 codec，两个 FFT 软件专用 | `tmp/codec-mode-controls/build-software.log` |
| UAC1，两个 codec，两个硬件 FFT 后端 | `tmp/codec-mode-controls/build-uac1.log` |
| UAC2，两个 codec，两个硬件 FFT 后端 | `tmp/codec-mode-controls/build-uac2.log` |

其他验证日志位于同目录：`protocol.log`、`settings.log`、`lhdc-fft.log`、`lhdc-software.log`、`bt.log`、`ldac-audio.log`、`audio.log`、`abi.log`、`vm.log`、`web-fixtures.log`、`web-tests.log`、`web-build.log`。

## 板端验证与边界

通过 HID 进入升级器，再执行 `make flash_ac792n_USBPods UAC=2 LHDC=1 LDAC=1 LHDC_HW_FFT=1 LDAC_HW_FFT=1 -j8`。`tmp/codec-mode-controls/flash.log` 含 `Device online`、`Download completed`；HID 读回 `AC7925BE-8`，见 `updated-hid.jsonl`。最终 ELF SHA-256：`19c320366f6aa55fe409d9e62ae88179fce9754cfc5227a1a4ce9c457d1d9113`。

升级后保留原 EDGE 2 设备槽、自动 codec 偏好、LDAC 软件／HQ 和 LHDC 500 kbps；LHDC 请求模式为硬件，两个后端支持位图均为 3，实际后端均为 inactive。

`python tmp/codec-mode-controls/verify_board_modes.py` 对实际设备依次设置 LHDC 软件、LDAC 硬件、LHDC 硬件，并读回状态确认两者独立；随后恢复原模式、取消连接重试，等待设置保存。5 个结束采样确认蓝牙保持断开、实际后端 inactive、revision=saved revision，设备槽未变。完整回执和读回证据为 `board-modes.jsonl`。

这是板端**控制、保存与迁移**验证。耳机离线，没有测试本轮新 LHDC 模式在真实播放中的后端切换、音质、延迟或软件编码高码率负载；主机 FFT 模型不能替代这些结果。既有 LHDC 硬件播放记录和 LDAC 板端记录保留在历史报告中。
