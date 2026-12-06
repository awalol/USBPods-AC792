#include "app_config.h"
#include "system/includes.h"
#include "system/spinlock.h"
#include "codec/sbc_enc.h"
#include "usbpods.h"
#include "resample_taps.h"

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
static u16 gain[2] = {100, 100};
static u8 codec_active;
static sbc_t encoder;
static void *encoder_storage;
static u32 sample_rate;
static u32 timestamp;
static s16 history[2][16];
static int phase;
static int numerator;
static int denominator;
static const s16 (*taps)[16];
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
    memset(history, 0, sizeof(history));
    phase = numerator;
    pcm_samples = packet_len = packet_frames = encoded_len = 0;
    timestamp = 0;
}

void usbpods_audio_init(void)
{
    /* Buffer allocation is deferred until the native codec START callback. */
}

void usbpods_audio_usb_format(u32 rate, u8 channels, u8 bits, u8 enabled)
{
    spin_lock(&pcm_lock);
    usb_enabled = enabled && rate == 48000 && channels == 2 && bits == 16;
    read_pos = write_pos = 0;
    input_epoch++;
    spin_unlock(&pcm_lock);
    if (enabled && !usb_enabled) {
        printf("USBPods: unsupported USB format %u/%u/%u\n", rate, channels, bits);
    }
}

void usbpods_audio_rx(void *priv, void *data, int len)
{
    if (len <= 0 || (len & 3) || (u32)len > sizeof(pcm_ring)) {
        malformed_packets++;
        return;
    }
    spin_lock(&pcm_lock);
    if (usb_enabled && codec_active) {
        u32 used = write_pos - read_pos;
        if (used + len > sizeof(pcm_ring)) {
            u32 dropped = used + len - sizeof(pcm_ring);
            read_pos += dropped; /* Always a whole stereo S16 frame. */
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

static int read_stereo(s16 *out)
{
    spin_lock(&pcm_lock);
    if (write_pos - read_pos < 4) {
        spin_unlock(&pcm_lock);
        return 0;
    }
    memcpy(out, pcm_ring + read_pos % sizeof(pcm_ring), 4);
    out[0] = (s32)out[0] * gain[0] / 100;
    out[1] = (s32)out[1] * gain[1] / 100;
    read_pos += 4;
    spin_unlock(&pcm_lock);
    return 1;
}

static int resample_one(s16 *out)
{
    while (phase >= numerator) {
        s16 input[2];
        if (!read_stereo(input)) {
            return 0;
        }
        for (int ch = 0; ch < 2; ch++) {
            memmove(history[ch] + 1, history[ch], 15 * sizeof(s16));
            history[ch][0] = input[ch];
        }
        phase -= numerator;
    }
    for (int ch = 0; ch < 2; ch++) {
        if (!taps) {
            out[ch] = history[ch][0];
        } else {
            s32 sum = 0;
            for (int i = 0; i < 16; i++) {
                sum += (s32)history[ch][i] * taps[phase][i];
            }
            sum >>= 15;
            out[ch] = sum > 32767 ? 32767 : sum < -32768 ? -32768 : sum;
        }
    }
    phase += denominator;
    return 1;
}

/* Native weak hook: param is sbc_t's negotiated configuration, or NULL on STOP.
 * Copy fields only; its private encoder pointers belong to the SDK. */
int a2dp_sbc_encoder_init(void *param)
{
    spin_lock(&pcm_lock);
    codec_active = 0;
    read_pos = write_pos = 0;
    spin_unlock(&pcm_lock);
    sample_rate = 0;
    reset_pipeline();
    if (!param) {
        return 0;
    }
    const sbc_t *cfg = param;
    if (cfg->frequency > SBC_FREQ_48000 || cfg->blocks > SBC_BLK_16 ||
        cfg->subbands > SBC_SB_8 || cfg->mode > SBC_MODE_JOINT_STEREO) {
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
    numerator = sample_rate == 44100 ? 147 : sample_rate == 32000 ? 2 : 1;
    denominator = sample_rate == 44100 ? 160 : sample_rate == 48000 ? 1 : 3;
    taps = sample_rate == 44100 ? taps_44100 :
           sample_rate == 32000 ? taps_32000 :
           sample_rate == 16000 ? taps_16000 : NULL;
    frame_samples = ((encoder.blocks + 1) * 4) * (encoder.subbands ? 8 : 4);
    reset_pipeline();
    spin_lock(&pcm_lock);
    read_pos = write_pos = 0;
    pump_epoch = input_epoch;
    codec_active = 1;
    spin_unlock(&pcm_lock);
    printf("USBPods: SBC %uHz mode=%u bitpool=%u samples/frame=%u\n",
           sample_rate, encoder.mode, encoder.bitpool, frame_samples);
    return 0;
}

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

void usbpods_audio_pump(void *unused)
{
    if (!codec_active) {
        return;
    }
    spin_lock(&pcm_lock);
    u8 enabled = usb_enabled;
    u32 epoch = input_epoch;
    spin_unlock(&pcm_lock);
    if (!enabled) {
        return;
    }
    if (pump_epoch != epoch) {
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
    /* The frame budget exceeds 5 ms of input at every negotiated block size.
     * The bound prevents monopolizing the stack when the USB ring is full. */
    unsigned int channels = encoder.mode == SBC_MODE_MONO ? 1 : 2;
    unsigned int budget_max = (sample_rate / 200 + frame_samples - 1) / frame_samples + 1;
    for (unsigned int budget = 0; budget < budget_max; budget++) {
        while (!encoded_len && pcm_samples < frame_samples) {
            s16 output[2];
            if (!resample_one(output)) {
                send_packet();
                return;
            }
            if (encoder.mode == SBC_MODE_MONO) {
                frame_pcm[pcm_samples] = ((s32)output[0] + output[1]) / 2;
            } else {
                frame_pcm[pcm_samples * 2] = output[0];
                frame_pcm[pcm_samples * 2 + 1] = output[1];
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

int usbpods_audio_streaming(void)
{
    return codec_active && usb_enabled;
}

void usbpods_audio_status(void)
{
    printf("Audio: stream=%d SBC=%uHz packets=%u backlog=%u bytes "
           "overflow=%u idle-drop=%u bad-USB=%u busy=%u\n",
           usbpods_audio_streaming(), sample_rate, sent_packets, write_pos - read_pos,
           overflow_bytes, idle_drop_bytes, malformed_packets, backpressure);
}
