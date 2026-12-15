#ifndef USBPODS_H
#define USBPODS_H

#include "generic/typedef.h"
#include "event/event.h"

#define USBPODS_NAME_LEN 32
#define USBPODS_SLOT_COUNT 2
#define USBPODS_SCAN_COUNT 4

/* Wire IDs match USBPods' registry, not the SDK's private codec numbers. */
enum usbpods_codec_id {
    USBPODS_CODEC_AUTO, USBPODS_CODEC_SBC, USBPODS_CODEC_AAC,
    USBPODS_CODEC_LDAC, USBPODS_CODEC_ELD, USBPODS_CODEC_LHDC
};
enum usbpods_result {
    USBPODS_OK, USBPODS_PENDING, USBPODS_INVALID, USBPODS_UNSUPPORTED,
    USBPODS_BUSY, USBPODS_FAILED, USBPODS_NOT_READY
};
enum usbpods_lhdc_rate {
    USBPODS_LHDC_RATE_256 = 1, USBPODS_LHDC_RATE_400, USBPODS_LHDC_RATE_500,
    USBPODS_LHDC_RATE_900, USBPODS_LHDC_RATE_1000,
};
enum usbpods_short_action {
    USBPODS_SHORT_VOLUME_UP = 1,
    USBPODS_SHORT_PLAY_PAUSE = 3,
    USBPODS_SHORT_NONE = 4,
    USBPODS_SHORT_TOGGLE_CONNECTION = 5,
};
enum usbpods_long_action {
    USBPODS_LONG_PAIR_OFFLINE = 1,
    USBPODS_LONG_VOLUME_DOWN_OR_PAIR = 2,
    USBPODS_LONG_UPGRADE = 3,
    USBPODS_LONG_NONE = 4,
};
#define USBPODS_CMD_SHORT_BUTTON 37
#define USBPODS_CMD_LHDC_RATE 51
#define USBPODS_CMD_LDAC_MODE 52
#define USBPODS_CMD_LDAC_QUALITY 53
#define USBPODS_CMD_LHDC_MODE 54
#define USBPODS_CMD_LONG_BUTTON 55
#define USBPODS_CMD_EDGE2 56
#define USBPODS_CMD_EQUALIZER 57
#define USBPODS_CMD_TX_POWER 58
#define USBPODS_CMD_RF_SWITCH 59
#define USBPODS_TX_POWER_MAX 10
#define USBPODS_TX_POWER_AUTO 0xff
#define USBPODS_SHORT_BUTTON(cfg) ((cfg).btn_mode & 0x0f)
#define USBPODS_LONG_BUTTON(cfg) ((cfg).btn_mode >> 4)
#define USBPODS_LDAC_MODE(cfg) ((cfg).encoder_modes & 1u)
#define USBPODS_LHDC_MODE(cfg) (((cfg).encoder_modes >> 1) & 1u)
#define USBPODS_RF_SWITCH(cfg) (((cfg).encoder_modes >> 2) & 1u)
#define USBPODS_PCM_FORMAT(rate, bits) ((rate) | ((u32)(bits) << 20))
#define USBPODS_PCM_RATE(format) ((format) & 0xfffff)
#define USBPODS_PCM_BITS(format) ((format) >> 20)
#define USBPODS_PCM_DEFAULT USBPODS_PCM_FORMAT(48000, 16)

struct usbpods_slot {
    u8 addr[6]; /* Native Jieli address order; do not reverse when dialing. */
    char name[USBPODS_NAME_LEN];
};

struct usbpods_settings {
    u32 magic;
    u16 version;
    u8 slot;
    u8 boot_connect;
    struct usbpods_slot slots[USBPODS_SLOT_COUNT];
    u8 codec_dis;
    u8 preferred_codec;
    u8 connmode;
    u8 usb_volume;
    u8 btn_mode;
    u8 lhdc_rate; /* enum usbpods_lhdc_rate */
    u8 encoder_modes; /* bits 0/1: FFT; bit 2: internal antenna; high nibble: TX power */
    u8 ldac_quality; /* 0: HQ, 1: SQ, 2: MQ */
    u32 crc;
};

