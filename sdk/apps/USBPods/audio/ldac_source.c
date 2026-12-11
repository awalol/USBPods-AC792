#include "app_config.h"
#include "system/includes.h"
#include "usbpods.h"

/*
 * Private WL83 ABI, pinned by extend_lhdc_btstack.py's btstack.a digest.
 * Reuse native stream handlers but register a Source SEP and encoder, rather
 * than enabling the SDK's LDAC Sink decoder.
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

extern const struct _avdtp_sep_ind usbpods_ldac_sep;
extern void avdtp_sep_init(struct avdtp *session, int role,
                          const struct _avdtp_sep_ind *callbacks, u8 codec);
extern void avdtp_discover_req(struct avdtp *session);
extern struct a2dp_conn *__a2dp_conn_for_addr(const u8 *addr);

enum {
    SDK_LDAC = 11, /* A2DP_CODEC_LDAC in this SDK, not wire codec 0xff. */
    SDK_ROLE_MASK = 0x3000,
    SDK_CAP_SCAN_INDEX_MASK = 0x00f0,
    SDK_CODEC_PRIORITY_MASK = 0x0f00,
    SDK_VENDOR_PRIORITY = 0x0400,
    AVDTP_MEDIA_TRANSPORT = 1,
    AVDTP_SET_CONFIGURATION = 3,
    AVDTP_MEDIA_CODEC = 7,
    AVDTP_DELAY_REPORTING = 8,
    LDAC_RATE_96K = 0x04,
    LDAC_RATE_48K = 0x10,
    LDAC_RATE_44K = 0x20,
    LDAC_STEREO = 0x01,
    /* LDAC does not negotiate PCM depth. These bytes stay local. */
    LDAC_SESSION_BITS = 14,
    LDAC_SESSION_FLAGS = 15,
    LDAC_REJECTED = BIT(7),
};

/* AVDTP category + length, media type, vendor codec, Sony ID and codec ID. */
static const u8 ldac_cap[] = {
    AVDTP_MEDIA_CODEC, 10, 0, 0xff, 0x2d, 0x01, 0, 0, 0xaa, 0,
    LDAC_RATE_44K | LDAC_RATE_48K | LDAC_RATE_96K, LDAC_STEREO,
};

