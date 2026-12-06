# AC7925BE codec、网页配置与实际协商状态

日期：2026-12-06。应用：`sdk/apps/USBPods`。在原工作区继续开发，没有重置已有源码。
连接流程依据 [前次 A2DP Source 修复报告](2026-12-06-ac7925be-a2dp-source-fix.md) 保留。
本文记录 LHDC V5 Source 移植前的历史状态。后续移植、性能测量和验证边界见
[音频 codec 移植与验证状态](2026-12-06-ac7925be-codec-follow-up.md)。

本轮交付了 UAC + 厂商 HID 配置接口、WebUSB EP0 命令接口、可运行的本地网页、
最终 SBC 参数日志及回归测试。**本轮没有完成 AAC-LC、AAC-ELD、LDAC、LHDC V5 的发送移植**：
当前 SDK 的 Source SEP 注册路径存在硬限制。固件和本地网页均只声明 SBC 可发送。
下文区分上板证据、主机模拟结果和剩余验证，不能把编译或主机模拟当成耳机测试。

## 上游核对与协议来源

本轮执行 `git fetch upstream`，默认分支 `main` 为
`6286ab1618ec1143d828b1fc377d8e22c449e567`，提交日期 2026-09-14。
核对本地 `upstream/` 中 45 个 `src/` 文件及主要构建/配置文件，与该提交一致。

主要对照位置：

- `upstream/src/btstack/codec/codec_registry.c`：优先级 AAC-ELD → LHDC V5 → LDAC → AAC → SBC。
- `codec_aac.c`、`codec_aaceld.c`、`codec_ldac.c`、`codec_lhdc.c`：能力字节、端点匹配、配置解析、编码器与发送。
- `upstream/src/btstack/btstack_avdtp_source.c`、`a2dp_engine.h`：协商与发送调度。
- `upstream/src/tinyusb/usb_descriptors.c`：Consumer report 1、厂商 usage page `0xFF00`、feature reports，以及无端点 vendor interface。
- `upstream/src/settings.h`：codec ID、禁用掩码和设置语义。

公开仓库是 Lite 版本，`src/lite_stubs.c` 中 `webhid_get_report/set_report/task`
为空实现；Full 的 `webhid_cmd.c` 未提供。因此不能从公开源码声称已核实其完整处理行为。
本轮另外读取了 `https://hub.usbpods.com` 当时实际返回的 HTML/JavaScript，
页面版本为 `1.0.2 Beta`、UI code 3，用来核对当前客户端读写格式和使用的命令。
审计副本在 `tmp/usbpods-protocol-audit/hub.html`，没有将该整页复制到应用。
本地网页是新写的客户端，复用已经核对的 wire 格式。

## codec 支持审计

| Codec | 上游编码与媒体格式 | 当前 SDK / 移植条件 | 固件状态 |
| --- | --- | --- | --- |
| SBC，wire ID 1 | SBC 帧；RTP 后带帧数 | 原生 Source SEP、`sbc_enc` 编码器、SDK 媒体发送器均可用 | 支持 |
| AAC-LC，ID 2 | FDK AAC；AAC/LATM 负载 | `lib_aac_enc.a` 导出 `get_aac_enc_ops`、`AacEncOpen/Encode`，但不是上游 FDK API；未提供可用的 AAC Source SEP/配置入口和 LATM 发送路径 | 不声明支持 |
| LDAC，ID 3 | Sony vendor `0x012D/0x00AA`；编码帧数 + RTP | SDK 有 Sink 能力声明；没有当前应用可链接的 LDAC 编码器。上游有可移植的 C 编码器源码，但尚无 pi32v2 构建/性能验证，且 Source 注册接口受限 | 不声明支持 |
| AAC-ELD，ID 4 | 上游 Apple vendor 配置；FDK ELD 编码与专用封包 | SDK AAC 库没有 FDK `aacEncOpen/aacEncoder_SetParam` ELD 接口；上游 FDK 源码不是已验证的 pi32v2 编码库；同时缺少对应 Source 协商与封包入口 | 不声明支持 |
| LHDC V5，ID 5 | Savitech vendor `0x053A/0x4C35`；V5 专用封包 | SDK 的 `lib_lhdcv5_dec.a` 是解码库。上游 Rust/C 编码实现没有本 SDK 的目标构建与 ABI 接入；缺少 vendor Source 接口 | 不声明支持 |

