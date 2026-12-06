#include "app_config.h"
#include "system/includes.h"
#include "usbpods.h"

/*
 * Private WL83 ABI used with extend_lhdc_btstack.py. The generator verifies
 * the exact library revision before linking any of these hooks into USBPods.
 */
struct avdtp;
struct _avdtp_sep_ind;

struct _avdtp_local_sep {
    const struct _avdtp_sep_ind *callbacks;
    struct avdtp *session;
    u16 seid_flags;
    u8 state;
    u8 codec;
    u8 config[16];
};

struct avdtp_core {
    u8 stream;
    u8 padding[3];
    struct _avdtp_local_sep *selected;
    u8 reserved[2];
    u16 signal_cid;
    u8 remote_seps[14];
    u8 remote_index;
    u8 command;
    u8 delay_report;
    u16 discovery;
    u8 transaction;
} __attribute__((packed));

struct avdtp {
    u8 header[16];
    struct _avdtp_local_sep local_seps[5];
    struct avdtp_core core;
};

struct a2dp_conn {
    u8 header[8];
    struct avdtp session;
};

#ifdef __GCC_PI32V2__
_Static_assert(sizeof(struct _avdtp_local_sep) == 28, "Unexpected SEP layout");
_Static_assert(__builtin_offsetof(struct avdtp, core) == 156, "Unexpected AVDTP layout");
_Static_assert(__builtin_offsetof(struct avdtp_core, discovery) == 29, "Unexpected discovery layout");
_Static_assert(__builtin_offsetof(struct a2dp_conn, session) == 8, "Unexpected A2DP layout");
#endif

extern const struct _avdtp_sep_ind usbpods_lhdc_sep;
extern void avdtp_sep_init(struct avdtp *session, int role,
                          const struct _avdtp_sep_ind *callbacks, u8 codec);
extern void avdtp_discover_req(struct avdtp *session);
extern struct a2dp_conn *__a2dp_conn_for_addr(const u8 *addr);

enum {
    SDK_LHDC_V5 = 12,
    SDK_ROLE_MASK = 0x3000,
    SDK_CAP_SCAN_INDEX_MASK = 0x00f0,
    SDK_CODEC_PRIORITY_MASK = 0x0f00,
    SDK_VENDOR_PRIORITY = 0x0300,
    AVDTP_MEDIA_TRANSPORT = 1,
    AVDTP_SET_CONFIGURATION = 3,
    AVDTP_MEDIA_CODEC = 7,
    AVDTP_DELAY_REPORTING = 8,
    LHDC_RATE_48K = 0x10,
    LHDC_PCM_16 = 0x04,
    LHDC_MAX_1000 = 0x00,
    LHDC_MAX_400 = 0x10,
    LHDC_MAX_500 = 0x20,
    LHDC_MAX_900 = 0x30,
    LHDC_MAX_MASK = 0x30,
    LHDC_MIN_256 = 0x80,
    LHDC_MIN_400 = 0xc0,
    LHDC_MIN_MASK = 0xc0,
    LHDC_V1_FRAME_5MS = 0x11,
    /* Last byte is private, not sent in the 15-byte codec service configuration. */
    LHDC_SESSION_FLAGS = 15,
    LHDC_REJECTED = BIT(7),
    LHDC_TARGET_MASK = 0x7f,
};

/* Codec service capability, including the AVDTP category/length pair. */
static const u8 lhdc_cap[] = {
    AVDTP_MEDIA_CODEC, 13, 0, 0xff, 0x3a, 0x05, 0, 0, 0x35, 0x4c,
    LHDC_RATE_48K, LHDC_PCM_16 | LHDC_MAX_1000 | LHDC_MIN_256, LHDC_V1_FRAME_5MS, 0, 0,
};

static const u16 rate_kbps[] = {0, 256, 400, 500, 900, 1000};
static const u8 rate_max_field[] = {
    0, LHDC_MAX_400, LHDC_MAX_400, LHDC_MAX_500, LHDC_MAX_900, LHDC_MAX_1000,
};
static const u8 max_rate_id[] = {
    USBPODS_LHDC_RATE_1000, USBPODS_LHDC_RATE_400,
    USBPODS_LHDC_RATE_500, USBPODS_LHDC_RATE_900,
};

