"""Run the actual PCM/resampler/packet pump on a host with SDK I/O stubs.

This checks application data flow, not the closed-source SBC codec or radio.
Requires a host C compiler (cc, gcc or clang).
"""
from pathlib import Path
import shutil
import subprocess
import tempfile
import re

app = Path(__file__).resolve().parents[1]
sdk = app.parents[1]
compiler = next((shutil.which(name) for name in ("gcc", "clang", "cc") if shutil.which(name)), None)
if not compiler:
    raise SystemExit("A host C compiler is required")

source = (app / "audio/audio.c").read_text()
source += "\n" + (app / "audio/codec.c").read_text()
for header in ("app_config.h", "system/includes.h", "system/spinlock.h", "usbpods.h"):
    source = source.replace(f'#include "{header}"', "")

preamble = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int16_t s16;
typedef int32_t s32;
typedef int spinlock_t;
struct sys_event;
#define spin_lock(x) ((void)(x))
#define spin_unlock(x) ((void)(x))
#define MIN(a,b) ((a) < (b) ? (a) : (b))
#define USBPODS_PCM_BUFFER_BYTES (16 * 1024)
#define BIT(n) (1u << (n))
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
"""

header = re.sub(r'^#include.*$', '', (app / "include/usbpods.h").read_text(), flags=re.M)

tests = r"""
void usbpods_settings_get(struct usbpods_settings *out) {
    memset(out, 0, sizeof(*out));
    out->usb_volume = 100;
}
void usbpods_bt_get(struct usbpods_bt_snapshot *out) {
    memset(out, 0, sizeof(*out));
    strcpy(out->name, "test headphones");
}
static int mtu = 754;
static int fail_on_call;
static int send_calls;
static unsigned int stub_frame_len = 120;
static unsigned int encoded_samples_total;
static unsigned int sent_frames_total;
static unsigned int packets_total;
static int last_pcm_sample;
static u32 expected_timestamp;

