# USBPods-AC792

USBPods 在杰理 AC7925BE 上的原生固件。它把设备变成 USB 蓝牙音频发射器，将电脑通过 USB 播放的声音发送到蓝牙耳机或音箱。

- USB 音频输入支持 44.1、48、96 kHz 和 16、24 位双声道 PCM，构建时可选择 UAC1 或 UAC2。
- 蓝牙输出使用 A2DP Source，支持 SBC、LDAC 和可选的 LHDC V5。
- 可保存两个蓝牙设备槽，通过机身按键切换，也可以在网页上配对、连接和调整编码偏好。
- 耳机的播放、切歌和音量指令可通过 USB HID 转发给电脑。

## 硬件
https://oshwhub.com/the-mystery-team/project_bgzmwrzn

<img width="3052" height="2123" alt="image" src="https://github.com/user-attachments/assets/830b60ee-f5a1-43a2-b8fa-8236d19c2d95" />


## AC792 硬件资源

- **处理器**为双核浮点 DSP，AC792N 系列规格最高 320 MHz，USBPods 当前系统时钟配置为 192 MHz。
- **内存与存储**为 AC7925BE 封装内的 8 MB DDR1，以及板载的 8 MB 外置 Flash。
- **USB** 使用 USB 2.0 高速控制器（HUSB），面向电脑提供音频和 HID 接口。

### 蓝牙

以下为杰理 SDK 总览列出的 AC792N 系列蓝牙规格。USBPods 的音频发送使用经典蓝牙 A2DP Source。

- 双模蓝牙 **5.4**（BR/EDR + BLE）
- 支持 **AoA / AoD** 测向
- 支持 **LE Audio BIS / CIS**
- 最大发射功率 **+19 dBm**
- 接收灵敏度为 BR −97 dBm、EDR π/4 DQPSK −96 dBm、EDR 8DPSK −88 dBm

芯片规格见[杰理 SDK 总览](https://doc.zh-jieli.com/SDKWiki/master/Jieli-Tech/fw-AC792_SDK/1-overview/1-sdk-overview-and-chip-capabilities.html)。板级引脚和串口配置见 [USBPods 应用文档](sdk/apps/USBPods/README.md)。

## 构建工具

Windows 构建使用杰理 pi32v2 工具链（默认路径 `C:\JL\pi32\bin`）、Python 3 和 SDK 自带的 `make.exe`。工具链安装见[杰理开发环境文档](https://doc.zh-jieli.com/Tools/zh-cn/dev_tools/dev_env/index.html)。

## 构建与烧录

在仓库根目录执行以下命令。默认目标为 `ac792n_USBPods`，默认选项为 `UAC=1 LHDC=1 LDAC=1`。

```powershell
# UAC1，启用 SBC、LDAC 和 LHDC V5
& .\sdk\tools\utils\make.exe -C sdk -j4

# UAC2，启用 SBC、LDAC 和 LHDC V5
& .\sdk\tools\utils\make.exe -C sdk UAC=2 -j4

# UAC1，仅启用 SBC
& .\sdk\tools\utils\make.exe -C sdk UAC=1 LHDC=0 LDAC=0 -j4

# UAC2，启用 LDAC 软件编码，关闭可选 FFT 后端
& .\sdk\tools\utils\make.exe -C sdk UAC=2 LHDC=0 LDAC=1 LDAC_HW_FFT=0 -j4
```

固件 `sdk.elf` 和链接映射 `sdk.map` 均输出到 `sdk/cpu/wl83/tools/`。各构建模式共用这两个输出路径。

将开发板置于杰理 USB 下载模式，使用 `flash_ac792n_USBPods` 构建并烧录。按需要指定 `UAC`、`LHDC` 和 `LDAC` 选项。

```powershell
& .\sdk\tools\utils\make.exe -C sdk flash_ac792n_USBPods UAC=1 LHDC=1
```

## 配对与播放

1. 用 USB 数据线连接设备和电脑，将耳机置于配对模式。
2. 网页配置工具位于独立子模块 `sdk/apps/USBPods/web`（首次拉取请执行 `git submodule update --init --recursive`），使用 `pnpm` 启动本地服务：

   ```powershell
   pnpm --dir sdk/apps/USBPods/web install
   pnpm --dir sdk/apps/USBPods/web dev
   ```

   如需静态构建，可运行 `pnpm --dir sdk/apps/USBPods/web build` 后通过 `pnpm --dir sdk/apps/USBPods/web preview` 或任意静态服务器提供 `dist/`。

3. 用 Chrome 或 Edge 打开 [本地配置页](http://localhost:8765)，点「连接配置设备 · WebHID」并授权 `USBPods AC7925BE`。选择设备槽，点「扫描耳机」，在结果中选择要配对的耳机。
4. 在电脑的声音设置中选择 `USBPods AC7925BE` 作为输出设备。

## 项目资料

- [应用文档](sdk/apps/USBPods/README.md)包含板级参数、串口和按键操作、网页配置及主机测试命令。
- [开发与验证记录](references/README.md)包含构建、主机测试和板端验证报告。

## 致谢

- 感谢 `wasdwasd0105` 和贡献者开发原版 USBPods。Pico 2 W 版本的 USB 转蓝牙音频设计和双设备槽交互是本移植的起点。[USBPods-Pico2W](https://github.com/wasdwasd0105/USBPods-Pico2W)
- 感谢 `WillyBilly06` 和贡献者将 AOSP 的 LHDC V5 编码器移植到 C99，为本固件的 LHDC V5 蓝牙音频发送提供编码实现。[LHDC V5 Encoder — portable C port](https://github.com/WillyBilly06/LHDC-V5-Encoder)
- 感谢 Sony 和 AOSP 提供 [LDAC 编码实现](sdk/apps/USBPods/third_party/ldac/README.md)。

## 许可

- [杰理 SDK 许可证](Jieli-SDK-LICENSE)
- [USBPods 上游 COPYING](sdk/apps/USBPods/COPYING)
- [LHDC V5 编码器来源与授权说明](sdk/apps/USBPods/third_party/lhdcv5/README.md)
- [LDAC 编码器来源与修改说明](sdk/apps/USBPods/third_party/ldac/README.md) · [Apache-2.0 许可证](sdk/apps/USBPods/third_party/ldac/LICENSE) · [上游 NOTICE](sdk/apps/USBPods/third_party/ldac/NOTICE)
