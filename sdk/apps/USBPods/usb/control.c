#include "app_config.h"
#include "system/includes.h"
#include "system/spinlock.h"
#include "asm/adc_api.h"
#include "asm/sfc_norflash_api.h"
#include "usbpods.h"

#define QUEUE_SIZE 8
#define CORE_TEMP_SAMPLE_MS 1000
#define ADC_10BIT_MAX 1023u
struct control_command {
    u8 data[8];
    u32 epoch;
};
struct completed_command {
    u8 data[8], result, valid;
    u32 epoch, tick;
};
static spinlock_t control_lock;
static struct control_command queue[QUEUE_SIZE];
static struct completed_command completed[QUEUE_SIZE];
static u8 queue_read, queue_count, completed_next;
static u8 last_op, last_result;
static u16 last_token;
static u16 core_temp_mv;
static u8 temperature_device_id[8];
static u32 epoch, ticks;
/* Two bounded EP0 transfers stage a complete curve. Only a matching
 * session/token in a queued command can consume it on btstack. */
static struct {
    u8 key[8], received, curve[USBPODS_EQ_CURVE_SIZE];
} eq_upload;

static void sample_core_temperature(void *priv)
{
    u32 sample = adc_get_value(ADC_PMU_CH_VTEMP);
    u32 vbg = adc_get_value(ADC_PMU_CH_VBG);
    u16 mv = 0;

    /* The SDK uses 1 to seed a new channel. Wait for a real ADC sample. */
    if (sample > 1 && sample < ADC_10BIT_MAX && vbg && vbg < ADC_10BIT_MAX) {
        mv = adc_value_to_voltage(vbg, sample);
    }
    spin_lock(&control_lock);
    core_temp_mv = mv;
    spin_unlock(&control_lock);
}

void usbpods_core_temperature_init(void)
{
    const u8 *flash_id = get_norflash_uuid(0);
    if (flash_id) {
        /* Use the same eight UUID bytes as the USB serial number. */
        memcpy(temperature_device_id, flash_id, sizeof(temperature_device_id));
    }
    if (adc_add_sample_ch(ADC_PMU_CH_VTEMP) >= ADC_MAX_CH ||
        !sys_timer_add(NULL, sample_core_temperature, CORE_TEMP_SAMPLE_MS)) {
        puts("USBPods: failed to start VTEMP sampling\n");
    }
}

static u16 command_token(const u8 *data)
{
    return data[6] | ((u16)data[7] << 8);
}

static void put16(u8 *out, u16 value)
{
    out[0] = value;
    out[1] = value >> 8;
}

static void put32(u8 *out, u32 value)
{
    put16(out, value);
    put16(out + 2, value >> 16);
}

static void wire_addr(u8 *out, const u8 *native)
{
    for (int i = 0; i < 6; i++) out[i] = native[5 - i];
}

static u16 report_size(u8 id)
{
    static const u16 sizes[] = {0, 0, 8, 40, 16, 80, 126, 16, 241, 121, 24, 189, 16, 64,
                                USBPODS_EDGE2_SIZE, USBPODS_EQ_REPORT_SIZE, 0,
                                USBPODS_GENERAL_REPORT_SIZE};
    return id < ARRAY_SIZE(sizes) ? sizes[id] : 0;
}

