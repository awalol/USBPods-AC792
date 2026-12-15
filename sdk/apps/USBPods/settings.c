#include "app_config.h"
#include "system/includes.h"
#include "system/spinlock.h"
#include "syscfg/syscfg_id.h"
#include "usbpods.h"

#define SETTINGS_MAGIC 0x55504253u
#define SETTINGS_VERSION 8
#define EQUALIZER_SETTINGS_ID 2
#define EQUALIZER_MAGIC 0x31455155u

struct equalizer_record {
    u32 magic;
    struct usbpods_equalizer config;
    u8 reserved[3];
    u32 crc;
};

/* Preserve the previously verified v1 slots and keys when adding options. */
struct settings_v1 {
    u32 magic;
    u16 version;
    u8 slot, boot_connect;
    struct usbpods_slot slots[USBPODS_SLOT_COUNT];
    u32 crc;
};

/* v6 stores short and long actions in the low and high nibbles of byte 88. */
_Static_assert(__builtin_offsetof(struct usbpods_settings, btn_mode) == 88 &&
               __builtin_offsetof(struct usbpods_settings, lhdc_rate) == 89 &&
               __builtin_offsetof(struct usbpods_settings, encoder_modes) == 90 &&
               __builtin_offsetof(struct usbpods_settings, ldac_quality) == 91 &&
               __builtin_offsetof(struct usbpods_settings, crc) == 92 &&
               sizeof(struct usbpods_settings) == 96, "USBPods v2 VM layout changed");

static struct usbpods_settings settings;
static spinlock_t settings_lock;
static OS_MUTEX vm_lock;
static u32 revision;
static u32 saved_revision;
static struct usbpods_equalizer equalizer;
static u32 eq_generation = 1, saved_eq_generation = 1;

static u32 settings_crc(const void *data, unsigned int size)
{
    const u8 *p = data;
    u32 crc = ~0u;
    while (size--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++) {
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
        }
    }
    return ~crc;
}

static void equalizer_defaults(void)
{
    static const u16 frequencies[] = {31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};
    memset(&equalizer, 0, sizeof(equalizer));
    for (unsigned i = 0; i < USBPODS_GENERAL_BANDS; i++) {
        u8 *band = equalizer.curve + 2 + i * 7;
        band[0] = frequencies[i] >> 8;
        band[1] = frequencies[i];
        band[2] = 16; /* Q = 1.0, encoded as Q12 */
    }
}

static int equalizer_valid(u8 enabled, const u8 *curve)
{
    int preamp = (short)((curve[0] << 8) | curve[1]);
    if (enabled > 1 || preamp < -1440 || preamp > 720) return 0;
    for (unsigned i = 0; i < USBPODS_GENERAL_BANDS; i++) {
        const u8 *band = curve + 2 + i * 7;
        int hz = (band[0] << 8) | band[1];
        int q = (band[2] << 8) | band[3];
        int gain = (short)((band[5] << 8) | band[6]);
        if (hz < 20 || hz > 20000 || q < 410 || q > 40960 ||
            band[4] > 2 || gain < -720 || gain > 720) return 0;
    }
    return 1;
}

int usbpods_equalizer_set(u8 enabled, const u8 *curve)
{
    if (!equalizer_valid(enabled, curve)) return USBPODS_INVALID;
    spin_lock(&settings_lock);
    if (equalizer.enabled != enabled || memcmp(equalizer.curve, curve, sizeof(equalizer.curve))) {
        equalizer.enabled = enabled;
        memcpy(equalizer.curve, curve, sizeof(equalizer.curve));
        eq_generation++;
    }
    spin_unlock(&settings_lock);
    return USBPODS_OK;
}

u32 usbpods_equalizer_get(struct usbpods_equalizer *out, u32 generation)
{
    spin_lock(&settings_lock);
    u32 current = eq_generation;
    if (current != generation) *out = equalizer;
    spin_unlock(&settings_lock);
    return current;
}

static int short_action_valid(u8 action)
{
    return action == USBPODS_SHORT_VOLUME_UP || action == USBPODS_SHORT_PLAY_PAUSE ||
           action == USBPODS_SHORT_NONE || action == USBPODS_SHORT_TOGGLE_CONNECTION;
}

static int long_action_valid(u8 action)
{
    return action >= USBPODS_LONG_PAIR_OFFLINE && action <= USBPODS_LONG_NONE;
}

static int buttons_valid(void)
{
    if (settings.version < 6) {
        return settings.btn_mode == 1 || settings.btn_mode == 3 || settings.btn_mode == 4;
    }
    return short_action_valid(USBPODS_SHORT_BUTTON(settings)) &&
           long_action_valid(USBPODS_LONG_BUTTON(settings));
}