static u8 select_rate(u8 range, u8 flags)
{
    u8 min = (range & LHDC_MIN_MASK) == LHDC_MIN_400
             ? USBPODS_LHDC_RATE_400 : USBPODS_LHDC_RATE_256;
    u8 max = max_rate_id[(range & LHDC_MAX_MASK) >> 4];
    u8 target = flags & LHDC_TARGET_MASK;
    return MIN(MAX(target, min), max);
}

static const u8 *find_codec(const u8 *data, unsigned int len, int configuration)
{
    const u8 *codec = NULL;
    int transport = 0;
    while (len >= 2) {
        unsigned int size = data[1] + 2u;
        if (size > len) {
            return NULL;
        }
        switch (data[0]) {
        case AVDTP_MEDIA_TRANSPORT:
            if (transport || size != 2) {
                return NULL;
            }
            transport = 1;
            break;
        case AVDTP_MEDIA_CODEC:
            if (codec || size != sizeof(lhdc_cap) ||
                memcmp(data + 2, lhdc_cap + 2, 8)) {
                return NULL;
            }
            codec = data;
            break;
        case AVDTP_DELAY_REPORTING:
            if (size != 2) {
                return NULL;
            }
            break;
        default:
            if (configuration) {
                return NULL;
            }
            break;
        }
        data += size;
        len -= size;
    }
    return !len && transport ? codec : NULL;
}

void usbpods_lhdc_register(struct avdtp *session, const struct _avdtp_sep_ind *callbacks)
{
    struct usbpods_settings cfg;
    usbpods_settings_get(&cfg);
    if ((cfg.preferred_codec == USBPODS_CODEC_AUTO ||
         cfg.preferred_codec == USBPODS_CODEC_LHDC) &&
        !(cfg.codec_dis & BIT(USBPODS_CODEC_LHDC))) {
        avdtp_sep_init(session, 0, callbacks, SDK_LHDC_V5);
        for (unsigned int i = 0; i < ARRAY_SIZE(session->local_seps); i++) {
            struct _avdtp_local_sep *sep = &session->local_seps[i];
            if (sep->callbacks == callbacks) {
                sep->config[LHDC_SESSION_FLAGS] = cfg.lhdc_rate;
                break;
            }
        }
    }
}

u8 usbpods_lhdc_getcap(u8 seid, u8 *out, u8 *len, u8 all_caps)
{
    out[0] = AVDTP_MEDIA_TRANSPORT;
    out[1] = 0;
    memcpy(out + 2, lhdc_cap, sizeof(lhdc_cap));
    *len = 2 + sizeof(lhdc_cap);
    return 1;
}

u8 usbpods_lhdc_setconf(struct _avdtp_local_sep *sep, const u8 *data, u8 len,
                       u8 *selection, u8 *error)
{
    if (selection) {
        /* Discovery uses the priority-aware selector below. */
        return 0;
    }
    const u8 *codec = find_codec(data, len, 1);
    if (!codec || codec[10] != LHDC_RATE_48K ||
        (codec[11] & 0x0f) != LHDC_PCM_16 ||
        codec[12] != LHDC_V1_FRAME_5MS || codec[13] || codec[14]) {
        if (error) {
            error[0] = 0xff;
            error[1] = 0x29; /* Unsupported Configuration */
        }
        return 0;
    }
    memcpy(sep->config, codec, sizeof(lhdc_cap));
    return 1;
}

void usbpods_lhdc_getconf(const struct _avdtp_local_sep *sep, u8 *out, u8 *len)
{
    if (sep->callbacks == &usbpods_lhdc_sep && (sep->seid_flags & 2)) {
        memcpy(out + 2, sep->config, sizeof(lhdc_cap));
        *len = 2 + sizeof(lhdc_cap);
    }
}

