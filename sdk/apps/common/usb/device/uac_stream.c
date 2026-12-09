#include "app_config.h"
#include "system/includes.h"
#include "usb/usb_config.h"
#include "usb/device/usb_stack.h"
#include "event/device_event.h"

#if TCFG_USB_SLAVE_AUDIO_ENABLE
#include "usb/device/uac_audio.h"
#include "uac_stream.h"
#if USBPODS_WEB_CONFIG
#include "usbpods.h"
#endif

#define LOG_TAG_CONST       USB
#define LOG_TAG             "[UAC]"
#define LOG_ERROR_ENABLE
#define LOG_DEBUG_ENABLE
#define LOG_INFO_ENABLE
/* #define LOG_DUMP_ENABLE */
#define LOG_CLI_ENABLE
#include "debug.h"

#define UAC_DEBUG_ECHO_MODE 0

static u8 speaker_stream_is_open[USB_MAX_HW_NUM];

struct uac_speaker_handle {
#if !TCFG_USB_SLAVE_AUDIO_SPK_ENABLE
    cbuffer_t cbuf;
    void *buffer;
#endif
    u32 samplerate;
    u32 bitwidth;
    u32 last_spk_l_vol;
    u32 last_spk_r_vol;
    volatile u8 need_resume;
    u8 channel;
    u8 alive;
};

static void (*uac_rx_handler[USB_MAX_HW_NUM])(void *, void *, int);
static void *uac_rx_priv[USB_MAX_HW_NUM];

#ifndef UAC_BUFFER_SIZE
#if (SOUNDCARD_ENABLE)
#define UAC_BUFFER_SIZE     (4 * 1024)
#else
#define UAC_BUFFER_SIZE     (2 * 1024)
#endif
#endif

#define UAC_BUFFER_MAX		(UAC_BUFFER_SIZE * 50 / 100)

static struct uac_speaker_handle *uac_speaker[USB_MAX_HW_NUM];

#if USB_MALLOC_ENABLE
#else
static struct uac_speaker_handle uac_speaker_handle[USB_MAX_HW_NUM] SEC(.uac_var);
static u8 uac_rx_buffer[USB_MAX_HW_NUM][UAC_BUFFER_SIZE] ALIGNED(4) SEC(.uac_rx);
#endif

void set_uac_speaker_rx_handler(const usb_dev usb_id, void *priv, void (*rx_handler)(void *, void *, int))
{
    uac_rx_priv[usb_id] = priv;
    uac_rx_handler[usb_id] = rx_handler;
}

void uac_speaker_stream_write(const usb_dev usb_id, const u8 *obuf, u32 len)
{
    if (speaker_stream_is_open[usb_id]) {
#if TCFG_USB_SLAVE_AUDIO_SPK_ENABLE
        if (uac_rx_handler[usb_id]) {
            uac_rx_handler[usb_id](uac_rx_priv[usb_id], (void *)obuf, len);
        }
#else
        //write dac
        int wlen = cbuf_write(&uac_speaker[usb_id]->cbuf, (void *)obuf, len);
        if (wlen != len) {
            //putchar('W');
        }
        //if (uac_speaker[usb_id]->rx_handler) {
        if (uac_rx_handler[usb_id]) {
            /* if (uac_speaker[usb_id]->cbuf.data_len >= UAC_BUFFER_MAX) { */
            // 马上就要满了，赶紧取走
            uac_speaker[usb_id]->need_resume = 1; //2020-12-22注:无需唤醒
            /* } */
            if (uac_speaker[usb_id]->need_resume) {
                uac_speaker[usb_id]->need_resume = 0;
                uac_rx_handler[usb_id](uac_rx_priv[usb_id], (void *)obuf, len);
                //uac_speaker[usb_id]->rx_handler(0, (void *)obuf, len);
            }
        }
        uac_speaker[usb_id]->alive = 0;
#endif
    }
}

#if USBPODS_WEB_CONFIG
#define SPK_RX_PACKET_BYTES (((SPK_AUDIO_RATE + 999) / 1000) * SPK_CHANNEL * (SPK_AUDIO_RES_2 / 8))
#define SPK_RX_MAX_GAP_PACKETS 2