u16 usbpods_control_get(u8 id, u8 *out, u16 capacity)
{
    u16 size = report_size(id);
    if (!size || id == 2 || !out || !capacity) return 0;
    /* Build a complete bounded report, then truncate. Short GETs must not
     * write beyond the caller's buffer or change the underlying state. */
    u8 data[241] = {0};
    struct usbpods_settings settings;
    struct usbpods_bt_snapshot bt;
    struct usbpods_audio_snapshot audio;
    usbpods_settings_get(&settings);
    usbpods_bt_get(&bt);
    usbpods_audio_get(&audio);
    switch (id) {
    case 3:
        data[0] = 1;
        data[1] = (bt.media_open ? 1 : 0) | (audio.streaming ? 2 : 0) |
                  (bt.connecting ? 4 : 0) | (bt.searching ? 0x20 : 0);
        data[2] = 127; /* Headset absolute volume is not implemented. */
        data[3] = settings.slot + 1;
        data[4] = bt.rf_switch; /* 0 legacy/unavailable, 1 external, 2 internal */
        data[7] = bt.media_open ? audio.codec : 0;
        data[8] = bt.media_open && !bt.disconnecting && bt.battery_percent <= 100
                  ? bt.battery_percent : 0xff;
        data[9] = (settings.boot_connect ? 1 : 0) | 16 |
                  (USB_AUDIO_VERSION == 0x10 ? 4 : 0) | 64;
        data[10] = settings.connmode;
        data[11] = settings.usb_volume;
        put32(data + 12, audio.usb_format);
        /* Legacy firmware returns zero. 1..11 encode levels 0..10, 255 is auto. */
        u8 power = usbpods_tx_power(&settings);
        data[16] = power == USBPODS_TX_POWER_AUTO ? power : power + 1;
        data[17] = USBPODS_LONG_BUTTON(settings);
        data[18] = USBPODS_SHORT_BUTTON(settings);
#if USBPODS_LDAC_SOURCE
        data[19] = USBPODS_LDAC_MODE(settings);
        data[20] = settings.ldac_quality;
        data[21] = 1 | (USBPODS_LDAC_HW_FFT ? 2 : 0);
        data[22] = usbpods_ldac_active_mode(); /* 0: inactive, 1: software, 2: WL83 */
#endif
#if USBPODS_LHDC_SOURCE
        data[23] = usbpods_lhdc_active_mode();
        data[26] = USBPODS_LHDC_MODE(settings);
        data[27] = 1 | (USBPODS_LHDC_HW_FFT ? 2 : 0);
#endif
        spin_lock(&control_lock);
        put16(data + 24, core_temp_mv); /* VTEMP in mV, 0 if unavailable. */
        spin_unlock(&control_lock);
        put16(data + 28, bt.media_open ? audio.bitrate / 1000 : 0);
        data[30] = settings.codec_dis;
        data[31] = usbpods_edge2_available(&bt) ? 2 : 1; /* 0 legacy, 1 capable, 2 ready */
        if (bt.linked) wire_addr(data + 32, bt.addr);
        data[38] = 1; /* EDGE 2 EQ reports 15/16 */
        data[39] = 1; /* USBPods equalizer, report 17 */
        break;
    case 4:
        put16(data, 3);
#ifdef CONFIG_NO_SDRAM_ENABLE
        memcpy(data + 2, "AC7925BE-S", 10);
#else
        memcpy(data + 2, "AC7925BE-8", 10);
#endif
        break;
    case 5:
        data[0] = settings.slot + 1;
        for (int i = 0; i < 2; i++) {
            u8 *entry = data + 1 + i * 39;
            entry[0] = usbpods_slot_valid(&settings.slots[i]);
            if (entry[0]) {
                wire_addr(entry + 1, settings.slots[i].addr);
                memcpy(entry + 7, settings.slots[i].name, USBPODS_NAME_LEN);
            }
        }
        break;
    case 6:
        data[0] = MIN(bt.scan_count, USBPODS_SCAN_COUNT);
        for (int i = 0; i < data[0]; i++) {
            u8 *entry = data + 1 + i * 31;
            wire_addr(entry, bt.scan[i].addr);
            entry[6] = bt.scan[i].rssi;
            memcpy(entry + 7, bt.scan[i].name, 24);
        }
        break;
    case 8:
        for (int i = 0; i < 2; i++) {
            if (!usbpods_slot_valid(&settings.slots[i])) continue;
            u8 *entry = data + 1 + data[0]++ * 30;
            wire_addr(entry, settings.slots[i].addr);
            memcpy(entry + 6, settings.slots[i].name, 23);
        }
        break;
    case 9: {
        struct usbpods_uac_rx_diagnostics diag;
        uac_speaker_stream_get_rx_diagnostics(&diag);
        memcpy(data, &diag, sizeof(diag));
        break;
    }
    case 12:
        data[0] = 1; /* frozen CAPS header: ver, ncap, platform, reserved */
        data[1] = 3;
        data[2] = 3; /* AC7925BE; neither Pico nor BL616 */
        data[4] = 0x20; /* pairing/key wipe */
        data[5] = 0xc0; /* software USB volume, slot clear */
        data[6] = 0x01; /* UAC host volume/mute changes are applied */
        memcpy(data + 8, temperature_device_id, sizeof(temperature_device_id));
        break;
    case 13: {
        data[0] = 1;
        spin_lock(&control_lock);
        data[1] = last_result;
        data[2] = last_op;
        put16(data + 40, last_token);
        data[42] = queue_count;
        spin_unlock(&control_lock);
        data[3] = settings.preferred_codec;
        data[4] = usbpods_codec_supported_mask();
        data[5] = settings.codec_dis;
        data[6] = bt.media_open ? audio.codec : 0;
        data[7] = (bt.linked ? 1 : 0) | (audio.streaming ? 2 : 0) |
                  (bt.connecting ? 4 : 0) | (bt.searching ? 8 : 0) |
                  (bt.disconnecting ? 16 : 0) | (bt.media_open ? 32 : 0) |
                  (bt.ready ? 64 : 0) | (bt.media_open && audio.bits == 24 ? 128 : 0);
        put32(data + 8, audio.rate);
        put32(data + 12, audio.bitrate);
        put32(data + 16, audio.generation);
        put32(data + 20, audio.packets);
        put32(data + 24, audio.busy);
        put32(data + 28, audio.overflow);
        u32 current, saved;
        usbpods_settings_revisions(&current, &saved);
        put32(data + 32, current);
        put32(data + 36, saved);
        data[43] = audio.fallback;
        put32(data + 44, bt.last_result);
        put16(data + 48, bt.channels);
        data[50] = audio.mode;
        data[51] = audio.bitpool;
        data[52] = audio.channels;
        data[53] = audio.blocks;
        data[54] = audio.subbands;
        data[55] = audio.allocation;
        put16(data + 56, audio.frame_samples);
        data[58] = audio.negotiation_preference;
#if USBPODS_LHDC_SOURCE
        data[62] = settings.lhdc_rate; /* 0: old firmware/SBC-only build. */
        data[63] = USBPODS_LHDC_RATE_1000; /* Highest selectable preset ID. */
#endif
        data[59] = bt.profile_timeout;
        data[60] = bt.profile_attempts;
        data[61] = bt.encrypted;
        break;
    }
    case 14:
        usbpods_edge2_report(data);
        break;
    case 15:
        usbpods_edge2_eq_report(data);
        break;
    case 17: {
        struct usbpods_equalizer eq;
        usbpods_equalizer_get(&eq, 0);
        data[0] = 1;
        data[1] = eq.enabled;
        data[2] = USBPODS_GENERAL_BANDS;
        data[3] = eq.enabled && audio.streaming && usbpods_equalizer_error();
        memcpy(data + 4, eq.curve, sizeof(eq.curve));
        break;
    }
    /* Unsupported AirPods, phone, identity and licence reports are empty.
     * CAPS marks those features absent; SET is rejected, never acknowledged
     * as a successful licence installation. */
    default: break;
    }
    size = MIN(size, capacity);
    memcpy(out, data, size);
    return size;
}

