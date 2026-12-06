# AC7925BE USBPods A2DP Source 连接故障修复报告

报告日期为 2026-12-06。应用位于 `sdk/apps/USBPods`，测试硬件为 AC7925BE，
耳机为 MOONDROP EDGE 2，成功验证使用 UAC1 固件。

本次修复已通过用户上板验证。最新串口日志记录了 AVDTP Discover、Set Configuration、
Open 和 Start 的响应，Source 信令与媒体通道建立，随后 SBC 编码器初始化。
用户在该轮测试后反馈“ok成功了”。

## 故障表现

最初固件可以搜索到耳机并建立 ACL，认证、链路加密也能完成，
但随后没有建立 A2DP 音频通道，状态停留在 `A2DP=0`、`channels=0x0`、`SBC=0Hz`。

中间版本已经通过 emitter API 建立 ACL，但三次 Profile 重试仍返回 `0x5`，
20 秒后输出 A2DP setup timeout。该阶段的代表性日志如下。

```text
USBPods BT event: from=3 event=0x8 value=0xaa
USBPods: A2DP connect request 1: encrypted=1 emitter=1 channels=0x0 result=0x5
USBPods: A2DP connect request 2: encrypted=1 emitter=1 channels=0x0 result=0x5
USBPods: A2DP connect request 3: encrypted=1 emitter=1 channels=0x0 result=0x5
USBPods: A2DP setup timeout: ACL=1 encrypted=1 emitter=1 channels=0x0 requests=3 result=0x5
```

早期固件还会在配对期间不断积压主机输入的 PCM，填满 16 KB 缓冲并累计 overflow。
连接修复前已调整该行为，编码器未启动时丢弃的 PCM 单独计入 `idle-drop`，
停止编码时清空缓冲并将采样率置零。

## 原因定位

定位依据包括当前 SDK 头文件、随 SDK 提供的 `btstack.a` 导出符号和 LLVM IR，
以及修复前后的串口日志。接口声明和静态库实际导出分别核对。

### 搜索结果触发了普通连接路径

当前 SDK 的 `hci_vendor.c.o` 在 Inquiry 回调返回 TRUE 后，会自动调用普通
`bt_cmd_prepare(USER_CTRL_START_CONNEC_VIA_ADDR, 6, addr)`。

早期日志在 ACL 建立时输出 `emitter_or_receiver 0`。USBPods 需要作为 A2DP Source
向耳机发射音频，因此应用需要掌握搜索结束与 emitter Page 的调用顺序。

修复后，应用保存候选耳机地址，提交 Inquiry Cancel，回调返回 FALSE。
收到 `HCI_EVENT_INQUIRY_COMPLETE` 后再调用
`bt_emitter_cmd_prepare(USER_CTRL_START_CONNEC_VIA_ADDR, 6, peer)`。
后续日志中的角色已变为 `emitter_or_receiver 1`。

### 已有 ACL 时重复提交建链命令

中间版本的 `profile_connect()` 先提交 emitter `START_CONNEC_VIA_ADDR`，
准备在成功返回后提交按地址的 `USER_CTRL_CONN_A2DP`。

本应用通过 `bt_set_user_ctrl_conn_num(1)` 限制为一个 Classic ACL。
已有耳机 ACL 时，SDK 的建链参数检查返回
`CMD_PREPARE_ERR_CODE_CONN_MAX`，对应数值 `5`。
由于第一条命令返回失败，后面的 A2DP 请求没有提交。

此前“在现有 ACL 上重复 START 就能设置角色并继续建立 Profile”的假设不成立。
日志中该 `0x5` 是本地命令准备阶段的返回值，尚未到耳机回复 AVDTP 的阶段。

### 公开 A2DP 命令接口存在寻址和角色限制

`avctp_user.c.o` 显示，普通 `bt_cmd_prepare_for_addr()` 给命令队列写入的 emitter
标志为 `0`。在 emitter 开启时处理 `USER_CTRL_CONN_A2DP`，SDK 根据该队列标志
设置远端 Profile 提示，普通命令选择 remote Audio Source，emitter 命令选择
remote Audio Sink。USBPods 所需的远端角色是 Audio Sink。

`bt_emitter_cmd_prepare()` 虽然会写入 emitter 标志 `1`，但其默认连接选择通过
`get_bt_current_conn(1)` 查找已有 Source 音频通道或 HFP AG 通道。
只有 ACL、尚未打开音频通道时，这一路径无法可靠选择目标耳机。

头文件还声明了 `bt_emitter_cmd_prepare_for_addr()`，但当前 `btstack.a` 没有导出
该符号，直接使用会导致链接失败。最终实现使用了静态库实际导出的内部 A2DP 入口。

## 最终实现

主要修改位于 [bt.c](../sdk/apps/USBPods/bt.c)。