实际限制通过当前 `btstack.a` 的 LLVM IR 确认：

1. `a2dp.c.o::__create_a2dp_conn` 遍历 `.a2dp_source_media_codec` 后，仅在
   `codec_type == 0` 时调用 `avdtp_sep_init(..., a2dp_sep_ind_sbc, 0)`。
   加一个其他 codec 的 section 注册项不会注册其 Source SEP。
2. `a2dp_source.c.o::__source_codec_init` 取 `sbc_param_str`，
   固定调用 `a2dp_sbc_encoder_init`。
3. 原生媒体函数使用 `sbc_packet_head_buf`。不能把 AAC、ELD 或 LHDC 字节直接送入
   SBC 编码回调和媒体包装函数，并宣称完成其封包。
4. `TCFG_BT_SUPPORT_AAC/LDAC/LHDC/LHDC_V5` 控制的额外端点位于 Sink 分支。
   本应用继续保持这些宏为 0。

进一步移植需要杰理提供可注册 Source SEP、读取最终 vendor/AAC 配置和发送正确 RTP
   负载的扩展接口，或提供可修改的对应 Source 实现；之后再接入、构建并测量各编码器。
本报告没有认定 AC7925BE 算力不足：尚未在该芯片上跑这些编码器，没有性能测量依据。

## 最终协商结果与偏好

新增 `audio/codec.c` 集中提供 wire ID、支持掩码、不可用原因和最终状态。
支持掩码为 `0x02`，即 `1 << SBC_ID`。

Source 信令与媒体通道同时就绪（`0x2004`）后，通过
`a2dp_sbc_encoder_get_param(peer)` 读取 SDK 接受的参数，即使主机还没有开始播放也能报告。
START 的 `a2dp_sbc_encoder_init(param)` 再核对同一配置，并按其参数编码。
日志包含耳机名称、保存偏好、本次协商偏好、实际 codec、采样率、声道数、
channel mode、bitpool、blocks、subbands、allocation、samples/frame 和码率。
SBC 码率按最终帧参数计算，不是无线链路吞吐测量。

配置不变的 OPEN/START 通知不会增加 negotiation generation；
配置变化、断开和重连会更新 generation。STOP/SUSPEND 停止编码，但保留已协商的配置；
Profile/ACL 断开清除实际 codec 和采样率。非法最终 SBC 配置也清除实际状态。
保存偏好改变后，本次协商偏好保持不变，新偏好在下一次连接生效。
网页分别显示这些状态，不把偏好或支持能力冒充实际 codec。

本地客户端允许选择 Auto/SBC，其他 codec 显示不可用原因。
协议仍能保存 ID 2–5 的偏好和上游 `codec_dis` 掩码，以便保留迁移/外部客户端设置；
这些值不会启用没有发送实现的 codec。最终 SBC 协商时会明确记录回退原因。
SBC 不允许通过 `codec_dis` 禁用。

## USB 身份和网页使用

实际设备为 `3654:7926`，产品字符串 `USBPods AC7925BE`。
UAC1 和 UAC2 都包含音频接口、Consumer HID、厂商 HID，以及零端点 WebUSB 接口。
HID 接口为 2；上板的 vendor interface 为 3。客户端按描述符寻找 vendor interface，
不依赖固定编号。

SDK 原 `user_setup.c` 会按 class bits 增加 PID 高字节、按 USB ID 增加低字节，
并把产品名称改成 `USBAudio2.0`。这解释了前次报告中 `3654:7F26` 的实际枚举。
本轮通过 `USBPODS_WEB_CONFIG` 条件分支保留本应用的固定 PID 和产品名，
仍保留 composite class `EF/02/01`。其他 SDK 应用保留原行为。
新 PID 避免 Windows 复用旧的无配置 reports 的 HID 描述符。

在仓库根目录启动：

```powershell
python -m http.server 8765 --bind 127.0.0.1 --directory sdk/apps/USBPods/web
```

浏览器打开 `http://localhost:8765`，使用 Chrome/Edge 的 **WebHID** 按钮并授权
`USBPods AC7925BE`。可查询状态、扫描、选择配对、管理两个槽、连接/断开、
设置 codec 偏好、上电连接/播放时连接、USB 软件音量和按键模式、保存、进入下载模式。
USB 音频不需要关闭配置连接。