void usbpods_control_reset(void)
{
    spin_lock(&control_lock);
    epoch++;
    eq_upload.received = 0;
    queue_read = queue_count = completed_next = 0;
    memset(completed, 0, sizeof(completed));
    last_op = last_result = last_token = 0;
    spin_unlock(&control_lock);
}

static int stage_eq(const u8 *data)
{
    u8 count = data[2], start = data[3];
    int headset = data[0] == USBPODS_CMD_EDGE2 && data[1] == USBPODS_EQ_WRITE;
    int general = data[0] == USBPODS_CMD_EQUALIZER && data[1] <= 1 && count == USBPODS_GENERAL_BANDS;
    if ((!headset && !general) || !count || count > USBPODS_EQ_MAX_BANDS || (start != 0 && start != 7) ||
        start >= count || !command_token(data)) return USBPODS_INVALID;
    spin_lock(&control_lock);
    if (!start) {
        memcpy(eq_upload.key, data, 8);
        memcpy(eq_upload.curve, data + 8, 2);
    } else if (!eq_upload.received || memcmp(eq_upload.key, data, 3) ||
               memcmp(eq_upload.key + 4, data + 4, 4) || memcmp(eq_upload.curve, data + 8, 2)) {
        spin_unlock(&control_lock);
        return USBPODS_INVALID;
    }
    eq_upload.received = MIN(count, start + 7);
    memcpy(eq_upload.curve + 2 + start * 7, data + 10, (eq_upload.received - start) * 7);
    spin_unlock(&control_lock);
    return USBPODS_OK;
}

int usbpods_control_set(u8 id, const u8 *data, u16 len)
{
    if (id == 16 && data && len == USBPODS_EQ_CHUNK_SIZE) return stage_eq(data);
    if (id != 2 || !data || len != 8) return USBPODS_INVALID;
    spin_lock(&control_lock);
    for (int i = 0; i < queue_count; i++) {
        if (!memcmp(queue[(queue_read + i) % QUEUE_SIZE].data, data, 8)) {
            spin_unlock(&control_lock);
            return USBPODS_PENDING;
        }
    }
    for (int i = 0; i < QUEUE_SIZE; i++) {
        const struct completed_command *done = &completed[i];
        if (done->valid && done->epoch == epoch && !memcmp(done->data, data, 8) &&
            (command_token(data) || (data[0] != 9 && ticks - done->tick < 10))) {
            int result = done->result;
            last_op = data[0];
            last_token = command_token(data);
            last_result = result;
            spin_unlock(&control_lock);
            return result;
        }
    }
    if (queue_count == QUEUE_SIZE) {
        last_op = data[0];
        last_token = command_token(data);
        last_result = USBPODS_BUSY;
        spin_unlock(&control_lock);
        return USBPODS_BUSY;
    }
    struct control_command *command = &queue[(queue_read + queue_count++) % QUEUE_SIZE];
    memcpy(command->data, data, 8);
    command->epoch = epoch;
    last_op = data[0];
    last_token = command_token(data);
    last_result = USBPODS_PENDING;
    spin_unlock(&control_lock);
    return USBPODS_PENDING;
}

