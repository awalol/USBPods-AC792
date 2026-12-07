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

#if USBPODS_LHDC_SOURCE
#include "lhdcv5_enc.h"
#define LHDC_MAX_FRAME_SAMPLES 480
#define LHDC_HEADER_BYTES 2
static lhdcv5_enc_t *lhdc_encoder;
static u16 lhdc_mtu;
static u8 lhdc_quality;
static u8 lhdc_seq;
static u32 lhdc_encode_max_us;
#endif

/* These interfaces are used by sdk/audio/framework/nodes/a2dp_tx_node.c.
 * Pump and codec lifecycle run exclusively on the native btstack task. */
extern int bt_source_a2dp_send_media_packet(void *priv, u8 *data, int len,
                                          int frame_count, u32 timestamp);
extern int bt_get_source_send_a2dp_buf_size(void);

static spinlock_t pcm_lock;
static u8 pcm_ring[USBPODS_PCM_BUFFER_BYTES] __attribute__((aligned(32)));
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
static struct src_buffers *src_pcm;
static void *resampler;
static struct resample_frame src_input, src_output;
static int src_output_pos;
static u8 src_error;
#if USBPODS_LHDC_SOURCE
static u8 lhdc_pcm[LHDC_MAX_FRAME_SAMPLES * 2 * 3];
#endif
static s16 frame_pcm[256];
static unsigned int frame_samples;
static unsigned int pcm_samples;
static u8 packet[754];
static unsigned int packet_len;
static unsigned int packet_frames;
static u8 encoded_frame[512];
static unsigned int encoded_len;

static void reset_pipeline(void)
{
    pcm_samples = packet_len = packet_frames = encoded_len = 0;
    if (resampler) {
        audio_src_base_close(resampler);
        resampler = NULL;
    }
    if (src_pcm) {
        media_dma_free(src_pcm);
        src_pcm = NULL;
    }
    src_input.len = src_input.offset = src_output.len = src_output_pos = 0;
    src_error = 0;
}

