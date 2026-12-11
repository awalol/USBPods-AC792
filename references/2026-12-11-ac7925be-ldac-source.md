# AC7925BE LDAC Source 软件编码与 WL83 FFT 模式

日期：2026-12-11。目标是 `ac792n_USBPods`，硬件为 AC7925BE、8 MB DDR1／8 MB Flash、192 MHz Debug，耳机为 MOONDROP EDGE 2。设备固件标识更新为 `AC7925BE-7`；耳机内部固件版本未读取。串口实际为 CH340 `COM7`、115200，USB HID 为 `3654:7926`。原有 `bt.c` 天线切换修改保留，本轮开始时的差异存于 `tmp/ldac-migration/preexisting-bt.patch`。

## 实现与来源

- 软件编码使用 AOSP `platform/external/libldac`，固定提交 `eeee1a3f5f8df1282e3a6d297085885fd886737b`。源码和原始 `LICENSE`、`NOTICE` 保存在 `sdk/apps/USBPods/third_party/ldac/`；仅编译 `src/ldaclib.c`、`src/ldacBT.c`，其他 Sony `.c` 是内部包含文件。
- 支持 44.1／48／96 kHz、16／24 位立体声输入，HQ／SQ／MQ 对应 48／96 kHz 的 990／660／330 kbps 和 44.1 kHz 的 909／606／303 kbps。LDAC 协议只协商采样率和声道；这里的位深是应用本地 PCM 输入格式，不能称为耳机通过 LDAC 协商的位深。
- AVDTP Sony vendor ID 为 `0x0000012d`、codec ID 为 `0x00aa`，当前只发布立体声 Source。协议常量对照 AOSP Bluetooth 提交 `745ee92b87ed62b5a8a1bac47d5df8cad623bf59`，证据在 `tmp/ldac-port/aosp-a2dp-vendor-ldac-constants.h`。WL83 私有 codec ID 是 **11**，不是网页 wire ID **3**。
- 通过应用专用生成器扩展 `btstack.a`，保留原生 OPEN／START／STOP、背压和 RTP。原 archive SHA-256 为 `25a9e36f12d9bf624649d12a74e59104e3eddf943692a950fc943c33b3343e44`；生成器继续校验摘要和精确 IR 锚点。没有改原始 archive 或 `upstream/`，其他 SDK 应用没有链接这些应用专用 hooks。
- `usbpods_ldac` 独立任务编码；USB IRQ 仅复制 PCM，`btstack` 负责发送。每次编码输入 128 samples/channel；96 kHz 的完整 LDAC 帧含 256 样本。应用添加一字节、低四位 frame count 的媒体头，SDK 添加 12 字节 RTP。
- Sony BT 包装器要求内部 MTU 至少 679。应用适配器使用有界 FIFO，在完整 LDAC 帧边界重组以适配较小的实际 MTU，不切开单帧。HQ／SQ／MQ 的最低 raw payload 容量分别为 330／220／110 字节；主机验证较小 MTU 重组前后的完整帧流逐字节一致。

## 杰理静态库与优化模式

用户指定 `sdk/cpu/wl83/liba/media/lib_ldac_dec.a`，SHA-256 为 `3b184de34ed1f91e53872a791e2b8e0a8447aec8e69ad1c766ea2d1fb7da546d`。成员和导出符号证据在 `tmp/ldac-port/decoder-symbols-current.txt`，变换 IR 为 `tmp/ldac-port/ldac_mdct.ll`。该库提供 `get_ldac_ops`、`ldac_decoder_open`、`ldac_dec_frame`、`fldac_imdct`、`fast_ifft` 等解码入口；没有从此符号清单找到编码入口。

优化模式参考该库 `fast_ifft` 与 WL83 共享 FFT 驱动的调用关系，对 Sony 编码 MDCT 做窗口折叠、前旋转、2N 点复数前向 FFT 和后旋转。输入缩放避免 signed 29-bit 输出回绕，输出补偿 Sony 的归一化。**没有把解码库作为编码器调用或链接**。

每个优化编码器创建时检查真实 FFT 的方向、顺序、缩放，再将 DC、脉冲和确定性 PCM 的 MDCT 与 Sony 软件实现对照。失败或内存不足时回退软件。网页同时显示请求模式和实际后端。优化与软件可能产生不同量化决策，不声明编码字节完全一致。

创建、自检和主机数学测试使用显式独立工作区；只有单一编码任务在同步编码期间设置 MDCT hook 的当前工作区，避免 btstack 重建与旧编码调用竞争。没有用覆盖整个编码过程的关中断锁。实现和并发边界见 `tmp/ldac-port/fft-workspace-owner-audit.md`。

