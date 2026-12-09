# macOS USB Audio 偶尔爆音定位与修复

## 现象与现场观测

在 macOS（Darwin 27.2.0）上使用 `AC7925BE-6` 固件播放音频时偶尔出现爆音，蓝牙链路未见异常。

在接入同一台 macOS 主机的开发板上读取实时信息（`USBPods AC7925BE`，VID `0x3654` / PID `0x7926`，USB 2.0 High-Speed 480 Mbps）：

- CoreAudio 与 `ioreg` 显示当前工作在 UAC 1.0（`bInterfaceProtocol=0`）、Alternate Setting 2（24-bit 立体声）、`48000 Hz`、`bInterval=4`（1 ms）。
- 通过 macOS IOKit HID 读取 Report 3 与 Report 13：
  - `fw=AC7925BE-6`，`uac1=True`，`usb_rate=48000`，`usb_bits=24`
  - `codec=5 (LHDC V5)`，`bt_rate=48000`，`bt_bits=24`，`bitrate=500000`，`packets=208988`，`busy=0`，`overflow=0`，`frame_samples=240`
- 持续发送约 17 分钟未出现任何蓝牙背压或 PCM 环形缓冲溢出，确认问题出在 USB Audio 接收路径，而非蓝牙编码或 A2DP 链路。

## 根因分析

反汇编 `sdk/cpu/wl83/liba/cpu.a` 中的 `usb.c.o`（LLVM IR 见 `tmp/usb-audit/usb.ll`）并核对 `sdk/apps/common/usb/device/uac1.c` 与 `uac2.c` 后，定位到以下问题：

1. **`spk_transfer()` 传入 `ptr = NULL` 与 `spk_frame_len = 96 kHz` 帧长调用 `usb_g_iso_read()`（主因）**
   - `usb_g_iso_read()` 直接转发给 `usb_g_ep_read(usb_id, ep, ptr, len, block=0)`。
   - 当 `ptr == NULL` 时，`usb_g_ep_read()` 跳过 `ssync` 和拷贝，**先写入 `RXCSR | FLUSHFIFO (BIT(4))` 释放硬件 RX FIFO 并重新开放 HUSB DMA 写入同一个 `spk_dma_buffer`**，然后才返回给 `spk_transfer()` 调用 `uac_speaker_stream_write()` -> `usbpods_audio_rx()` -> `spin_lock(&pcm_lock)` -> `memcpy(pcm_ring, ep_buffer, rx_len)`。一旦锁竞争或下一包紧邻到达，硬件 DMA 与 CPU 读取同一块缓冲区产生竞态。
   - `220cb8c` 将 `spk_frame_len` 固定为 96 kHz 帧长（16-bit 为 384 字节，24-bit 为 576 字节），在 48 kHz（192 / 288 字节）与 44.1 kHz（176–180 / 264–270 字节）下，单包读完后 `usb_g_ep_read()` 的 `while (len)` 剩余长度仍大于 0，**每 1 ms 必进入第二轮循环**：
     - 若第二轮 `usb_read_rxcount() == 0`，函数在 `RXCSR & 0x4000 (ISO)` 分支**对空 FIFO 再次写入 `FLUSHFIFO`**，与下一到达的 ISO 包竞争并可能直接冲毁新包；
     - 若中断短暂延迟（如蓝牙中断抢占或 EP0 控制传输串行）导致第二轮恰好读到下一包（288 字节），由于 `ptr == NULL` 不拷贝首包且覆写 `ep_buffer[0..287]`，函数将两包长度相加返回 `rx_len = 576`。`spk_transfer()` 随即将 `ep_buffer[0..575]` 写入 `pcm_ring`，其中 `ep_buffer[288..575]` 为 `ram_malloc` 未初始化的随机 SRAM 数据，且 `576 % 6 == 0` 绕过 `malformed_packets` 检查，直接造成爆音而 `overflow` 与 `busy` 均保持 0。
2. **Adaptive ISO OUT 端点在 96 kHz 缺少 `+1 sample` 余量**
   - UAC 1.0 / UAC 2.0 描述符中的 `wMaxPacketSize`、`spk_get_max_frame_len()` 与 `usb_g_ep_config()` 传入的 `RXMAXP` 均为 `384`（16-bit）和 `576`（24-bit），未给 Adaptive 同步（macOS `usbaudiod` 时钟调节时可发送 `nominal ± 1` sample，即 96 kHz 下 97 samples = 388 / 582 字节）预留余量。
