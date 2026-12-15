#include "app_config.h"
#include "system/includes.h"
#include "system/spinlock.h"
#include "codec/sbc_enc.h"
#include "usbpods.h"
#include "asm/audio_src_base.h"
#include "asm/audio_dma_malloc.h"

/* USBPods links the WL83 SRC without the SDK audio graph configuration. */
const int config_audio_sync_resample_use_sram = 0;
const int config_src_v2_select_mode = 0;
const int config_src_v2_taplen = 96;
const int config_media_24bit_enable = 1;

#define MEDIA_PACKET_BYTES 754
#if USBPODS_LDAC_SOURCE
#include "usbpods_ldac_encoder.h"
#define LDAC_INPUT_SAMPLES 128
#define LDAC_HEADER_BYTES 1
#define LDAC_QUEUE_DEPTH 2
#define LDAC_PAYLOAD_BYTES (MEDIA_PACKET_BYTES - LDAC_HEADER_BYTES)
struct ldac_config {
    u32 rate;
    u16 mtu;
    u8 bits, mode, quality;
};
struct ldac_payload {
    u32 ready_us;
    u16 len;
    u8 frames;
    u8 data[LDAC_PAYLOAD_BYTES];
};
#ifndef CONFIG_NO_SDRAM_ENABLE
static OS_SEM ldac_wake;
static void ldac_task(void *unused);
#endif
static u8 ldac_task_ready, ldac_wake_pending, ldac_active, ldac_error, ldac_backend;
static u32 ldac_session;
static struct usbpods_ldac_encoder *ldac_pending;
static struct ldac_config ldac_config;
static struct ldac_payload ldac_queue[LDAC_QUEUE_DEPTH];
static u8 ldac_head, ldac_count;
static u32 ldac_encode_max_us, ldac_encode_late, ldac_queue_full, ldac_queue_max_us;
#endif
#if USBPODS_LHDC_SOURCE
#include "lhdcv5_enc.h"
#define LHDC_MAX_FRAME_SAMPLES 480
#define LHDC_HEADER_BYTES 2
#define LHDC_QUEUE_DEPTH 2
#define LHDC_PAYLOAD_BYTES (MEDIA_PACKET_BYTES - LHDC_HEADER_BYTES)
/* ~57 ms of PCM at 96 kHz/24-bit/stereo, without changing startup prefill. */
#define LHDC_PCM_BUFFER_BYTES (32 * 1024)

struct lhdc_config {
    u32 rate;
    u16 mtu;
    u16 samples;
    u16 frame_us;
    u8 bits;
    u8 quality;
    u8 mode;
};

struct lhdc_payload {
    u32 ready_us;
    u16 len;
    u8 frames;
    u8 data[LHDC_PAYLOAD_BYTES];
};

/* pcm_lock protects the handoff, session and output queue. The worker owns
 * the encoder after taking it from lhdc_pending. */
#ifndef CONFIG_NO_SDRAM_ENABLE
static OS_SEM lhdc_wake;
static void lhdc_task(void *unused);
#endif
static u8 lhdc_task_ready;
static u8 lhdc_wake_pending;
static u8 lhdc_active;
static u8 lhdc_error;
static u8 lhdc_backend;
static u32 lhdc_session;
static lhdcv5_enc_t *lhdc_pending;
static struct lhdc_config lhdc_config;
static struct lhdc_payload lhdc_queue[LHDC_QUEUE_DEPTH];
static u8 lhdc_head;
static u8 lhdc_count;
static u8 lhdc_seq;
static u32 lhdc_encode_max_us;
static u32 lhdc_encode_late;
static u32 lhdc_queue_full;
static u32 lhdc_queue_max_us;
#endif

#if defined(CONFIG_NO_SDRAM_ENABLE) && (USBPODS_LHDC_SOURCE || USBPODS_LDAC_SOURCE)
#define SHARED_CODEC_WORKER 1
/* A2DP selects one encoder. STOP waits for any in-flight work before START
 * overwrites this memory. The worker never waits while holding pcm_lock. */
#if USBPODS_LHDC_SOURCE
#include "../third_party/lhdcv5/src/lhdcv5_int.h"
static void lhdc_work(void);
#endif
#if USBPODS_LDAC_SOURCE
static void ldac_work(void);
#endif
static union {
#if USBPODS_LHDC_SOURCE
    struct lhdcv5_enc lhdc;
#endif
#if USBPODS_LDAC_SOURCE
    u8 ldac[USBPODS_LDAC_STORAGE_BYTES];
#endif
} codec_storage __attribute__((aligned(8)));
#if USBPODS_LDAC_SOURCE
void *usbpods_ldac_storage(void) { return codec_storage.ldac; }
#endif
static OS_SEM codec_wake;
static OS_MUTEX codec_mutex;
static u8 codec_ready;

static void codec_task(void *unused)
{
    for (;;) {
        os_sem_pend(&codec_wake, 0);
        os_mutex_pend(&codec_mutex, 0);
#if USBPODS_LHDC_SOURCE
        lhdc_work();
#endif
#if USBPODS_LDAC_SOURCE
        ldac_work();
#endif
        os_mutex_post(&codec_mutex);
    }
}
#endif

/* These interfaces are used by sdk/audio/framework/nodes/a2dp_tx_node.c.
 * A2DP submission and codec negotiation run on the native btstack task. */
extern int bt_source_a2dp_send_media_packet(void *priv, u8 *data, int len,
                                          int frame_count, u32 timestamp);
extern int bt_get_source_send_a2dp_buf_size(void);

static spinlock_t pcm_lock;
#if USBPODS_PCM_BUFFER_BYTES == 0 || (USBPODS_PCM_BUFFER_BYTES & (USBPODS_PCM_BUFFER_BYTES - 1))
#error USBPODS_PCM_BUFFER_BYTES must be a power of two
#endif
#if USBPODS_LHDC_SOURCE || USBPODS_LDAC_SOURCE
#define VENDOR_PCM_BUFFER_BYTES (32 * 1024)
#if VENDOR_PCM_BUFFER_BYTES < USBPODS_PCM_BUFFER_BYTES || (VENDOR_PCM_BUFFER_BYTES & (VENDOR_PCM_BUFFER_BYTES - 1))
#error VENDOR_PCM_BUFFER_BYTES must be a power of two and at least the SBC capacity
#endif
static u8 pcm_ring[VENDOR_PCM_BUFFER_BYTES] __attribute__((aligned(32)));
#else
static u8 pcm_ring[USBPODS_PCM_BUFFER_BYTES] __attribute__((aligned(32)));
#endif
/* Power-of-two sizes keep cursor wrap equivalent to ring offset wrap. */
static u32 pcm_capacity = USBPODS_PCM_BUFFER_BYTES;
static u32 pcm_peak;
static u32 read_pos;
static u32 write_pos;
static u32 input_epoch;
static u32 pump_epoch;
static u32 overflow_bytes;
static u32 idle_drop_bytes;
static u32 malformed_packets;
static u32 sent_packets;
static u32 backpressure;
static u8 usb_enabled;
static u32 usb_format = USBPODS_PCM_DEFAULT;
static u8 usb_frame_bytes;
static u16 gain[2] = {100, 100};
static u8 software_volume = 100;
static u8 codec_active;
static sbc_t encoder;
static void *encoder_storage;
static u32 sample_rate;
static u8 sample_bits;
static u32 timestamp;
/* The largest upsampling ratio is 44.1 -> 96 kHz. The output buffer
 * has room for the full batch plus filter carryover. */