static int execute_command(const u8 *data)
{
    u8 op = data[0], value = data[1], extra = data[2];
    switch (op) {
    case 1: case 2: case 3: case 4: case 10: case 11: case 12: case 13:
    case 14: case 15: case 16: case 28: case 29: case 30:
    case USBPODS_CMD_TX_POWER:
    case USBPODS_CMD_RF_SWITCH:
#if USBPODS_LHDC_SOURCE
    case USBPODS_CMD_LHDC_RATE: case USBPODS_CMD_LHDC_MODE:
#endif
#if USBPODS_LDAC_SOURCE
    case USBPODS_CMD_LDAC_MODE: case USBPODS_CMD_LDAC_QUALITY:
#endif
        return usbpods_bt_control(op, value, extra);
    case USBPODS_CMD_EQUALIZER:
    case USBPODS_CMD_EDGE2:
        if (op == USBPODS_CMD_EQUALIZER || value == USBPODS_EQ_WRITE) {
            u8 curve[USBPODS_EQ_CURVE_SIZE];
            spin_lock(&control_lock);
            int valid = extra && eq_upload.received == extra && !memcmp(eq_upload.key, data, 8);
            if (valid) {
                memcpy(curve, eq_upload.curve, sizeof(curve));
                eq_upload.received = 0;
            }
            spin_unlock(&control_lock);
            if (!valid) return USBPODS_INVALID;
            if (op == USBPODS_CMD_EQUALIZER) return usbpods_equalizer_set(value, curve);
            return usbpods_edge2_eq_start(value, extra, command_token(data), curve);
        }
        if (value >= USBPODS_EQ_READ)
            return usbpods_edge2_eq_start(value, extra, command_token(data), NULL);
        return usbpods_edge2_control(value, extra, command_token(data));
    case 24: case 25: case 26: case 43: case 49:
    case USBPODS_CMD_SHORT_BUTTON: case USBPODS_CMD_LONG_BUTTON:
    {
        int result = usbpods_settings_option(op, value, extra);
        if (result == USBPODS_OK && op == 26) usbpods_audio_software_volume(value);
        return result;
    }
    case 9: {
        static const u16 keys[] = {0, BIT(3), BIT(4), BIT(5)};
        if (value < 1 || value > 3) return USBPODS_INVALID;
        return usbpods_usb_key_submit(keys[value]) ? USBPODS_FAILED : USBPODS_OK;
    }
    case 7: /* Same upgrade-entry opcode; AC792 uses the JL downloader. */
        return usbpods_update_request() ? USBPODS_FAILED : USBPODS_OK;
    case 50: /* SAVE: periodic VM writer reports completion in revisions. */
        return USBPODS_OK;
    default:
        return USBPODS_UNSUPPORTED;
    }
}

void usbpods_control_tick(void)
{
    /* Native btstack task. No flash write, allocation, inquiry or Page occurs
     * in the USB callback. Four commands bound work per 50ms tick. */
    spin_lock(&control_lock);
    ticks++;
    u32 usb_epoch = epoch;
    spin_unlock(&control_lock);
    usbpods_edge2_tick(usb_epoch);
    for (int budget = 0; budget < 4; budget++) {
        struct control_command command;
        spin_lock(&control_lock);
        if (!queue_count) {
            spin_unlock(&control_lock);
            break;
        }
        /* Keep the head visible to USB retries until its result is cached. */
        command = queue[queue_read];
        spin_unlock(&control_lock);
        int result = execute_command(command.data);
        spin_lock(&control_lock);
        /* A USB reset can clear the head and enqueue a new session's work. */
        if (command.epoch == epoch) {
            queue_read = (queue_read + 1) % QUEUE_SIZE;
            queue_count--;
            struct completed_command *done = &completed[completed_next++ % QUEUE_SIZE];
            memcpy(done->data, command.data, 8);
            done->result = result;
            done->valid = 1;
            done->epoch = epoch;
            done->tick = ticks;
            last_op = command.data[0];
            last_token = command_token(command.data);
            last_result = result;
        }
        spin_unlock(&control_lock);
        printf("USBPods config: command=%u token=%u result=%d\n",
               command.data[0], command_token(command.data), result);
    }
}