WebUSB 按钮使用同一 report payload，经 vendor interface EP0 传输。
Windows 默认建议 WebHID：vendor interface 没有在本轮增加 WinUSB/MS OS 绑定描述符，
不能把 Windows WebUSB claim 成功列为已验证。Android WebUSB 尚待实际浏览器验证。

**原在线网页的兼容范围**：当前网页仅过滤 VID `0xCAFE`，
且升级器只有 Pico/BL616 路径；其部分 codec capability 位并未用于禁用相应 UI。
未经修改的在线网页不能发现本移植，也不能给 AC792 选择正确升级方式。
如果改用那一页，需要至少修改发现过滤、AC792 平台识别、codec 支持门控和升级流程。
本地前端已经实现这些适配；不伪装成 Pico/BL616。

## report 格式

所有下表长度都是 **payload** 长度。HID Feature GET 在前面额外有 report ID；
HID SET report 2 的传输为 9 字节（ID 2 + 8 字节命令）。
WebUSB 不带该额外 ID，`request=0x10` GET、`0x11` SET，recipient 为 interface，
`wValue=report_id`。

| ID | Payload 长度 | 实现 |
| --- | --- | --- |
| 1 | 2 | Consumer 输入 bitmap，全部主机均带 ID 1 |
| 2 | 8 | 配置命令 SET |
| 3 | 40 | 上游状态布局：连接/播放/扫描、当前槽、实际 codec、USB 设置、peer MAC、码率、禁用掩码 |
| 4 | 16 | version code 3，名称 `AC7925BE-2` |
| 5 | 80 | 当前槽 + 两个 `{valid, MAC6, name32}` |
| 6 | 126 | 数量 + 最多四个 `{MAC6, signed RSSI, name24}` |
| 7 | 16 | 空 AirPods 状态；能力报告不声明 AACP |
| 8 | 241 | 已保存设备列表，当前为两个槽的有效设备，最多两条 |
| 9 | 121 | 空 phone 列表；能力报告不声明 relay |
| 10 | 24 | 空上游授权 identity；不声明授权子系统 |
| 11 | 189 | 空授权状态；拒绝写入 |
| 12 | 16 | CAPS：version 1、ncap 3、platform 3（AC792）、`20 C0 01` |
| 13 | 64 | AC792 扩展：请求结果、偏好/支持/实际、最终参数、计数、保存 revision、token、失败/超时诊断 |

MAC 在应用和 SDK 中保持杰理原生顺序；仅 report 输出时反转一次。
Report 8 不是 Full 固件独立于两个收藏槽的八设备 MRU 数据库；
本轮保持原移植的两设备所有权，客户端不能据此声称能保存八副耳机。

命令 payload：byte 0 opcode、byte 1 value、byte 2 extra。
byte 4–5 可选客户端 session tag，byte 6–7 为可选 LE16 token；
上游客户端发送这些字节为 0，仍可使用。

| 命令 | 处理范围 |
| --- | --- |
| 1 / 2 | 连接 / 断开；重复连接不会重启已有 Page |
| 3 / 11 | 选择槽 1/2 并连接；11 是旧槽选择别名，当前网页未调用 |
| 4 | 清除两个槽和对应 link key |
| 7 | 投递到应用任务，保存后关灯并进入杰理下载模式 |
| 9 | value 1/2/3：主机播放暂停/下一曲/上一曲 |
| 10 | 自动选择首个匹配音频设备配对 |
| 12 | 设置默认槽，不立即建链 |
| 13 | 空闲时交换两个槽 |
| 14 | 清除指定槽和 link key；该耳机正在连接时同时断开 |
| 15 | 按 report 6 的 index 选择配对；等待取消 Inquiry 完成后 Page |
| 16 | 只扫描，不自动配对；重复扫描请求不重启当前扫描 |
| 24 | USBSET boot connect；SWVOL 只能保持启用。其余位返回不支持 |
| 25 | 模式 1 手动/上电、3 主机播放时连接；模式 2 不支持 |
| 26 | 0–100 USB 软件音量，与 UAC 主机音量/静音相乘 |
| 28 / 29 / 30 | 两槽已保存列表的分配 / 删除 / 连接；不提供独立八设备列表语义 |
| 37 | 按键模式 1 相对主机音量、3 播放暂停、4 无；模式 2 不支持 |
| 43 | 保存 codec 禁用掩码，只接受 `0x3C` 范围内的位 |
| 49 | AC792 扩展：保存 codec 偏好 0–5 |
| 50 | AC792 扩展：保存屏障；客户端等 current revision == saved revision |