static void settings_defaults(void)
{
    memset(&settings, 0, sizeof(settings));
    settings.magic = SETTINGS_MAGIC;
    settings.version = SETTINGS_VERSION;
    settings.boot_connect = 1;
    settings.connmode = 1;
    settings.usb_volume = 100;
    settings.btn_mode = (USBPODS_LONG_PAIR_OFFLINE << 4) | USBPODS_SHORT_PLAY_PAUSE;
    settings.lhdc_rate = USBPODS_LHDC_RATE_400;
#if USBPODS_LDAC_SOURCE && USBPODS_LDAC_HW_FFT
    settings.encoder_modes |= 1;
#endif
#if USBPODS_LHDC_HW_FFT
    settings.encoder_modes |= 2;
#endif
}

int usbpods_slot_valid(const struct usbpods_slot *slot)
{
    u8 any = 0;
    u8 all = 0xff;
    for (unsigned int i = 0; i < sizeof(slot->addr); i++) {
        any |= slot->addr[i];
        all &= slot->addr[i];
    }
    return any && all != 0xff;
}

void usbpods_settings_init(void)
{
    os_mutex_create(&vm_lock);
    struct equalizer_record record;
    if (syscfg_read(EQUALIZER_SETTINGS_ID, &record, sizeof(record)) == sizeof(record) &&
        record.magic == EQUALIZER_MAGIC &&
        record.crc == settings_crc(&record, offsetof(struct equalizer_record, crc)) &&
        equalizer_valid(record.config.enabled, record.config.curve)) {
        equalizer = record.config;
    } else {
        equalizer_defaults();
    }
    eq_generation = saved_eq_generation = 1;
    int len = syscfg_read(USBPODS_SETTINGS_ID, &settings, sizeof(settings));
    if (len != sizeof(settings) || settings.version == 1) {
        struct settings_v1 old;
        int old_len = syscfg_read(USBPODS_SETTINGS_ID, &old, sizeof(old));
        if (old_len == sizeof(old) && old.magic == SETTINGS_MAGIC && old.version == 1 &&
            old.slot < USBPODS_SLOT_COUNT && old.boot_connect <= 1 &&
            old.crc == settings_crc(&old, offsetof(struct settings_v1, crc))) {
            settings_defaults();
            settings.slot = old.slot;
            settings.boot_connect = old.boot_connect;
            memcpy(settings.slots, old.slots, sizeof(old.slots));
            revision++;
            len = sizeof(settings);
            settings.crc = settings_crc(&settings, offsetof(struct usbpods_settings, crc));
        }
    }
    if (len != sizeof(settings) || settings.magic != SETTINGS_MAGIC ||
        settings.version < 2 || settings.version > SETTINGS_VERSION ||
        settings.slot >= USBPODS_SLOT_COUNT || settings.boot_connect > 1 ||
        settings.preferred_codec > USBPODS_CODEC_LHDC || (settings.codec_dis & ~0x3c) ||
        (settings.connmode != 1 && settings.connmode != 3) || settings.usb_volume > 100 ||
        !buttons_valid() ||
        (settings.version >= 3 &&
         (settings.lhdc_rate < USBPODS_LHDC_RATE_256 || settings.lhdc_rate > USBPODS_LHDC_RATE_1000)) ||
        (settings.version >= 4 && settings.ldac_quality > 2) ||
        (settings.version == 4 && settings.encoder_modes > 1) ||
        (settings.version >= 5 && settings.version < 7 && (settings.encoder_modes & ~3u)) ||
        (settings.version == 7 && (settings.encoder_modes & 4)) ||
        (settings.version >= 7 && ((settings.encoder_modes & 8) ||
                                   (settings.encoder_modes >> 4) > USBPODS_TX_POWER_MAX + 1)) ||
        settings.crc != settings_crc(&settings, offsetof(struct usbpods_settings, crc))) {
        settings_defaults();
        revision++;
    } else if (settings.version < SETTINGS_VERSION) {
        if (settings.version == 2) settings.lhdc_rate = USBPODS_LHDC_RATE_400;
        if (settings.version < 4) {
            settings.encoder_modes = settings.ldac_quality = 0;
#if USBPODS_LDAC_SOURCE && USBPODS_LDAC_HW_FFT
            settings.encoder_modes |= 1;
#endif
        }
#if USBPODS_LHDC_HW_FFT
        if (settings.version < 5) settings.encoder_modes |= 2;
#endif
        if (settings.version < 6) {
            u8 long_action = settings.btn_mode == USBPODS_SHORT_VOLUME_UP
                             ? USBPODS_LONG_VOLUME_DOWN_OR_PAIR : USBPODS_LONG_PAIR_OFFLINE;
            settings.btn_mode |= long_action << 4;
        }
        settings.version = SETTINGS_VERSION;
        settings.crc = settings_crc(&settings, offsetof(struct usbpods_settings, crc));
        revision++;
    }
#if USBPODS_LDAC_SOURCE && !USBPODS_LDAC_HW_FFT
    /* A software-only image can load settings saved by an optimized image. */
    if (USBPODS_LDAC_MODE(settings)) {
        settings.encoder_modes &= ~1u;
        revision++;
    }
#endif
#if USBPODS_LHDC_SOURCE && !USBPODS_LHDC_HW_FFT
    if (USBPODS_LHDC_MODE(settings)) {
        settings.encoder_modes &= ~2u;
        revision++;
    }
#endif
    for (int i = 0; i < USBPODS_SLOT_COUNT; i++) {
        settings.slots[i].name[USBPODS_NAME_LEN - 1] = 0;
    }
}

