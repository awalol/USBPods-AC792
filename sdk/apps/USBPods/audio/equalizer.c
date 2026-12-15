#include "app_config.h"
#include "system/includes.h"
#include "usbpods.h"
#include "audio_def.h"
#include "asm/hw_eq.h"
#include "effects/fix_iir_filter_api.h"

/* USBPods runs the same fixed-point engine as the SDK software EQ node,
 * with interleaved, sign-extended 24-bit samples in 32-bit containers. */
const int iir_filter_run_mode = EFx_BW_32t32;
static volatile u8 filter_error;

u8 usbpods_equalizer_error(void)
{
    return filter_error;
}

static int word(const u8 *p)
{
    return (p[0] << 8) | p[1];
}

static int configure(struct usbpods_eq_filter *filter, const u8 *curve, u32 rate, u8 channels)
{
    float coefficients[USBPODS_GENERAL_BANDS * 5];
    int sections = 0;
    for (unsigned i = 0; i < USBPODS_GENERAL_BANDS; i++) {
        const u8 *band = curve + 2 + i * 7;
        int hz = word(band);
        float gain = (short)word(band + 5) / 60.f;
        if (gain == 0 || hz * 2 >= rate) continue;
        float q = word(band + 2) / 4096.f;
        float *coeff = coefficients + 5 * sections;
        switch (band[4]) {
        case 0: design_pe(hz, rate, gain, q, coeff); break;
        case 1: design_ls_Q(hz, rate, gain, q, coeff); break;
        case 2: design_hs_Q(hz, rate, gain, q, coeff); break;
        default: return -1;
        }
        if (eq_stable_check(coeff)) return -1;
        sections++;
    }
    int preamp = (short)word(curve);
    if (!sections) {
        if (!preamp) return 0;
        memset(coefficients, 0, 5 * sizeof(float));
        coefficients[0] = 1.f;
        sections = 1;
    }
    /* The SDK stores the overall linear gain in the first SOS scale. */
    coefficients[0] *= eq_db2mag(preamp / 60.f);
    struct iir_filter_param param = {
        .channel = channels, .n_section = sections, .sos_matrix = coefficients,
        .pcm_info = {DATA_INT_32BIT, DATA_INT_32BIT, channels, channels, 23},
    };
    int size = need_fix_iir_filter_buf(&param);
    if (size <= 0 || size > sizeof(filter->work) || fix_iir_filter_init(filter->work, &param)) {
        return -1;
    }
    filter->active = 1;
    return 0;
}

void usbpods_equalizer_process(struct usbpods_eq_filter *filter, void *pcm,
                               u32 frames, u32 rate, u8 bits, u8 channels)
{
    struct usbpods_equalizer config;
    u32 known = filter->rate == rate ? filter->generation : 0;
    u32 generation = usbpods_equalizer_get(&config, known);
    if (generation != known) {
        filter->generation = generation;
        filter->rate = rate;
        filter->active = 0;
        filter_error = config.enabled && configure(filter, config.curve, rate, channels);
    }
    if (!filter->active) return;

    u8 *packed = pcm;
    u8 width = bits / 8;
    while (frames) {
        s32 block[32 * 2];
        u32 count = MIN(frames, 32);
        for (u32 i = 0; i < count * channels; i++) {
            const u8 *src = packed + width * i;
            u32 raw = src[0] | (src[1] << 8);
            block[i] = width == 2 ? (s16)raw * 256 : (s32)((raw | (src[2] << 16)) << 8) >> 8;
        }
        if (fix_iir_filter_run(filter->work, block, block, count)) {
            filter_error = 1;
            filter->active = 0;
            return;
        }
        for (u32 i = 0; i < count * channels; i++) {
            s32 value = block[i];
            if (value > 8388607) value = 8388607;
            if (value < -8388608) value = -8388608;
            if (width == 2) value >>= 8;
            *packed++ = value;
            *packed++ = value >> 8;
            if (width == 3) *packed++ = value >> 16;
        }
        frames -= count;
    }
}
