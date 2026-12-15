# USBPods 杰理通用调音

2026-12-15。目标为 AC7925BE-S，WL83 SDK，`ac792n_USBPods`。基于主仓库 `f525327` 与网页子模块 `8111354`，沿用 [EDGE 2 调音](2026-12-15-ac7925be-edge2-tuning.md) 的曲线格式与编辑器。网页验证环境为 Node.js 26.13.0、Vitest 3.2.7、Vite 7.3.8 和 Chromium 158.0.8127.109。主机脚本使用 Python 3.12。

## 信号路径

在 USBPods 的重采样和音量处理后、SBC、LDAC 或 LHDC V5 编码前调用 `sdk/apps/USBPods/audio/equalizer.c`。各编码路径分别持有滤波器历史。关闭或所有增益为零时直通。采样率或设置变化时重新计算系数，跳过增益为零、频率达到或超过采样率一半的段。滤波器出错后走直通路径。

系数由 WL83 `media.a` 的 `design_pe`、`design_ls_Q`、`design_hs_Q` 计算，经 `eq_stable_check` 检查。软件滤波使用 `media/libIIRFilter.a`，每块最多 32 帧。16 位或 24 位 PCM 转为交错的 Q23 数据，在 32 位容器中处理后限幅并写回。SDK 接口见 `sdk/include_lib/media/cpu/wl83/asm/hw_eq.h` 和 `sdk/include_lib/media/effects/fix_iir_filter_api.h`。本地库检查记录在 `tmp/general-eq/` 的 `audio_sof_eq_fade.c.ll`、`eq_design.c.ll` 和 `fix_iir_filter.ll`。

## 网页与存储

`#eq` 的「调音」页修改 USBPods 的公共曲线。所有耳机共用，耳机内部 EQ 可叠加。默认关闭，十段初始频率为 31、62、125、250、500、1000、2000、4000、8000、16000 Hz，Q 为 1。每段可选峰值、低架或高架，频率范围 20 至 20000 Hz，Q 为 0.1 至 10，增益为 ±12 dB，前级为 −24 至 +12 dB。

「保存预设」写入当前站点的 `usbpods.equalizer.presets.v1`，同名可覆盖。EDGE 2 继续使用 `usbpods.edge2.presets.v1`。「加载预设」只填入草稿。「应用并启用 EQ」提交曲线与开关，顶部开关只控制设备已保存的曲线。VM 用户 ID 2 的 84 字节记录含标识和 CRC，校验失败时恢复默认调音。原有设置位于 ID 1。

报告 3 偏移 39 标记能力。报告 16 以第 0、7 段为起点暂存两包，通过命令、开关、段数、会话和 token 匹配。命令 57 提交。报告 17 共 76 字节，前四字节依次为版本 1、开关、段数 10、运行错误标记。曲线以两字节前级开始，每段七字节依次为频率、Q × 4096、类型 0 至 2 和增益，数值采用大端，增益与前级按有符号 dB × 60 编码。网页等待保存版本追平后回读比较。

## 验证

从仓库根目录执行以下命令。

```powershell
sdk/tools/utils/make.exe -C sdk DDR=0 UAC=1 LHDC=1 LDAC=1 -j8
python -X utf8 sdk/apps/USBPods/tools/test_equalizer.py
python -X utf8 sdk/apps/USBPods/tools/test_audio.py
python -X utf8 sdk/apps/USBPods/tools/test_ldac_audio.py --mock-wl83-fft
python -X utf8 sdk/apps/USBPods/tools/test_ldac_settings.py
python -X utf8 sdk/apps/USBPods/tools/test_lhdc.py
python -X utf8 sdk/apps/USBPods/tools/test_protocol.py
python -X utf8 sdk/apps/USBPods/tools/test_usb_descriptors.py
python -X utf8 sdk/apps/USBPods/tools/test_vm_layout.py
node sdk/apps/USBPods/tools/test_web.mjs
pnpm --dir sdk/apps/USBPods/web test
pnpm --dir sdk/apps/USBPods/web build
```

本地 Release 配置下的无 DDR 构建链接通过。初次链接视频 SRAM 超出 256 字节，将三个 PCM reader 放入 RAM0 后，链接符号显示 RAM0 堆 90428 字节，视频 SRAM 堆 1600 字节。日志见 `tmp/general-eq/build.log` 和 `tmp/general-eq/rebuild.log`。共享输出 `sdk/cpu/wl83/tools/sdk.elf` 的 SHA-256 为 `C82E559EB52D5E1BD329A93C472490CEF67800FC09460BF26BEFED832C16429C`。

主机脚本通过，覆盖定点样本转换和限幅、旁路、编码前调用、分包校验、保存重试与 CRC 恢复。主机使用替代函数检查 DSP 调用参数与缓冲区。网页 47 项测试及生产构建通过。离线演示在宽度 320、390 和 1366 像素下输入 −3.5 dB、保存、刷新、加载、启用、关闭并删除预设。浏览器脚本和结果见本地 `tmp/general-eq/check.cjs` 与 `tmp/general-eq/interaction.log`。

`tmp/general-eq/hid.log` 记录主机未检测到 `3654:7926` 的配置接口。未烧录，待板测实际频响、重启后曲线恢复、切换时的音频连续性，以及 96 kHz / 24 位下十段同时开启的实时负载和丢包情况。