#define SRC_INPUT_FRAMES 192
#define SRC_OUTPUT_FRAMES 448
struct src_buffers {
    s32 input[SRC_INPUT_FRAMES * 2];
    s32 output[SRC_OUTPUT_FRAMES * 2];
};
struct pcm_reader {
    struct usbpods_eq_filter equalizer;
    struct src_buffers *pcm;
    void *resampler;
    struct resample_frame input, output;
    int output_pos;
    u8 error;
};
/* Keep the independent filter histories in RAM0 on Flash-only boards. */
#ifdef CONFIG_NO_SDRAM_ENABLE
#define READER_STORAGE __attribute__((section(".sram")))
#else
#define READER_STORAGE
#endif
static struct pcm_reader sbc_reader READER_STORAGE;
static s16 frame_pcm[256];
static unsigned int frame_samples;
static unsigned int pcm_samples;
static u8 packet[MEDIA_PACKET_BYTES];
static unsigned int packet_len;
static unsigned int packet_frames;
static u8 encoded_frame[512];
static unsigned int encoded_len;

static void reset_reader(struct pcm_reader *reader)
{
    if (reader->resampler) {
        audio_src_base_close(reader->resampler);
    }
    if (reader->pcm) {
        media_dma_free(reader->pcm);
    }
    memset(reader, 0, sizeof(*reader));
}

static void reset_pipeline(void)
{
    pcm_samples = packet_len = packet_frames = encoded_len = 0;
    reset_reader(&sbc_reader);
}

#if USBPODS_LHDC_SOURCE
static void wake_lhdc(void)
{
    spin_lock(&pcm_lock);
    u8 post = lhdc_task_ready && !lhdc_wake_pending;
    lhdc_wake_pending |= post;
    spin_unlock(&pcm_lock);
    if (post) {
#if SHARED_CODEC_WORKER
        os_sem_post(&codec_wake);
#else
        os_sem_post(&lhdc_wake);
#endif
    }
}
#endif

#if USBPODS_LDAC_SOURCE
static void wake_ldac(void)
{
    spin_lock(&pcm_lock);
    u8 post = ldac_task_ready && !ldac_wake_pending;
    ldac_wake_pending |= post;
    spin_unlock(&pcm_lock);
#if SHARED_CODEC_WORKER
    if (post) os_sem_post(&codec_wake);
#else
    if (post) os_sem_post(&ldac_wake);
#endif
}
#endif

void usbpods_audio_init(void)
{
    struct usbpods_settings cfg;
    usbpods_settings_get(&cfg);
    software_volume = cfg.usb_volume;
#if SHARED_CODEC_WORKER
    codec_ready = !os_mutex_create(&codec_mutex) && !os_sem_create(&codec_wake, 0) &&
                  !task_create(codec_task, NULL, "usbpods_codec");
#if USBPODS_LDAC_SOURCE
    ldac_task_ready = codec_ready;
#endif
#if USBPODS_LHDC_SOURCE
    lhdc_task_ready = codec_ready;
#endif
    if (!codec_ready) puts("USBPods: codec task creation failed\n");
#else
#if USBPODS_LDAC_SOURCE
    ldac_task_ready = !os_sem_create(&ldac_wake, 0) &&
                      !task_create(ldac_task, NULL, "usbpods_ldac");
    if (!ldac_task_ready) puts("USBPods: LDAC encoding task creation failed\n");
#endif
#if USBPODS_LHDC_SOURCE
    lhdc_task_ready = !os_sem_create(&lhdc_wake, 0) &&
                      !task_create(lhdc_task, NULL, "usbpods_lhdc");
    if (!lhdc_task_ready) {
        puts("USBPods: LHDC encoding task creation failed\n");
    }
#endif
#endif
}

void usbpods_audio_usb_format(u32 rate, u8 channels, u8 bits, u8 enabled)
{
    u8 valid = enabled && (rate == 44100 || rate == 48000 || rate == 96000) &&
               channels == 2 && (bits == 16 || bits == 24);
    spin_lock(&pcm_lock);
    usb_enabled = valid;
    if (valid) {
        usb_format = USBPODS_PCM_FORMAT(rate, bits);
        usb_frame_bytes = channels * (bits / 8);
    }
    read_pos = write_pos = 0;
    input_epoch++;
#if USBPODS_LDAC_SOURCE
    ldac_head = ldac_count = 0;
    u8 wake_ld = ldac_active;
#endif
#if USBPODS_LHDC_SOURCE
    lhdc_head = lhdc_count = 0;
    u8 wake = lhdc_active;
#endif
    spin_unlock(&pcm_lock);
#if USBPODS_LDAC_SOURCE
    if (wake_ld) wake_ldac();
#endif
#if USBPODS_LHDC_SOURCE
    if (wake) {
        wake_lhdc();
    }
#endif
    if (enabled && !valid) {
        printf("USBPods: unsupported USB format %u/%u/%u\n", rate, channels, bits);
    }
}

u32 usbpods_audio_preferred_format(void)
{
    spin_lock(&pcm_lock);
    u32 format = usb_format;
    spin_unlock(&pcm_lock);
    return format;
}