当前客户端中其他命令（5/6、17–23、27、31–36、38–42、44–48）没有发送实现，
返回 `UNSUPPORTED`，不会假装成功。绝对耳机音量、AirPods 控制、授权、
phone relay、HFP、游戏模式、运行时 UAC/44.1k 切换均不显示为可用控制。
未知 opcode 同样返回不支持。当前上游表没有定义 8。

Report 13 的关键字段：

| Payload 偏移 | 内容 |
| --- | --- |
| 0–7 | 扩展版本、result、opcode、保存偏好、支持 mask、禁用 mask、实际 codec、连接 flags |
| 8 / 12 / 16 | LE32 采样率 / SBC 码率 / negotiation generation |
| 20 / 24 / 28 | LE32 已提交包数 / backpressure 次数 / overflow 字节数 |
| 32 / 36 | LE32 当前设置 revision / VM 保存 revision |
| 40 / 42 / 43 | LE16 token / 队列长度 / 本次协商回退标志 |
| 44 / 48 | signed LE32 SDK 命令结果 / LE16 通道 mask |
| 50–57 | SBC mode、bitpool、声道、blocks、subbands、allocation、LE16 samples/frame |
| 58–61 | 本次协商偏好、Profile timeout、请求次数、ACL encrypted |

result：0 OK、1 PENDING、2 INVALID、3 UNSUPPORTED、4 BUSY、5 FAILED、6 NOT_READY。
连接命令 OK 表示建链动作已受理，耳机是否已建立媒体通道看连接状态；
保存命令 OK 后还要等待 VM revision 相等。

## 任务、重复请求和保存

USB callback 只进行有界 report 构造、格式检查和 8 字节请求复制。
8 项队列由 btstack 的 50ms tick 每次最多处理四条，Inquiry/Page/断开在该任务执行。
Consumer HID 发送及升级投递到 app_core，避免 SDK HID 的等待阻塞 btstack。
Flash 在设置定时任务或升级的 app_core 中写入，以 mutex 防止并发 VM 提交。

短 GET 安全截断；错误 report 类型、ID、SET 长度、实际 EP0 短包被拒绝。
队列满返回 BUSY。带 token/session tag 的请求按完整八字节重放去重；
零 token 的旧客户端对非媒体键命令提供 500ms 去重窗口。
USB reset 清除未执行请求和重放记录。浏览器换连接后取消旧请求的 UI 更新，
重新读取真实状态，不沿用旧连接显示。

设置由 v1 的 88 字节迁移到 v2 的 96 字节，包含 magic/version/CRC。
v2 读取失败时再按 v1 长度读取，兼容 VM 对长度不匹配的拒绝。
主机测试验证 v1 槽、名字和上电选项保留；坏 CRC 恢复默认；
写失败保持 dirty 并在下次任务 tick 重试。升级前保存失败时保持运行并允许重新请求。

### VM 固定区域及首次下载遗漏

本轮首次下载前没有检查 VM 的实际地址。前次下载日志显示程序末尾和 VM 起点均为
`0x88000`；本轮新增代码后，默认 `VM_ADR=0` 把 VM 起点移到 `0x8A000`。
下载器写入了旧 VM 所在的 `0x88000/0x89000` 扇区，旧槽因此没有保留。
即使 `VM_OPT=1` 和 `ERASE MODE=NONE`，也无法保护被新增程序覆盖的旧 VM 起点。
当前已不能通过 syscfg 读回原槽，需要重新配对；不能声称此设备的 v1 迁移已成功。

现已在应用和 loader 下载配置中，仅对 USBPods 固定：

```text
VM_ADR=0x700000
VM_LEN=0xFD000
VM_OPT=1
```

这是本板 8 MB Flash 内的固定区域，终点 `0x7FD000`；
BTIF `0x7FD000–0x7FE000`、USER `0x7FE000–0x7FF000` 保持原位置。
设置与原生 link key 不再随应用体积增长移动。该区域也保留足够空间用于当前 SDK
更新组件，下载器的更新空间检查通过。其他应用沿用其原配置。
`test_vm_layout.py` 检查预处理后的两份实际 INI，避免只检查宏而漏掉下载配置。