## 设置和控制

设置升级为 v4，占用 v2／v3 的两个保留字节，CRC 仍在 offset 92，总大小仍为 96 字节。v1／v2／v3 迁移保留两个设备槽及原 LHDC 参数。默认软件模式、HQ；软件后端专用构建读取旧优化模式设置时会转为软件。

命令 `52` 的值为 `0` 软件、`1` WL83 FFT；命令 `53` 的值为 `0` HQ、`1` SQ、`2` MQ。通过原有有界命令队列在 btstack 执行。改变当前 LDAC 会话设置时，先停止旧编码和 PCM 消费，再断开、重连同一耳机；重复相同值或 USB 命令重放不重复重连。SBC／离线时只保存设置。

原 40 字节 status report 的保留 offset 19／20／21／22 分别用于请求模式、码率档位、后端支持位图、实际后端（0 inactive、1 软件、2 WL83）。旧固件这些字节为零，网页不显示新模式控件；64 字节扩展 report 布局保留。

## 板端首次问题与修复

首次软件编码实际 PCM 时发生 CPU1 `div0_err`，日志 `tmp/ldac-migration/board-uart.log` 的 `00:02:21.864`，现场 ELF／map 为 `crash-software.elf`／`crash-software.map`，反汇编为 `crash-disasm.txt`，均在同目录。

虽然最近返回轨迹包含 `sqrtf`，实际 `reti=0x1803aa16` 位于后续频谱重心计算。原目标汇编在检查 `s2 < 1e-6` 之前无条件执行 `s1/s2`；静音输入两个和均为零，因此提前算 `0/0`。修改仅在 LDAC `sigana_ldac.c`：先选择 `1.0f` 或 `s2` 作为安全除数，经 volatile 存取再除，保持原有低能量零结果。没有覆盖 SDK 数学库。原始和修复汇编／IR、调查边界见 `tmp/ldac-port/centroid-divzero-audit.md`。

修复后第一次模式切换验证能持续发送，WL83 自检通过，但 HCI 断开等待期间旧编码队列暂停发送、PCM 环形缓冲仍接收，出现 1,693,380 bytes overflow。证据是 `tmp/ldac-migration/silent-fixed-switch.jsonl` 和 `board-final-uart.log`。随后把旧编码停止提前到模式／码率重连请求之前；此阶段计数不能作为最终版本的稳定性结论。

## 构建与主机验证

构建均使用 Windows `sdk/tools/utils/make.exe -C sdk`、pi32v2 r3／mfprev1／O2／LTO，目标 `ac792n_USBPods`。共享输出 `sdk/cpu/wl83/tools/sdk.elf` 和 `sdk.map` 的最终模式为 `UAC=2 LHDC=1 LDAC=1 LDAC_HW_FFT=1`。

| 构建参数 | 日志 |
| --- | --- |
| `UAC=1 LHDC=1 LDAC=1 LDAC_HW_FFT=1` | `tmp/ldac-migration/build-uac1-final.log` |
| `UAC=2 LHDC=1 LDAC=1 LDAC_HW_FFT=1` | `tmp/ldac-migration/build-uac2-final.log` |
| `UAC=1 LHDC=0 LDAC=1 LDAC_HW_FFT=0` | `tmp/ldac-migration/build-ldac-software.log` |
| `UAC=1 LHDC=0 LDAC=0` | `tmp/ldac-migration/build-sbc-only.log` |

主机测试执行实际应用／Sony C 源，SDK、FFT、SRC、无线收发使用模型；不能称为板端验证。复现命令：

```powershell
python sdk/apps/USBPods/tools/test_ldac_encoder.py
python sdk/apps/USBPods/tools/test_ldac_source.py
python sdk/apps/USBPods/tools/test_ldac_settings.py
python sdk/apps/USBPods/tools/test_ldac_audio.py
python sdk/apps/USBPods/tools/test_ldac_audio.py --mock-wl83-fft
python sdk/apps/USBPods/tools/test_bt.py --ldac
python sdk/apps/USBPods/tools/test_protocol.py
node sdk/apps/USBPods/tools/test_web.mjs
pnpm --dir sdk/apps/USBPods/web build
```