#ifdef CONFIG_NO_SDRAM_ENABLE
SEC(.volatile_ram_code)
#endif
void usbpods_audio_rx(void *priv, void *data, int len)
{
#if USBPODS_LDAC_SOURCE
    u8 wake_ld = 0;
#endif
#if USBPODS_LHDC_SOURCE
    u8 wake = 0;
#endif
    spin_lock(&pcm_lock);
    if (usb_enabled && (len <= 0 || (u32)len > pcm_capacity || len % usb_frame_bytes)) {
        malformed_packets++;
    } else if (usb_enabled && codec_active) {
        u32 used = write_pos - read_pos;
        if (used + len > pcm_capacity) {
            u32 dropped = used + len - pcm_capacity;
            dropped = (dropped + usb_frame_bytes - 1) / usb_frame_bytes * usb_frame_bytes;
            read_pos += dropped;
            overflow_bytes += dropped;
        }
        u32 offset = write_pos & (pcm_capacity - 1);
        u32 first = MIN((u32)len, pcm_capacity - offset);
        memcpy(pcm_ring + offset, data, first);
        memcpy(pcm_ring, (u8 *)data + first, len - first);
        write_pos += len;
        used = write_pos - read_pos;
        if (used > pcm_peak) {
            pcm_peak = used;
        }
#if USBPODS_LDAC_SOURCE
        wake_ld = ldac_active && !ldac_error && ldac_count < LDAC_QUEUE_DEPTH &&
                  (USBPODS_PCM_RATE(usb_format) != ldac_config.rate ||
                   used >= LDAC_INPUT_SAMPLES * usb_frame_bytes);
#endif
#if USBPODS_LHDC_SOURCE
        wake = lhdc_active && !lhdc_error && lhdc_count < LHDC_QUEUE_DEPTH &&
               (USBPODS_PCM_RATE(usb_format) != lhdc_config.rate ||
                used >= lhdc_config.samples * usb_frame_bytes);
#endif
    } else if (usb_enabled) {
        /* USB can stream while headphones are still pairing. Keep those
         * samples out of the live audio queue and its overflow diagnostics. */
        idle_drop_bytes += len;
    }
    spin_unlock(&pcm_lock);
#if USBPODS_LDAC_SOURCE
    if (wake_ld) wake_ldac();
#endif
#if USBPODS_LHDC_SOURCE
    if (wake) {
        wake_lhdc();
    }
#endif
}

void usbpods_audio_volume(u16 left, u16 right)
{
    spin_lock(&pcm_lock);
    gain[0] = MIN(left, 100);
    gain[1] = MIN(right, 100);
    spin_unlock(&pcm_lock);
}

void usbpods_audio_software_volume(u8 volume)
{
    spin_lock(&pcm_lock);
    software_volume = MIN(volume, 100);
    spin_unlock(&pcm_lock);
}

/* Return sign-extended samples in S24 units, including S16 scaled by 256. */
static void pcm_read_locked(u8 *dest, u32 len)
{
    u32 offset = read_pos & (pcm_capacity - 1);
    u32 first = MIN(len, pcm_capacity - offset);
    memcpy(dest, pcm_ring + offset, first);
    memcpy(dest + first, pcm_ring, len - first);
    read_pos += len;
}

static inline s32 pcm_scale(s32 raw, u16 scale)
{
    /* Split the product to keep full S24 precision without 64-bit division. */
    return (raw / 10000) * scale + (raw % 10000) * scale / 10000;
}

static int read_stereo(u32 epoch, s32 out[2])
{
    spin_lock(&pcm_lock);
    if (epoch != input_epoch || write_pos - read_pos < usb_frame_bytes) {
        spin_unlock(&pcm_lock);
        return 0;
    }
    u8 bytes[6];
    pcm_read_locked(bytes, usb_frame_bytes);
    u8 sample_bytes = usb_frame_bytes / 2;
    u16 left = gain[0] * software_volume;
    u16 right = gain[1] * software_volume;
    spin_unlock(&pcm_lock);
    const u16 scale[] = {left, right};
    for (int ch = 0; ch < 2; ch++) {
        const u8 *sample = bytes + ch * sample_bytes;
        s32 raw = sample[0] | ((u32)sample[1] << 8);
        if (sample_bytes == 3) {
            raw |= (u32)sample[2] << 16;
            raw = (s32)((u32)raw << 8) >> 8;
        } else {
            raw = (s16)raw * 256;
        }
        out[ch] = pcm_scale(raw, scale[ch]);
    }
    return 1;
}

static int open_resampler(struct pcm_reader *reader, u32 input_rate, u32 output_rate)
{
    reader->pcm = media_dma_malloc(sizeof(*reader->pcm));
    if (reader->pcm) {
        reader->resampler = audio_src_base_open(2, input_rate, output_rate,
                        SET_RESAMPLE_TYPE(AUDIO_SAMPLE_FMT_24BIT, AUDIO_ONLY_RESAMPLE));
        if (reader->resampler) {
            reader->input = (struct resample_frame){.nch = 2, .size = sizeof(reader->pcm->input),
                                                    .data = reader->pcm->input};
            reader->output = (struct resample_frame){.nch = 2, .size = sizeof(reader->pcm->output),
                                                     .data = reader->pcm->output};
            printf("USBPods: hardware SRC %u -> %u Hz\n", input_rate, output_rate);
            reader->error = 0;
            return 1;
        }
        media_dma_free(reader->pcm);
        reader->pcm = NULL;
    }
    if (!reader->error) {
        printf("USBPods: hardware SRC unavailable for %u -> %u Hz\n", input_rate, output_rate);
        reader->error = 1;
    }
    return 0;
}

static int read_output(struct pcm_reader *reader, u32 epoch, u32 input_rate,
                       u32 output_rate, s32 out[2])
{
    if (input_rate == output_rate) {
        return read_stereo(epoch, out);
    }
    if (!reader->resampler && !open_resampler(reader, input_rate, output_rate)) {
        return 0;
    }
    struct resample_frame *input = &reader->input;
    struct resample_frame *output = &reader->output;
    if (reader->output_pos == output->len) {
        const int frame_bytes = sizeof(s32) * 2;
        if (input->offset == input->len) {
            input->offset = input->len = 0;
            for (int i = 0; i < SRC_INPUT_FRAMES && read_stereo(epoch, reader->pcm->input + i * 2); i++) {
                input->len += frame_bytes;
            }
        }
        if (!input->len) {
            return 0;
        }
        reader->output_pos = output->len = 0;
        audio_src_base_frame_resample(reader->resampler, input, output);
        if (output->len < frame_bytes) {
            return 0;
        }
    }
    memcpy(out, (u8 *)reader->pcm->output + reader->output_pos, sizeof(s32) * 2);
    reader->output_pos += sizeof(s32) * 2;
    return 1;
}