## SDK 接口依赖

本轮静态库仍为前次报告的同一个 `btstack.a`：

```text
25a9e36f12d9bf624649d12a74e59104e3eddf943692a950fc943c33b3343e44
```

保留 `a2dp_send_cmd(addr, 50)`、`support_profile` 字节偏移 10、
remote Audio Sink 位 `BIT(5)`、单 ACL 下的 AVDTP PSM `0x0019` 检查。
不引用没有导出的 `bt_emitter_cmd_prepare_for_addr`。
新增依赖 `a2dp_sbc_encoder_get_param(addr)`；只在 Source 初始化成功且媒体就绪后调用。
`a2dp_sbc_encoder_init(param)` 的参数继续按已审计的 `sbc_t/sbc_param_str` ABI 使用。

USB 公共代码只有 `USBPODS_WEB_CONFIG` 分支扩展：
`hid.c` 配置自定义 report descriptor、Feature 处理和 vendor interface；
`user_setup.c` 保留本应用的 VID/PID 与产品字符串。
HUSB EP0 数据长度必须调用 `usb_read_count0()`：
`usb_read_rxcount(id, 0)` 在 HUSB 分支会使用普通端点 `ep-1`，不能用于 EP0。
SET 数据 callback 必须返回 STALL 阶段；仅写 `bsetup_phase` 会被 SDK callback 返回值覆盖。
SDK dlog 每次 printf 最多十五个参数，完整协议日志因此分两行打印。
Windows Feature GET 可能返回 collection 最大长度的填充缓冲；
本地前端核对 ID 和最小长度后截取该 report 的有效 payload，并测试了 242 字节填充情况。

## 构建、测试和本轮上板证据

最终源码完成 UAC2 编译，然后恢复 UAC1 编译并刷入。
下载器确认芯片 A、8 MB Flash，输出 `Download completed.` 和 reboot。
最终输出为 `sdk/cpu/wl83/tools/sdk.elf`，UAC1。
本地日志在 `tmp/usbpods-web-build-uac1.log`、`usbpods-web-build-uac2.log`、
`usbpods-web-flash-uac1.log`（首次）、
`usbpods-web-flash-uac1-fixed-vm.log` 和 `usbpods-web-flash-uac1-persistence.log`（最终）。

运行：

```powershell
python .\sdk\apps\USBPods\tools\test_bt.py
python .\sdk\apps\USBPods\tools\test_audio.py
python .\sdk\apps\USBPods\tools\test_status_led.py
python .\sdk\apps\USBPods\tools\test_protocol.py
python .\sdk\apps\USBPods\tools\test_usb_descriptors.py
python .\sdk\apps\USBPods\tools\test_sdk_abi.py
python .\sdk\apps\USBPods\tools\test_vm_layout.py
node .\sdk\apps\USBPods\tools\test_web.mjs
```

`test_protocol.py` 执行真实 C 设置、codec、report、队列和 USB setup 代码，
生成 `tools/fixtures/report-*.bin`；`test_web.mjs` 用实际前端模块解析这些结果，
覆盖 C/JS 偏移、MAC 顺序、HID ID、DataView offset、token 和两个传输。
连接测试额外验证 Web 扫描不会自动 Page，选择后才等 Inquiry Cancel 完成。
描述符测试经过真实 SDK `setup_device`，覆盖 PID/产品名重写，且验证其他应用行为保留。
ABI 测试实际读取静态库、导出符号和 IR，不依赖旧的临时审计文件。

本轮 Windows 实机验证：

- 音频 `USBPods Audio`、Consumer collection 01、vendor collection 02、vendor interface 03 同时枚举。
- 设备真实 VID/PID `3654:7926`；厂商 HID usage page `0xFF00`，Feature 最大长度 242。
- GET reports 3/4/5/6/8/12/13 全部成功，包括跨 EP0 包的长 report。
- SET report 2 的扫描命令 16 成功，report 13 回显同一 token、result 0，
  report 3 的 scanning 变为 true；报告 6 本轮未找到耳机。