struct spk_rx_state {
    u8 pcm[(1 + SPK_RX_MAX_GAP_PACKETS) * SPK_RX_PACKET_BYTES];
    u8 last_frame[SPK_CHANNEL * (SPK_AUDIO_RES_2 / 8)];
    u32 last_us;
    u16 last_sof;
    u8 have_last_frame;
    u8 lost_packets;
    u8 recover_after_rx_error;
};

static struct spk_rx_state spk_rx[USB_MAX_HW_NUM];
static volatile struct usbpods_uac_rx_diagnostics spk_rx_diag = {.magic = 0x58524155};


void uac_speaker_stream_reset_rx(usb_dev usb_id)
{
    spk_rx[usb_id].have_last_frame = 0;
    spk_rx[usb_id].lost_packets = 0;
    spk_rx[usb_id].recover_after_rx_error = 0;
    spk_rx_diag.resets++;
}

void uac_speaker_stream_get_rx_diagnostics(struct usbpods_uac_rx_diagnostics *out)
{
    /* EP0 and speaker IRQ on the active controller, no PCM lock. These
     * cumulative counters are for debugging, not part of stream state. */
    *out = spk_rx_diag;
}

/* Scale packed S16 to S24 so rounding the interpolation step costs less
 * than one S16 LSB even over two 96 kHz packets. */
static s32 spk_rx_sample(const u8 *p, u32 bytes)
{
    u32 word = p[0] | ((u32)p[1] << 8);
    if (bytes == 2) {
        return (s16)word * 256;
    }
    word |= (u32)p[2] << 16;
    return (s32)(word << 8) >> 8;
}

static void spk_rx_interpolate(u8 *out, const u8 *last, const u8 *next,
                               u32 frames, u32 sample_bytes)
{
    const u32 frame_bytes = sample_bytes * SPK_CHANNEL;
    for (u32 ch = 0; ch < SPK_CHANNEL; ch++) {
        s32 sample = spk_rx_sample(last, sample_bytes);
        s32 step = (spk_rx_sample(next, sample_bytes) - sample) / (s32)(frames + 1);
        u8 *dst = out;
        for (u32 i = 0; i < frames; i++, dst += frame_bytes) {
            sample += step;
            u32 word = (u32)(sample_bytes == 2 ? sample >> 8 : sample);
            dst[0] = word;
            dst[1] = word >> 8;
            if (sample_bytes == 3) {
                dst[2] = word >> 16;
            }
        }
        last += sample_bytes;
        next += sample_bytes;
        out += sample_bytes;
    }
}

