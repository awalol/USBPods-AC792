"""Exercise the USBPods speaker IRQ path with a DMA buffer reused on flush."""
from pathlib import Path
import shutil
import subprocess
import tempfile


sdk = Path(__file__).resolve().parents[3]
source = (sdk / "apps/common/usb/device/uac_stream.c").read_text()
start = source.index("#define SPK_RX_PACKET_BYTES")
end = source.index("\n#endif\n\nvoid uac_speaker_stream_get_volume", start)
rx_source = source[start:end]
header = (sdk / "apps/USBPods/include/usbpods.h").read_text()
diag_start = header.index("struct usbpods_uac_rx_diagnostics {")
diag_end = header.index("};", diag_start) + 2

fixture = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8, usb_dev;
typedef uint16_t u16;
typedef int16_t s16;
typedef uint32_t u32;
typedef int32_t s32;
#define USB_MAX_HW_NUM 2
#define SPK_AUDIO_RATE 96000
#define SPK_AUDIO_RES_2 24
#define SPK_CHANNEL 2
#define SPK_ISO_EP_OUT 3
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define RXCSRP_RxPktRdy 0x01
#define RXCSRP_OverRun 0x04
#define RXCSRP_DataError 0x08
#define RXCSRP_FlushFIFO 0x10
#define RXCSRP_SendStall 0x20
#define RXCSRP_SentStall 0x40
#define RXCSRP_IncompRx 0x100

struct uac_speaker_handle { u32 samplerate, bitwidth; };
static struct uac_speaker_handle speaker = {48000, 24};
static const struct uac_speaker_handle *uac_speaker[] = {NULL, &speaker};
static u8 speaker_stream_is_open[] = {0, 1};
static u8 dma[576], output[3 * sizeof(dma)];
static unsigned csr, count, flushes, reads, size, writes;
static u32 now;
static u16 sof;

static u32 usb_read_rxcsr(usb_dev id, u32 ep)
{
    assert(id == 1 && ep == SPK_ISO_EP_OUT);
    return csr;
}

static u32 usb_read_rxcount(usb_dev id, u32 ep)
{
    assert(id == 1 && ep == SPK_ISO_EP_OUT);
    assert(csr & RXCSRP_RxPktRdy);
    assert(!(csr & (RXCSRP_OverRun | RXCSRP_DataError | RXCSRP_IncompRx)));
    reads++;
    return count;
}

static void usb_write_rxcsr(usb_dev id, u32 ep, u32 value)
{
    assert(id == 1 && ep == SPK_ISO_EP_OUT);
    assert(csr & (RXCSRP_RxPktRdy | RXCSRP_OverRun | RXCSRP_DataError | RXCSRP_IncompRx));
    assert(value == (0x4000u | (csr & RXCSRP_RxPktRdy) | RXCSRP_FlushFIFO));
    csr &= ~RXCSRP_RxPktRdy;
    flushes++;
    memset(dma, 0xb5, sizeof(dma));
}

/* The SDK's successful single-packet path copies then releases DMA. */
static u32 usb_g_iso_read(usb_dev id, u32 ep, u8 *dst, u32 len, u32 block)
{
    assert(len != 0 && len == count && len <= sizeof(dma) && !block);
    assert(csr & RXCSRP_RxPktRdy);
    assert(!(csr & (RXCSRP_OverRun | RXCSRP_DataError | RXCSRP_IncompRx)));
    memcpy(dst, dma, len);
    usb_write_rxcsr(id, ep, csr | RXCSRP_FlushFIFO);
    return len;
}

static u32 jiffies_usec(void) { return now; }
static u16 usb_read_sofframe(usb_dev id) { assert(id == 1); return sof; }
static void uac_speaker_stream_write(usb_dev id, const u8 *data, u32 len)
{
    assert(id == 1 && !(csr & RXCSRP_RxPktRdy));
    assert(len <= sizeof(output));
    writes++;
    size = len;
    memcpy(output, data, len);
}
"""

tests = r"""
static void recv(u32 flags, u32 len)
{
    unsigned initial_flushes = flushes;
    count = len;
    csr = 0x4000 | flags;
    uac_speaker_stream_receive(1, dma, speaker.bitwidth == 16 ? 384 : 576);
    assert(flushes == initial_flushes +
           !!(flags & (RXCSRP_RxPktRdy | RXCSRP_OverRun | RXCSRP_DataError | RXCSRP_IncompRx)));
}

static void packet(u8 value, u32 len, u32 frame_time, u16 frame)
{
    memset(dma, value, len);
    now = frame_time;
    sof = frame;
    unsigned before_writes = writes;
    recv(RXCSRP_RxPktRdy, len);
    if (writes != before_writes) {
        assert(size >= len);
        for (u32 i = size - len; i < size; i++) {
            assert(output[i] == value);
        }
    }
}

