#include "app_config.h"
#include "system/includes.h"
#include "system/spinlock.h"
#include "codec/sbc_enc.h"
#include "usbpods.h"

static spinlock_t codec_lock;
static struct usbpods_audio_snapshot negotiated;
static u32 generation;

u8 usbpods_codec_supported_mask(void)
{
    u8 mask = BIT(USBPODS_CODEC_SBC);
#if USBPODS_LHDC_SOURCE
    mask |= BIT(USBPODS_CODEC_LHDC);
#endif
#if USBPODS_LDAC_SOURCE
    mask |= BIT(USBPODS_CODEC_LDAC);
#endif
    return mask;
}

const char *usbpods_codec_name(u8 id)
{
    static const char *const names[] = {"Auto", "SBC", "AAC-LC", "LDAC", "AAC-ELD", "LHDC V5"};
    return id < ARRAY_SIZE(names) ? names[id] : "Unknown";
}

const char *usbpods_codec_unavailable(u8 id)
{
    switch (id) {
    case USBPODS_CODEC_AAC: return "SDK Source SEP/config API and AAC LATM sender missing";
    case USBPODS_CODEC_ELD: return "pi32v2 FDK AAC-ELD encoder and Source API missing";
    case USBPODS_CODEC_LDAC:
#if USBPODS_LDAC_SOURCE
        return "LDAC disabled or no compatible headset endpoint";
#else
        return "LDAC Source is disabled in this build";
#endif
    case USBPODS_CODEC_LHDC:
#if USBPODS_LHDC_SOURCE
        return "LHDC V5 disabled or no compatible headset endpoint";
#else
        return "LHDC V5 Source is disabled in this build";
#endif

    default: return "";
    }
}

void usbpods_codec_get(struct usbpods_audio_snapshot *out)
{
    spin_lock(&codec_lock);
    *out = negotiated;
    spin_unlock(&codec_lock);
}

static void store_negotiation(struct usbpods_audio_snapshot next)
{
    struct usbpods_settings settings;
    usbpods_settings_get(&settings);
    spin_lock(&codec_lock);
    struct usbpods_audio_snapshot old = negotiated;
    next.negotiation_preference = old.codec ? old.negotiation_preference : settings.preferred_codec;
    next.fallback = next.negotiation_preference != USBPODS_CODEC_AUTO &&
                    next.negotiation_preference != next.codec;
    next.active = old.active;
    next.generation = old.generation;
    /* OPEN and START report the same configuration. */
    if (old.codec != next.codec || old.rate != next.rate || old.bits != next.bits || old.mode != next.mode ||
        old.bitpool != next.bitpool || old.blocks != next.blocks ||
        old.subbands != next.subbands || old.allocation != next.allocation ||
        old.bitrate != next.bitrate) {
        next.generation = ++generation;
    }
    negotiated = next;
    spin_unlock(&codec_lock);
}

#if USBPODS_LDAC_SOURCE
void usbpods_codec_negotiated_ldac(u32 format, u32 bitrate)
{
    u32 rate = USBPODS_PCM_RATE(format);
    struct usbpods_audio_snapshot next = {
        .codec = USBPODS_CODEC_LDAC, .channels = 2, .frame_samples = rate == 96000 ? 256 : 128,
        .rate = rate, .bits = USBPODS_PCM_BITS(format), .bitrate = bitrate,
    };
    store_negotiation(next);
}
#endif

#if USBPODS_LHDC_SOURCE
void usbpods_codec_negotiated_lhdc(u32 format, u32 bitrate)
{
    u32 rate = USBPODS_PCM_RATE(format);
    struct usbpods_audio_snapshot next = {
        .codec = USBPODS_CODEC_LHDC, .channels = 2, .frame_samples = rate == 96000 ? 480 : 240,
        .rate = rate, .bits = USBPODS_PCM_BITS(format), .bitrate = bitrate,
    };
    store_negotiation(next);
}
#endif

/* The patched Source SDK consumes the selected wire bit and rate together. */
u32 usbpods_sbc_sample_rate(u32 caps)
{
    static const u32 rates[] = {48000, 44100, 32000, 16000};
    u32 preferred = USBPODS_PCM_RATE(usbpods_codec_requested_format(USBPODS_CODEC_SBC));
    u32 fallback = 0;
    for (unsigned int i = 0; i < ARRAY_SIZE(rates); i++) {
        u32 bit = BIT(4 + i);
        if (caps & bit) {
            u32 selection = (rates[i] << 8) | bit;
            if (rates[i] == preferred) {
                return selection;
            }
            if (!fallback) {
                fallback = selection;
            }
        }
    }
    return fallback;
}

