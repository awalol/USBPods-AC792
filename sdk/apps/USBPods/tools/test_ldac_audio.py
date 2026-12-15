"""Run the actual LDAC worker, PCM path and A2DP pump with Sony encoding.

SDK task/SRC/radio calls are host models. --mock-wl83-fft also exercises
backend changes and validation fallback; it does not verify board hardware.
"""

import argparse
from pathlib import Path
import re
import shutil
import subprocess


app = Path(__file__).resolve().parents[1]
sdk = app.parents[1]
root = sdk.parent
ldac = app / "third_party/ldac"
out = root / "tmp/ldac-port/audio-test"
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--mock-wl83-fft", action="store_true")
args = parser.parse_args()
cc = shutil.which("gcc") or shutil.which("clang")
if not cc:
    raise SystemExit("A host C compiler is required")
header = re.sub(r"^#include.*$", "", (app / "include/usbpods.h").read_text(), flags=re.M)
source = "\n".join((app / path).read_text(encoding="utf-8")
                   for path in ("audio/ldac_source.c", "audio/audio.c", "audio/codec.c"))
source = re.sub(r'^#include "(app_config.h|system/includes.h|system/spinlock.h|usbpods.h|'
                r'asm/audio_src_base.h|asm/audio_dma_malloc.h)"\n', "", source, flags=re.M)