static void stop_pipeline(void)
{
    usbpods_codec_stream(0);
    spin_lock(&pcm_lock);
    codec_active = 0;
    read_pos = write_pos = 0;
#if USBPODS_LDAC_SOURCE
    u8 wake_ld = ldac_active;
    ldac_active = ldac_error = ldac_backend = 0;
    ldac_head = ldac_count = 0;
    struct usbpods_ldac_encoder *pending_ld = ldac_pending;
    ldac_pending = NULL;
    ldac_session++;
#endif
    input_epoch++;
#if USBPODS_LHDC_SOURCE
    u8 wake = lhdc_active;
    lhdc_active = lhdc_error = lhdc_backend = 0;
    lhdc_head = lhdc_count = 0;
    lhdcv5_enc_t *pending = lhdc_pending;
    lhdc_pending = NULL;
    lhdc_session++;
#endif
    spin_unlock(&pcm_lock);
#if SHARED_CODEC_WORKER
    /* Invalidate the old session first, then drain it outside the spinlock. */
    if (codec_ready) {
        os_mutex_pend(&codec_mutex, 0);
        os_mutex_post(&codec_mutex);
    }
#endif
    sample_rate = 0;
    sample_bits = 0;
    reset_pipeline();
#if USBPODS_LDAC_SOURCE
    usbpods_ldac_encoder_destroy(pending_ld);
    if (wake_ld) wake_ldac();
#endif
#if USBPODS_LHDC_SOURCE
#if !SHARED_CODEC_WORKER
    lhdcv5_enc_free(pending);
#endif
    if (wake) {
        wake_lhdc();
    }
#endif
}

static void start_pipeline(u32 capacity)
{
    reset_pipeline();
    timestamp = 0;
    spin_lock(&pcm_lock);
    read_pos = write_pos = 0;
    pcm_peak = 0;
    pcm_capacity = capacity;
    pump_epoch = input_epoch;
    codec_active = 1;
    spin_unlock(&pcm_lock);
    usbpods_codec_stream(1);
}

/* Native weak hook: param is sbc_t's negotiated configuration, or NULL on STOP.
 * Copy fields only; its private encoder pointers belong to the SDK. */
int a2dp_sbc_encoder_init(void *param)
{
    stop_pipeline();
    if (!param) {
        return 0;
    }
    const sbc_t *cfg = param;
    if (usbpods_codec_negotiated(param)) {
        puts("USBPods: invalid negotiated SBC parameters\n");
        return -1;
    }
    if (!encoder_storage) {
        encoder_storage = malloc(sbc_enc_query());
        if (!encoder_storage) {
            return -1;
        }
    }
    if (sbc_init(&encoder, 0, encoder_storage)) {
        return -1;
    }
    encoder.frequency = cfg->frequency;
    encoder.blocks = cfg->blocks;
    encoder.subbands = cfg->subbands;
    encoder.mode = cfg->mode;
    encoder.allocation = cfg->allocation;
    encoder.bitpool = cfg->bitpool;
    encoder.endian = SBC_LE;
    static const u32 rates[] = {16000, 32000, 44100, 48000};
    sample_rate = rates[cfg->frequency];
    sample_bits = 16;
    frame_samples = ((encoder.blocks + 1) * 4) * (encoder.subbands ? 8 : 4);
    start_pipeline(USBPODS_PCM_BUFFER_BYTES);
    printf("USBPods: SBC %uHz mode=%u bitpool=%u samples/frame=%u\n",
           sample_rate, encoder.mode, encoder.bitpool, frame_samples);
    struct usbpods_bt_snapshot peer;
    usbpods_bt_get(&peer);
    usbpods_codec_log(peer.name);
    return 0;
}

#if USBPODS_LHDC_SOURCE
static int lhdc_init_encoder(lhdcv5_enc_t *encoder, const struct lhdc_config *config)
{
    int result = lhdcv5_enc_set_hw_fft_enabled(encoder, config->mode != 0);
    if (result != LHDC_FRET_SUCCESS) return result;
    return lhdcv5_enc_init_encoder(encoder, config->rate, config->bits, config->quality,
                                 config->mtu, LHDC_ENC_INTERVAL_10MS);
}

int usbpods_lhdc_stream_start(const u8 *addr)
{
    stop_pipeline();
    if (!lhdc_task_ready) {
        return -1;
    }
    int capacity = bt_get_source_send_a2dp_buf_size() - LHDC_HEADER_BYTES;
    if (capacity < (int)LHDC_MTU_MIN) {
        printf("USBPods: LHDC V5 MTU too small (%d)\n", capacity);
        return -1;
    }
    u32 format = usbpods_lhdc_source_format(addr);
    struct usbpods_settings settings;
    usbpods_settings_get(&settings);
    struct lhdc_config config = {
        .rate = USBPODS_PCM_RATE(format),
        .bits = USBPODS_PCM_BITS(format),
        .mtu = MIN(capacity, LHDC_PAYLOAD_BYTES),
        .mode = USBPODS_LHDC_MODE(settings),
    };
    const u32 bitrate = usbpods_lhdc_stream_bitrate(addr, config.mtu);
    switch (bitrate) {
    case 240000:
    case 256000: config.quality = LHDC_QUALITY_LOW3; break;
    case 400000: config.quality = LHDC_QUALITY_LOW; break;
    case 480000:
    case 500000: config.quality = LHDC_QUALITY_MID; break;
    case 900000: config.quality = LHDC_QUALITY_HIGH; break;
    case 1000000: config.quality = LHDC_QUALITY_HIGH1; break;
    default:
        printf("USBPods: no negotiated LHDC V5 rate fits %u-byte payload\n", config.mtu);
        return -1;
    }
    /* Keep the SDK START hook synchronous for allocation/configuration errors. */
#if SHARED_CODEC_WORKER
    lhdcv5_enc_t *encoder = lhdcv5_enc_setup_mem(&codec_storage.lhdc, LHDC_VERSION_1);
#else
    lhdcv5_enc_t *encoder = lhdcv5_enc_new(LHDC_VERSION_1);
#endif
    unsigned int samples;
    if (!encoder || lhdc_init_encoder(encoder, &config) != LHDC_FRET_SUCCESS ||
        lhdcv5_enc_get_block_size(encoder, &samples) != LHDC_FRET_SUCCESS ||
        samples == 0 || samples > LHDC_MAX_FRAME_SAMPLES) {
        puts("USBPods: LHDC V5 encoder initialization failed\n");
#if !SHARED_CODEC_WORKER
        lhdcv5_enc_free(encoder);
#endif
        return -1;
    }
    sample_rate = config.rate;
    sample_bits = config.bits;
    frame_samples = config.samples = samples;
    config.frame_us = samples * 1000000u / config.rate;
    bool hw_fft = lhdcv5_enc_uses_hw_fft(encoder);
    lhdc_seq = 0;
    usbpods_codec_negotiated_lhdc(format, bitrate);
    start_pipeline(LHDC_PCM_BUFFER_BYTES);
    spin_lock(&pcm_lock);
    lhdc_encode_max_us = 0;
    lhdc_encode_late = lhdc_queue_full = lhdc_queue_max_us = 0;
    lhdc_config = config;
    lhdc_pending = encoder;
    lhdc_active = 1;
    lhdc_backend = hw_fft ? 2 : 1;
    spin_unlock(&pcm_lock);
    wake_lhdc();
    printf("USBPods: LHDC V5 %uHz/%u-bit %ukbps, payload MTU=%u, samples/frame=%u, FFT=%s\n",
           sample_rate, sample_bits, bitrate / 1000, config.mtu, frame_samples,
           hw_fft ? "WL83" : "software");
    return 0;
}