static inline u8 usbpods_tx_power(const struct usbpods_settings *cfg)
{
    u8 code = cfg->encoder_modes >> 4;
    return code ? code - 1 : USBPODS_TX_POWER_AUTO;
}

struct usbpods_scan_entry {
    u8 addr[6];
    signed char rssi;
    char name[24];
};
struct usbpods_bt_snapshot {
    u8 ready, linked, connecting, searching, disconnecting, media_open;
    u8 rf_switch; /* PA14 output latch: 0 unavailable, 1 external, 2 internal */
    u8 battery_percent; /* 0xff until the current headset reports a level. */
    u8 addr[6];
    char name[USBPODS_NAME_LEN];
    u8 scan_count;
    struct usbpods_scan_entry scan[USBPODS_SCAN_COUNT];
    int last_result;
    u16 channels;
    u8 profile_timeout, profile_attempts, encrypted;
};
struct usbpods_audio_snapshot {
    u8 codec, channels, mode, bitpool, blocks, subbands, allocation;
    u8 active, streaming, fallback, negotiation_preference;
    u16 frame_samples;
    u32 rate, bitrate, generation, packets, busy, overflow;
    u32 usb_format;
    u8 bits;
};

/* Debug-only wire report, all words are little endian on WL83. */
struct usbpods_uac_rx_diagnostics {
    u32 magic;
    u32 resets;
    u32 packets;
    u32 empty_packets;
    u32 overrun_packets;
    u32 data_errors;
    u32 incomplete_packets;
    u32 oversized_packets;
    u32 malformed_packets;
    u32 read_mismatches;
    u32 gaps_2ms;
    u32 gaps_3ms_plus;
    u32 max_gap_us;
    u32 max_sof_delta;
    u32 inferred_lost_packets;
    u32 reconstructed_frames;
    u32 last_error_csr;
    u32 last_bad_count;
    u32 min_packet_len;
    u32 max_packet_len;
    u32 usb_frames;
    u32 sample_steps;
    u32 max_packet_step;
    u32 quarantined_packets;
};

void uac_speaker_stream_get_rx_diagnostics(struct usbpods_uac_rx_diagnostics *out);

void usbpods_settings_init(void);
void usbpods_settings_get(struct usbpods_settings *out);
void usbpods_settings_select(u8 slot);
void usbpods_settings_remember(u8 slot, const u8 *addr, const char *name);
void usbpods_settings_toggle_boot(void);
void usbpods_settings_clear(void);
void usbpods_settings_tick(void *unused);
int usbpods_settings_flush(void);
void usbpods_settings_revisions(u32 *current, u32 *saved);
int usbpods_settings_option(u8 command, u8 value, u8 extra);
void usbpods_settings_clear_slot(u8 slot);
void usbpods_settings_swap(void);
int usbpods_slot_valid(const struct usbpods_slot *slot);

u8 usbpods_codec_supported_mask(void);
const char *usbpods_codec_name(u8 id);
const char *usbpods_codec_unavailable(u8 id);
void usbpods_codec_get(struct usbpods_audio_snapshot *out);
int usbpods_codec_negotiated(void *param);
#if USBPODS_LHDC_SOURCE
u8 usbpods_lhdc_source_target(const u8 *addr);
u32 usbpods_lhdc_source_format(const u8 *addr);
u32 usbpods_lhdc_source_bitrate(const u8 *addr);
u32 usbpods_lhdc_stream_bitrate(const u8 *addr, unsigned int payload_bytes);
void usbpods_codec_negotiated_lhdc(u32 format, u32 bitrate);
u8 usbpods_lhdc_active_mode(void);
#endif
#if USBPODS_LDAC_SOURCE
u32 usbpods_ldac_source_format(const u8 *addr);
u8 usbpods_ldac_source_channels(const u8 *addr);
void usbpods_codec_negotiated_ldac(u32 format, u32 bitrate);
u8 usbpods_ldac_active_mode(void);
#endif
void usbpods_codec_stream(u8 active);
void usbpods_codec_clear(void);
void usbpods_codec_log(const char *name);
void usbpods_audio_get(struct usbpods_audio_snapshot *out);