3. **空包 / `DataError` 与冗余 `SET_CUR` 重配**
   - 当 `usb_read_rxcount()` 因 0 字节 ISO 包或 `DataError (BIT(3))` 返回 0 时，旧代码仍将 `rx_len = 0` 传给 `uac_speaker_stream_write()`。
   - UAC 1.0 `uac_endpoint_recv()` 在主机 `SET_INTERFACE` 打开流后再发相同采样率的 `SET_CUR` 时无条件重调 `open_spk()`，触发 `usb_g_ep_config()` 清空端点 FIFO。
   - UAC 2.0 `UAC2_CS_RANGE` 的 `UAC_FU_VOLUME` 回复以 `setup->wLength` 而非 Layout 2 参数块实际长度（8 字节）发送，当主机请求长度大于 14 时会越界读取栈缓冲区。

## 修复内容

所有共享 SDK 修改均保留在 `#if USBPODS_WEB_CONFIG` 守卫内，不改变其他 SDK 应用行为：

- `sdk/apps/common/usb/device/uac1.c`、`sdk/apps/common/usb/device/uac2.c`：
  - 新增 `spk_max_packet_len(spk_res)`，为 `ceil(max_rate / 1000) + 1` samples 预留空间（Alt 1: `388` 字节，Alt 2: `582` 字节），统一用于描述符 `wMaxPacketSize`、DMA 缓冲区分配、`RXMAXP` 与接收上限检查。
  - 在 `struct spk_info_t` 中分配独立非 DMA 拷贝缓冲 `spk_rx_buffer`（并在 `uac_spk_release()` 释放，且初始化清零 `spk_dma_buffer`）。
  - 在 `spk_transfer()` 中先用 `usb_read_rxcount()` 读取当前单包长度：
    - 若为 0，仅在 `RXCSR` 含 `RxPktRdy (BIT(0))` 或 `DataError (BIT(3))` 时清错误位并写 `FLUSHFIFO (BIT(4))`，不向音频流提交 0 字节；
    - 若超长，安全 flush 丢弃，避免越界或破坏 24-bit 样本对齐；
    - 正常包调用 `usb_g_iso_read(usb_id, SPK_ISO_EP_OUT, rx_buffer, pkt_len, 0)`，确保 `usb_g_ep_read()` 先执行 `ssync` + `memcpy` 再释放硬件 FIFO，且精确 1 轮退出，不发出二次 `FLUSHFIFO`、不合并多包，再从 `rx_buffer` 提交给 `uac_speaker_stream_write()`。
  - UAC1/UAC2 的采样率 `SET_CUR` 仅在采样率变化或流未打开时重新调用 `open_spk()`。
  - UAC2 音量 `UAC2_CS_RANGE` 回复长度固定为 8 字节。
- 新增宿主回归测试 `sdk/apps/USBPods/tools/test_uac_rx.py`。

## 验证结果与边界

- **主机仿真测试（已验证）**：
  - `python3 sdk/apps/USBPods/tools/test_uac_rx.py`：以 `cpu.a(usb.c.o)` 反汇编还原的 `usb_g_ep_read()` 行为编译测试真实 `uac1.c` 与 `uac2.c`（`USBPODS_WEB_CONFIG=0/1` 共 4 组），验证 48 kHz / 24-bit 释放即覆写 DMA、连续双包排队不混入垃圾、96 kHz +1 sample（388B / 582B）、`DataError`、空 FIFO 误中断、超长包、冗余 `SET_CUR` 及 UAC2 音量 `RANGE` 长度，全部通过。
  - `test_audio.py`、`test_protocol.py`、`test_status_led.py` 全部通过（`test_bt.py` 因前序提交 `e312d63` 引入的 `TCFG_RF_SWITCH_INTERNAL` 宏未在测试桩定义而编译失败，与本次 USB Audio 修改无关）。
- **固件交叉编译（已验证）**：
  - 通过本地 Linux `pi32v2` 工具链（`orb -m debian-x64`）编译 `ac792n_USBPods`，`UAC=2 LHDC=1`、`UAC=1 LHDC=0`、`UAC=2 LHDC=0`、`UAC=1 LHDC=1` 四种组合均编译链接成功（最终共享输出留在 `UAC=1 LHDC=1`），构建日志位于 `tmp/usb-audit/build-uac*-lhdc*.log`。
- **未完成验证**：
  - 尚未将新编译固件刷入 AC7925BE 开发板并在 macOS 上做长时间听感与 44.1 / 48 / 96 kHz 实机复测，需刷机后以实机结果确认爆音消除。