void uac_speaker_stream_receive(usb_dev usb_id, const u8 *dma_buffer, u32 packet_limit)
{
    const u32 ep = SPK_ISO_EP_OUT;
    const u32 errors = RXCSRP_OverRun | RXCSRP_DataError | RXCSRP_IncompRx;
    const u32 csr = usb_read_rxcsr(usb_id, ep);
    if (csr & errors) {
        spk_rx_diag.last_error_csr = csr;
        spk_rx_diag.overrun_packets += !!(csr & RXCSRP_OverRun);
        spk_rx_diag.data_errors += !!(csr & RXCSRP_DataError);
        spk_rx_diag.incomplete_packets += !!(csr & RXCSRP_IncompRx);
    }
    if (!(csr & (RXCSRP_RxPktRdy | errors))) {
        return;
    }

    struct spk_rx_state *rx = &spk_rx[usb_id];
    if (usb_id && (csr & errors)) {
        rx->recover_after_rx_error = 1;
    }
    const struct uac_speaker_handle *speaker = uac_speaker[usb_id];
    const u32 bits = speaker_stream_is_open[usb_id] && speaker ? speaker->bitwidth : 0;
    const u32 sample_bytes = bits / 8;
    const u32 frame_bytes = sample_bytes * SPK_CHANNEL;
    u32 len = csr & errors ? 0 : usb_read_rxcount(usb_id, ep);
    u8 *packet = rx->pcm + SPK_RX_MAX_GAP_PACKETS * SPK_RX_PACKET_BYTES;

    if (!dma_buffer || (bits != 16 && bits != 24)) {
        len = 0;
    } else if ((csr & errors) || len > packet_limit || len > SPK_RX_PACKET_BYTES ||
               len % frame_bytes) {
        if (len > packet_limit || len > SPK_RX_PACKET_BYTES) {
            spk_rx_diag.last_bad_count = len;
            spk_rx_diag.oversized_packets++;
        } else if (len && len % frame_bytes) {
            spk_rx_diag.last_bad_count = len;
            spk_rx_diag.malformed_packets++;
        }
        if (rx->have_last_frame && rx->lost_packets < SPK_RX_MAX_GAP_PACKETS) {
            rx->lost_packets++;
        }
        len = 0;
    } else if (!len) {
        spk_rx_diag.empty_packets++;
    }

    if (!len) {
        usb_write_rxcsr(usb_id, ep, (csr & ~(errors | RXCSRP_SendStall | RXCSRP_SentStall)) |
                        RXCSRP_FlushFIFO);
        return;
    }
    /* With a non-NULL destination and this packet's actual size, the SDK
     * copies before releasing the FIFO and does not read a second packet. */
    if (usb_g_iso_read(usb_id, ep, packet, len, 0) != len) {
        spk_rx_diag.read_mismatches++;
        return;
    }

    const u32 now = jiffies_usec();
    const u16 sof = usb_read_sofframe(usb_id);
    const u32 elapsed = now - rx->last_us;
    const u8 quarantine = rx->recover_after_rx_error;
    /* On HUSB we observed a normal-length packet shifted by one byte just
     * after DataError. After an RX error, drain the first successful read
     * without feeding its data to the encoder. Conceal it with the gap. */
    if (quarantine) {
        rx->recover_after_rx_error = 0;
        spk_rx_diag.quarantined_packets++;
        if (rx->have_last_frame && rx->lost_packets < SPK_RX_MAX_GAP_PACKETS) {
            rx->lost_packets++;
        }
        return;
    }
    const u32 sof_delta = ((u32)sof - rx->last_sof) & 0x7ff;
    u32 lost = rx->lost_packets;
    /* A missed transaction need not raise an IRQ. On HUSB require both
     * the bus frame and elapsed time to agree before inferring a loss. */
    if (usb_id && rx->have_last_frame && sof_delta >= 2 &&
        sof_delta <= 1 + SPK_RX_MAX_GAP_PACKETS &&
        elapsed >= sof_delta * 1000 - 250 && elapsed <= sof_delta * 1000 + 250) {
        lost = MAX(lost, sof_delta - 1);
    }
    /* Don't join stale PCM to a new burst after an idle gap. */
    if (elapsed > (1 + SPK_RX_MAX_GAP_PACKETS) * 1000 + 500) {
        lost = 0;
    }

    const u32 gap_frames = MIN((speaker->samplerate * lost + 500) / 1000,
                               SPK_RX_MAX_GAP_PACKETS * (SPK_AUDIO_RATE / 1000));
    const u32 gap_bytes = gap_frames * frame_bytes;
    spk_rx_diag.packets++;
    spk_rx_diag.usb_frames += len / frame_bytes;
    if (!spk_rx_diag.min_packet_len || len < spk_rx_diag.min_packet_len) {
        spk_rx_diag.min_packet_len = len;
    }
    if (len > spk_rx_diag.max_packet_len) {
        spk_rx_diag.max_packet_len = len;
    }
    if (rx->have_last_frame) {
        spk_rx_diag.max_gap_us = MAX(spk_rx_diag.max_gap_us, elapsed);
        spk_rx_diag.max_sof_delta = MAX(spk_rx_diag.max_sof_delta, sof_delta);
        if (elapsed > 2500) {
            spk_rx_diag.gaps_3ms_plus++;
        } else if (elapsed >= 1500) {
            spk_rx_diag.gaps_2ms++;
        }
        /* One left-channel boundary measurement, no scanning/copying PCM
         * for the diagnostic and no extra work under the audio lock. */
        s32 step = spk_rx_sample(packet, sample_bytes) - spk_rx_sample(rx->last_frame, sample_bytes);
        u32 abs_step = step < 0 ? -step : step;
        spk_rx_diag.max_packet_step = MAX(spk_rx_diag.max_packet_step, abs_step);
        spk_rx_diag.sample_steps += abs_step >= (1 << 19);
    }
    if (gap_frames) {
        spk_rx_diag.inferred_lost_packets += lost;
        spk_rx_diag.reconstructed_frames += gap_frames;
        spk_rx_interpolate(packet - gap_bytes, rx->last_frame, packet, gap_frames, sample_bytes);
    }
    memcpy(rx->last_frame, packet + len - frame_bytes, frame_bytes);
    rx->lost_packets = 0;
    rx->last_us = now;
    rx->last_sof = sof;
    rx->have_last_frame = 1;
    uac_speaker_stream_write(usb_id, packet - gap_bytes, gap_bytes + len);
}
#endif