u8 usbpods_lhdc_active_mode(void)
{
    spin_lock(&pcm_lock);
    u8 backend = lhdc_active ? lhdc_backend : 0;
    spin_unlock(&pcm_lock);
    return backend;
}
#endif

static int send_packet(void)
{
    if (!packet_len) {
        return 1;
    }
    int ret = bt_source_a2dp_send_media_packet(NULL, packet, packet_len,
                                              packet_frames, timestamp);
    if (ret < 0) {
        backpressure++;
        return 0; /* Nothing submitted; retain the exact packet for retry. */
    }
    /* The SDK retains/retries a packet after a nonnegative submission. */
    timestamp += packet_frames * frame_samples;
    packet_len = packet_frames = 0;
    sent_packets++;
    return 1;
}

#if USBPODS_LHDC_SOURCE || USBPODS_LDAC_SOURCE
/* Read a whole matching-format block under one lock. Apply the snapshotted
 * channel gains to private PCM after releasing it, never in the USB IRQ. */
static int lhdc_read_packed(u32 epoch, u8 *dest, unsigned int samples, u8 frame_bytes)
{
    spin_lock(&pcm_lock);
    if (epoch != input_epoch) {
        spin_unlock(&pcm_lock);
        return 0;
    }
    if (usb_frame_bytes != frame_bytes) {
        spin_unlock(&pcm_lock);
        return -1;
    }
    const u16 scale[] = {gain[0] * software_volume, gain[1] * software_volume};
    u32 available = write_pos - read_pos;
    if (available < samples * frame_bytes) {
        samples = available / frame_bytes;
    }
    pcm_read_locked(dest, samples * frame_bytes);
    spin_unlock(&pcm_lock);

    if (!(scale[0] | scale[1])) {
        memset(dest, 0, samples * frame_bytes);
    } else if (scale[0] != 10000 || scale[1] != 10000) {
        const u8 sample_bytes = frame_bytes / 2;
        for (unsigned int i = 0; i < samples; i++) {
            for (unsigned int ch = 0; ch < 2; ch++, dest += sample_bytes) {
                if (scale[ch] == 10000) {
                    continue;
                }
                u32 word = dest[0] | ((u32)dest[1] << 8);
                if (sample_bytes == 3) {
                    word |= (u32)dest[2] << 16;
                    word = (u32)pcm_scale((s32)(word << 8) >> 8, scale[ch]);
                    dest[2] = word >> 16;
                } else {
                    word = (u32)(pcm_scale((s16)word * 256, scale[ch]) >> 8);
                }
                dest[0] = word;
                dest[1] = word >> 8;
            }
        }
    }
    return samples;
}
#endif

#if USBPODS_LHDC_SOURCE
static void lhdc_work(void)
{
    static lhdcv5_enc_t *encoder;
    static struct lhdc_config config;
    static struct pcm_reader reader READER_STORAGE;
    static u8 pcm[LHDC_MAX_FRAME_SAMPLES * 2 * 3];
    static u32 session, epoch;
    static unsigned int samples;
    static struct lhdc_payload result;

    spin_lock(&pcm_lock);
    lhdc_wake_pending = 0;
    spin_unlock(&pcm_lock);
    for (;;) {
        spin_lock(&pcm_lock);
        u32 next_session = lhdc_session;
        u32 next_epoch = input_epoch;
        u32 input_rate = USBPODS_PCM_RATE(usb_format);
        u32 available = write_pos - read_pos;
        u8 input_frame_bytes = usb_frame_bytes;
        lhdcv5_enc_t *next = lhdc_pending;
        lhdc_pending = NULL;
        if (next) {
            config = lhdc_config;
        }
        u8 can_encode = lhdc_active && usb_enabled && !lhdc_error &&
                        lhdc_count < LHDC_QUEUE_DEPTH;
        spin_unlock(&pcm_lock);

        if (next || session != next_session) {
            reset_reader(&reader);
#if !SHARED_CODEC_WORKER
            lhdcv5_enc_free(encoder);
#endif
            encoder = next;
            session = next_session;
            epoch = next_epoch;
            samples = 0;
        }
        if (!encoder) {
            return;
        }
        if (epoch != next_epoch) {
            reset_reader(&reader);
            samples = 0;
            epoch = next_epoch;
            lhdcv5_enc_setup_mem(encoder, LHDC_VERSION_1);
            if (lhdc_init_encoder(encoder, &config) != LHDC_FRET_SUCCESS) {
                spin_lock(&pcm_lock);
                if (session == lhdc_session) {
                    lhdc_error = 1;
                }
                spin_unlock(&pcm_lock);
                return;
            }
            spin_lock(&pcm_lock);
            if (session == lhdc_session) {
                lhdc_backend = lhdcv5_enc_uses_hw_fft(encoder) ? 2 : 1;
            }
            spin_unlock(&pcm_lock);
        }
        if (!can_encode || (input_rate == config.rate &&
                            available < (config.samples - samples) * input_frame_bytes)) {
            return;
        }

        u8 sample_bytes = config.bits / 8;
        if (input_rate == config.rate) {
            u8 frame_bytes = sample_bytes * 2;
            int direct = lhdc_read_packed(epoch, pcm + samples * frame_bytes,
                                          config.samples - samples, frame_bytes);
            if (direct >= 0) {
                samples += direct;
                if (samples < config.samples) {
                    return;
                }
            }
        }
        while (samples < config.samples) {
            s32 output[2];
            if (!read_output(&reader, epoch, input_rate, config.rate, output)) {
                return;
            }
            u8 *dest = pcm + samples * 2 * sample_bytes;
            for (int ch = 0; ch < 2; ch++) {
                u32 sample = sample_bytes == 3 ? output[ch] : output[ch] >> 8;
                for (int i = 0; i < sample_bytes; i++) {
                    *dest++ = sample >> (i * 8);
                }
            }
            samples++;
        }
        u32 bytes = 0, frames = 0;
        u32 started = jiffies_usec();
        usbpods_equalizer_process(&reader.equalizer, pcm, config.samples, config.rate, config.bits, 2);
        int ret = lhdcv5_enc_encode(encoder, pcm, config.samples * 2 * sample_bytes,
                                    result.data, config.mtu, &bytes, &frames);
        u32 finished = jiffies_usec();
        u32 elapsed = finished - started;
        samples = 0;
        spin_lock(&pcm_lock);
        if (session != lhdc_session || epoch != input_epoch) {
            spin_unlock(&pcm_lock);
            continue;
        }
        if (elapsed > lhdc_encode_max_us) {
            lhdc_encode_max_us = elapsed;
        }
        if (elapsed > config.frame_us) {
            lhdc_encode_late++;
        }
        if (ret != LHDC_FRET_SUCCESS || bytes > config.mtu || (bytes && (!frames || frames > 15))) {
            lhdc_error = 1;
            spin_unlock(&pcm_lock);
            printf("USBPods: LHDC V5 encode failed (%d, %u bytes, %u frames)\n", ret, bytes, frames);
            return;
        }
        u8 notify = 0;
        if (bytes) {
            notify = !lhdc_count;
            unsigned int tail = (lhdc_head + lhdc_count) % LHDC_QUEUE_DEPTH;
            lhdc_queue[tail].ready_us = finished;
            lhdc_queue[tail].len = bytes;
            lhdc_queue[tail].frames = frames;
            memcpy(lhdc_queue[tail].data, result.data, bytes);
            if (++lhdc_count == LHDC_QUEUE_DEPTH) {
                lhdc_queue_full++;
            }
        }
        spin_unlock(&pcm_lock);
        if (notify) {
            usbpods_bt_media_ready();
        }
    }
}