int usbpods_codec_negotiated(void *param)
{
    if (!param) {
        return -1;
    }
    const sbc_t *cfg = param;
    unsigned int subbands = cfg->subbands ? 8 : 4;
    unsigned int max_pool = MIN(250, cfg->mode < SBC_MODE_STEREO ? 16 * subbands : 32 * subbands);
    if (cfg->frequency > SBC_FREQ_48000 || cfg->blocks > SBC_BLK_16 ||
        cfg->subbands > SBC_SB_8 || cfg->mode > SBC_MODE_JOINT_STEREO ||
        cfg->allocation > SBC_AM_SNR || cfg->bitpool < 2 ||
        cfg->bitpool > max_pool) {
        puts("USBPods: rejected invalid final SBC configuration\n");
        usbpods_codec_clear();
        return -1;
    }
    struct usbpods_audio_snapshot next = {0};
    static const u32 rates[] = {16000, 32000, 44100, 48000};
    next.codec = USBPODS_CODEC_SBC;
    next.bits = 16;
    next.channels = cfg->mode == SBC_MODE_MONO ? 1 : 2;
    next.mode = cfg->mode;
    next.bitpool = cfg->bitpool;
    next.blocks = (cfg->blocks + 1) * 4;
    next.subbands = subbands;
    next.allocation = cfg->allocation;
    next.frame_samples = next.blocks * subbands;
    next.rate = rates[cfg->frequency];
    unsigned int bits = next.blocks * cfg->bitpool;
    if (next.mode == SBC_MODE_MONO || next.mode == SBC_MODE_DUAL_CHANNEL) {
        bits *= next.channels;
    } else if (next.mode == SBC_MODE_JOINT_STEREO) {
        bits += subbands;
    }
    unsigned int bytes = 4 + subbands * next.channels / 2 + (bits + 7) / 8;
    next.bitrate = bytes * 8 * next.rate / next.frame_samples;
    store_negotiation(next);
    return 0;
}

void usbpods_codec_stream(u8 active)
{
    spin_lock(&codec_lock);
    negotiated.active = active;
    spin_unlock(&codec_lock);
}

void usbpods_codec_clear(void)
{
    spin_lock(&codec_lock);
    if (negotiated.codec) {
        generation++;
    }
    memset(&negotiated, 0, sizeof(negotiated));
    negotiated.generation = generation;
    spin_unlock(&codec_lock);
}

void usbpods_codec_log(const char *name)
{
    struct usbpods_audio_snapshot live;
    struct usbpods_settings settings;
    usbpods_codec_get(&live);
    usbpods_settings_get(&settings);
    printf("USBPods: peer=\"%s\" preference=%s negotiation-preference=%s supported=0x%02x actual=%s "
           "rate=%uHz bits=%u channels=%u mode=%u bitpool=%u generation=%u\n",
           name && name[0] ? name : "Unknown headphones",
           usbpods_codec_name(settings.preferred_codec), usbpods_codec_name(live.negotiation_preference),
           usbpods_codec_supported_mask(),
           live.codec ? usbpods_codec_name(live.codec) : "Pending",
           live.rate, live.bits, live.channels, live.mode, live.bitpool, live.generation);
    /* SDK dlog supports at most fifteen arguments per printf. */
    if (live.codec == USBPODS_CODEC_SBC) {
        printf("USBPods: SBC blocks=%u subbands=%u allocation=%u samples/frame=%u bitrate=%u\n",
               live.blocks, live.subbands, live.allocation, live.frame_samples, live.bitrate);
    }
#if USBPODS_LHDC_SOURCE
    if (live.codec == USBPODS_CODEC_LHDC) {
        printf("USBPods: LHDC V5 samples/frame=%u bitrate=%u\n", live.frame_samples, live.bitrate);
    }
#endif
    if (live.fallback) {
        printf("USBPods: fallback %s -> %s: %s\n",
               usbpods_codec_name(live.negotiation_preference),
               usbpods_codec_name(live.codec),
               usbpods_codec_unavailable(live.negotiation_preference));
    }
}