void uac_speaker_stream_get_volume(const usb_dev usb_id, u16 *l_vol, u16 *r_vol)
{
    uac_get_cur_vol(usb_id, l_vol, r_vol);
}

u8 uac_speaker_stream_status(const usb_dev usb_id)
{
    return speaker_stream_is_open[usb_id];
}

void uac_speaker_stream_open(const usb_dev usb_id, u32 samplerate, u32 ch, u32 bitwidth)
{
    log_info("%s", __func__);

#if USBPODS_WEB_CONFIG
    uac_speaker_stream_reset_rx(usb_id);
#endif
#if TCFG_USB_SLAVE_AUDIO_SPK_ENABLE
    if (speaker_stream_is_open[usb_id]) {
        if (uac_speaker[usb_id]->samplerate != samplerate ||
            uac_speaker[usb_id]->channel != ch ||
            uac_speaker[usb_id]->bitwidth != bitwidth) {
            uac_speaker[usb_id]->samplerate = samplerate;
            uac_speaker[usb_id]->channel = ch;
            uac_speaker[usb_id]->bitwidth = bitwidth;
#if USBPODS_WEB_CONFIG
            usbpods_usb_format_changed(usb_id, samplerate, ch, bitwidth, 1);
#endif
            /* pc_spk_set_fmt(usb_id, ch, bitwidth, samplerate); */
            struct device_event event = {0};
            event.event = USB_AUDIO_PLAY_RESTART;
            event.value = (int)((ch << 28) | (bitwidth << 20) | samplerate);
            event.arg = (void *)(int)usb_id;
            device_event_notify(DEVICE_EVENT_FROM_UAC, &event);
        }
        return;
    }
#else
    if (speaker_stream_is_open[usb_id]) {
        return;
    }
#endif

    if (!uac_speaker[usb_id]) {
#if USB_MALLOC_ENABLE
        uac_speaker[usb_id] = zalloc(sizeof(struct uac_speaker_handle));
        if (!uac_speaker[usb_id]) {
            return;
        }

#if !TCFG_USB_SLAVE_AUDIO_SPK_ENABLE
        uac_speaker[usb_id]->buffer = malloc(UAC_BUFFER_SIZE);
        if (!uac_speaker[usb_id]->buffer) {
            free(uac_speaker[usb_id]);
            uac_speaker[usb_id] = NULL;
            return;
        }
#endif
#else
        uac_speaker[usb_id] = &uac_speaker_handle[usb_id];
#if !TCFG_USB_SLAVE_AUDIO_SPK_ENABLE
        memset(uac_speaker[usb_id], 0, sizeof(struct uac_speaker_handle));
        uac_speaker[usb_id]->buffer = uac_rx_buffer[usb_id];
#endif
#endif
        uac_speaker[usb_id]->last_spk_l_vol = (u32) - 1;
        uac_speaker[usb_id]->last_spk_r_vol = (u32) - 1;
    }

    uac_speaker[usb_id]->channel = ch;
    uac_speaker[usb_id]->samplerate = samplerate;
    uac_speaker[usb_id]->bitwidth = bitwidth;
#if USBPODS_WEB_CONFIG
    usbpods_usb_format_changed(usb_id, samplerate, ch, bitwidth, 1);
#endif
    //uac_speaker[usb_id]->rx_handler = NULL;

#if TCFG_USB_SLAVE_AUDIO_SPK_ENABLE
    /* pc_spk_set_fmt(usb_id, ch, bitwidth, samplerate); */
#else
    cbuf_init(&uac_speaker[usb_id]->cbuf, uac_speaker[usb_id]->buffer, UAC_BUFFER_SIZE);
#endif

    struct device_event event = {0};
    event.event = USB_AUDIO_PLAY_OPEN;
    event.value = (int)((ch << 28) | (bitwidth << 20) | samplerate);
    event.arg = (void *)(int)usb_id;

#if !UAC_DEBUG_ECHO_MODE
    device_event_notify(DEVICE_EVENT_FROM_UAC, &event);
#endif

    speaker_stream_is_open[usb_id] = 1;
}