#if !SHARED_CODEC_WORKER
static void lhdc_task(void *unused)
{
    for (;;) {
        os_sem_pend(&lhdc_wake, 0);
        lhdc_work();
    }
}
#endif

static void lhdc_pump(unsigned int capacity, u32 epoch)
{
    /* Pacing and retries stay on btstack. Preserve a refused packet verbatim. */
    for (unsigned int budget = 0; budget < LHDC_QUEUE_DEPTH; budget++) {
        spin_lock(&pcm_lock);
        if (epoch != input_epoch || !lhdc_count) {
            spin_unlock(&pcm_lock);
            return;
        }
        const struct lhdc_payload *payload = &lhdc_queue[lhdc_head];
        if (payload->len + LHDC_HEADER_BYTES > capacity) {
            spin_unlock(&pcm_lock);
            puts("USBPods: LHDC media payload exceeds current MTU\n");
            stop_pipeline();
            return;
        }
        packet[0] = payload->frames << 2;
        packet[1] = lhdc_seq++;
        packet_len = payload->len + LHDC_HEADER_BYTES;
        packet_frames = payload->frames;
        u32 queued_us = (u32)jiffies_usec() - payload->ready_us;
        if (queued_us > lhdc_queue_max_us) {
            lhdc_queue_max_us = queued_us;
        }
        memcpy(packet + LHDC_HEADER_BYTES, payload->data, payload->len);
        lhdc_head = (lhdc_head + 1) % LHDC_QUEUE_DEPTH;
        u8 wake = lhdc_count-- == LHDC_QUEUE_DEPTH;
        spin_unlock(&pcm_lock);
        if (wake) {
            wake_lhdc();
        }
        if (!send_packet()) {
            return;
        }
    }
}
#endif

#if USBPODS_LDAC_SOURCE
static struct usbpods_ldac_encoder *ldac_new(const struct ldac_config *cfg)
{
    return usbpods_ldac_encoder_create(cfg->rate, cfg->bits, 2,
                                       cfg->mode, cfg->quality, cfg->mtu);
}

int usbpods_ldac_stream_start(void *param)
{
    const u8 *addr = param;
    stop_pipeline();
    if (!addr || !ldac_task_ready) return -1;
    u32 format = usbpods_ldac_source_format(addr);
    int capacity = bt_get_source_send_a2dp_buf_size() - LDAC_HEADER_BYTES;
    if (!format || capacity <= 0 || usbpods_ldac_source_channels(addr) != 2) return -1;
    struct usbpods_settings settings;
    usbpods_settings_get(&settings);
    struct ldac_config cfg = {
        .rate = USBPODS_PCM_RATE(format), .bits = USBPODS_PCM_BITS(format),
        .mode = USBPODS_LDAC_MODE(settings), .quality = settings.ldac_quality,
        .mtu = MIN(capacity, LDAC_PAYLOAD_BYTES),
    };
    struct usbpods_ldac_encoder *enc = ldac_new(&cfg);
    if (!enc) {
        printf("USBPods: LDAC initialization failed, payload MTU=%u\n", cfg.mtu);
        return -1;
    }
    sample_rate = cfg.rate;
    sample_bits = cfg.bits;
    frame_samples = cfg.rate == 96000 ? 256 : 128;
    u32 bitrate = usbpods_ldac_encoder_bitrate(enc);
    usbpods_codec_negotiated_ldac(format, bitrate);
    start_pipeline(VENDOR_PCM_BUFFER_BYTES);
    spin_lock(&pcm_lock);
    ldac_encode_max_us = ldac_encode_late = ldac_queue_full = ldac_queue_max_us = 0;
    ldac_config = cfg;
    ldac_backend = usbpods_ldac_encoder_active_backend(enc) + 1;
    ldac_pending = enc;
    ldac_active = 1;
    spin_unlock(&pcm_lock);
    wake_ldac();
    printf("USBPods: LDAC %uHz/%u-bit %ukbps MTU=%u samples/frame=%u FFT=%s\n",
           cfg.rate, cfg.bits, bitrate / 1000, cfg.mtu, frame_samples,
           ldac_backend == 2 ? "WL83" : "software");
    return 0;
}

u8 usbpods_ldac_active_mode(void)
{
    spin_lock(&pcm_lock);
    u8 backend = ldac_active ? ldac_backend : 0;
    spin_unlock(&pcm_lock);
    return backend;
}

