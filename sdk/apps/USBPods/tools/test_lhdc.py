"""Exercise the LHDC V5 Source selection and separate encoder/media pumps.

Pass the reference ESP32 repository's external/lhdc-v5 directory to also
decode every packet with its decoder. --mock-wl83-fft models the SDK FFT ABI
with an unnormalized DFT and signed 29-bit output wrapping.
"""

import argparse
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


app = Path(__file__).resolve().parents[1]
sdk = app.parents[1]
encoder = app / "third_party/lhdcv5"
cc = shutil.which("gcc") or shutil.which("clang")
if not cc:
    raise SystemExit("A host C compiler is required")
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("decoder", type=Path, nargs="?")
parser.add_argument("--mock-wl83-fft", action="store_true")
args = parser.parse_args()

sources = ["audio/lhdc_source.c", "audio/audio.c", "audio/codec.c"]
combined = "\n".join((app / src).read_text(encoding="utf-8") for src in sources)
combined = re.sub(r'^#include "(app_config.h|system/includes.h|system/spinlock.h|usbpods.h)"\n',
                  "", combined, flags=re.M)
combined = re.sub(r'^#include "asm/audio_(src_base|dma_malloc).h"\n', "", combined, flags=re.M)
header = re.sub(r"^#include.*$", "", (app / "include/usbpods.h").read_text(), flags=re.M)
preamble = r"""
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef VERIFY_DECODE
#include "lhdc_dec.h"
#endif
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int16_t s16;
typedef int32_t s32;
typedef int spinlock_t;
typedef unsigned int OS_SEM;
static int os_sem_create(OS_SEM *sem, int count) { *sem = count; return 0; }
static int os_sem_post(OS_SEM *sem) { assert(!*sem); ++*sem; return 0; }
static int os_sem_pend(OS_SEM *sem, int timeout) { abort(); }
static int task_create(void (*entry)(void *), void *arg, const char *name)
{
    assert(entry && !arg && !strcmp(name, "usbpods_lhdc"));
    return 0;
}
struct sys_event;
#define spin_lock(x) ((void)(x))
#define spin_unlock(x) ((void)(x))
#define MIN(a,b) ((a) < (b) ? (a) : (b))
#define MAX(a,b) ((a) > (b) ? (a) : (b))
#define BIT(n) (1u << (n))
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define USBPODS_PCM_BUFFER_BYTES (16 * 1024)
#define USBPODS_LHDC_SOURCE 1
static unsigned long jiffies_usec(void) { return 0; }
#define AUDIO_SAMPLE_FMT_24BIT 1
#define AUDIO_ONLY_RESAMPLE 1
#define SET_RESAMPLE_TYPE(fmt, type) (((fmt) << 4) | (type))
struct resample_frame { u8 nch; int offset, len, size; void *data; };
static void *media_dma_malloc(size_t size) { return malloc(size); }
static void media_dma_free(void *p) { free(p); }
static void *audio_src_base_open(u8 ch, int in, int out, u8 type) { abort(); }
static void audio_src_base_close(void *src) { abort(); }
static int audio_src_base_frame_resample(void *src, struct resample_frame *in,
                                         struct resample_frame *out) { abort(); }
"""