/* Reports contain payload only. HID adds the ID; WebUSB does not. */
void usbpods_core_temperature_init(void);
u16 usbpods_control_get(u8 id, u8 *out, u16 capacity);
int usbpods_control_set(u8 id, const u8 *data, u16 len);
void usbpods_control_reset(void);
void usbpods_control_tick(void);
int usbpods_bt_control(u8 command, u8 value, u8 extra);
void usbpods_bt_get(struct usbpods_bt_snapshot *out);
#define USBPODS_EDGE2_SIZE 36
#define USBPODS_EQ_READ 8
#define USBPODS_EQ_SELECT 9
#define USBPODS_EQ_WRITE 10
#define USBPODS_EQ_REPORT_SIZE 147
#define USBPODS_EQ_CHUNK_SIZE 63
#define USBPODS_EQ_MAX_BANDS 14
#define USBPODS_EQ_CURVE_SIZE (2 + 7 * USBPODS_EQ_MAX_BANDS)
#define USBPODS_GENERAL_BANDS 10
#define USBPODS_GENERAL_CURVE_SIZE (2 + 7 * USBPODS_GENERAL_BANDS)
#define USBPODS_GENERAL_REPORT_SIZE (4 + USBPODS_GENERAL_CURVE_SIZE)
struct usbpods_equalizer {
    u8 enabled;
    u8 curve[USBPODS_GENERAL_CURVE_SIZE];
};
struct usbpods_eq_filter {
    u32 generation;
    u32 rate;
    u32 work[137]; /* WL83 IIR: 28 + 10 * (20 + 16 * 2) bytes */
    u8 active;
};
int usbpods_equalizer_set(u8 enabled, const u8 *curve);
u32 usbpods_equalizer_get(struct usbpods_equalizer *out, u32 generation);
void usbpods_equalizer_process(struct usbpods_eq_filter *filter, void *pcm,
                               u32 frames, u32 rate, u8 bits, u8 channels);
u8 usbpods_equalizer_error(void);
int usbpods_edge2_eq_start(u8 action, u8 value, u16 token, const u8 *curve);
void usbpods_edge2_eq_report(u8 *data);
int usbpods_edge2_available(const struct usbpods_bt_snapshot *bt);
int usbpods_edge2_control(u8 action, u8 value, u16 token);
void usbpods_edge2_tick(u32 usb_epoch);
void usbpods_edge2_report(u8 *data);

void usbpods_console_init(void);
void usbpods_console_input(u8 key);
void usbpods_console_status(void);

int usbpods_bt_init(void);
void usbpods_bt_event(struct sys_event *event);
void usbpods_bt_command(u8 command);
void usbpods_bt_playback(u8 enabled);
void usbpods_bt_status(void);

void usbpods_audio_init(void);
void usbpods_audio_usb_format(u32 rate, u8 channels, u8 bits, u8 enabled);
u32 usbpods_audio_preferred_format(void);
u32 usbpods_codec_requested_format(u8 codec);
void usbpods_audio_rx(void *priv, void *data, int len);
void usbpods_audio_volume(u16 left, u16 right);
void usbpods_audio_software_volume(u8 volume);
void usbpods_audio_pump(void *unused);
#if USBPODS_LHDC_SOURCE || USBPODS_LDAC_SOURCE
/* Called by the encoder task, never by USB IRQ. Sends remain on btstack. */
void usbpods_bt_media_ready(void);
#endif
void usbpods_audio_status(void);
int usbpods_audio_streaming(void);

void usb_start(u8 usb_id, u32 device_class);
void usb_pause(u8 usb_id);
void usbpods_usb_event(void *event);
void usbpods_usb_format_changed(u8 usb_id, u32 rate, u8 channels, u8 bits, u8 enabled);
void usbpods_usb_key(u16 key);
int usbpods_usb_key_submit(u16 key);
void go_mask_usb_updata(void);
int usbpods_update_request(void);

int usbpods_led_init(void);
void usbpods_led_set(u8 on);
void usbpods_led_shutdown(void);

#endif