int main(void)
{
    recv(0, 288);
    assert(!reads && !flushes && !writes);
    recv(RXCSRP_DataError, 288); /* Error without RxPktRdy still arms recovery. */
    recv(RXCSRP_RxPktRdy, 0);
    packet(0x10, 288, 1000, 0x7fe);
    assert(!writes);
    packet(0x11, 288, 2000, 0x7ff);
    assert(size == 288);
    unsigned before_overrun = writes;
    recv(RXCSRP_RxPktRdy | RXCSRP_OverRun, 288);
    assert(writes == before_overrun);
    packet(0x80, 288, 4000, 1);
    assert(writes == before_overrun); /* First post-OverRun packet is quarantined. */
    packet(0x81, 288, 5000, 2);
    assert(size == 3 * 288); /* Conceal both the error and its suspect successor. */
    s32 first = spk_rx_sample(output, 3);
    s32 last = spk_rx_sample(output + 95 * 6, 3);
    assert(first < 0x101010 && first > last);
    assert(last > spk_rx_sample(output + 576, 3));
    assert(!memcmp(output, output + 3, 3)); /* Each channel starts at the correct byte. */

    packet(0x20, 288, 6000, 4);
    assert(size == 288); /* SOF alone cannot prove an elapsed frame. */
    packet(0x21, 288, 8000, 6);
    assert(size == 2 * 288); /* Timed SOF gap is reconstructed. */
    packet(0x22, 288, 9220, 8);
    assert(size == 288); /* SOF alone cannot distinguish a delayed ISR. */
    recv(RXCSRP_RxPktRdy, 577);
    recv(RXCSRP_RxPktRdy, 287);
    recv(RXCSRP_RxPktRdy | RXCSRP_IncompRx, 288);
    unsigned before_incomplete = writes;
    packet(0x23, 288, 11220, 10);
    assert(writes == before_incomplete); /* IncompRx also quarantines one packet. */
    packet(0x24, 288, 12220, 11);
    assert(size == 3 * 288); /* At most two packets of interpolation. */
    recv(RXCSRP_RxPktRdy | RXCSRP_IncompRx, 288);
    packet(0x25, 288, 14220, 13);
    assert(size == 3 * 288); /* Still quarantined. */
    packet(0x26, 288, 16220, 15);
    assert(size == 288); /* No interpolation after idle. */

    uac_speaker_stream_reset_rx(1);
    speaker.samplerate = 44100;
    speaker.bitwidth = 16;
    packet(0x7f, 176, 17000, 14);
    assert(size == 176);
    recv(RXCSRP_RxPktRdy | RXCSRP_DataError, 176);
    memset(dma, 0x80, 180);
    now = 19000;
    sof = 16;
    unsigned before = writes;
    recv(RXCSRP_RxPktRdy, 180);
    assert(writes == before); /* Valid RXCOUNT and CSR do not make the data safe. */
    packet(0xf0, 180, 20000, 17);
    assert(size == 88 * 4 + 180); /* Fractional rate, conceal exactly two packets. */
    assert(spk_rx_sample(output, 2) > spk_rx_sample(output + 87 * 4, 2));
    packet(0xcc, 176, 21000, 18);
    assert(size == 176);

    uac_speaker_stream_reset_rx(1);
    speaker.samplerate = 96000;
    speaker.bitwidth = 24;
    packet(0x10, 576, 0xfffffc17u, 0x7ff);
    assert(size == 576);
    packet(0x11, 576, 1999, 2);
    assert(size == sizeof(output)); /* Three packets of PCM and both clocks wrapped. */
    struct usbpods_uac_rx_diagnostics diag;
    uac_speaker_stream_get_rx_diagnostics(&diag);
    assert(diag.magic == 0x58524155 && diag.resets == 2);
    assert(diag.data_errors == 2 && diag.incomplete_packets == 2);
    assert(diag.overrun_packets == 1 && diag.quarantined_packets == 5);
    assert(diag.oversized_packets == 1 && diag.malformed_packets == 1);
    assert(diag.empty_packets == 1 && diag.reconstructed_frames >= 192);
    assert(diag.min_packet_len == 176 && diag.max_packet_len == 576);
    puts("PASS: single-packet DMA handoff and format-aware USB loss concealment");
}
"""

compiler = next((path for name in ("cc", "clang", "gcc") if (path := shutil.which(name))), None)
if not compiler:
    raise SystemExit("Host C compiler required")

with tempfile.TemporaryDirectory(prefix="usbpods-speaker-rx-") as directory:
    path = Path(directory)
    c_file = path / "test.c"
    executable = path / "test"
    c_file.write_text(fixture + header[diag_start:diag_end] + "\n" + rx_source + tests)
    subprocess.run([compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                    "-DUSBPODS_UAC_CAPTURE=0",
                    str(c_file), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