/* A dedicated worker owns the encoder and SRC. A2DP submission stays on
 * btstack. Session/USB epochs discard stale results after STOP or reformat. */
static void ldac_work(void)
{
    static struct usbpods_ldac_encoder *enc;
    static struct ldac_config cfg;
    static struct pcm_reader reader READER_STORAGE;
    static u8 pcm[LDAC_INPUT_SAMPLES * 2 * 3];
    static struct ldac_payload result;
    static u32 session, epoch;
    static unsigned int samples;
    spin_lock(&pcm_lock);
    ldac_wake_pending = 0;
    spin_unlock(&pcm_lock);
    for (;;) {
        spin_lock(&pcm_lock);
        u32 next_session = ldac_session, next_epoch = input_epoch;
        u32 input_rate = USBPODS_PCM_RATE(usb_format);
        u32 available = write_pos - read_pos;
        u8 input_frame_bytes = usb_frame_bytes;
        struct usbpods_ldac_encoder *next = ldac_pending;
        ldac_pending = NULL;
        if (next) cfg = ldac_config;
        u8 can_encode = ldac_active && usb_enabled && !ldac_error &&
                        ldac_count < LDAC_QUEUE_DEPTH;
        spin_unlock(&pcm_lock);
        if (next || session != next_session) {
            reset_reader(&reader);
            usbpods_ldac_encoder_destroy(enc);
            enc = next;
            session = next_session;
            epoch = next_epoch;
            samples = 0;
        }
        if (!enc) return;
        if (epoch != next_epoch) {
            reset_reader(&reader);
            usbpods_ldac_encoder_destroy(enc);
            enc = ldac_new(&cfg);
            samples = 0;
            epoch = next_epoch;
            if (!enc) {
                spin_lock(&pcm_lock);
                if (session == ldac_session) ldac_error = 1;
                spin_unlock(&pcm_lock);
                return;
            }
        }
        if (!can_encode || (input_rate == cfg.rate &&
                            available < (LDAC_INPUT_SAMPLES - samples) * input_frame_bytes)) return;
        unsigned int sample_bytes = cfg.bits / 8;
        if (input_rate == cfg.rate) {
            u8 frame_bytes = sample_bytes * 2;
            int direct = lhdc_read_packed(epoch, pcm + samples * frame_bytes,
                                         LDAC_INPUT_SAMPLES - samples, frame_bytes);
            if (direct >= 0) samples += direct;
        }
        while (samples < LDAC_INPUT_SAMPLES) {
            s32 output[2];
            if (!read_output(&reader, epoch, input_rate, cfg.rate, output)) return;
            u8 *dest = pcm + samples * 2 * sample_bytes;
            for (int ch = 0; ch < 2; ch++) {
                u32 value = sample_bytes == 3 ? output[ch] : output[ch] >> 8;
                for (unsigned int b = 0; b < sample_bytes; b++) *dest++ = value >> (8 * b);
            }
            samples++;
        }
        unsigned int consumed = 0, bytes = 0, frames = 0;
        u32 started = jiffies_usec();
        usbpods_equalizer_process(&reader.equalizer, pcm, LDAC_INPUT_SAMPLES, cfg.rate, cfg.bits, 2);
        int ret = usbpods_ldac_encoder_encode(enc, pcm, result.data, cfg.mtu,
                                              &consumed, &bytes, &frames);
        u32 finished = jiffies_usec(), elapsed = finished - started;
        samples = 0;
        spin_lock(&pcm_lock);
        if (session != ldac_session || epoch != input_epoch) {
            spin_unlock(&pcm_lock);
            continue;
        }
        if (elapsed > ldac_encode_max_us) ldac_encode_max_us = elapsed;
        if (elapsed > LDAC_INPUT_SAMPLES * 1000000u / cfg.rate) ldac_encode_late++;
        ldac_backend = usbpods_ldac_encoder_active_backend(enc) + 1;
        if (ret || consumed != LDAC_INPUT_SAMPLES * 2 * sample_bytes ||
            bytes > cfg.mtu || (bytes && (!frames || frames > 15))) {
            ldac_error = 1;
            spin_unlock(&pcm_lock);
            printf("USBPods: LDAC encode failed=%d consumed=%u bytes=%u frames=%u\n",
                   ret, consumed, bytes, frames);
            return;
        }
        u8 notify = 0;
        if (bytes) {
            notify = !ldac_count;
            unsigned int tail = (ldac_head + ldac_count) % LDAC_QUEUE_DEPTH;
            ldac_queue[tail].ready_us = finished;
            ldac_queue[tail].len = bytes;
            ldac_queue[tail].frames = frames;
            memcpy(ldac_queue[tail].data, result.data, bytes);
            if (++ldac_count == LDAC_QUEUE_DEPTH) ldac_queue_full++;
        }
        spin_unlock(&pcm_lock);
        if (notify) usbpods_bt_media_ready();
    }
}

#if !SHARED_CODEC_WORKER
static void ldac_task(void *unused)
{
    for (;;) {
        os_sem_pend(&ldac_wake, 0);
        ldac_work();
    }
}
#endif

static void ldac_pump(unsigned int capacity, u32 epoch)
{
    for (unsigned int budget = 0; budget < LDAC_QUEUE_DEPTH; budget++) {
        spin_lock(&pcm_lock);
        if (epoch != input_epoch || !ldac_count) {
            spin_unlock(&pcm_lock);
            return;
        }
        const struct ldac_payload *payload = &ldac_queue[ldac_head];
        if (payload->len + LDAC_HEADER_BYTES > capacity) {
            spin_unlock(&pcm_lock);
            puts("USBPods: LDAC payload exceeds current MTU\n");
            stop_pipeline();
            return;
        }
        packet[0] = payload->frames; /* F/S/L clear, unfragmented frame count. */
        packet_frames = payload->frames;
        packet_len = payload->len + LDAC_HEADER_BYTES;
        memcpy(packet + LDAC_HEADER_BYTES, payload->data, payload->len);
        u32 queued_us = (u32)jiffies_usec() - payload->ready_us;
        if (queued_us > ldac_queue_max_us) ldac_queue_max_us = queued_us;
        ldac_head = (ldac_head + 1) % LDAC_QUEUE_DEPTH;
        u8 wake = ldac_count-- == LDAC_QUEUE_DEPTH;
        spin_unlock(&pcm_lock);
        if (wake) wake_ldac();
        if (!send_packet()) return;
    }
}
#endif

