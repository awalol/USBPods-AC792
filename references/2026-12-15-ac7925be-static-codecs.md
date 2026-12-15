# USBPods AC7925BE 无 DDR 静态编码器与 LDAC 板测

2026-12-15，跟进[无 DDR 初次链接](2026-12-15-ac7925be-ddr-off.md)。前一份报告的数据对应引入静态工作区前的构建。板测使用 AC7925BE、192 MHz、8 MiB Flash、MOONDROP EDGE 2 和 Windows USB HID `3654:7926`。固件由仓库基线 `b2d6045` 加本次改动构建，HID 版本为 `AC7925BE-S`。当时工作区的 `app_config.h` 启用 `CONFIG_RELEASE_ENABLE`，关闭 `CONFIG_MPU_DEBUG_ENABLE` 和 `CONFIG_DEBUG_ENABLE`，复现相同布局需要这组本地设置。

## 构建与布局

```powershell
& .\sdk\tools\utils\make.exe -C sdk flash_ac792n_USBPods DDR=0 UAC=1 LHDC=1 LDAC=1 LHDC_HW_FFT=1 LDAC_HW_FFT=1 -j8
& C:/JL/pi32/bin/llvm-nm.exe -S sdk/cpu/wl83/tools/sdk.elf | rg 'codec_storage|codec_stack|_MALLOC_SIZE|VIDEO_RAM_HEAP_SIZE|SDRAM_SIZE'
python -X utf8 sdk/apps/USBPods/tools/probe_hid.py --watch 2
```

通过 HID 命令 `7 0 0` 进入下载器。`isd_config.ini` 设定 `ENABLE_SDRAM=0`、`SDRAM_SIZE=0M`，入口 `0x08000120`。LHDC 和 LDAC 交替使用同一个编码任务。停止编码时先标记旧会话失效，等待正在执行的编码结束，再复用工作区。

| ELF 符号 | 地址 | 字节 |
|---|---|---:|
| `codec_stack`，任务控制块及栈 | `0x07f00f18` | 16640 |
| `codec_storage`，共享编码器工作区 | `0x07f05090` | 54504 |
| `pcm_ring`，音频环形缓冲 | `0x07f12580` | 32768 |

RAM0 主堆链接容量为 92284 字节，视频 SRAM 堆为 2432 字节。任务创建、蓝牙和重采样后的动态内存峰值仍待测量。

## 烧录与播放

本机日志位于 `tmp/ddr-off/static/`。`flash.log` 记录 `Download completed`。`before.jsonl` 和 `after.jsonl` 显示 HID 版本从 `AC7925BE-8` 变为 `AC7925BE-S`，配对槽保留，耳机自动重连。板端回报 UAC1、48 kHz、24 位、LDAC 990 kbps 和硬件 FFT。Windows 播放脚本提交 96 kHz 音频，设备报告的 USB 输入为 48 kHz。

- `ldac-play.log` 记录首轮 24 秒播放。期间一次 HID 查询出现 Windows 错误 31，重新查询时连接代次相同，发包计数继续增长。
- `ldac990-play.log` 和 `ldac990.jsonl` 记录 36 秒播放，发包计数从 7528 增至 14355，忙重试和溢出计数均为 0。
- `switch.jsonl` 记录首选 LHDC 后重连实际协商为 SBC。LHDC 实机编码与持续播放仍待验证。恢复 LDAC 后，`ldacback-play.log` 和 `ldacback.jsonl` 记录 20 秒播放，最终偏好和实际编码均为 3，设置版本与保存版本均为 4。

以上数据验证了板端协商和发包。耳机端听感、DDR 实际供电和功耗仍待独立测量。主机回归 `test_lhdc.py`、`test_ldac_audio.py`、`test_audio.py`、`test_uac_speaker_rx.py`、`test_uac_dma_capacity.py` 和 `test_vm_layout.py` 均通过，日志见同目录。主机模型覆盖各自的编码流程，共享任务和静态工作区的实机播放证据限于 LDAC。