1. 搜索回调选择候选耳机并取消 Inquiry，等待取消完成后通过 emitter API 建立 ACL。
2. 将 ACL、encrypted 和 A2DP 媒体就绪作为独立状态处理。链路加密后给 SDK
   自动 SDP 流程约一秒时间。
3. Profile 重试前确认 SDK 仍有该耳机的有效 ACL，并检查是否已有 AVDTP 通道。
   已有通道时由 SDK 继续协商。
4. 给当前 SDK 的 `support_profile` 加上 remote Audio Sink 位，然后直接调用
   `a2dp_send_cmd(peer, A2DP_CMD_CONNECT)`，在现有 ACL 上打开 AVDTP。
5. 同时检测 Source 信令和媒体通道，满足条件后才保存设备槽，并根据 USB 播放状态
   调用 `bt_emitter_send_media_toggle()`。
6. 请求间隔为三秒，每轮最多三次，从 ACL 建立起设置 20 秒诊断超时。
   串口 `c` 可重新开始请求，`d` 按耳机地址断开连接。

Profile 连接的核心操作如下，前置条件和已有通道检查由 `profile_connect()` 完成。

```c
u8 *support_profile = (u8 *)user_stack_configs + STACK_SUPPORT_PROFILE_OFFSET;
u16 profiles;
memcpy(&profiles, support_profile, sizeof(profiles));
profiles |= REMOTE_AUDIO_SINK;
memcpy(support_profile, &profiles, sizeof(profiles));
profile_result = a2dp_send_cmd(peer, A2DP_CMD_CONNECT);
```

Source 媒体就绪条件如下。

```c
#define A2DP_SOURCE_MEDIA_CHANNELS (A2DP_SRC_CH | A2DP_CH)

static u8 a2dp_source_media_open(u32 channels)
{
    return (channels & A2DP_SOURCE_MEDIA_CHANNELS) == A2DP_SOURCE_MEDIA_CHANNELS;
}
```

当前 SDK 中，`A2DP_SRC_CH` 为 `0x2000`，`A2DP_CH` 为 `0x0004`。
只有 `0x2000` 时继续等待媒体通道，包含 `0x2004` 后才视为应用音频连接完成。
SDK 事件通知与应用的通道轮询都检查这一条件，重复通知不会重复保存或启动。

连接和断开状态机还采用按地址的取消、断开命令。
`BT_STATUS_FIRST_DISCONNECT` 处理停止音频，后续动作由
`HCI_EVENT_DISCONNECTION_COMPLETE` 驱动，避免一次断开事件触发两次重连转换。

## SDK 内部 ABI 依赖

本次采用内部导出接口是针对当前 SDK 的实现选择，已通过本地静态库审计、链接和
MOONDROP EDGE 2 上板验证。更换 SDK 静态库后，需要重新核对下面这些值和接口。

| 依赖 | 当前值或行为 |
| --- | --- |
| `a2dp_send_cmd(u8 *addr, int command)` | 当前静态库导出，按地址进入 A2DP 通道建立流程 |
| `A2DP_CMD_CONNECT` | `50` |
| `user_stack_configs` | 当前 `_stack_config` 指针 |
| `_stack_config.support_profile` | 16 位字段，字节偏移 `10` |
| remote Audio Sink 标志 | `BIT(5)`，即 `0x20` |
| `l2cap_search_channel_exist_via_psm(u16 psm)` | 当前静态库导出，检查对应 PSM 的通道状态 |
| AVDTP PSM | `0x0019` |
| `bt_emitter_cmd_prepare_for_addr()` | 头文件有声明，当前静态库无导出 |

`support_profile` 的偏移来自 LLVM 调试信息中的 `offset: 80`，单位为 bit，
折合字节偏移 `10`。实现使用 `memcpy()` 读取和写回该 16 位字段，保留已有 Profile 位。

`l2cap_search_channel_exist_via_psm()` 按 PSM 全局搜索，当前应用只允许一个 Classic ACL，
因此可用于阻止同一耳机重复创建 AVDTP 通道。若后续增加同时连接多个耳机的功能，
该检查需要进一步按设备地址区分。

审计时使用的静态库为 `sdk/cpu/wl83/liba/btstack.a`，SHA-256 如下。

```text
25a9e36f12d9bf624649d12a74e59104e3eddf943692a950fc943c33b3343e44
```

相关审计中间文件位于 `tmp/usbpods-connect-audit/`，
包括 `avctp_user.c.o.ll`、`user_interface.c.o.ll`、`a2dp.c.o.ll`、
`sdp_master.c.o.ll` 和 `sdp_util.c.o.ll`。这些是本地临时分析产物，
本报告记录了修复所依赖的接口和数值，便于清理临时文件后追溯。

## 上板成功证据

下表摘自用户 2026-12-06 提供的最新串口日志。时间为设备启动后的日志时间。