void usbpods_audio_pump(void *unused)
{
    if (!codec_active) {
        return;
    }
    spin_lock(&pcm_lock);
    u8 enabled = usb_enabled;
    u32 epoch = input_epoch;
    u32 input_rate = USBPODS_PCM_RATE(usb_format);
#if USBPODS_LHDC_SOURCE
    u8 error = lhdc_error;
#elif USBPODS_LDAC_SOURCE
    u8 error = 0;
#endif
#if USBPODS_LDAC_SOURCE
    error |= ldac_error;
#endif
    spin_unlock(&pcm_lock);
#if USBPODS_LHDC_SOURCE || USBPODS_LDAC_SOURCE
    if (error) {
        stop_pipeline();
        return;
    }
#endif
    if (!enabled) {
        return;
    }
    if (pump_epoch != epoch) {
        timestamp += packet_frames * frame_samples;
        reset_pipeline();
        pump_epoch = epoch;
    }
    if (!send_packet()) {
        return;
    }
    int sdk_capacity = bt_get_source_send_a2dp_buf_size();
    if (sdk_capacity <= 0) {
        return;
    }
    unsigned int capacity = MIN((unsigned int)sdk_capacity, sizeof(packet));
#if USBPODS_LDAC_SOURCE
    if (ldac_active) {
        if (capacity > LDAC_HEADER_BYTES) ldac_pump(capacity, epoch);
        return;
    }
#endif
#if USBPODS_LHDC_SOURCE
    if (lhdc_active) {
        if (capacity > LHDC_HEADER_BYTES) {
            lhdc_pump(capacity, epoch);
        }
        return;
    }
#endif
    /* The frame budget exceeds 5 ms of input at every negotiated block size.
     * The bound prevents monopolizing the stack when the USB ring is full. */
    unsigned int channels = encoder.mode == SBC_MODE_MONO ? 1 : 2;
    unsigned int budget_max = (sample_rate / 200 + frame_samples - 1) / frame_samples + 1;
    for (unsigned int budget = 0; budget < budget_max; budget++) {
        while (!encoded_len && pcm_samples < frame_samples) {
            s32 output[2];
            if (!read_output(&sbc_reader, epoch, input_rate, sample_rate, output)) {
                send_packet();
                return;
            }
            if (encoder.mode == SBC_MODE_MONO) {
                frame_pcm[pcm_samples] = ((output[0] + output[1]) / 2) >> 8;
            } else {
                frame_pcm[pcm_samples * 2] = output[0] >> 8;
                frame_pcm[pcm_samples * 2 + 1] = output[1] >> 8;
            }
            pcm_samples++;
        }
        if (!encoded_len) {
            unsigned int input_bytes = frame_samples * channels * 2;
            usbpods_equalizer_process(&sbc_reader.equalizer, frame_pcm, frame_samples, sample_rate, 16, channels);
            unsigned int consumed = sbc_encode(&encoder, frame_pcm, input_bytes,
                                              encoded_frame, sizeof(encoded_frame), &encoded_len);
            pcm_samples = 0;
            if (consumed != input_bytes || !encoded_len || encoded_len > capacity) {
                spin_lock(&pcm_lock);
                codec_active = 0;
                read_pos = write_pos = 0;
                spin_unlock(&pcm_lock);
                usbpods_codec_stream(0);
                printf("USBPods: SBC encode/MTU error consumed=%u written=%u mtu=%u\n",
                       consumed, encoded_len, capacity);
                return;
            }
        }
        if (packet_len + encoded_len > capacity) {
            /* Current packet is flushed every pump; this only handles a small MTU. */
            if (!send_packet()) {
                return;
            }
        }
        memcpy(packet + packet_len, encoded_frame, encoded_len);
        packet_len += encoded_len;
        encoded_len = 0;
        packet_frames++;
        if (packet_frames == 15 && !send_packet()) {
            return;
        }
    }
    send_packet();
}

void usbpods_audio_get(struct usbpods_audio_snapshot *out)
{
    usbpods_codec_get(out);
    spin_lock(&pcm_lock);
    out->streaming = codec_active && usb_enabled;
    out->usb_format = usb_enabled ? usb_format : 0;
    spin_unlock(&pcm_lock);
    out->packets = sent_packets;
    out->busy = backpressure;
    out->overflow = overflow_bytes;
}

int usbpods_audio_streaming(void)
{
    return codec_active && usb_enabled;
}

void usbpods_audio_status(void)
{
    struct usbpods_audio_snapshot live;
    usbpods_audio_get(&live);
    u32 format = live.usb_format;
    spin_lock(&pcm_lock);
    u32 backlog = write_pos - read_pos;
    u32 peak = pcm_peak;
    u32 capacity = pcm_capacity;
#if USBPODS_LHDC_SOURCE
    u8 active = lhdc_active;
    u32 max_us = lhdc_encode_max_us;
    u32 late = lhdc_encode_late;
    u32 frame_us = lhdc_config.frame_us;
    u32 queue_full = lhdc_queue_full;
    u32 queue_max_us = lhdc_queue_max_us;
#endif
    spin_unlock(&pcm_lock);
    printf("Audio: stream=%d USB=%uHz/%u-bit Bluetooth=%uHz/%u-bit packets=%u backlog=%u bytes "
           "pcm-peak=%u/%u overflow=%u idle-drop=%u bad-USB=%u busy=%u\n",
           usbpods_audio_streaming(), USBPODS_PCM_RATE(format), USBPODS_PCM_BITS(format),
           sample_rate, sample_bits, sent_packets, backlog, peak, capacity,
           overflow_bytes, idle_drop_bytes, malformed_packets, backpressure);
#if USBPODS_LHDC_SOURCE
    if (active) {
        printf("Audio: LHDC V5 max encode=%u us/frame budget=%u us late=%u q-full=%u max queue=%u us\n",
               max_us, frame_us, late, queue_full, queue_max_us);
    }
#endif
#if USBPODS_LDAC_SOURCE
    if (live.codec == USBPODS_CODEC_LDAC) {
        spin_lock(&pcm_lock);
        u32 ld_max = ldac_encode_max_us, ld_late = ldac_encode_late;
        u32 ld_full = ldac_queue_full, ld_queue_us = ldac_queue_max_us;
        u8 ld_mode = ldac_backend;
        spin_unlock(&pcm_lock);
        printf("Audio: LDAC FFT=%s max encode=%u us/128 samples budget=%u us late=%u q-full=%u max queue=%u us\n",
               ld_mode == 2 ? "WL83" : "software", ld_max,
               sample_rate ? LDAC_INPUT_SAMPLES * 1000000u / sample_rate : 0,
               ld_late, ld_full, ld_queue_us);
    }
#endif
}
