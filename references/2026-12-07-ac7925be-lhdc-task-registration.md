# AC7925BE 的 LHDC 任务注册

继 [LHDC 编码任务与硬件 FFT 接入](2026-12-07-ac7925be-lhdc-task-hw-fft.md)之后，将 `usbpods_lhdc` 的优先级 `17`、栈大小 `2048` words（8 KiB）和队列大小 `0` 集中在 `task_info_table`。`usbpods_audio_init()` 创建唤醒信号量后调用 `task_create()`，由 SDK 按名称加载任务配置。任务表项随 `LHDC=1` 启用。[任务表](../sdk/apps/USBPods/app_main.c) · [初始化入口](../sdk/apps/USBPods/audio/audio.c)

目标为 `ac792n_USBPods`，工作区配置为 320 MHz、`CONFIG_DEBUG_ENABLE` 开启、`CONFIG_RELEASE_ENABLE` 关闭。使用 `sdk/tools/utils/make.exe -C sdk -j8` 分别构建 `UAC=1 LHDC=1`、`UAC=2 LHDC=1`、`UAC=1 LHDC=0`，均完成链接。使用 `C:/JL/pi32/bin/opt.exe -S` 核对 `app_main.c.o` 的任务表与 `audio.c.o` 的创建调用，确认两个 LHDC 构建均包含注册与启动，SBC-only 构建省略该任务。构建日志和 IR 保存在 `tmp/lhdc-task-table/`。

主机端通过 `test_lhdc.py --mock-wl83-fft` 与参考解码器验证了初始化和编解码路径。本轮验证范围为构建、编译对象和主机测试。