void usbpods_lhdc_select(struct avdtp *session, const u8 *caps, int len)
{
    struct avdtp_core *core = &session->core;
    if ((core->discovery & SDK_ROLE_MASK) ||
        (core->discovery & SDK_CODEC_PRIORITY_MASK) >= SDK_VENDOR_PRIORITY ||
        len < 0 || len > 126) {
        return;
    }
    const u8 *codec = find_codec(caps, len, 0);
    if (!codec || !(codec[10] & LHDC_RATE_48K) || !(codec[11] & LHDC_PCM_16) ||
        (codec[12] & LHDC_V1_FRAME_5MS) != LHDC_V1_FRAME_5MS) {
        return;
    }
    for (unsigned int i = 0; i < ARRAY_SIZE(session->local_seps); i++) {
        struct _avdtp_local_sep *sep = &session->local_seps[i];
        if (sep->callbacks == &usbpods_lhdc_sep && !(sep->config[LHDC_SESSION_FLAGS] & LHDC_REJECTED)) {
            u8 rate = select_rate(codec[11], sep->config[LHDC_SESSION_FLAGS]);
            memcpy(sep->config, lhdc_cap, sizeof(lhdc_cap));
            sep->config[11] = LHDC_PCM_16 | rate_max_field[rate] |
                (rate == USBPODS_LHDC_RATE_256 ? LHDC_MIN_256 : LHDC_MIN_400);
            core->selected = sep;
            core->remote_index = (core->discovery & SDK_CAP_SCAN_INDEX_MASK) >> 4;
            core->discovery = (core->discovery & ~SDK_CODEC_PRIORITY_MASK) | SDK_VENDOR_PRIORITY;
            return;
        }
    }
}

void usbpods_lhdc_retry_sbc(struct avdtp *session, u8 signal)
{
    struct avdtp_core *core = &session->core;
    struct _avdtp_local_sep *sep = core->selected;
    if (signal != AVDTP_SET_CONFIGURATION || core->command != signal ||
        !sep || sep->callbacks != &usbpods_lhdc_sep || (sep->seid_flags & 2)) {
        return;
    }
    sep->config[LHDC_SESSION_FLAGS] |= LHDC_REJECTED;
    core->selected = NULL;
    core->discovery &= SDK_ROLE_MASK;
    puts("USBPods: LHDC V5 configuration rejected, retrying with SBC\n");
    avdtp_discover_req(session);
}

static int lhdc_configured(const struct avdtp *session)
{
    const struct _avdtp_local_sep *sep = session->core.selected;
    return !(session->core.discovery & SDK_ROLE_MASK) && sep &&
           sep->callbacks == &usbpods_lhdc_sep && (sep->seid_flags & 2);
}

static const struct _avdtp_local_sep *configured_sep(const u8 *addr)
{
    const struct a2dp_conn *conn = __a2dp_conn_for_addr(addr);
    return conn && lhdc_configured(&conn->session) ? conn->session.core.selected : NULL;
}

u32 usbpods_lhdc_source_bitrate(const u8 *addr)
{
    const struct _avdtp_local_sep *sep = configured_sep(addr);
    return sep ? rate_kbps[select_rate(sep->config[11], sep->config[LHDC_SESSION_FLAGS])] * 1000u : 0;
}

u32 usbpods_lhdc_stream_bitrate(const u8 *addr, unsigned int payload_bytes)
{
    const struct _avdtp_local_sep *sep = configured_sep(addr);
    if (!sep) {
        return 0;
    }
    const u8 range = sep->config[11];
    const u8 min = (range & LHDC_MIN_MASK) == LHDC_MIN_400
                   ? USBPODS_LHDC_RATE_400 : USBPODS_LHDC_RATE_256;
    for (u8 rate = select_rate(range, sep->config[LHDC_SESSION_FLAGS]); rate >= min; rate--) {
        /* 5 ms of stereo data. Allow up to four bytes for frame header/rounding. */
        if (payload_bytes >= (rate_kbps[rate] * 5u + 7) / 8 + 4) {
            return rate_kbps[rate] * 1000u;
        }
    }
    return 0;
}

void usbpods_lhdc_media_open(const struct avdtp *session, u8 *codec)
{
    if (lhdc_configured(session)) {
        *codec = SDK_LHDC_V5;
    }
}