void usbpods_audio_init(void)
{
    /* Buffer allocation is deferred until the native codec START callback. */
    struct usbpods_settings cfg;
    usbpods_settings_get(&cfg);
    software_volume = cfg.usb_volume;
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
    spin_unlock(&pcm_lock);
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

void usbpods_audio_rx(void *priv, void *data, int len)
{
    spin_lock(&pcm_lock);
    if (usb_enabled && (len <= 0 || (u32)len > sizeof(pcm_ring) || len % usb_frame_bytes)) {
        malformed_packets++;
    } else if (usb_enabled && codec_active) {
        u32 used = write_pos - read_pos;
        if (used + len > sizeof(pcm_ring)) {
            u32 dropped = used + len - sizeof(pcm_ring);
            dropped = (dropped + usb_frame_bytes - 1) / usb_frame_bytes * usb_frame_bytes;
            read_pos += dropped;
            overflow_bytes += dropped;
        }
        u32 offset = write_pos % sizeof(pcm_ring);
        u32 first = MIN((u32)len, sizeof(pcm_ring) - offset);
        memcpy(pcm_ring + offset, data, first);
        memcpy(pcm_ring, (u8 *)data + first, len - first);
        write_pos += len;
    } else if (usb_enabled) {
        /* USB can stream while headphones are still pairing. Keep those
         * samples out of the live audio queue and its overflow diagnostics. */
        idle_drop_bytes += len;
    }
    spin_unlock(&pcm_lock);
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
static int read_stereo(s32 out[2])
{
    spin_lock(&pcm_lock);
    if (pump_epoch != input_epoch || write_pos - read_pos < usb_frame_bytes) {
        spin_unlock(&pcm_lock);
        return 0;
    }
    u8 bytes[6];
    u32 offset = read_pos % sizeof(pcm_ring);
    u32 first = MIN((u32)usb_frame_bytes, sizeof(pcm_ring) - offset);
    memcpy(bytes, pcm_ring + offset, first);
    memcpy(bytes + first, pcm_ring, usb_frame_bytes - first);
    u8 sample_bytes = usb_frame_bytes / 2;
    u16 left = gain[0] * software_volume;
    u16 right = gain[1] * software_volume;
    read_pos += usb_frame_bytes;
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
        /* Split the product to keep full S24 precision without 64-bit division. */
        out[ch] = (raw / 10000) * scale[ch] + (raw % 10000) * scale[ch] / 10000;
    }
    return 1;
}

static int open_resampler(u32 input_rate)
{
    src_pcm = media_dma_malloc(sizeof(*src_pcm));
    if (src_pcm) {
        resampler = audio_src_base_open(2, input_rate, sample_rate,
                        SET_RESAMPLE_TYPE(AUDIO_SAMPLE_FMT_24BIT, AUDIO_ONLY_RESAMPLE));
        if (resampler) {
            src_input = (struct resample_frame){.nch = 2, .size = sizeof(src_pcm->input),
                                                .data = src_pcm->input};
            src_output = (struct resample_frame){.nch = 2, .size = sizeof(src_pcm->output),
                                                 .data = src_pcm->output};
            printf("USBPods: hardware SRC %u -> %u Hz\n", input_rate, sample_rate);
            src_error = 0;
            return 1;
        }
        media_dma_free(src_pcm);
        src_pcm = NULL;
    }
    if (!src_error) {
        printf("USBPods: hardware SRC unavailable for %u -> %u Hz\n", input_rate, sample_rate);
        src_error = 1;
    }
    return 0;
}

static int read_output(u32 input_rate, s32 out[2])
{
    if (input_rate == sample_rate) {
        return read_stereo(out);
    }
    if (!resampler && !open_resampler(input_rate)) {
        return 0;
    }
    if (src_output_pos == src_output.len) {
        const int frame_bytes = sizeof(s32) * 2;
        if (src_input.offset == src_input.len) {
            src_input.offset = src_input.len = 0;
            for (int i = 0; i < SRC_INPUT_FRAMES && read_stereo(src_pcm->input + i * 2); i++) {
                src_input.len += frame_bytes;
            }
        }
        if (!src_input.len) {
            return 0;
        }
        src_output_pos = src_output.len = 0;
        audio_src_base_frame_resample(resampler, &src_input, &src_output);
        if (src_output.len < frame_bytes) {
            return 0;
        }
    }
    memcpy(out, (u8 *)src_pcm->output + src_output_pos, sizeof(s32) * 2);
    src_output_pos += sizeof(s32) * 2;
    return 1;
}

static void stop_pipeline(void)
{
    usbpods_codec_stream(0);
    spin_lock(&pcm_lock);
    codec_active = 0;
    read_pos = write_pos = 0;
    spin_unlock(&pcm_lock);
    sample_rate = 0;
    sample_bits = 0;
    reset_pipeline();
#if USBPODS_LHDC_SOURCE
    lhdcv5_enc_free(lhdc_encoder);
    lhdc_encoder = NULL;
#endif
}

static void start_pipeline(void)
{
    reset_pipeline();
    timestamp = 0;
    spin_lock(&pcm_lock);
    read_pos = write_pos = 0;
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
    start_pipeline();
    printf("USBPods: SBC %uHz mode=%u bitpool=%u samples/frame=%u\n",
           sample_rate, encoder.mode, encoder.bitpool, frame_samples);
    struct usbpods_bt_snapshot peer;
    usbpods_bt_get(&peer);
    usbpods_codec_log(peer.name);
    return 0;
}

#if USBPODS_LHDC_SOURCE
static int lhdc_init_encoder(void)
{
    return lhdcv5_enc_init_encoder(lhdc_encoder, sample_rate, sample_bits, lhdc_quality,
                                   lhdc_mtu, LHDC_ENC_INTERVAL_10MS);
}

int usbpods_lhdc_stream_start(const u8 *addr)
{
    stop_pipeline();
    int capacity = bt_get_source_send_a2dp_buf_size() - LHDC_HEADER_BYTES;
    if (capacity < (int)LHDC_MTU_MIN) {
        printf("USBPods: LHDC V5 MTU too small (%d)\n", capacity);
        return -1;
    }
    lhdc_mtu = MIN((unsigned int)capacity, sizeof(packet) - LHDC_HEADER_BYTES);
    u32 format = usbpods_lhdc_source_format(addr);
    const u32 bitrate = usbpods_lhdc_stream_bitrate(addr, lhdc_mtu);
    switch (bitrate) {
    case 240000:
    case 256000: lhdc_quality = LHDC_QUALITY_LOW3; break;
    case 400000: lhdc_quality = LHDC_QUALITY_LOW; break;
    case 480000:
    case 500000: lhdc_quality = LHDC_QUALITY_MID; break;
    case 900000: lhdc_quality = LHDC_QUALITY_HIGH; break;
    case 1000000: lhdc_quality = LHDC_QUALITY_HIGH1; break;
    default:
        printf("USBPods: no negotiated LHDC V5 rate fits %u-byte payload\n", lhdc_mtu);
        return -1;
    }
    sample_rate = USBPODS_PCM_RATE(format);
    sample_bits = USBPODS_PCM_BITS(format);
    lhdc_encoder = lhdcv5_enc_new(LHDC_VERSION_1);
    if (!lhdc_encoder || lhdc_init_encoder() != LHDC_FRET_SUCCESS ||
        lhdcv5_enc_get_block_size(lhdc_encoder, &frame_samples) != LHDC_FRET_SUCCESS ||
        frame_samples == 0 || frame_samples > LHDC_MAX_FRAME_SAMPLES) {
        puts("USBPods: LHDC V5 encoder initialization failed\n");
        stop_pipeline();
        return -1;
    }
    lhdc_seq = 0;
    lhdc_encode_max_us = 0;
    usbpods_codec_negotiated_lhdc(format, bitrate);
    start_pipeline();
    printf("USBPods: LHDC V5 %uHz/%u-bit %ukbps, payload MTU=%u, samples/frame=%u\n",
           sample_rate, sample_bits, bitrate / 1000, lhdc_mtu, frame_samples);
    return 0;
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

#if USBPODS_LHDC_SOURCE
static void lhdc_pump(unsigned int capacity, u32 input_rate)
{
    /* Consume one frame on schedule and allow one frame to catch up. */
    for (unsigned int budget = 0; budget < 2; budget++) {
        while (pcm_samples < frame_samples) {
            s32 output[2];
            if (!read_output(input_rate, output)) {
                return;
            }
            u8 sample_bytes = sample_bits / 8;
            u8 *pcm = lhdc_pcm + pcm_samples * 2 * sample_bytes;
            for (int ch = 0; ch < 2; ch++) {
                u32 sample = sample_bits == 24 ? output[ch] : output[ch] >> 8;
                for (int i = 0; i < sample_bytes; i++) {
                    *pcm++ = sample >> (i * 8);
                }
            }
            pcm_samples++;
        }
        u32 bytes = 0, frames = 0;
        u32 started = jiffies_usec();
        int ret = lhdcv5_enc_encode(lhdc_encoder, lhdc_pcm,
                                    frame_samples * 2 * (sample_bits / 8), packet + LHDC_HEADER_BYTES,
                                    capacity - LHDC_HEADER_BYTES, &bytes, &frames);
        u32 elapsed = jiffies_usec() - started;
        if (elapsed > lhdc_encode_max_us) {
            lhdc_encode_max_us = elapsed;
        }
        pcm_samples = 0;
        if (ret != LHDC_FRET_SUCCESS || (bytes && (!frames || frames > 15))) {
            printf("USBPods: LHDC V5 encode failed (%d, %u bytes, %u frames)\n", ret, bytes, frames);
            stop_pipeline();
            return;
        }
        if (bytes) {
            packet[0] = frames << 2;
            packet[1] = lhdc_seq++;
            packet_len = bytes + LHDC_HEADER_BYTES;
            packet_frames = frames;
            if (!send_packet()) {
                return;
            }
        }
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
    spin_unlock(&pcm_lock);
    if (!enabled) {
        return;
    }
    if (pump_epoch != epoch) {
        timestamp += packet_frames * frame_samples;
        reset_pipeline();
#if USBPODS_LHDC_SOURCE
        if (lhdc_encoder) {
            /* Discard incomplete PCM and encoded frames across USB formats. */
            lhdcv5_enc_setup_mem(lhdc_encoder, LHDC_VERSION_1);
            if (lhdc_init_encoder() != LHDC_FRET_SUCCESS) {
                stop_pipeline();
                return;
            }
        }
#endif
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
#if USBPODS_LHDC_SOURCE
    if (lhdc_encoder) {
        if (capacity > LHDC_HEADER_BYTES) {
            lhdc_pump(capacity, input_rate);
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
            if (!read_output(input_rate, output)) {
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
    printf("Audio: stream=%d USB=%uHz/%u-bit Bluetooth=%uHz/%u-bit packets=%u backlog=%u bytes "
           "overflow=%u idle-drop=%u bad-USB=%u busy=%u\n",
           usbpods_audio_streaming(), USBPODS_PCM_RATE(format), USBPODS_PCM_BITS(format),
           sample_rate, sample_bits, sent_packets, write_pos - read_pos,
           overflow_bytes, idle_drop_bytes, malformed_packets, backpressure);
#if USBPODS_LHDC_SOURCE
    if (lhdc_encoder) {
        printf("Audio: LHDC V5 max encode=%u us/frame\n", lhdc_encode_max_us);
    }
#endif
}