tests = r"""
#ifdef USBPODS_LHDC_HW_FFT
#include "lhdcv5_int.h"
static unsigned int fft_calls;
static int fft_bad_direction;

static int wl83_wrap(double value)
{
    int64_t rounded = (int64_t)round(value);
    uint32_t bits = (uint32_t)rounded & 0x1fffffffu;
    return (int)(bits ^ 0x10000000u) - 0x10000000;
}

void hw_fft_run(unsigned int config, const int *in, int *out)
{
    const int nfft = (config >> 16) & 0xfff;
    assert((nfft == 120 && config == 0x20783300u) ||
           (nfft == 240 && config == 0x20f03410u));
    assert(in != out);
    fft_calls++;
    int64_t magnitude = 0;
    for (int i = 0; i < 2 * nfft; i++) magnitude += llabs(in[i]);
    assert(magnitude <= (1 << 27) + 2 * nfft);
    for (int k = 0; k < nfft; k++) {
        double angle = (fft_bad_direction ? 1 : -1) * 2 * 3.141592653589793 * k / nfft;
        double step_r = cos(angle), step_i = sin(angle), wr = 1, wi = 0;
        double re = 0, im = 0;
        for (int j = 0; j < nfft; j++) {
            re += in[2 * j] * wr - in[2 * j + 1] * wi;
            im += in[2 * j] * wi + in[2 * j + 1] * wr;
            double next_wr = wr * step_r - wi * step_i;
            wi = wi * step_r + wr * step_i;
            wr = next_wr;
        }
        out[2 * k] = wl83_wrap(re);
        out[2 * k + 1] = wl83_wrap(im);
    }
}

static void verify_fft_fallback(void)
{
    lv5e_fft_state_t fft;
    lv5e_complex_t in[120], out[120];
    lv5e_fft_reset(&fft, 120, 0);
    fft_bad_direction = 1;
    lv5e_fft_check_hw(&fft, in, out);
    assert(!fft.hw_reciprocal_q31);
    unsigned int probe_calls = fft_calls;
    in[0].r = 12000;
    lv5e_fft(&fft, in, out);
    assert(fft_calls == probe_calls && abs(out[0].r - 100) < 5);
    fft_bad_direction = 0;
}
#endif

u32 usbpods_codec_requested_format(u8 codec) { return usbpods_audio_preferred_format(); }
struct _avdtp_sep_ind { int placeholder; };
const struct _avdtp_sep_ind usbpods_lhdc_sep = {0};
static struct a2dp_conn conn;
static struct usbpods_settings cfg = {.usb_volume = 100, .lhdc_rate = USBPODS_LHDC_RATE_256};
static unsigned int discoveries;

void usbpods_settings_get(struct usbpods_settings *out) { *out = cfg; }
void usbpods_bt_get(struct usbpods_bt_snapshot *out) { memset(out, 0, sizeof(*out)); }
struct a2dp_conn *__a2dp_conn_for_addr(const u8 *addr) { return &conn; }
void avdtp_discover_req(struct avdtp *session) { discoveries++; }
void avdtp_sep_init(struct avdtp *session, int role,
                   const struct _avdtp_sep_ind *callbacks, u8 codec)
{
    assert(!role && codec == SDK_LHDC_V5);
    struct _avdtp_local_sep *sep = &session->local_seps[1];
    sep->callbacks = callbacks;
    sep->session = session;
    sep->codec = codec;
}
unsigned int sbc_enc_query(void) { abort(); }
int sbc_init(sbc_t *sbc, unsigned long flags, void *priv) { abort(); }
unsigned int sbc_encode(sbc_t *sbc, const void *in, size_t len,
                       void *out, size_t capacity, unsigned int *written) { abort(); }
static int sdk_capacity = 646;
int bt_get_source_send_a2dp_buf_size(void) { return sdk_capacity; }

static unsigned int sent_frames, sent_payloads, sent_bytes, retries;
static u8 failed_payload[754];
static int failed_len;

/* Step the worker independently of the btstack pump. */
static void run_encoding_task(void)
{
    while (lhdc_wake) {
        lhdc_wake--;
        lhdc_work();
    }
}
#ifdef VERIFY_DECODE
static lhdc_decoder_t *decoder;
static int audible;
/* Diagnostic variables provided by the ESP32 decoder's host harness. */
int g_nzc_formula;
int g_pkframe;
#endif

int bt_source_a2dp_send_media_packet(void *priv, u8 *data, int len,
                                    int frames, u32 ts)
{
    assert(len > 2 && len <= sdk_capacity);
    assert(frames > 0 && frames <= 2);
    assert(data[0] == frames * 4);
    assert(data[1] == (u8)sent_payloads);
    assert(ts == sent_frames * frame_samples);
    if (sent_payloads == 2 && !retries) {
        retries++;
        failed_len = len;
        memcpy(failed_payload, data, len);
        return -1;
    }
    if (sent_payloads == 2) {
        assert(failed_len == len && !memcmp(failed_payload, data, len));
    }
#ifdef VERIFY_DECODE
    size_t offset = 2;
    for (int i = 0; i < frames; i++) {
        union { s16 s16_samples[960]; s32 s24_samples[960]; } output;
        size_t consumed = 0;
        u32 generated = 0;
        lhdc_dec_frame_info_t info;
        assert(offset < (size_t)len);
        lhdc_dec_ret_t ret = lhdc_dec_decode_frame(decoder, data + offset,
            len - offset, &output, frame_samples, &consumed, &generated, &info);
        assert(ret == LHDC_DEC_OK && generated == frame_samples && consumed);
        assert(info.sample_rate == sample_rate && info.channels == 2);
        for (unsigned int j = 0; j < frame_samples * 2; j++) {
            int decoded = sample_bits == 24 ? output.s24_samples[j] >> 8 : output.s16_samples[j];
            if (abs(decoded) > 500) audible = 1;
        }
        offset += consumed;
    }
    assert(offset == (size_t)len);
#endif
    sent_frames += frames;
    sent_payloads++;
    sent_bytes += len - 2;
    return 0;
}

static unsigned int verify_stream(u32 bitrate)
{
    sent_frames = sent_payloads = sent_bytes = retries = 0;
    u32 format = usbpods_lhdc_source_format(NULL);
    unsigned int rate = USBPODS_PCM_RATE(format), bits = USBPODS_PCM_BITS(format);
    usbpods_audio_usb_format(rate, 2, bits, 1);
#ifdef VERIFY_DECODE
    lhdc_dec_config_t dec_config = {rate, bits, 5, 2, (uint16_t)(sdk_capacity - 2), 0};
    void *workspace = malloc(lhdc_dec_get_workspace_size(rate, 5));
    assert(workspace);
    decoder = lhdc_dec_init(workspace, &dec_config);
    assert(decoder);
    audible = 0;
#endif
    assert(!usbpods_lhdc_stream_start(NULL));
#ifdef USBPODS_LHDC_HW_FFT
    unsigned int probe_calls = fft_calls;
    assert(lhdcv5_enc_uses_hw_fft(lhdc_pending));
#endif
    for (unsigned int f = 0; f < 80; f++) {
        u8 pcm[2880], *dest = pcm;
        for (unsigned int i = 0; i < frame_samples; i++) {
            s32 val = (s32)(12000 * sin(2.0 * 3.141592653589793 * 440 * (f * frame_samples + i) / rate));
            if (bits == 24) val *= 256;
            for (int ch = 0; ch < 2; ch++, val /= 2) {
                for (unsigned int b = 0; b < bits / 8; b++) *dest++ = (u32)val >> (b * 8);
            }
        }
        usbpods_audio_rx(NULL, pcm, dest - pcm);
        run_encoding_task();
        usbpods_audio_pump(NULL);
    }
#ifdef USBPODS_LHDC_HW_FFT
    assert(fft_calls > probe_calls);
#endif
    assert(retries == 1 && sent_frames >= 78 && sent_frames <= 80 && !overflow_bytes);
    if (bitrate >= 900000) assert(sent_frames == sent_payloads);
    struct usbpods_audio_snapshot live;
    usbpods_audio_get(&live);
    assert(live.codec == USBPODS_CODEC_LHDC && live.bitrate == bitrate && live.streaming);
    assert(live.rate == rate && live.bits == bits && live.frame_samples == (rate == 96000 ? 480 : 240));
    a2dp_sbc_encoder_init(NULL);
    run_encoding_task();
    assert(!usbpods_audio_streaming());
#ifdef VERIFY_DECODE
    assert(audible);
    lhdc_dec_free_window();
    free(workspace);
#endif
    printf("%u Hz/%u-bit, %u kbps: %u frames in %u packets (%u encoded bytes)\n",
           rate, bits, bitrate / 1000, sent_frames, sent_payloads, sent_bytes);
    return sent_bytes;
}

static void verify_worker_lifecycle(void)
{
    u8 pcm[2880] = {0};
    u32 format = usbpods_lhdc_source_format(NULL);
    u32 rate = USBPODS_PCM_RATE(format), bits = USBPODS_PCM_BITS(format);
    usbpods_audio_usb_format(rate, 2, bits, 1);
    assert(!usbpods_lhdc_stream_start(NULL));
    unsigned int length = frame_samples * 2 * (bits / 8);
    unsigned int original_packets = sent_payloads;
    usbpods_audio_rx(NULL, pcm, length);
    usbpods_audio_pump(NULL);
    assert(sent_payloads == original_packets && !lhdc_count);
    for (unsigned int i = 0; i < 4; i++) usbpods_audio_rx(NULL, pcm, length);
    run_encoding_task();
    assert(lhdc_count == LHDC_QUEUE_DEPTH && write_pos > read_pos);

    /* An input epoch discards both queued media and incomplete PCM. */
    usbpods_audio_usb_format(rate, 2, bits, 0);
    run_encoding_task();
    usbpods_audio_pump(NULL);
    assert(!lhdc_count && sent_payloads == original_packets && !usbpods_audio_streaming());

    /* STOP followed immediately by START replaces a handoff before the
     * worker can claim it, including when it still owns the older encoder. */
    assert(!usbpods_lhdc_stream_start(NULL));
    assert(!usbpods_lhdc_stream_start(NULL));
    usbpods_audio_usb_format(rate, 2, bits, 1);
    assert(lhdc_pending && !lhdc_count);
    run_encoding_task();
    assert(usbpods_audio_streaming() && !lhdc_count);
    a2dp_sbc_encoder_init(NULL);
    run_encoding_task();
    assert(!lhdc_pending && !lhdc_count && !usbpods_audio_streaming());
}

int main(void)
{
#ifdef USBPODS_LHDC_HW_FFT
    verify_fft_fallback();
#endif
    struct avdtp *session = &conn.session;
    struct _avdtp_local_sep *sbc = &session->local_seps[0];
    struct _avdtp_local_sep *lhdc = &session->local_seps[1];
    session->core.selected = sbc;
    session->core.discovery = 0x0134;
    session->core.remote_index = 1;
    u8 cap[24];
    u8 cap_len;
    usbpods_lhdc_getcap(0, cap, &cap_len, 0);
    assert(cap_len == 17);
    assert(cap[12] == 0x34 && cap[13] == 0x86);
    cfg.preferred_codec = USBPODS_CODEC_SBC;
    usbpods_lhdc_register(session, &usbpods_lhdc_sep);
    assert(!lhdc->callbacks);
    cfg.preferred_codec = USBPODS_CODEC_LHDC;
    cfg.codec_dis = BIT(USBPODS_CODEC_LHDC);
    usbpods_lhdc_register(session, &usbpods_lhdc_sep);
    assert(!lhdc->callbacks);
    cfg.codec_dis = 0;
    usbpods_lhdc_register(session, &usbpods_lhdc_sep);
    assert(lhdc->callbacks);
    cfg.lhdc_rate = USBPODS_LHDC_RATE_400; /* After AVDTP session creation. */
    usbpods_lhdc_select(session, cap, cap_len - 1);
    assert(session->core.selected == sbc);
    cap[12] = 1;  /* 192 kHz only. */
    usbpods_lhdc_select(session, cap, cap_len);
    assert(session->core.selected == sbc);
    cap[12] = 0x30;  /* 44.1 or 48 kHz. */
    cap[13] = 0x54;  /* Remote permits 160–400 kbps. */
    usbpods_lhdc_select(session, cap, cap_len);
    assert(session->core.selected == lhdc && session->core.remote_index == 3);
    assert(lhdc->config[10] == 0x10 && lhdc->config[11] == 0x94);
    assert(!usbpods_lhdc_source_bitrate(NULL) && !usbpods_lhdc_source_target(NULL));
    lhdc->seid_flags |= 2;  /* SET_CONFIGURATION accepted. */
    assert(usbpods_lhdc_source_bitrate(NULL) == 256000);
    assert(usbpods_lhdc_source_target(NULL) == USBPODS_LHDC_RATE_256);
    usbpods_lhdc_getconf(lhdc, cap, &cap_len);
    assert(cap[12] == 0x10);
    u8 media_codec = 0;
    usbpods_lhdc_media_open(session, &media_codec);
    assert(media_codec == 12);
    assert(usbpods_codec_supported_mask() == 0x22);
    u8 err[2];
    cap[12] = 0x30;
    assert(!usbpods_lhdc_setconf(lhdc, cap, cap_len, NULL, err));
    assert(err[0] == 0xff && err[1] == 0x29);
    cap[12] = 0x10;
    assert(usbpods_lhdc_setconf(lhdc, cap, cap_len, NULL, err));

    usbpods_audio_init();
    usbpods_audio_usb_format(48000, 2, 16, 1);
    unsigned int bytes_256 = verify_stream(256000);

    /* With the original target, a sink floor of 400 keeps LHDC at 400. */
    session->core.discovery = 0x0134;
    lhdc->seid_flags &= ~2;
    cap[13] = 0xd4;
    usbpods_lhdc_select(session, cap, cap_len);
    assert(session->core.selected == lhdc && lhdc->config[11] == 0xd4);
    lhdc->seid_flags |= 2;
    assert(usbpods_lhdc_source_bitrate(NULL) == 400000);
    assert(usbpods_lhdc_source_target(NULL) == USBPODS_LHDC_RATE_256);

    /* Reconnect with target 400, even with a lower sink floor. A new
     * preference saved after registration still cannot change this session. */
    memset(session, 0, sizeof(*session));
    usbpods_lhdc_register(session, &usbpods_lhdc_sep);
    cfg.lhdc_rate = USBPODS_LHDC_RATE_256;
    session->core.discovery = 0x0134;
    cap[13] = 0x84; /* min 256; max 1000 (zero encoding). */
    usbpods_lhdc_select(session, cap, cap_len);
    assert(session->core.selected == lhdc && lhdc->config[11] == 0xd4);
    assert(!usbpods_lhdc_source_bitrate(NULL));
    lhdc->seid_flags |= 2;
    assert(usbpods_lhdc_source_target(NULL) == USBPODS_LHDC_RATE_400);
    unsigned int bytes_400 = verify_stream(400000);
    assert(bytes_400 > bytes_256);

    /* Request the highest preset from sinks with each of the four caps. */
    const u8 peer_max[] = {0x10, 0x20, 0x30, 0x00};
    const u32 expected_bps[] = {400000, 500000, 900000, 1000000};
    unsigned int previous = bytes_400;
    for (unsigned int i = 0; i < ARRAY_SIZE(peer_max); i++) {
        memset(session, 0, sizeof(*session));
        cfg.lhdc_rate = USBPODS_LHDC_RATE_1000;
        usbpods_lhdc_register(session, &usbpods_lhdc_sep);
        session->core.discovery = 0x0134;
        cap[13] = 0x44 | peer_max[i];
        usbpods_lhdc_select(session, cap, cap_len);
        assert(session->core.selected == lhdc && lhdc->config[11] == (0xc4 | peer_max[i]));
        lhdc->seid_flags |= 2;
        assert(usbpods_lhdc_source_bitrate(NULL) == expected_bps[i]);
        if (i > 0) {
            unsigned int bytes = verify_stream(expected_bps[i]);
            assert(bytes > previous);
            previous = bytes;
        }
    }
    sdk_capacity = 602;
    assert(verify_stream(900000) > bytes_400); /* Link MTU excludes a 1000 kbps frame. */
    sdk_capacity = 400;
    assert(verify_stream(500000) > bytes_400);
    assert(!usbpods_lhdc_stream_bitrate(NULL, 200)); /* Below accepted 400 kbps minimum. */

    lhdc->seid_flags &= ~2;
    session->core.command = AVDTP_SET_CONFIGURATION;
    usbpods_lhdc_retry_sbc(session, AVDTP_SET_CONFIGURATION);
    assert(discoveries == 1 && !session->core.selected);
    usbpods_lhdc_select(session, cap, cap_len);
    assert(!session->core.selected);
    sdk_capacity = 646;
    const u32 formats[] = {USBPODS_PCM_FORMAT(44100, 24), USBPODS_PCM_FORMAT(96000, 24)};
    const u32 extra_bps[] = {240000, 256000};
    for (unsigned int i = 0; i < ARRAY_SIZE(formats); i++) {
        memset(session, 0, sizeof(*session));
        cfg.lhdc_rate = USBPODS_LHDC_RATE_256;
        usbpods_lhdc_register(session, &usbpods_lhdc_sep);
        session->core.discovery = 0x0134;
        usbpods_audio_usb_format(USBPODS_PCM_RATE(formats[i]), 2, USBPODS_PCM_BITS(formats[i]), 1);
        usbpods_lhdc_getcap(0, cap, &cap_len, 0);
        cap[12] = 0x10; /* First SEP can only supply 48 kHz, S16. */
        cap[13] = 0x84;
        usbpods_lhdc_select(session, cap, cap_len);
        assert(lhdc->config[10] == 0x10 && (lhdc->config[11] & 0x07) == 0x04);
        session->core.discovery += 0x10;
        usbpods_lhdc_getcap(0, cap, &cap_len, 0);
        usbpods_lhdc_select(session, cap, cap_len);
        assert(session->core.remote_index == 4);
        lhdc->seid_flags |= 2;
        assert(usbpods_lhdc_source_format(NULL) == formats[i]);
        assert(verify_stream(extra_bps[i]) > 0);
    }
    memset(session, 0, sizeof(*session));
    cfg.lhdc_rate = USBPODS_LHDC_RATE_1000;
    usbpods_lhdc_register(session, &usbpods_lhdc_sep);
    session->core.discovery = 0x0134;
    usbpods_lhdc_getcap(0, cap, &cap_len, 0);
    usbpods_lhdc_select(session, cap, cap_len);
    lhdc->seid_flags |= 2;
    assert(usbpods_lhdc_source_format(NULL) == USBPODS_PCM_FORMAT(96000, 24));
    assert(verify_stream(1000000) > bytes_400);
    verify_worker_lifecycle();
    puts("PASS: LHDC V5 through 1000 kbps, peer and MTU limits, SBC fallback, worker queue/format/restart and send retry");
    return 0;
}
"""

with tempfile.TemporaryDirectory(prefix="usbpods-lhdc-") as tmp:
    tmp = Path(tmp)
    probe = tmp / "probe.c"
    probe.write_text("\n".join((preamble, header, combined, tests)), encoding="utf-8")
    exe = tmp / "probe.exe"
    flags = ["-std=c11", "-O2", "-fwrapv", "-DLHDCV5_MAX_SAMPLE_RATE=96000",
             f"-I{app / 'audio'}", f"-I{sdk / 'include_lib/media'}", f"-I{encoder / 'include'}"]
    files = [probe, *sorted((encoder / "src").glob("*.c"))]
    if args.mock_wl83_fft:
        flags.extend(["-DUSBPODS_LHDC_HW_FFT=1", f"-I{encoder / 'src'}"])
    if args.decoder is not None:
        decoder = args.decoder.resolve()
        flags.extend(["-DVERIFY_DECODE", "-DLHDC_HOST_BUILD", f"-I{decoder}"])
        files.extend(sorted(decoder.glob("*.c")))
    subprocess.run([cc, *flags, *files, "-lm", "-o", exe], check=True)
    subprocess.run([exe], check=True)