void uac_speaker_stream_close(const usb_dev usb_id, int release)
{
    log_info("%s", __func__);

#if USBPODS_WEB_CONFIG
    uac_speaker_stream_reset_rx(usb_id);
#endif
    if (speaker_stream_is_open[usb_id] == 0) {
        return;
    }

    speaker_stream_is_open[usb_id] = 0;
#if USBPODS_WEB_CONFIG
    usbpods_usb_format_changed(usb_id, 0, 0, 0, 0);
#endif

    if (uac_speaker[usb_id]) {
#if USB_MALLOC_ENABLE
#if !TCFG_USB_SLAVE_AUDIO_SPK_ENABLE
        if (uac_speaker[usb_id]->buffer) {
            free(uac_speaker[usb_id]->buffer);
        }
#endif
        free(uac_speaker[usb_id]);
#endif
        uac_speaker[usb_id] = NULL;
        uac_rx_handler[usb_id] = NULL;
        uac_rx_priv[usb_id] = NULL;
    }

    struct device_event event = {0};
    event.event = USB_AUDIO_PLAY_CLOSE;
    event.arg = (void *)(int)usb_id;
    device_event_notify(DEVICE_EVENT_FROM_UAC, &event);
}

__attribute__((weak))
int uac_get_spk_vol(void)
{
    return 99;
}

static u8 mic_stream_is_open[USB_MAX_HW_NUM];

struct uac_mic_handle {
    int (*mic_tx_handler)(void *, void *, int);
    void *mic_tx_priv;
    u32 last_mic_vol;
    u32 samplerate;
    u32 bitwidth;
    u8  channel;
};

static struct uac_mic_handle uac_mic[USB_MAX_HW_NUM];

void uac_mute_volume(const usb_dev usb_id, u32 type, u32 l_vol, u32 r_vol)
{
    struct device_event event = {0};

    switch (type) {
    case MIC_FEATURE_UNIT_ID: //MIC
        if (mic_stream_is_open[usb_id] == 0) {
            return;
        }
        if (l_vol == uac_mic[usb_id].last_mic_vol) {
            return;
        }
        uac_mic[usb_id].last_mic_vol = l_vol;
        event.event = USB_AUDIO_SET_MIC_VOL;
        break;
    case SPK_FEATURE_UNIT_ID: //SPK
        if (speaker_stream_is_open[usb_id] == 0) {
            return;
        }
        if (l_vol == uac_speaker[usb_id]->last_spk_l_vol && r_vol == uac_speaker[usb_id]->last_spk_r_vol) {
            return;
        }
        uac_speaker[usb_id]->last_spk_l_vol = l_vol;
        uac_speaker[usb_id]->last_spk_r_vol = r_vol;
        event.event = USB_AUDIO_SET_PLAY_VOL;
        break;
    default:
        break;
    }

    event.value = (int)(r_vol << 16 | l_vol);
    event.arg = (void *)(int)usb_id;
    device_event_notify(DEVICE_EVENT_FROM_UAC, &event);
}

