# AC7925BE 的 LHDC START 硬件 FFT 崩溃

用户提供的 AC7925BE 串口日志显示，MOONDROP EDGE 2 协商到 LHDC V5、48 kHz、24 位和 1000 kbps。耳机接受 AVDTP START 后，CPU0 报 `DBG_CPU0_RD` 和 `hmem access inv exception`，物理读地址为 `0x644b8`，设备随后复位。耳机固件版本未知。本文接续[编码任务和硬件 FFT 接入](2026-12-07-ac7925be-lhdc-task-hw-fft.md)与[任务注册](2026-12-07-ac7925be-lhdc-task-registration.md)。

## 原因

匹配地址的 `sdk.elf` 保存在 `tmp/lhdc-fft-start-crash/crashing-sdk.elf`。`llvm-symbolizer` 将栈上的 `0x18038a74` 和 `0x18038aa4` 解析到首次 FFT 自检 `lv5e_fft_check_hw()`，`0x1802803a` 解析到解码库的 `hw_Cfft_NP2_run()`。反汇编显示该函数通过 `0x2006449c` 读取 `COMPLEX_FFT_NP2_CONFIG`。48 kHz 使用 120 点 FFT，索引 7 的表项为 `0x200644b8`，低位偏移正好匹配报告的物理读地址。该表在 ELF 的 `.lhdcv5_dec.data` 段中，USBPods 打包脚本只提取 `.text`、`.data`、`.ram0_data`、`.dcache_ram_data` 和 `.video_ram_data` 来生成应用镜像。因此链接完成后，该表仍未被装入运行的固件。[打包脚本](../sdk/cpu/wl83/tools/download.c)

## 修复

移除 USBPods 对 `lib_lhdcv5_dec.a` 的链接依赖。编码器直接把核对过的复数正向 FFT 配置字传给 WL83 SDK 的 `hw_fft_run()`，由现有驱动完成 SRAM 缓冲和硬件串行化。配置字分别为 120 点 `0x20783300`、240 点 `0x20f03410`、480 点 `0x21e03520`。自检和软件回退仍由编码器处理。[硬件 FFT 适配](../sdk/apps/USBPods/third_party/lhdcv5/src/lhdcv5_fft.c)

## 验证

- `ac792n_USBPods` 在 192 MHz、`CONFIG_DEBUG_ENABLE` 开启、`CONFIG_RELEASE_ENABLE` 关闭的工作区配置下，通过 `UAC=1 LHDC=1`、`UAC=2 LHDC=1` 和 `UAC=1 LHDC=0` 构建。两种 LHDC ELF 保留 WL83 FFT 驱动，所有构建均无 `.lhdcv5_dec.*` 段及 `hw_Cfft_NP2_run` 符号。
- `test_lhdc.py --mock-wl83-fft` 配合参考解码器通过。模拟接口检查当前编码支持的 120 和 240 点原始配置字，并覆盖软件回退、发送重试及 96 kHz／24 位、1000 kbps 的编码与解码。主机测试使用模拟 FFT。
- 使用 `sdk/tools/utils/make.exe -C sdk flash_ac792n_USBPods UAC=1 LHDC=1 -j8` 刷入 AC7925BE 开发板。下载日志确认 `ERASE MODE : NONE` 和 `Download completed.`。板端保留配对的 MOONDROP EDGE 2，重新连接并协商 96 kHz／24 位、1000 kbps。`python sdk/apps/USBPods/tools/probe_hid.py --watch 21` 在约 20 秒内采到 21 次连续连接和收流状态，发送包计数从 7451 增至 11454，`busy` 和 `overflow` 计数增量均为 0。见 `flash-uac1-lhdc1.log`、`board-96k24-1000.log` 和 `board-96k24-1000-summary.json`。
- 本轮板测通过 HID 观察发送侧状态和计数。原日志的 48 kHz／24 位组合未单独重测，FFT 自检的最终选择与耳机端听感未采集。
- 构建日志、段表、符号解析和主机测试结果均位于 `tmp/lhdc-fft-start-crash/`。
