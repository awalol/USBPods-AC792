# USBPods — AC7925BE

这是 USBPods 在杰理 AC7925BE 上的原生 SDK 应用，目录为 `sdk/apps/USBPods`。
排查记录、codec 状态及验证结论见仓库的 [`references/`](../../../references/README.md)。

上游：[wasdwasd0105/USBPods-Pico2W](https://github.com/wasdwasd0105/USBPods-Pico2W)，
本次对照提交 `6286ab1618ec1143d828b1fc377d8e22c449e567`，参考源码保存在仓库的 `upstream/`。

## 硬件配置来源

当前板级配置来源及参数见[板级配置与构建记录](../../../references/2026-12-06-ac7925be-build-and-board.md)。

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
# 默认 SDK 目标为 ac792n_USBPods；默认 UAC1，启用 LDAC、LHDC V5 和 SBC。
& .\sdk\tools\utils\make.exe -C sdk -j4

# UAC2：切换时自动重编译相关对象，无需先 clean。
& .\sdk\tools\utils\make.exe -C sdk UAC=2 -j4

# 恢复 UAC1。
& .\sdk\tools\utils\make.exe -C sdk UAC=1 -j4

# 关闭 DDR，主程序从 Flash 执行，PCM 接收回调和运行数据放在片内 SRAM。
# 默认 DDR=1。下载该版本时，给 flash_ac792n_USBPods 同样传入 DDR=0。
& .\sdk\tools\utils\make.exe -C sdk UAC=1 DDR=0 -j4

# 仅构建 SBC，用于排查兼容性。
& .\sdk\tools\utils\make.exe -C sdk UAC=1 LHDC=0 LDAC=0 -j4

# 仅启用 LDAC 和 SBC，禁用可选的 WL83 FFT 后端。
& .\sdk\tools\utils\make.exe -C sdk UAC=1 LHDC=0 LDAC=1 LDAC_HW_FFT=0 -j4
```

输出为 `sdk/cpu/wl83/tools/sdk.elf`，链接映射为同目录的 `sdk.map`。
`firmware` / 默认目标只编译和链接。下载由独立目标启动：

```powershell
& .\sdk\tools\utils\make.exe -C sdk flash_ac792n_USBPods UAC=1
```

也可以在 `board/wl83` 下直接运行 `make firmware UAC=1` 或 `make flash UAC=1`。
Linux 构建入口和验证状态见[板级配置与构建记录](../../../references/2026-12-06-ac7925be-build-and-board.md)。

## 当前音频路径

```text
USB Speaker，44.1 / 48 / 96 kHz，16 / 24 位，立体声
  → USB IRQ 复制到 16 KB PCM 环形缓冲
  → btstack 任务按 5 ms 节奏处理
  → 按协商参数重采样 / 单声道混合 / SBC、LDAC 或 LHDC V5 编码
  → SDK A2DP Source 包装 RTP 和发送
  → 蓝牙耳机
```

在主机的 USB 音频设置中选择采样率和位深。蓝牙优先跟随主机的格式，
采样率不同时使用杰理硬件 SRC。SBC 输入为 16 位 PCM，LHDC V5 可协商 16 或 24 位。
切换格式可能触发耳机重连。主机的左右音量和静音通过 PCM 增益实现。

USB 回调不编码、不写 Flash；蓝牙 API 和发送在 `btstack` 任务中执行。
SBC 编码在 `btstack`，LDAC 和 LHDC 分别使用独立编码任务。
应用设置使用 SDK `syscfg` 的用户 VM ID 1，带 magic、版本和 CRC，
由任务定时保存；Bluetooth link key 仍由原生协议栈管理。
设置格式独立于 Pico Flash 布局。VM 地址问题和修复验证见[VM 布局报告](../../../references/2026-12-06-ac7925be-vm-layout-follow-up.md)。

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

PC09 默认短按播放/暂停，未连接时长按进入配对，双击始终切换设备槽。
在网页「设备与交互设置」中可分别设置短按和长按，也可单独关闭其中一项。
短按可选主机音量加或「连接 / 断开蓝牙设备」：空闲时连接当前槽，空槽则进入配对，
连接中再次短按可取消，已连接时短按断开并保留配对。长按可选已连接时音量减、未连接时配对，
或选择进入 USB 升级模式（无论耳机是否连接，长按都会中断 USB 音频并进入升级模式）。
已配对设备会记录在当前槽；同一设备不会同时占用两个槽。
耳机 AVRCP 播放、暂停、切歌、相对音量按键也转发给主机 HID。

WS2812 默认低亮度白光。空闲和耳机连接成功后均常亮，播放或暂停时也是如此。
配对搜索时快闪，连接中按槽号闪一次或两次。颜色由板级配置中的 `TCFG_STATUS_LED_RED/GREEN/BLUE` 设置。
LEDC1 在 PD14 发送一颗灯的 GRB 数据，每次发送后等待 500 μs 锁存。
串口 `U`、USB 私有更新命令和 SCSI 更新入口统一进入应用任务：
停止后续点灯、发送全零黑色帧、等待锁存、释放 LEDC 并保持 DIN 为低电平，
设置先保存成功，再执行关灯和 SDK 原有的更新模式切换；保存失败则保持运行并允许重试。
USB 中断内只投递请求，不等待 LED 发送。
状态中的 `overflow` 表示消费滞后而丢弃了旧 PCM；
`busy` 表示发送尚未获受理。
耳机未进入 SBC 音频流时的 USB PCM 单独记为 `idle-drop`，不会填满音频缓冲，
也不计入播放溢出。`rate=0Hz` 表示编码器尚未初始化。

Bluetooth 状态把 `ACL`、`encrypted` 和 `A2DP` 分开显示。
使用 `p`、`c` 和 `d` 完成配对、连接和断开。连接诊断、重试条件和上板证据见
[A2DP Source 连接故障修复](../../../references/2026-12-06-ac7925be-a2dp-source-fix.md)。

## codec 与验证记录

当前 codec 移植范围、性能测量和验证边界见[音频 codec 移植与验证状态](../../../references/2026-12-06-ac7925be-codec-follow-up.md)。

## 网页配置与实际 codec

网页配置工具为独立 Git 子模块（`sdk/apps/USBPods/web`，使用 `pnpm` 与 Material Design 3 构建）。在仓库根目录运行：

```powershell
git submodule update --init --recursive
pnpm --dir sdk/apps/USBPods/web install
pnpm --dir sdk/apps/USBPods/web dev
```

也可执行 `pnpm --dir sdk/apps/USBPods/web build` 生成静态产物到 `sdk/apps/USBPods/web/dist`。

打开 `http://localhost:8765`，Chrome/Edge 选择 WebHID，授权 `USBPods AC7925BE`。
可以扫描/选择配对、管理两个槽、连接/断开、设置 codec 偏好和 LHDC V5 目标码率（256、400、500、900、1000 kbps，默认 400 kbps）、保存、进入杰理下载模式。更改目标码率时，当前 LHDC V5 连接会自动断开并重连同一副耳机；未连接或使用 SBC 时只保存设置。页面分别显示目标和实际码率。
LDAC 支持 HQ、SQ、MQ 三个码率档位及软件／WL83 FFT 模式；支持硬件 FFT 的固件默认使用硬件 FFT 优化和 HQ。
更改 LDAC 模式或码率时，当前 LDAC 连接自动断开并重连。优化自检失败时使用软件，
网页同时显示保存的模式和实际后端。使用 `LDAC=0` 关闭 LDAC，或用
`LDAC_HW_FFT=0` 仅保留软件后端。移植和验证记录见 [LDAC 报告](../../../references/2026-12-11-ac7925be-ldac-source.md)。
LHDC V5 也可在网页选择软件编码或硬件 FFT 优化，默认保留硬件 FFT；
切换时自动重连，校验失败回退软件。使用 `LHDC_HW_FFT=0` 构建软件后端专用固件。
LDAC 码率选项按当前采样率显示具体 kbps，并附 44.1 kHz 与 48／96 kHz 的参数对照。
选择指定的首选编码后立即显示该编码的模式和码率设置，无需连接耳机；首选为自动时跟随实际编码，尚未协商则显示受支持编码的设置。已有保存配置保持用户选择，初始化、恢复默认或旧配置新增对应选项时使用上述默认值。
这轮界面、模式控制和验证见 [codec 模式控制报告](../../../references/2026-12-11-ac7925be-codec-mode-controls.md)。
连接新版固件后，可在「设置 → 杰理核心温度 → 校准温度」输入两个已知的芯片温度，并在各温度稳定时采集对应的 VTEMP。保存后可在「概览」查看摄氏度估算值，校准数据保存在当前浏览器。
网页协议、设备身份和兼容性排查记录见
[codec、网页配置与持久化报告](../../../references/2026-12-06-ac7925be-codecs-web-config.md)。

## 验证

运行实际音频应用代码的主机测试：

```powershell
python .\sdk\apps\USBPods\tools\test_audio.py
python .\sdk\apps\USBPods\tools\test_lhdc.py
python .\sdk\apps\USBPods\tools\test_ldac_encoder.py
python .\sdk\apps\USBPods\tools\test_ldac_source.py
python .\sdk\apps\USBPods\tools\test_ldac_settings.py
python .\sdk\apps\USBPods\tools\test_ldac_audio.py --mock-wl83-fft
python .\sdk\apps\USBPods\tools\test_status_led.py
python .\sdk\apps\USBPods\tools\test_protocol.py
python .\sdk\apps\USBPods\tools\test_usb_descriptors.py
python .\sdk\apps\USBPods\tools\test_sdk_abi.py
python .\sdk\apps\USBPods\tools\test_vm_layout.py
node .\sdk\apps\USBPods\tools\test_web.mjs
python .\sdk\apps\USBPods\tools\test_bt.py --ldac
```

构建、主机测试和板端验证结果见 `references/` 中的专项报告。

上游授权文本保存在 `upstream/`，`COPYING` 为上游 GPLv3 文本的副本。
杰理 SDK 和原板级文件保留各自的版权与授权信息。
感谢 Sony 和 AOSP 提供 [LDAC 编码实现](third_party/ldac/README.md)。