int usbpods_settings_option(u8 command, u8 value, u8 extra)
{
    if (command == USBPODS_CMD_RF_SWITCH) {
        if (value > 1) return USBPODS_INVALID;
        spin_lock(&settings_lock);
        if (USBPODS_RF_SWITCH(settings) != value) {
            settings.encoder_modes = (settings.encoder_modes & ~4u) | (value << 2);
            revision++;
        }
        spin_unlock(&settings_lock);
        return USBPODS_OK;
    }
    if (command == USBPODS_CMD_TX_POWER) {
        if (value > USBPODS_TX_POWER_MAX && value != USBPODS_TX_POWER_AUTO) return USBPODS_INVALID;
        u8 code = value == USBPODS_TX_POWER_AUTO ? 0 : value + 1;
        spin_lock(&settings_lock);
        if (usbpods_tx_power(&settings) != value) {
            settings.encoder_modes = (settings.encoder_modes & 0x0f) | (code << 4);
            revision++;
        }
        spin_unlock(&settings_lock);
        return USBPODS_OK;
    }
    if (command == USBPODS_CMD_SHORT_BUTTON || command == USBPODS_CMD_LONG_BUTTON) {
        int is_long = command == USBPODS_CMD_LONG_BUTTON;
        if (!(is_long ? long_action_valid(value) : short_action_valid(value))) {
            return USBPODS_UNSUPPORTED;
        }
        spin_lock(&settings_lock);
        u8 modes = is_long ? (value << 4) | USBPODS_SHORT_BUTTON(settings)
                           : (settings.btn_mode & 0xf0) | value;
        if (settings.btn_mode != modes) {
            settings.btn_mode = modes;
            revision++;
        }
        spin_unlock(&settings_lock);
        return USBPODS_OK;
    }
    if (command == USBPODS_CMD_LDAC_MODE || command == USBPODS_CMD_LHDC_MODE) {
        if (value > 1) return USBPODS_INVALID;
        if (command == USBPODS_CMD_LDAC_MODE) {
#if !USBPODS_LDAC_SOURCE
            return USBPODS_UNSUPPORTED;
#elif !USBPODS_LDAC_HW_FFT
            if (value) return USBPODS_UNSUPPORTED;
#endif
        } else {
#if !USBPODS_LHDC_SOURCE
            return USBPODS_UNSUPPORTED;
#elif !USBPODS_LHDC_HW_FFT
            if (value) return USBPODS_UNSUPPORTED;
#endif
        }
        u8 bit = command == USBPODS_CMD_LDAC_MODE ? 1 : 2;
        spin_lock(&settings_lock);
        u8 modes = (settings.encoder_modes & ~bit) | (value ? bit : 0);
        if (modes != settings.encoder_modes) {
            settings.encoder_modes = modes;
            revision++;
        }
        spin_unlock(&settings_lock);
        return USBPODS_OK;
    }
    u8 *field = NULL;
    if (command == 24) {
        if (extra > 1) {
            return USBPODS_INVALID;
        }
        if (value == 1) {
            field = &settings.boot_connect;
            value = extra;
        } else if (value == 16) {
            /* USB volume scaling is always active in this port. */
            return extra ? USBPODS_OK : USBPODS_UNSUPPORTED;
        } else {
            return USBPODS_UNSUPPORTED;
        }
    } else if (command == 25) {
        if (value != 1 && value != 3) return USBPODS_UNSUPPORTED;
        field = &settings.connmode;
    } else if (command == 26) {
        if (value > 100) return USBPODS_INVALID;
        field = &settings.usb_volume;
    } else if (command == 43) {
        if (value & ~0x3c) return USBPODS_INVALID; /* SBC cannot be disabled. */
        field = &settings.codec_dis;
    } else if (command == 49) {
        if (value > USBPODS_CODEC_LHDC) return USBPODS_INVALID;
        field = &settings.preferred_codec;
    } else if (command == USBPODS_CMD_LHDC_RATE) {
        if (value < USBPODS_LHDC_RATE_256 || value > USBPODS_LHDC_RATE_1000) return USBPODS_INVALID;
        field = &settings.lhdc_rate;
    } else if (command == USBPODS_CMD_LDAC_QUALITY) {
#if USBPODS_LDAC_SOURCE
        if (value > 2) return USBPODS_INVALID;
        field = &settings.ldac_quality;
#else
        return USBPODS_UNSUPPORTED;
#endif
    } else {
        return USBPODS_UNSUPPORTED;
    }
    spin_lock(&settings_lock);
    if (*field != value) {
        *field = value;
        revision++;
    }
    spin_unlock(&settings_lock);
    return USBPODS_OK;
}