- 设置命令 49 将偏好改为 SBC，actual codec 仍为 0（没有耳机），没有冒报已协商。
  revision 从 2/saved 1 变为 2/2，证实真实 VM 写入完成。
  首次控制测试随后恢复 Auto，执行命令 50，revision/saved 均为 3。
- 固定 VM 后保存 SBC 偏好，进入下载模式并再次刷入 UAC1，重启后仍读到 preference 1、
  revision/saved 0/0（有效记录载入后没有 dirty 变更），证实真实 VM 跨重刷恢复。
  最后恢复 Auto，最终 preference 0、revision/saved 1/1。
- 命令 7 的应用任务升级入口已在实机反复成功进入下载模式，随后下载器正常识别并写入。

对应实机记录在 `tmp/usbpods-web-hid-board.log`、`usbpods-web-hid-scan.log`、
`usbpods-web-hid-setting.log`、`usbpods-web-hid-restore.log`、`usbpods-web-hid-save.log`。
固定区域持久化证据在 `usbpods-web-hid-fixed-vm-before.log`、
`usbpods-web-hid-fixed-vm-after.log`，最终状态在 `usbpods-web-hid-final.log`。
读取工具 `tools/probe_hid.py` 使用 Windows 自带 HID API，不需要安装 Python 包或接管 UART。

```powershell
python .\sdk\apps\USBPods\tools\probe_hid.py --watch 5
python .\sdk\apps\USBPods\tools\probe_hid.py --command 16 0 0 --watch 15
# 耳机连接后，按实际 Windows 输出名称进行安静的 3 秒音频/发包检查：
python .\sdk\apps\USBPods\tools\probe_hid.py --tone "USBPods Audio" --watch 3
```

## 成功/失败日志的来源与剩余验证

前次真实 MOONDROP EDGE 2 成功日志仍见前次报告，
包含 Discover、Set Configuration、Open、Start、`0x2004`、SBC 48000Hz/mode 3/bitpool 53。
**本轮实机当前两个槽均为空，且扫描未发现耳机；没有新的耳机连接或音质成功证据。**
旧槽丢失的地址覆盖原因及固定 VM 修复见上文；主机 v1 迁移测试只覆盖旧记录仍可读的情况。

下例是本轮主机测试使用最终配置生成的日志，**不是本轮实机串口摘录**：

```text
USBPods: peer="MOONDROP EDGE 2" preference=AAC-ELD negotiation-preference=AAC-ELD supported=0x02 actual=SBC rate=48000Hz channels=2 mode=3 bitpool=53 generation=4
USBPods: SBC blocks=16 subbands=8 allocation=0 samples/frame=128 bitrate=357000
USBPods: fallback AAC-ELD -> SBC: pi32v2 FDK AAC-ELD encoder and Source API missing
USBPods settings save failed: -1
USBPods: rejected invalid final SBC configuration
USBPods config: command=46 token=12 result=3
USBPods: update cancelled: settings save failed
```

VM 失败、非法配置、HFP 未实现和升级保存失败来自故障注入测试。
本轮真实 HID 成功状态示例：

```text
submitted_command=[16,0,0], token=44382
scanning=true, command=16, command_result=0, token=44382, actual_codec=0
preference=1, revision=2, saved_revision=1
preference=1, revision=2, saved_revision=2
preference=0, command=50, command_result=0, revision=3, saved_revision=3
固定 VM 重刷后：preference=1, revision=0, saved_revision=0
最终恢复：preference=0, revision=1, saved_revision=1
```

COM4 115200 的已有会话打开探测返回 `Access to the path 'COM4' is denied`；
未关闭或抢占该会话。接下来需要用户将 MOONDROP EDGE 2 放入配对模式，
在本地网页扫描并选择它，保留现有串口会话提供：

1. 本次连接的 Discover/Set Configuration/Open/Start、通道 `0x2004`，
   新的 `peer/preference/negotiation-preference/actual` 两行配置日志。
2. 播放 3–10 秒后 `packets` 增加，以及 busy/overflow、听到的声音是否正常。
3. 断开重连、槽 1/2 切换、断电重插后的槽和设置保持。
4. 浏览器权限授予/拔插恢复、WebUSB Android；UAC2 耳机实测仍待单独刷入验证。

不支持的四种 codec 需要前述 Source/编码条件补齐后再进行真实协商、封包和音质验证。