static u32 sample_rate_hz(u8 field)
{
    switch (field) {
    case LDAC_RATE_44K: return 44100;
    case LDAC_RATE_48K: return 48000;
    case LDAC_RATE_96K: return 96000;
    default: return 0;
    }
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
            if (codec || size != sizeof(ldac_cap) ||
                memcmp(data + 2, ldac_cap + 2, 8)) {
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

void usbpods_ldac_register(struct avdtp *session, const struct _avdtp_sep_ind *callbacks)
{
    struct usbpods_settings cfg;
    usbpods_settings_get(&cfg);
    if ((cfg.preferred_codec == USBPODS_CODEC_AUTO ||
         cfg.preferred_codec == USBPODS_CODEC_LDAC) &&
        !(cfg.codec_dis & BIT(USBPODS_CODEC_LDAC))) {
        avdtp_sep_init(session, 0, callbacks, SDK_LDAC);
        for (unsigned int i = 0; i < ARRAY_SIZE(session->local_seps); i++) {
            struct _avdtp_local_sep *sep = &session->local_seps[i];
            if (sep->callbacks == callbacks) {
                sep->config[LDAC_SESSION_FLAGS] = 0;
                break;
            }
        }
    }
}

u8 usbpods_ldac_getcap(u8 seid, u8 *out, u8 *len, u8 all_caps)
{
    out[0] = AVDTP_MEDIA_TRANSPORT;
    out[1] = 0;
    memcpy(out + 2, ldac_cap, sizeof(ldac_cap));
    *len = 2 + sizeof(ldac_cap);
    return 1;
}

u8 usbpods_ldac_setconf(struct _avdtp_local_sep *sep, const u8 *data, u8 len,
                       u8 *selection, u8 *error)
{
    if (selection) {
        /* Preserve the native scanner's SBC candidate until our selector. */
        return 0;
    }
    const u8 *codec = find_codec(data, len, 1);
    if (!codec || !sample_rate_hz(codec[10]) || codec[11] != LDAC_STEREO) {
        if (error) {
            error[0] = 0xff;
            error[1] = 0x29; /* Unsupported Configuration */
        }
        return 0;
    }
    memcpy(sep->config, codec, sizeof(ldac_cap));
    if (!sep->config[LDAC_SESSION_BITS]) {
        u32 format = usbpods_codec_requested_format(USBPODS_CODEC_LDAC);
        sep->config[LDAC_SESSION_BITS] = USBPODS_PCM_BITS(format) == 24 ? 24 : 16;
    }
    return 1;
}

void usbpods_ldac_getconf(const struct _avdtp_local_sep *sep, u8 *out, u8 *len)
{
    if (sep->callbacks == &usbpods_ldac_sep && (sep->seid_flags & 2)) {
        memcpy(out + 2, sep->config, sizeof(ldac_cap));
        *len = 2 + sizeof(ldac_cap);
    }
}

void usbpods_ldac_select(struct avdtp *session, const u8 *caps, int len)
{
    struct avdtp_core *core = &session->core;
    if ((core->discovery & SDK_ROLE_MASK) || len < 0 || len > 126) {
        return;
    }
    const u8 *codec = find_codec(caps, len, 0);
    if (!codec || !(codec[10] & ldac_cap[10]) || !(codec[11] & LDAC_STEREO)) {
        return;
    }
    for (unsigned int i = 0; i < ARRAY_SIZE(session->local_seps); i++) {
        struct _avdtp_local_sep *sep = &session->local_seps[i];
        if (sep->callbacks != &usbpods_ldac_sep ||
            (sep->config[LDAC_SESSION_FLAGS] & LDAC_REJECTED)) {
            continue;
        }
        u32 format = usbpods_codec_requested_format(USBPODS_CODEC_LDAC);
        u8 rates = codec[10] & ldac_cap[10];
        u8 rate = rates & LDAC_RATE_48K ? LDAC_RATE_48K :
                  rates & LDAC_RATE_44K ? LDAC_RATE_44K : LDAC_RATE_96K;
        static const u8 supported[] = {LDAC_RATE_44K, LDAC_RATE_48K, LDAC_RATE_96K};
        for (unsigned int j = 0; j < ARRAY_SIZE(supported); j++) {
            if ((rates & supported[j]) &&
                sample_rate_hz(supported[j]) == USBPODS_PCM_RATE(format)) {
                rate = supported[j];
            }
        }
        u16 priority = SDK_VENDOR_PRIORITY;
        if (sample_rate_hz(rate) == USBPODS_PCM_RATE(format)) {
            priority += 0x0200;
        }
        /* A tie retains the first selected vendor (LHDC precedes LDAC). */
        if ((core->discovery & SDK_CODEC_PRIORITY_MASK) >= priority) {
            return;
        }
        memcpy(sep->config, ldac_cap, sizeof(ldac_cap));
        sep->config[10] = rate;
        sep->config[LDAC_SESSION_BITS] = USBPODS_PCM_BITS(format) == 24 ? 24 : 16;
        core->selected = sep;
        core->remote_index = (core->discovery & SDK_CAP_SCAN_INDEX_MASK) >> 4;
        core->discovery = (core->discovery & ~SDK_CODEC_PRIORITY_MASK) | priority;
        return;
    }
}

void usbpods_ldac_retry_sbc(struct avdtp *session, u8 signal)
{
    struct avdtp_core *core = &session->core;
    struct _avdtp_local_sep *sep = core->selected;
    if (signal != AVDTP_SET_CONFIGURATION || core->command != signal ||
        !sep || sep->callbacks != &usbpods_ldac_sep || (sep->seid_flags & 2)) {
        return;
    }
    sep->config[LDAC_SESSION_FLAGS] |= LDAC_REJECTED;
    core->selected = NULL;
    core->discovery &= SDK_ROLE_MASK;
    puts("USBPods: LDAC configuration rejected, retrying discovery with SBC fallback\n");
    avdtp_discover_req(session);
}

static int ldac_configured(const struct avdtp *session)
{
    const struct _avdtp_local_sep *sep = session->core.selected;
    return !(session->core.discovery & SDK_ROLE_MASK) && sep &&
           sep->callbacks == &usbpods_ldac_sep && (sep->seid_flags & 2);
}

static const struct _avdtp_local_sep *configured_sep(const u8 *addr)
{
    const struct a2dp_conn *conn = __a2dp_conn_for_addr(addr);
    return conn && ldac_configured(&conn->session) ? conn->session.core.selected : NULL;
}

u32 usbpods_ldac_source_format(const u8 *addr)
{
    const struct _avdtp_local_sep *sep = configured_sep(addr);
    return sep ? USBPODS_PCM_FORMAT(sample_rate_hz(sep->config[10]),
                                  sep->config[LDAC_SESSION_BITS] == 24 ? 24 : 16) : 0;
}

u8 usbpods_ldac_source_channels(const u8 *addr)
{
    return configured_sep(addr) ? 2 : 0;
}

u8 usbpods_ldac_source_channel_mode(const u8 *addr)
{
    const struct _avdtp_local_sep *sep = configured_sep(addr);
    return sep ? sep->config[11] : 0;
}

void usbpods_ldac_media_open(const struct avdtp *session, u8 *codec)
{
    if (ldac_configured(session)) {
        *codec = SDK_LDAC;
    }
}