int uac_mic_stream_read(const usb_dev usb_id, u8 *buf, u32 len)
{
    if (mic_stream_is_open[usb_id] == 0) {
        return 0;
    }
#if 0//48K 1ksin
    const s16 sin_48k[] = {
        0, 2139, 4240, 6270, 8192, 9974, 11585, 12998,
        14189, 15137, 15826, 16244, 16384, 16244, 15826, 15137,
        14189, 12998, 11585, 9974, 8192, 6270, 4240, 2139,
        0, -2139, -4240, -6270, -8192, -9974, -11585, -12998,
        -14189, -15137, -15826, -16244, -16384, -16244, -15826, -15137,
        -14189, -12998, -11585, -9974, -8192, -6270, -4240, -2139
    };
    u16 *l_ch = (u16 *)buf;
    u16 *r_ch = (u16 *)buf;
    r_ch++;
    for (int i = 0; i < len / 2; i++) {
        *l_ch = sin_48k[i];
        *r_ch = sin_48k[i];
        l_ch += 1;
        r_ch += 1;
    }
    return len;
#elif   UAC_DEBUG_ECHO_MODE
    uac_speaker_read(NULL, buf, len);
#if MIC_CHANNEL == 2
    const s16 sin_48k[] = {
        0, 2139, 4240, 6270, 8192, 9974, 11585, 12998,
        14189, 15137, 15826, 16244, 16384, 16244, 15826, 15137,
        14189, 12998, 11585, 9974, 8192, 6270, 4240, 2139,
        0, -2139, -4240, -6270, -8192, -9974, -11585, -12998,
        -14189, -15137, -15826, -16244, -16384, -16244, -15826, -15137,
        -14189, -12998, -11585, -9974, -8192, -6270, -4240, -2139
    };
    u16 *r_ch = (u16 *)buf;
    r_ch++;
    for (int i = 0; i < len / 4; i++) {
        *r_ch = sin_48k[i];
        r_ch += 2;
    }
#endif
    return len;
#else
    if (uac_mic[usb_id].mic_tx_handler) {
#if 1
        return uac_mic[usb_id].mic_tx_handler(uac_mic[usb_id].mic_tx_priv, buf, len);
#else
        //16bit ---> 24bit
        int rlen = uac_mic[usb_id].mic_tx_handler(uac_mic[usb_id].mic_tx_priv, tmp_buf, len / 3 * 2);
        rlen /= 2; //sampe point
        for (int i = 0 ; i < rlen ; i++) {
            buf[i * 3] = 0;
            buf[i * 3 + 1] = tmp_buf[i * 2];
            buf[i * 3 + 2] = tmp_buf[i * 2 + 1];
        }
#endif
    } else {
        putchar('N');
    }
    return 0;
#endif
    return 0;
}

void set_uac_mic_tx_handler(const usb_dev usb_id, void *priv, int (*tx_handler)(void *, void *, int))
{
    uac_mic[usb_id].mic_tx_handler = tx_handler;
    uac_mic[usb_id].mic_tx_priv = priv;
}

void uac_mic_stream_get_volume(const usb_dev usb_id, u16 *vol)
{
    *vol = uac_get_mic_vol(usb_id);
}

u8 uac_get_mic_stream_status(const usb_dev usb_id)
{
    return mic_stream_is_open[usb_id];
}

u32 uac_mic_stream_open(const usb_dev usb_id, u32 samplerate, u32 frame_len, u32 ch, u32 bitwidth)
{
    log_info("%s", __func__);

    if (mic_stream_is_open[usb_id]) {
#if !TCFG_USB_SLAVE_AUDIO_SPK_ENABLE
        if (uac_mic[usb_id].samplerate != samplerate ||
            uac_mic[usb_id].channel != ch ||
            uac_mic[usb_id].bitwidth != bitwidth) {
            uac_mic[usb_id].mic_tx_handler = NULL;	//添加测试
            uac_mic[usb_id].samplerate = samplerate;
            uac_mic[usb_id].bitwidth = bitwidth;
            uac_mic[usb_id].channel = ch;
            struct device_event event = {0};
            event.event = USB_AUDIO_MIC_RESTART;
            event.value = (int)((ch << 28) | (bitwidth << 20) | samplerate);
            event.arg = (void *)(int)usb_id;
            device_event_notify(DEVICE_EVENT_FROM_UAC, &event);
        }
#endif
        return 0;
    }

    memset(&uac_mic[usb_id], 0, sizeof(struct uac_mic_handle));
    uac_mic[usb_id].samplerate = samplerate;
    uac_mic[usb_id].bitwidth = bitwidth;
    uac_mic[usb_id].channel = ch;
    uac_mic[usb_id].last_mic_vol = (u32) - 1;

    struct device_event event = {0};
    event.event = USB_AUDIO_MIC_OPEN;
    event.value = (int)((ch << 28) | (bitwidth << 20) | samplerate);
    event.arg = (void *)(int)usb_id;

#if !UAC_DEBUG_ECHO_MODE
    device_event_notify(DEVICE_EVENT_FROM_UAC, &event);
#endif

    mic_stream_is_open[usb_id] = 1;

    return 0;
}

void uac_mic_stream_close(const usb_dev usb_id, int release)
{
    log_info("%s", __func__);

    if (mic_stream_is_open[usb_id] == 0) {
        return;
    }

    mic_stream_is_open[usb_id] = 0;

    struct device_event event = {0};
    event.event = USB_AUDIO_MIC_CLOSE;
    event.arg = (void *)(int)usb_id;
    device_event_notify(DEVICE_EVENT_FROM_UAC, &event);
}

#endif