preamble = r"""
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int16_t s16;
typedef int32_t s32;
typedef int spinlock_t;
typedef unsigned int OS_SEM;
struct sys_event;
#define spin_lock(x) ((void)(x))
#define spin_unlock(x) ((void)(x))
#define MIN(a,b) ((a) < (b) ? (a) : (b))
#define MAX(a,b) ((a) > (b) ? (a) : (b))
#define BIT(n) (1u << (n))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define USBPODS_PCM_BUFFER_BYTES (16 * 1024)
#define USBPODS_LDAC_SOURCE 1
#define USBPODS_LHDC_SOURCE 0
static u32 clock_us;
static u32 jiffies_usec(void) { return clock_us += 50; }
static int os_sem_create(OS_SEM *sem, int count) { *sem = count; return 0; }
static int os_sem_post(OS_SEM *sem) { assert(!*sem); ++*sem; return 0; }
static int os_sem_pend(OS_SEM *sem, int timeout) { abort(); }
static int task_create(void (*entry)(void *), void *arg, const char *name) {
    assert(entry && !arg && !strcmp(name, "usbpods_ldac"));
    return 0;
}
#define AUDIO_SAMPLE_FMT_24BIT 1
#define AUDIO_ONLY_RESAMPLE 1
#define SET_RESAMPLE_TYPE(fmt,type) (((fmt) << 4) | (type))
struct resample_frame { u8 nch; int offset, len, size; void *data; };
struct src_stub { unsigned input_rate, output_rate, fraction; };
static unsigned src_opens, src_closes;
static void *media_dma_malloc(size_t size) { return malloc(size); }
static void media_dma_free(void *p) { free(p); }
static void *audio_src_base_open(u8 channels, int in_rate, int out_rate, u8 type) {
    assert(channels == 2 && type == 0x11 && in_rate != out_rate);
    struct src_stub *src = malloc(sizeof(*src));
    assert(src);
    *src = (struct src_stub){in_rate, out_rate, 0};
    src_opens++;
    return src;
}
static void audio_src_base_close(void *handle) { src_closes++; free(handle); }
static int audio_src_base_frame_resample(void *handle, struct resample_frame *in,
                                        struct resample_frame *out) {
    struct src_stub *src = handle;
    while (in->offset < in->len) {
        unsigned next = src->fraction + src->output_rate;
        if (out->len + (int)(next / src->input_rate * 8) > out->size) break;
        src->fraction = next;
        while (src->fraction >= src->input_rate) {
            memcpy((u8 *)out->data + out->len, (u8 *)in->data + in->offset, 8);
            out->len += 8;
            src->fraction -= src->input_rate;
        }
        in->offset += 8;
    }
    return in->offset;
}
"""
tests = r"""
struct _avdtp_sep_ind { int placeholder; };
const struct _avdtp_sep_ind usbpods_ldac_sep = {0};
static struct a2dp_conn conn;
static struct usbpods_settings settings = {
    .usb_volume = 100, .preferred_codec = USBPODS_CODEC_LDAC,
};
static u32 requested;
static unsigned media_notifications;
static int sdk_capacity = 754;
static u32 expected_timestamp, submitted_frames, submitted_bytes;
static unsigned submitted_packets, send_calls;
static int fail_next, retry_pending;
static u8 rejected[754];
static int rejected_len, rejected_frames;
static u32 rejected_ts;
static int permit_timestamp_gap;
void usbpods_settings_get(struct usbpods_settings *out) { *out = settings; }
static unsigned eq_calls;
void usbpods_equalizer_process(struct usbpods_eq_filter *filter, void *pcm, u32 frames,
                               u32 rate, u8 bits, u8 channels) {
    assert(frames==128 && channels==2 && rate==ldac_config.rate && bits==ldac_config.bits);
    eq_calls++;
}
void usbpods_bt_get(struct usbpods_bt_snapshot *out) { memset(out, 0, sizeof(*out)); }
u32 usbpods_codec_requested_format(u8 codec) {
    return requested ? requested : usbpods_audio_preferred_format();
}
void usbpods_bt_media_ready(void) { media_notifications++; }
struct a2dp_conn *__a2dp_conn_for_addr(const u8 *addr) { return &conn; }
void avdtp_discover_req(struct avdtp *session) { abort(); }
void avdtp_sep_init(struct avdtp *session, int role,
                   const struct _avdtp_sep_ind *callbacks, u8 codec) {
    assert(!role && codec == 11 && callbacks == &usbpods_ldac_sep);
    struct _avdtp_local_sep *sep = &session->local_seps[2];
    sep->callbacks = callbacks; sep->session = session; sep->codec = codec;
}
unsigned sbc_enc_query(void) { abort(); }
int sbc_init(sbc_t *sbc, unsigned long flags, void *priv) { abort(); }
unsigned sbc_encode(sbc_t *sbc, const void *in, size_t len,
                    void *out, size_t cap, unsigned *written) { abort(); }
int bt_get_source_send_a2dp_buf_size(void) { return sdk_capacity; }
static unsigned parse_transport(const u8 *data, unsigned len, u32 rate) {
    unsigned cursor = 0, count = 0;
    while (cursor < len) {
        assert(len - cursor >= 3 && data[cursor] == 0xaa);
        unsigned header = ((unsigned)data[cursor + 1] << 8) | data[cursor + 2];
        assert((header >> 13) == (rate == 44100 ? 0 : rate == 48000 ? 1 : 3));
        assert(((header >> 11) & 3) == 2);
        cursor += 3 + ((header >> 2) & 0x1ff) + 1;
        count++;
    }
    assert(cursor == len);
    return count;
}
int bt_source_a2dp_send_media_packet(void *priv, u8 *data, int len,
                                    int frames, u32 ts) {
    send_calls++;
    assert(!priv && len > 1 && len <= sdk_capacity && len <= 754);
    assert(frames > 0 && frames <= 15 && data[0] == frames);
    assert(parse_transport(data + 1, len - 1, sample_rate) == (unsigned)frames);
    if (retry_pending) {
        assert(len == rejected_len && frames == rejected_frames && ts == rejected_ts);
        assert(!memcmp(data, rejected, len));
        retry_pending = 0;
    }
    if (fail_next) {
        memcpy(rejected, data, len); rejected_len = len;
        rejected_frames = frames; rejected_ts = ts;
        fail_next = 0; retry_pending = 1;
        return -1;
    }
    if (permit_timestamp_gap) {
        assert(ts >= expected_timestamp);
        expected_timestamp = ts;
        permit_timestamp_gap = 0;
    }
    assert(ts == expected_timestamp);
    expected_timestamp += frames * (sample_rate == 96000 ? 256 : 128);
    submitted_frames += frames; submitted_bytes += len - 1; submitted_packets++;
    return 0;
}
static void worker(void) {
    unsigned budget = 0;
    while (ldac_wake) {
        assert(++budget < 10);
        ldac_wake--;
        ldac_work();
    }
}
static void drain(void) {
    for (unsigned i = 0; i < 4; i++) {
        worker();
        usbpods_audio_pump(NULL);
    }
}
static void pcm_chunk(unsigned count, unsigned bits, unsigned position) {
    u8 pcm[2048 * 6];
    assert(count <= 2048);
    unsigned sample_bytes = bits / 8;
    u8 *dest = pcm;
    for (unsigned i = 0; i < count; i++) {
        int full = (1u << (bits - 1)) - 1;
        s32 left = (s32)(full * 0.6 * sin(6.283185307179586 * 997 * (position+i) /
                                        USBPODS_PCM_RATE(usb_format)));
        s32 right = -left / 2;
        for (unsigned ch = 0; ch < 2; ch++) {
            u32 value = ch ? right : left;
            for (unsigned b = 0; b < sample_bytes; b++) *dest++ = value >> (8 * b);
        }
    }
    usbpods_audio_rx(NULL, pcm, count * 2 * sample_bytes);
}
static void configure(u32 rate, u8 bits, u8 quality, u8 mode,
                      u32 input_rate, u8 input_bits) {
    stop_pipeline();
    worker();
    assert(!ldac_active && !ldac_pending && !packet_len && !ldac_count);
    usbpods_codec_clear();
    settings.ldac_quality = quality; settings.encoder_modes = mode;
    sdk_capacity = 754;
    requested = USBPODS_PCM_FORMAT(rate, bits);
    usbpods_audio_usb_format(input_rate, 2, input_bits, 1);
    memset(&conn, 0, sizeof(conn));
    conn.session.core.discovery = 0x0134;
    usbpods_ldac_register(&conn.session, &usbpods_ldac_sep);
    u8 caps[32], len;
    usbpods_ldac_getcap(0, caps, &len, 0);
    usbpods_ldac_select(&conn.session, caps, len);
    assert(conn.session.core.selected == &conn.session.local_seps[2]);
    conn.session.core.selected->seid_flags |= 2;
    submitted_frames = submitted_bytes = submitted_packets = expected_timestamp = 0;
    send_calls = fail_next = retry_pending = permit_timestamp_gap = 0;
    read_pos = write_pos = overflow_bytes = malformed_packets = 0;
    assert(!usbpods_ldac_stream_start((void *)"addr"));
    worker();
    assert(sample_rate == rate && sample_bits == bits && frame_samples == (rate == 96000 ? 256 : 128));
    assert(ldac_config.quality == quality && ldac_config.mode == mode);
    assert(usbpods_audio_streaming() && usbpods_ldac_active_mode() == mode + 1);
    assert(pcm_capacity == 32768);
    struct usbpods_audio_snapshot live;
    usbpods_audio_get(&live);
    u32 expected_bitrate = (rate == 44100 ? 303000 : 330000) * (3 - quality);
    assert(live.codec == USBPODS_CODEC_LDAC && live.active && live.streaming);
    if (live.rate != rate || live.bits != bits || live.bitrate != expected_bitrate)
        printf("snapshot actual %u/%u/%u expected %u/%u/%u\n",
               live.rate,live.bits,live.bitrate,rate,bits,expected_bitrate);
    assert(live.rate == rate && live.bits == bits && live.bitrate == expected_bitrate);
    assert(live.frame_samples == frame_samples && !live.fallback);
}
static void stream_test(u32 rate, u8 bits, u8 quality, u8 mode) {
    configure(rate, bits, quality, mode, rate, bits);
    for (unsigned tick = 0; tick < 64; tick++) {
        pcm_chunk(128, bits, tick * 128);
        drain();
    }
    assert(submitted_packets && submitted_frames >= (rate == 96000 ? 24 : 48));
    assert(!ldac_error && !overflow_bytes && !malformed_packets && media_notifications);
    assert(expected_timestamp == submitted_frames * frame_samples);
    assert(write_pos - read_pos < 128u * usb_frame_bytes);
    printf("stream %uHz/%ubit quality=%u backend=%u: %u packets, %u frames\n",
           rate, bits, quality, mode, submitted_packets, submitted_frames);
}
static void retry_and_epochs(void) {
    configure(96000, 24, 0, 0, 96000, 24);
    /* Fill both queue slots, then reject submission. The worker and queue may
     * progress independently while the exact rejected payload remains held. */
    pcm_chunk(2048, 24, 0);
    worker();
    assert(ldac_count == 2);
    fail_next = 1;
    usbpods_audio_pump(NULL);
    assert(retry_pending && packet_len && backpressure);
    u32 held_ts = timestamp;
    worker();
    assert(timestamp == held_ts && packet_len);
    usbpods_audio_pump(NULL);
    assert(!retry_pending && expected_timestamp > held_ts);
    drain();
    assert(!overflow_bytes && !ldac_error);

    /* Disabling USB queues no stale encoded data. Re-enable resets libldac's
     * partial internal transport packet through the input epoch. */
    pcm_chunk(512, 24, 2048); worker();
    fail_next = 1; usbpods_audio_pump(NULL);
    assert(packet_len && retry_pending);
    u32 previous = input_epoch;
    usbpods_audio_usb_format(96000, 2, 24, 0);
    assert(input_epoch == previous + 1 && !ldac_count && !read_pos && !write_pos);
    worker();
    unsigned sent = submitted_packets;
    usbpods_audio_pump(NULL);
    assert(submitted_packets == sent);
    retry_pending = 0; fail_next = 0; permit_timestamp_gap = 1;
    usbpods_audio_usb_format(96000, 2, 24, 1);
    drain();
    assert(!packet_len && !ldac_count && !ldac_error);
    for (unsigned i = 0; i < 16; i++) { pcm_chunk(128,24,i*128); drain(); }
    assert(submitted_packets > sent);

    /* STOP before the worker takes ownership, immediate START, and repeated
     * START must destroy pending encoders and clear transport/PCM queues. */
    stop_pipeline(); worker();
    assert(!usbpods_audio_streaming() && !usbpods_ldac_active_mode());
    assert(!usbpods_ldac_stream_start((void *)"addr") && ldac_pending);
    stop_pipeline();
    assert(!ldac_pending && !ldac_active);
    assert(!usbpods_ldac_stream_start((void *)"addr") && ldac_pending);
    assert(!usbpods_ldac_stream_start((void *)"addr") && ldac_pending);
    worker();
    assert(!ldac_pending && !ldac_error && !packet_len && !ldac_count);
    stop_pipeline(); worker();
}
static void format_conversion(void) {
    unsigned before = src_opens;
    configure(96000, 24, 2, 0, 44100, 16);
    for (unsigned i = 0; i < 64; i++) { pcm_chunk(128,16,i*128); drain(); }
    assert(submitted_packets && src_opens > before && !ldac_error && !overflow_bytes);
    /* Live USB rate/depth changes clear the source model and private input
     * while the AVDTP rate is held until the BT state machine reconnects. */
    before = src_closes;
    permit_timestamp_gap = 1;
    usbpods_audio_usb_format(48000,2,24,1);
    drain();
    assert(src_closes > before);
    for (unsigned i = 0; i < 64; i++) { pcm_chunk(128,24,i*128); drain(); }
    assert(submitted_packets && !ldac_error && !overflow_bytes);
    configure(48000,16,1,0,48000,24);
    for (unsigned i = 0; i < 64; i++) { pcm_chunk(128,24,i*128); drain(); }
    assert(submitted_packets && !ldac_error && !overflow_bytes);
}
int main(void) {
    setbuf(stdout, NULL);
    usbpods_audio_init();
    assert(ldac_task_ready);
    const u32 rates[] = {44100,48000,96000};
    for (unsigned r = 0; r < ARRAY_SIZE(rates); r++)
        for (u8 bits = 16; bits <= 24; bits += 8)
            for (u8 quality = 0; quality < 3; quality++)
                stream_test(rates[r], bits, quality, 0);
    assert(eq_calls);
    retry_and_epochs();
    format_conversion();
    configure(48000,16,0,0,48000,16);
    sdk_capacity = 330; /* One HQ transport frame requires 330 + media byte. */
    assert(usbpods_ldac_stream_start((void *)"addr") < 0);
    assert(!ldac_active && !usbpods_audio_streaming());
#ifdef USBPODS_LDAC_HW_FFT
    stream_test(48000,16,0,1);
    stream_test(96000,24,2,1);
    model_broken(1);
    settings.encoder_modes = 1; sdk_capacity = 754;
    assert(!usbpods_ldac_stream_start((void *)"addr")); worker();
    assert(usbpods_ldac_active_mode() == 1 && ldac_config.mode == 1);
    model_broken(0);
#else
    settings.encoder_modes = 1; sdk_capacity = 754;
    assert(usbpods_ldac_stream_start((void *)"addr") < 0);
#endif
    stop_pipeline(); worker();
    puts("PASS: real LDAC PCM/worker, transport framing, RTP timestamps, retry, lifecycle, quality and format epochs (host models)");
    return 0;
}
"""

if args.mock_wl83_fft:
    from test_ldac_encoder import MODEL
    preamble += MODEL

out.mkdir(parents=True, exist_ok=True)
variant = "fft-model" if args.mock_wl83_fft else "software"
probe = out / (variant + ".c")
probe.write_text("\n".join((preamble, header, source, tests)), encoding="utf-8")
exe = out / (variant + ".exe")
flags = ["-std=c11", "-O2", "-fwrapv", f"-I{sdk / 'include_lib/media'}",
         f"-I{ldac / 'inc'}", f"-I{ldac / 'src'}"]
if args.mock_wl83_fft:
    flags += ["-DUSBPODS_LDAC_HW_FFT=1"]
subprocess.run([cc, *flags, probe, app / "audio/ldac_encoder.c",
                ldac / "src/ldaclib.c", ldac / "src/ldacBT.c",
                "-lm", "-o", exe], check=True)
subprocess.run([exe], check=True)