void usbpods_settings_clear_slot(u8 slot)
{
    if (slot >= USBPODS_SLOT_COUNT) return;
    spin_lock(&settings_lock);
    memset(&settings.slots[slot], 0, sizeof(settings.slots[slot]));
    revision++;
    spin_unlock(&settings_lock);
}

void usbpods_settings_swap(void)
{
    spin_lock(&settings_lock);
    struct usbpods_slot slot = settings.slots[0];
    settings.slots[0] = settings.slots[1];
    settings.slots[1] = slot;
    settings.slot ^= 1;
    revision++;
    spin_unlock(&settings_lock);
}

void usbpods_settings_get(struct usbpods_settings *out)
{
    spin_lock(&settings_lock);
    *out = settings;
    spin_unlock(&settings_lock);
}

void usbpods_settings_select(u8 slot)
{
    if (slot >= USBPODS_SLOT_COUNT) {
        return;
    }
    spin_lock(&settings_lock);
    if (settings.slot != slot) {
        settings.slot = slot;
        revision++;
    }
    spin_unlock(&settings_lock);
}

void usbpods_settings_remember(u8 slot, const u8 *addr, const char *name)
{
    if (slot >= USBPODS_SLOT_COUNT) {
        return;
    }
    spin_lock(&settings_lock);
    /* A peer belongs to one slot, matching upstream Lite's ownership. */
    for (int i = 0; i < USBPODS_SLOT_COUNT; i++) {
        if (i != slot && !memcmp(settings.slots[i].addr, addr, 6)) {
            memset(&settings.slots[i], 0, sizeof(settings.slots[i]));
        }
    }
    memcpy(settings.slots[slot].addr, addr, 6);
    snprintf(settings.slots[slot].name, USBPODS_NAME_LEN, "%s", name ? name : "");
    revision++;
    spin_unlock(&settings_lock);
}

void usbpods_settings_toggle_boot(void)
{
    spin_lock(&settings_lock);
    settings.boot_connect ^= 1;
    revision++;
    spin_unlock(&settings_lock);
}

void usbpods_settings_clear(void)
{
    spin_lock(&settings_lock);
    settings_defaults();
    equalizer_defaults();
    eq_generation++;
    revision++;
    spin_unlock(&settings_lock);
}

void usbpods_settings_revisions(u32 *current, u32 *saved)
{
    spin_lock(&settings_lock);
    *current = revision + eq_generation - 1;
    *saved = saved_revision + saved_eq_generation - 1;
    spin_unlock(&settings_lock);
}

int usbpods_settings_flush(void)
{
    os_mutex_pend(&vm_lock, 0);
    struct equalizer_record record = {.magic = EQUALIZER_MAGIC};
    u32 generation = usbpods_equalizer_get(&record.config, saved_eq_generation);
    if (generation != saved_eq_generation) {
        record.crc = settings_crc(&record, offsetof(struct equalizer_record, crc));
        if (syscfg_write(EQUALIZER_SETTINGS_ID, &record, sizeof(record)) != sizeof(record)) {
            os_mutex_post(&vm_lock);
            return -1;
        }
        spin_lock(&settings_lock);
        saved_eq_generation = generation;
        spin_unlock(&settings_lock);
    }
    struct usbpods_settings snapshot;
    u32 commit_revision;
    spin_lock(&settings_lock);
    commit_revision = revision;
    snapshot = settings;
    spin_unlock(&settings_lock);
    if (commit_revision == saved_revision) {
        os_mutex_post(&vm_lock);
        return 0;
    }
    snapshot.crc = settings_crc(&snapshot, offsetof(struct usbpods_settings, crc));
    /* syscfg owns VM allocation and power-fail handling. Never write in IRQ/BT. */
    int len = syscfg_write(USBPODS_SETTINGS_ID, &snapshot, sizeof(snapshot));
    if (len == sizeof(snapshot)) {
        spin_lock(&settings_lock);
        saved_revision = commit_revision;
        spin_unlock(&settings_lock);
        os_mutex_post(&vm_lock);
        return 0;
    } else {
        printf("USBPods settings save failed: %d\n", len);
        os_mutex_post(&vm_lock);
        return -1;
    }
}

void usbpods_settings_tick(void *unused)
{
    usbpods_settings_flush();
}