| 日志时间 | 事件 | 验证结果 |
| --- | --- | --- |
| `00:09:58.707` | 发现 MOONDROP EDGE 2，RSSI `-25` | 候选耳机已选定 |
| `00:09:58.729` | emitter Page 返回 `0x0` | 连接命令已受理 |
| `00:10:00.296` | `emitter_or_receiver 1` | emitter 角色生效 |
| `00:10:00.700` | `BT_STATUS_ENCRY_COMPLETE`，值 `0xaa` | 应用进入 encrypted 状态 |
| `00:10:01.642` | 第一次现有 ACL 上的 AVDTP 请求返回 `0` | 修复后的入口成功调用 |
| `00:10:02.706` | `REP_AVDTP_DISCOVER` | 耳机回复端点发现 |
| `00:10:02.977` | `REP_AVDTP_SET_CONFIGURATION` | 编解码配置协商继续 |
| `00:10:03.033` | `REP_AVDTP_OPEN` | 音频流打开流程继续 |
| `00:10:03.150` | `BT_STATUS_CONN_A2DP_CH`，值 `0x2004` | Source 信令与媒体通道均建立 |
| `00:10:03.155` | `USBPods: A2DP Source connected` | 应用确认连接完成 |
| `00:10:03.218` | `REP_AVDTP_START` | 耳机回复启动请求 |
| `00:10:03.221` | `SBC 48000Hz mode=3 bitpool=53 samples/frame=128` | SBC 编码器初始化 |
| `00:10:03.335` | `vm_write idx:1` | 应用设置进入 VM 写入流程 |

关键日志节选如下。

```text
[00:10:01.642]USBPods: AVDTP connect on encrypted ACL: attempt=1 channels=0x0 result=0
[00:10:02.650]send avdtp_discover_req
[00:10:02.706]REP_AVDTP_DISCOVER
[00:10:02.977]REP_AVDTP_SET_CONFIGURATION
[00:10:03.033]REP_AVDTP_OPEN
[00:10:03.150]USBPods BT event: from=3 event=0x2b value=0x2004
[00:10:03.155]USBPods: A2DP Source connected
[00:10:03.218]REP_AVDTP_START
[00:10:03.221]USBPods: SBC 48000Hz mode=3 bitpool=53 samples/frame=128
```

摘录省略了地址和加密密钥字节，仅保留故障定位、协商进度和编码器启动所需内容。

## 构建与回归验证

本次修复在 Windows 上使用 `C:/JL/pi32/bin` 杰理 pi32v2/r3 工具链完成 UAC1、
UAC2 编译和链接。最终刷入 UAC1，下载器输出 `Download completed.` 并重启设备。
下载日志中的 `ERASE MODE` 为 `NONE`。

主机回归测试均通过。

| 测试 | 覆盖内容 |
| --- | --- |
| [test_bt.py](../sdk/apps/USBPods/tools/test_bt.py) | Inquiry 完成后再 Page、连接额度已占用时的回归、加密及有效 ACL 前置条件、Source 角色、已有 AVDTP 通道检查、有限重试、负返回值、媒体就绪与保存/START 去重、按地址断开 |
| [test_audio.py](../sdk/apps/USBPods/tools/test_audio.py) | 32 种 SBC 参数组合、采样率转换、增益和静音、MTU、发送阻塞后帧保留、缓冲溢出、非法 USB 格式和 idle PCM 丢弃 |
| [test_status_led.py](../sdk/apps/USBPods/tools/test_status_led.py) | WS2812 GRB 帧、锁存、重复状态、更新请求的 IRQ 投递、失败重试、更新前关灯和禁止重新点亮 |

可在仓库根目录复现主机测试和构建。

```powershell
python .\sdk\apps\USBPods\tools\test_bt.py
python .\sdk\apps\USBPods\tools\test_audio.py
python .\sdk\apps\USBPods\tools\test_status_led.py

& .\sdk\tools\utils\make.exe -C sdk -j4 UAC=1
& .\sdk\tools\utils\make.exe -C sdk -j4 UAC=2
& .\sdk\tools\utils\make.exe -C sdk -j4 UAC=1
```

下载目标如下。

```powershell
& .\sdk\tools\utils\make.exe -C sdk -j4 flash_ac792n_USBPods UAC=1
```

构建输出为 `sdk/cpu/wl83/tools/sdk.elf`。
本次构建日志为 `tmp/usbpods-avdtp-build-uac1.log`、
`tmp/usbpods-avdtp-build-uac2.log`，下载日志为 `tmp/usbpods-avdtp-flash-uac1.log`。

Windows 上板读取的音频控制描述符为 `bcdADC=0x0100`，确认运行 UAC1。
本轮设备枚举名称显示 `USBAudio2.0`，实际 VID/PID 为 `3654:7F26`，
因此判断 UAC 版本时使用描述符内容。

本报告确认 MOONDROP EDGE 2 的连接故障已解决，并记录用户成功反馈。
该日志展示了协商和 SBC 启动，本轮未记录持续播放包计数、音质测量、断电重连、
双槽切换或 UAC2 上板结果，后续验证这些功能时可补充相应记录。