unsigned int sbc_enc_query(void) { return 8192; }
int sbc_init(sbc_t *sbc, unsigned long flags, void *priv) {
    memset(sbc, 0, sizeof(*sbc));
    sbc->priv = priv;
    return 0;
}
unsigned int sbc_encode(sbc_t *sbc, const void *input, size_t len,
                       void *output, size_t capacity, unsigned int *written) {
    unsigned int channels = sbc->mode == SBC_MODE_MONO ? 1 : 2;
    assert(len == frame_samples * channels * 2);
    assert(capacity >= stub_frame_len);
    last_pcm_sample = ((const s16 *)input)[len / 2 - 1];
    encoded_samples_total += len / channels / 2;
    memset(output, 0x9c, stub_frame_len);
    *written = stub_frame_len;
    return len;
}
int bt_get_source_send_a2dp_buf_size(void) { return mtu; }
int bt_source_a2dp_send_media_packet(void *priv, u8 *data, int len,
                                    int frames, u32 ts) {
    if (++send_calls == fail_on_call) return -1;
    assert(len <= mtu && (unsigned int)len == frames * stub_frame_len);
    assert(ts == expected_timestamp);
    expected_timestamp += frames * frame_samples;
    sent_frames_total += frames;
    packets_total++;
    return 0;
}
static void reset_test(int frequency, int blocks, int subbands, int mono) {
    sbc_t cfg = {0};
    cfg.frequency = frequency;
    cfg.blocks = blocks;
    cfg.subbands = subbands;
    cfg.mode = mono ? SBC_MODE_MONO : SBC_MODE_JOINT_STEREO;
    cfg.bitpool = 35;
    read_pos = write_pos = overflow_bytes = input_epoch = pump_epoch = 0;
    malformed_packets = sent_packets = backpressure = idle_drop_bytes = 0;
    encoded_samples_total = sent_frames_total = packets_total = expected_timestamp = 0;
    send_calls = fail_on_call = 0;
    mtu = 754;
    stub_frame_len = 120;
    usbpods_audio_volume(100, 100);
    usbpods_audio_software_volume(100);
    usbpods_audio_usb_format(48000, 2, 16, 1);
    assert(a2dp_sbc_encoder_init(&cfg) == 0);
}
static void rate_test(int frequency, unsigned int expected, int blocks, int subbands, int mono) {
    reset_test(frequency, blocks, subbands, mono);
    s16 input[96];
    for (int i = 0; i < 96; i++) input[i] = 1000;
    for (int ms = 0; ms < 1000; ms++) {
        usbpods_audio_rx(NULL, input, sizeof(input));
        if (ms % 5 == 4) usbpods_audio_pump(NULL);
    }
    for (int i = 0; i < 30; i++) usbpods_audio_pump(NULL);
    assert(encoded_samples_total + pcm_samples == expected);
    assert(write_pos == read_pos);
    assert(overflow_bytes == 0);
    assert(abs(last_pcm_sample - 1000) <= 2);
}
int main(void) {
    for (int blocks = 0; blocks <= 3; blocks++) {
        for (int subbands = 0; subbands <= 1; subbands++) {
            rate_test(SBC_FREQ_48000, 48000, blocks, subbands, 0);
            rate_test(SBC_FREQ_44100, 44100, blocks, subbands, 0);
            rate_test(SBC_FREQ_32000, 32000, blocks, subbands, 1);
            rate_test(SBC_FREQ_16000, 16000, blocks, subbands, 1);
        }
    }
    reset_test(SBC_FREQ_48000, SBC_BLK_16, SBC_SB_8, 0);
    mtu = 180; /* One encoded frame per packet. */
    fail_on_call = 2;
    s16 input[1024];
    for (int i = 0; i < 1024; i++) input[i] = 1000;
    usbpods_audio_rx(NULL, input, sizeof(input));
    usbpods_audio_pump(NULL);
    assert(encoded_len == stub_frame_len); /* Encoded frame survives failed flush. */
    assert(packet_len == stub_frame_len);
    usbpods_audio_pump(NULL);
    assert(sent_frames_total == 4 && encoded_samples_total == 512);
    assert(encoded_len == 0 && packet_len == 0);
    assert(backpressure == 1);

    reset_test(SBC_FREQ_48000, SBC_BLK_16, SBC_SB_8, 0);
    usbpods_audio_volume(0, 0);
    usbpods_audio_rx(NULL, input, sizeof(input));
    usbpods_audio_pump(NULL);
    assert(last_pcm_sample == 0);
    usbpods_audio_volume(50, 50);
    usbpods_audio_rx(NULL, input, sizeof(input));
    usbpods_audio_pump(NULL);
    assert(last_pcm_sample == 500);
    usbpods_audio_usb_format(48000, 2, 16, 1); /* discard earlier partial frame */
    expected_timestamp = 0;
    usbpods_audio_software_volume(50);
    usbpods_audio_rx(NULL, input, sizeof(input));
    usbpods_audio_pump(NULL);
    assert(last_pcm_sample == 250); /* host volume and persistent USB gain compose */
    usbpods_audio_usb_format(48000, 2, 16, 1);
    expected_timestamp = 0;
    usbpods_audio_software_volume(0);
    usbpods_audio_rx(NULL, input, sizeof(input));
    usbpods_audio_pump(NULL);
    assert(last_pcm_sample == 0);
    usbpods_audio_software_volume(100);
    u32 before = write_pos;
    usbpods_audio_rx(NULL, input, 3);
    assert(write_pos == before && malformed_packets == 1);
    for (int i = 0; i < 10; i++) usbpods_audio_rx(NULL, input, sizeof(input));
    assert(write_pos - read_pos == USBPODS_PCM_BUFFER_BYTES);
    assert((read_pos & 3) == 0 && overflow_bytes > 0);
    usbpods_audio_usb_format(96000, 2, 16, 1);
    usbpods_audio_rx(NULL, input, sizeof(input));
    assert(write_pos == 0 && !usbpods_audio_streaming());
    a2dp_sbc_encoder_init(NULL);
    assert(!codec_active);
    usbpods_audio_usb_format(48000, 2, 16, 1);
    for (int i = 0; i < 100; i++) usbpods_audio_rx(NULL, input, sizeof(input));
    assert(write_pos == 0 && read_pos == 0);
    assert(idle_drop_bytes == 100 * sizeof(input));
    assert(sample_rate == 0);
    sbc_t cfg = {0};
    cfg.frequency = SBC_FREQ_48000;
    cfg.blocks = SBC_BLK_16;
    cfg.subbands = SBC_SB_8;
    cfg.mode = SBC_MODE_JOINT_STEREO;
    cfg.bitpool = 35;
    assert(a2dp_sbc_encoder_init(&cfg) == 0);
    assert(write_pos == 0 && read_pos == 0);
    usbpods_audio_rx(NULL, input, sizeof(input));
    assert(write_pos - read_pos == sizeof(input));
    a2dp_sbc_encoder_init(NULL);
    usbpods_audio_rx(NULL, input, sizeof(input));
    assert(write_pos == 0 && read_pos == 0);
    puts("PASS: 32 SBC format/rate combinations, sample counts, gain/mute, "
         "MTU/backpressure retention, overflow, invalid USB format and idle PCM discard");
    free(encoder_storage);
    return 0;
}
"""

with tempfile.TemporaryDirectory(prefix="usbpods-audio-test-") as directory:
    directory = Path(directory)
    test_c = directory / "test.c"
    test_c.write_text(preamble + header + source + tests)
    executable = directory / "test.exe"
    subprocess.run([compiler, "-std=c11", "-O2", "-Wall", "-Wextra",
                    "-Wno-unused-parameter", "-I", str(app / "audio"),
                    "-I", str(sdk / "include_lib/media"),
                    str(test_c), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
