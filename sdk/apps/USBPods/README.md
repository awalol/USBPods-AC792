# USBPods — AC7925BE

这是 USBPods 在杰理 AC7925BE 上的首版原生 SDK 应用，目录为 `sdk/apps/USBPods`。
已实现 USB 音频输入到经典蓝牙 SBC 发射的应用路径，完成 UAC1/UAC2 编译和链接，
并在 Windows 上验证 UAC1 枚举、MOONDROP EDGE 2 的 A2DP Source 连接和 SBC 编码器启动。
连接修复与上板日志见 [修复报告](../../../references/2026-12-06-ac7925be-a2dp-source-fix.md)。

上游：[wasdwasd0105/USBPods-Pico2W](https://github.com/wasdwasd0105/USBPods-Pico2W)，
本次对照提交 `6286ab1618ec1143d828b1fc377d8e22c449e567`，参考源码保存在仓库的 `upstream/`。

## 硬件配置来源

复制自 `C:/Users/awalol/Code/DS5Dongle_AC7925B/sdk/apps/ds5dongle/board/wl83` 的当前文件，
包括 `board.c`、`board_config.h`、`chip_cfg.h` 和 `board_ac7925b_dongle.h`。
本次没有更改 DS5Dongle 工程。

| 项目 | 配置 |
| --- | --- |
| 芯片 | AC7925BE |
| DDR1 / 外置 Flash | 各 8 MB |
| 晶振 / 系统时钟 | 24 MHz / 192 MHz |
| 调试 UART0 | PB00 TX、PB01 RX，115200 |
| 按键 | PC09，低电平按下 |
| 状态灯 | 单颗 WS2812，DIN 为 PD14，由 LEDC1 驱动 |
| FM8625H 天线切换 | PA14，默认输出 0，与 DS5Dongle 初始化一致 |
| PC USB | HUSB，USB ID 1 |

USB 应用配置改为双声道 Speaker + Consumer HID，去掉 DualSense 四声道、麦克风和自定义 HID。
状态灯已改为 WS2812 数据输出，移除原 GPIO/PWM 点灯实现。其他电源、DDR、Flash、RF 校准配置沿用原板。

## 构建

Windows 使用 `C:/JL/pi32/bin` 的杰理工具链和 SDK 自带 Make，另需 Python 3。
在仓库根目录运行：

```powershell
# 默认 SDK 目标为 ac792n_USBPods；默认 UAC1。
& .\sdk\tools\utils\make.exe -C sdk -j4

# UAC2：切换时自动重编译相关对象，无需先 clean。
& .\sdk\tools\utils\make.exe -C sdk UAC=2 -j4

# 恢复 UAC1。
& .\sdk\tools\utils\make.exe -C sdk UAC=1 -j4
```

输出为 `sdk/cpu/wl83/tools/sdk.elf`，链接映射为同目录的 `sdk.map`。
这些输出路径与 SDK 其他应用共用；构建别的应用会覆盖它们。
`firmware` / 默认目标只编译和链接。下载由独立目标启动：

```powershell
& .\sdk\tools\utils\make.exe -C sdk flash_ac792n_USBPods UAC=1
```

也可以在 `board/wl83` 下直接运行 `make firmware UAC=1` 或 `make flash UAC=1`。
Linux 继承 SDK 的 `/opt/jieli/pi32v2/bin` 工具链路径，使用 `make -C sdk UAC=1`；
本次仅验证 Windows 构建。

## 当前音频路径

```text
USB Speaker，48 kHz / 16-bit / stereo
  → USB IRQ 复制到 16 KB PCM 环形缓冲
  → btstack 任务按 5 ms 节奏处理
  → 按协商参数重采样 / 单声道混合 / SBC 编码
  → SDK A2DP Source 包装 RTP 和发送
  → 蓝牙耳机
```

SBC 跟随耳机协商的采样率、blocks、subbands、channel mode、allocation 和 bitpool。
USB 固定为 48 kHz。SBC 为 44.1/32/16 kHz 时使用 16-tap Q15 多相滤波；
48 kHz 时直接通过。主机的左右音量和静音通过 PCM 增益实现。

USB 回调不编码、不写 Flash；蓝牙 API 和编码操作在 `btstack` 任务中执行。
应用设置使用 SDK `syscfg` 的用户 VM ID 1，带 magic、版本和 CRC，
由任务定时保存；Bluetooth link key 仍由原生协议栈管理。
设置格式独立于 Pico Flash 布局。

## 控制和状态

UART0 串口控制沿用上游的主要操作键：

| 键 | 操作 |
| --- | --- |
| Enter / `h` / `l` | 状态、两个设备槽、音频统计 |
| `p` | 在当前槽配对，搜索 Audio/Video 设备，连接首个匹配设备 |
| `c` / `d` | 连接当前槽 / 断开 |
| `1` / `2` | 选择设备槽并切换连接 |
| `w` | 切换开机自动连接 |
| `r` | 清除两个槽及对应 link key |
| `/` / `,` / `.` | 向主机发 Play/Pause / Next / Previous HID 键 |
| `[` / `]` | 向主机发音量加 / 减 HID 键 |
| `U` | 先关闭 WS2812，再进入杰理 USB 升级模式 |

PC09 单击发 Play/Pause，双击切换槽，长按进入配对。
已配对设备会记录在当前槽；同一设备不会同时占用两个槽。
耳机 AVRCP 播放、暂停、切歌、相对音量按键也转发给主机 HID。

WS2812 默认低亮度白光，常亮表示空闲，快闪表示配对搜索，连接中按槽号闪一次或两次，
音频流开启时慢闪。颜色由板级配置中的 `TCFG_STATUS_LED_RED/GREEN/BLUE` 设置。
LEDC1 在 PD14 发送一颗灯的 GRB 数据，每次发送后等待 500 μs 锁存。
串口 `U`、USB 私有更新命令和 SCSI 更新入口统一进入应用任务：
停止后续点灯、发送全零黑色帧、等待锁存、释放 LEDC 并保持 DIN 为低电平，
随后保存设置并执行 SDK 原有的更新模式切换。USB 中断内只投递请求，不等待 LED 发送。
状态中的 `overflow` 表示消费滞后而丢弃了旧 PCM；
`busy` 表示发送尚未获受理。
耳机未进入 SBC 音频流时的 USB PCM 单独记为 `idle-drop`，不会填满音频缓冲，
也不计入播放溢出。`SBC=0Hz` 表示编码器尚未初始化。

Bluetooth 状态把 `ACL`、`encrypted` 和 `A2DP` 分开显示。
选中耳机后先取消 Inquiry，等 `INQUIRY_COMPLETE` 再通过 emitter 命令建立 ACL。
ACL 加密后，应用给 SDK 的自动 SDP 流程一秒时间。如果 AVDTP 还未打开，
应用选定本地 Source 角色，在现有 ACL 上按耳机地址直接发起 AVDTP，最多请求 3 次。
已有 AVDTP 通道时由 SDK 完成协商。Source 信令和媒体通道都打开后，应用保存设备槽，
并根据 USB 播放状态请求播放。20 秒仍未建立时输出通道掩码、请求次数和最后返回值。
`c` 可重试，`d` 可断开当前耳机。

## 与上游的差异

| 功能 | AC7925BE 当前状态 |
| --- | --- |
| USB → Bluetooth SBC | MOONDROP EDGE 2 上板连接及 SBC 启动已验证 |
| UAC1 / UAC2 | 独立构建选项；不支持运行中双配置切换 |
| USB 44.1 kHz 模式 | 未移植，USB 输入固定 48 kHz |
| 双设备槽、自动重连、串口菜单 | 已实现；待硬件测试 |
| AVRCP → USB 媒体键 | 已实现；待耳机测试 |
| 主机音量 / 静音 | 软件 PCM 增益；待硬件测试 |
| 双向绝对音量同步 | 未移植 |
| USB CDC 串口 | 未移植，当前使用硬件 UART0 |
| AAC-LC / AAC-ELD / LDAC / LHDC V5 | 未移植，不宣告支持 |
| WebHID / WebUSB、AirPods AACP、phone relay | 未移植 |
| USB / 蓝牙时钟漂移补偿 | 未实现自适应闭环；长期播放需观察缓冲统计 |

高阶 codec 需要移植上游 codec registry、vendor AVDTP capabilities、packetizer
和编码器，并核对杰理原生协议栈的扩展接口。
`TCFG_BT_SUPPORT_AAC/LDAC/LHDC` 是 SDK 支持开关，不能代替上游的 Source 协商和编码流程，
因此当前保持关闭。

本应用局部使用当前 SDK 的 `bt_profile_config.c` 和 USB `descriptor.c` 派生文件，
避免改变其他应用的 profile 或设备身份；没有复制 DS5Dongle 的控制器库补丁、HID/L2CAP
适配、Opus、WDL 或其编译产物。

## 验证

2026-12-06 在 Windows 上使用杰理 pi32v2/r3 工具链完成 UAC1、UAC2 的编译和链接。
运行实际音频应用代码的主机测试：

```powershell
python .\sdk\apps\USBPods\tools\test_audio.py
python .\sdk\apps\USBPods\tools\test_status_led.py
python .\sdk\apps\USBPods\tools\test_bt.py
```

测试使用主机 C 编译器，模拟 SBC 编码器和 A2DP 发送接口，
检查 32 种 SBC 参数组合的重采样样本数、DC 增益、单声道、静音、MTU、
发送阻塞后的帧保留、PCM 溢出和非法 USB 格式。
另检查未建立音频流时丢弃 PCM，停止流后清空缓冲并停止积压。
这些测试不验证闭源 SBC 编码器、蓝牙控制器或 USB 硬件。
状态灯测试检查 GRB 顺序、同步发送与锁存、重复状态不重发、
USB 中断内更新请求投递、队列失败重试、更新前黑色帧和后续状态无法重新点灯。
灯珠实际颜色和数据时序仍需上板确认。
蓝牙状态机测试模拟 SDK 事件，检查搜索取消完成后再 Page、现有加密 ACL 上的 Source
建链、已有 AVDTP 时防止重复请求、有限重试和超时，以及媒体通道就绪后保存和启动。
这些测试不代替耳机上的 SDP/AVDTP 和实际声音验证。

上板检查顺序：

1. UART0 启动日志和板级 DDR/Flash 初始化。
2. HUSB 枚举出 48 kHz、16-bit、双声道 Speaker 和 HID。Windows 显示为 `USBAudio2.0` 时，
   可通过音频控制描述符的 `bcdADC` 确认 UAC 版本。
3. 耳机进入配对模式，`p` 后出现 A2DP Source connected。
4. 主机播放音频，检查 SBC 参数、包计数、音量和静音。
5. 断电重连、切换两个设备槽、耳机媒体键、拔插和长时间播放。
6. 再以 `UAC=2` 构建并检查 UAC2 枚举及声音。
7. 检查 WS2812 的状态闪烁，分别通过串口 `U` 和 USB 私有命令进入更新模式，确认灯保持熄灭。

上游授权文本保存在 `upstream/`，`COPYING` 为上游 GPLv3 文本的副本。
杰理 SDK 和原板级文件保留各自的版权与授权信息。