编码器测试覆盖 72 个 rate／bits／quality／backend／MTU 组合、12 个静音组合、最小 subnormal／阈值重心计算、MDCT 数学对照、坏 FFT 回退、单编码任务 600 次调用与 80 次同时重建。音频测试覆盖实际 worker 的帧头／时间戳／原包重试／STOP-START／USB epoch／SRC 模型。蓝牙测试覆盖四种 LHDC／LDAC 构建组合与模式、品质重连；协议测试覆盖 v1／v2／v3 迁移、CRC、队列、重放及新增 status 字节。独立 settings 测试覆盖 `HW_FFT=0/1` 读取先前优化模式的 v4 VM 记录，验证保留设备槽、LHDC／品质参数与 CRC。

SBC／LHDC、USB descriptors、SDK ABI、VM、LED 主机回归也通过，日志为 `tmp/ldac-migration/test_*.py.log`，蓝牙四模式日志为 `bt-four-modes.log`；网页构建日志为 `web-build-final.log`。修改前 `bt.c` 已使用 `TCFG_RF_SWITCH_INTERNAL`，本轮测试补齐该板级宏 stub。

## 最终板端复测与结束状态

最终刷写日志为 `tmp/ldac-migration/flash-final.log`，包含 `Device online`、`Download completed`；重启后的 HID 读回 `AC7925BE-7`，见 `release-hid.jsonl`。最终 ELF SHA-256 为 `f77bf62c4e71a9156418eea6a75173e476dfa72f79a3c6ffc5b93055ab184f95`，模式为 `UAC=2 LHDC=1 LDAC=1 LDAC_HW_FFT=1`。表中 UAC1／UAC2 的 final 日志对应最终代码，软件专用和 SBC 专用日志是迁入阶段的构建记录。

第一次最终复测窗口中，耳机没有响应重连，`release-silent-switch.jsonl` 的媒体包计数为零，不能作为发送成功证据。随后耳机重新上线，再运行 `python tmp/ldac-migration/exercise_silent.py`，最终有效记录为 **`complete-silent-switch.jsonl`**，UART 为 **`board-complete-uart.log`**。这份 60.047 秒的记录覆盖软件 HQ → WL83 HQ → WL83 SQ，实际 USB／蓝牙输入为 48 kHz／24 位，raw payload MTU 为 664。所有有效 HID 采样的 `overflow=0`、`busy=0`；两个设置命令均执行成功并自动重连同一耳机。

| 有效发送会话 | HID 实际后端 | 有效采样 elapsed | 媒体包计数 |
| --- | --- | --- | --- |
| 软件，HQ 990 kbps | 1 | 0.000–19.016 s，20 个采样 | 0 → 3,564 |
| WL83，HQ 990 kbps | 2 | 27.016–39.032 s，13 个采样 | 3,827 → 6,078 |
| WL83，SQ 660 kbps | 2 | 47.032–59.047 s，13 个采样 | 6,312 → 7,813 |

切换中间约 7 秒的无流窗口是断开和重连，不能计作连续播放。此次提前停止旧 PCM 编码后，切换也没有使 overflow 增长。WL83 自检实际通过；SQ 活跃会话 UART 最大编码耗时为 715 μs／128 样本，预算为 2,666 μs，`late=0`。本次输入是静音，不能据此推断满幅音乐的性能或优化加速比例；媒体包计数是 SDK 提交计数，不是耳机收包或解码结果。

结束时通过实际 HID 命令 `2` 断开，恢复 `52=0`、`53=0`、`49=0`（软件、HQ、原自动偏好）。`python tmp/ldac-migration/final_watch.py` 验证命令回执后读取 30 个采样，跨度 29.078 秒；`connected`／`connecting`／`disconnecting`／`streaming` 均为 false，实际 codec 为 0、channel mask 为 0，设置 revision=saved revision=9。记录是 `tmp/ldac-migration/final-verified-idle.jsonl`，原设备槽和 500 kbps LHDC 设置保留。

HID 读取偶发 `WinError 31`：原不重试 probe 的结束监测因此中断，最终脚本对单份报告重试了 3 次后得到上述 30 个有效采样。该现象未定位原因，不能声称整个验证过程没有 USB 控制传输错误。断开和设置恢复以命令回执、读回状态和 VM 保存结果为依据。

未验证项目：耳机声学输出、完整 44.1／96 kHz 板端矩阵、满幅音乐时的耗时／丢包／温升、端到端延迟，以及偶发 HID GET 失败的原因。耳机自动关机依赖耳机自身策略；设备不提供远端电源状态接口，因此蓝牙断开不等同于确认耳机已经关机。最终测试只输入静音，不替用户确认听感、耳机解码输出或音质。
