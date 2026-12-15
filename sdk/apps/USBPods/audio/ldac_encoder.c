/*
 * USBPods LDAC encoder adapter and optional WL83 MDCT acceleration.
 * SPDX-License-Identifier: Apache-2.0
 *
 * Sony libldacBT is always the encoder. lib_ldac_dec.a is a decoder and is
 * deliberately not used as an encoder. Its fast_ifft() call sequence and the
 * WL83 hw_fft driver establish the complex-transform direction, buffers and
 * shared-driver entry point used below.
 */
#include "usbpods_ldac_encoder.h"
#include "ldacBT.h"
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if USBPODS_LDAC_HW_FFT
extern unsigned int hw_fft_config(int, int, int, int, int);
extern void hw_fft_run(unsigned int, const int *, int *);
extern void usbpods_ldac_mdct_software(const float *, float *, int);
extern const float *usbpods_ldac_mdct_window(int);

struct ldac_fft_workspace {
    int input[1024];
    int output[1024];
    float rotation[512];
    float time[512];
    float reference[256];
    float actual[256];
    unsigned n;
    unsigned config;
};
#endif

struct usbpods_ldac_encoder {
    HANDLE_LDAC_BT handle;
    unsigned backend;
    unsigned mtu;
    unsigned pcm_bytes;
    unsigned pending;
    int error;
    /* Sony emits up to 661-byte bursts. Retain complete frames when the
     * SDK transport admits a smaller application packet. */
    unsigned char encoded[2*LDACBT_MAX_NBYTES];
#if USBPODS_LDAC_HW_FFT
    struct ldac_fft_workspace *fft;
#endif
};

#ifdef CONFIG_NO_SDRAM_ENABLE
extern HANDLE_LDAC_BT usbpods_ldac_setup_handle(void *memory, size_t capacity);
extern void *usbpods_ldac_storage(void);
struct static_ldac {
    struct usbpods_ldac_encoder encoder;
#if USBPODS_LDAC_HW_FFT
    struct ldac_fft_workspace fft;
#endif
    uint64_t handle[3072];
};
_Static_assert(sizeof(struct static_ldac) <= USBPODS_LDAC_STORAGE_BYTES, "LDAC storage too small");
#endif

#if USBPODS_LDAC_HW_FFT
/* Only the single LDAC encoder worker writes this pointer, around its
 * synchronous encode call. Creation/validation on btstack passes its own
 * workspace explicitly and cannot replace the worker's active workspace.
 * The shared hardware driver serializes hardware access separately. */
static struct ldac_fft_workspace *current_fft;

static void prepare_rotation(struct ldac_fft_workspace *workspace, unsigned n)
{
    const double pi = 3.14159265358979323846264338327950288;
    workspace->n = n;
    workspace->config = hw_fft_config(n * 2, n == 128 ? 8 : 9, 0, 0, 0);
    for (unsigned i = 0; i < n; i++) {
        double angle = pi * i / (2.0 * n);
        workspace->rotation[2*i] = (float)cos(angle);
        workspace->rotation[2*i+1] = (float)sin(angle);
    }
}

static int mdct_with_workspace(struct ldac_fft_workspace *workspace,
                              const float *input, float *output,
                              int log2n, const float *window)
{
    if (!workspace || (log2n != 7 && log2n != 8)) {
        return 0;
    }
    const unsigned n = 1u << log2n;
    if (workspace->n != n) {
        return 0;
    }

    /* Fold the 2N-sample window exactly as the Sony transform does. This
     * leaves an N-point DCT-IV. Its cosine sum is a pre/post-rotated,
     * zero-padded 2N complex forward FFT. */
    float magnitude_sum = 0;
    for (unsigned i = 0; i < n/2; i++) {
        float first = -input[3*n/2-1-i] * window[n/2+i]
                      -input[3*n/2+i] * window[n/2-1-i];
        float second = input[i] * window[i]
                       -input[n-1-i] * window[n-1-i];
        workspace->time[i] = first;
        workspace->time[n/2+i] = second;
        magnitude_sum += fabsf(first) + fabsf(second);
    }
    if (magnitude_sum == 0) {
        memset(output, 0, n * sizeof(*output));
        return 1;
    }

    /* The WL83 transform returns unnormalised signed 29-bit components.
     * Bound the L1 norm (both components) to 2^27 so a full-scale constant
     * or impulse cannot wrap. A block-dependent scale preserves small PCM. */
    float scale = 67108864.0f / magnitude_sum;
    memset(workspace->input, 0, 4*n*sizeof(workspace->input[0]));
    for (unsigned i = 0; i < n; i++) {
        float value = workspace->time[i] * scale;
        workspace->input[2*i] = (int)(value * workspace->rotation[2*i]);
        workspace->input[2*i+1] = (int)(-value * workspace->rotation[2*i+1]);
    }
    hw_fft_run(workspace->config, workspace->input, workspace->output);

    /* post angle is pi*(k+.5)/(2N): reuse the pre-rotation table and a
     * half-step rotation, instead of calling trigonometric functions in
     * the frame loop. */
    const float half_cos = n == 128 ? 0.9999811752826011f : 0.9999952938095762f;
    const float half_sin = n == 128 ? 0.0061358846491545f : 0.0030679567629660f;
    const float gain = 2.0f / (n * scale);
    for (unsigned i = 0; i < n; i++) {
        float real = workspace->rotation[2*i];
        float imag = workspace->rotation[2*i+1];
        float cosine = real*half_cos - imag*half_sin;
        float sine = imag*half_cos + real*half_sin;
        output[i] = ((float)workspace->output[2*i]*cosine
                     +(float)workspace->output[2*i+1]*sine) * gain;
    }
    return 1;
}

int usbpods_ldac_mdct_accelerate(const float *input, float *output,
                                int log2n, const float *window)
{
    return mdct_with_workspace(current_fft, input, output, log2n, window);
}

static int validate_fft(struct ldac_fft_workspace *workspace)
{
    const unsigned n = workspace->n;
    int log2n = n == 128 ? 7 : 8;
    const unsigned fftn = n*2;

    /* Impulse at FFT N/4 checks direction, order and absolute scale without
     * accepting a backwards or normalised transform by accident. */
    memset(workspace->input, 0, 2*fftn*sizeof(int));
    workspace->input[2*(fftn/4)] = 1 << 20;
    workspace->input[2*(fftn/4)+1] = -(1 << 19);
    hw_fft_run(workspace->config, workspace->input, workspace->output);
    int real = 1 << 20, imag = -(1 << 19);
    for (unsigned i = 0; i < fftn; i++) {
        if (abs(workspace->output[2*i]-real) > 128 ||
            abs(workspace->output[2*i+1]-imag) > 128) {
            return 0;
        }
        int previous = real;
        real = imag;
        imag = -previous;
    }

    const float *window = usbpods_ldac_mdct_window(log2n);
    /* Full-scale DC, an edge impulse, and a deterministic mixed pattern
     * exercise windowing, low-energy bins and overflow compensation. */
    for (unsigned pattern = 0; pattern < 3; pattern++) {
        for (unsigned i = 0; i < 2*n; i++) {
            workspace->time[i] = pattern == 0 ? -32768.0f :
                pattern == 1 ? (i == n ? 32767.0f : 0.0f) :
                (float)((int)((i*7919u+104729u) & 65535u)-32768);
        }
        usbpods_ldac_mdct_software(workspace->time, workspace->reference, log2n);
        /* The hook uses workspace->time for folding, so retain input in the
         * first half of the output scratch across that operation. */
        memcpy(workspace->output, workspace->time, 2*n*sizeof(float));
        float *source = (float *)workspace->output;
        int accelerated = mdct_with_workspace(workspace, source, workspace->actual,
                                              log2n, window);
        if (!accelerated) {
            return 0;
        }
        for (unsigned i = 0; i < n; i++) {
            float tolerance = 0.02f + fabsf(workspace->reference[i])*0.00002f;
            if (fabsf(workspace->reference[i]-workspace->actual[i]) > tolerance) {
                return 0;
            }
        }
    }
    return 1;
}
#endif

unsigned usbpods_ldac_encoder_backend_supported_mask(void)
{
#if USBPODS_LDAC_HW_FFT
    return (1u << USBPODS_LDAC_SOFTWARE) | (1u << USBPODS_LDAC_WL83_FFT);
#else
    return 1u << USBPODS_LDAC_SOFTWARE;
#endif
}

struct usbpods_ldac_encoder *usbpods_ldac_encoder_create(
    unsigned rate, unsigned bits, unsigned channels, unsigned mode,
    unsigned quality, unsigned mtu_payload)
{
    if ((rate != 44100 && rate != 48000 && rate != 96000) ||
        (bits != 16 && bits != 24) || channels != 2 || quality > 2 || mode > 1 ||
        !(usbpods_ldac_encoder_backend_supported_mask() & (1u << mode)) ||
        mtu_payload < (quality == 0 ? 330u : quality == 1 ? 220u : 110u) ||
        mtu_payload > LDACBT_MAX_NBYTES) {
        return NULL;
    }
#ifdef CONFIG_NO_SDRAM_ENABLE
    struct static_ldac *storage = usbpods_ldac_storage();
    struct usbpods_ldac_encoder *encoder = &storage->encoder;
    memset(encoder, 0, sizeof(*encoder));
    encoder->handle = usbpods_ldac_setup_handle(storage->handle, sizeof(storage->handle));
#else
    struct usbpods_ldac_encoder *encoder = calloc(1, sizeof(*encoder));
    if (!encoder) {
        return NULL;
    }
    encoder->handle = ldacBT_get_handle();
#endif
    encoder->mtu = mtu_payload;
    encoder->pcm_bytes = LDACBT_ENC_LSU * channels * (bits/8);
    if (!encoder->handle || ldacBT_init_handle_encode(encoder->handle,
            (mtu_payload < 661 ? 661 : mtu_payload)+18,
            quality, LDACBT_CHANNEL_MODE_STEREO,
            bits == 16 ? LDACBT_SMPL_FMT_S16 : LDACBT_SMPL_FMT_S24, rate)) {
        usbpods_ldac_encoder_destroy(encoder);
        return NULL;
    }
#if USBPODS_LDAC_HW_FFT
    if (mode == USBPODS_LDAC_WL83_FFT) {
#ifdef CONFIG_NO_SDRAM_ENABLE
        encoder->fft = &storage->fft;
#else
        encoder->fft = calloc(1, sizeof(*encoder->fft));
#endif
        if (encoder->fft) {
            prepare_rotation(encoder->fft, rate == 96000 ? 256 : 128);
            int validated = validate_fft(encoder->fft);
            if (validated) {
                encoder->backend = USBPODS_LDAC_WL83_FFT;
            } else {
#ifndef CONFIG_NO_SDRAM_ENABLE
                free(encoder->fft);
#endif
                encoder->fft = NULL;
            }
        }
    }
#endif
    return encoder;
}

void usbpods_ldac_encoder_destroy(struct usbpods_ldac_encoder *encoder)
{
#ifdef CONFIG_NO_SDRAM_ENABLE
    (void)encoder;
#else
    if (!encoder) {
        return;
    }
    if (encoder->handle) {
        ldacBT_free_handle(encoder->handle);
    }
#if USBPODS_LDAC_HW_FFT
    free(encoder->fft);
#endif
    free(encoder);
#endif
}

int usbpods_ldac_encoder_encode(struct usbpods_ldac_encoder *encoder,
    const void *pcm, unsigned char *out, unsigned capacity,
    unsigned *pcm_used, unsigned *bytes, unsigned *frames)
{
    if (!encoder || !out || !pcm_used || !bytes || !frames ||
        capacity < encoder->mtu || encoder->pending > LDACBT_MAX_NBYTES) {
        return -1;
    }
    *pcm_used = *bytes = *frames = 0;
    int used = 0, length = 0, count = 0;
#if USBPODS_LDAC_HW_FFT
    current_fft = encoder->fft;
#endif
    int result = ldacBT_encode(encoder->handle, (void *)pcm, &used,
                              encoder->encoded+encoder->pending, &length, &count);
#if USBPODS_LDAC_HW_FFT
    current_fft = NULL;
#endif
    encoder->error = ldacBT_get_error_code(encoder->handle);
    if (result || used < 0 || (unsigned)used > encoder->pcm_bytes ||
        length < 0 || (unsigned)length > LDACBT_MAX_NBYTES ||
        count < 0 || count > 15) {
        return -1;
    }
    *pcm_used = (unsigned)used;
    unsigned new_end = encoder->pending + (unsigned)length;
    unsigned new_frames = 0;
    for (unsigned position = encoder->pending; position < new_end; new_frames++) {
        if (new_end-position < 3 || encoder->encoded[position] != 0xaa) {
            return -1;
        }
        unsigned header = ((unsigned)encoder->encoded[position+1] << 8) |
                          encoder->encoded[position+2];
        unsigned frame_bytes = 3 + ((header >> 2) & 0x1ffu) + 1;
        if (frame_bytes > new_end-position) {
            return -1;
        }
        position += frame_bytes;
    }
    if (new_frames != (unsigned)count) {
        return -1;
    }
    encoder->pending = new_end;
    unsigned output_bytes = 0, output_frames = 0;
    while (output_bytes < encoder->pending && output_frames < 15) {
        unsigned header = ((unsigned)encoder->encoded[output_bytes+1] << 8) |
                          encoder->encoded[output_bytes+2];
        unsigned frame_bytes = 3 + ((header >> 2) & 0x1ffu) + 1;
        if (frame_bytes > encoder->mtu-output_bytes) {
            break;
        }
        output_bytes += frame_bytes;
        output_frames++;
    }
    if (encoder->pending && !output_frames) {
        return -1;
    }
    *bytes = output_bytes;
    *frames = output_frames;
    if (output_bytes) {
        memcpy(out, encoder->encoded, output_bytes);
        encoder->pending -= output_bytes;
        memmove(encoder->encoded, encoder->encoded+output_bytes, encoder->pending);
    }
    return 0;
}

unsigned usbpods_ldac_encoder_bitrate(const struct usbpods_ldac_encoder *encoder)
{
    int kbps = encoder ? ldacBT_get_bitrate(encoder->handle) : 0;
    return kbps > 0 ? (unsigned)kbps*1000u : 0;
}

unsigned usbpods_ldac_encoder_active_backend(const struct usbpods_ldac_encoder *encoder)
{
    return encoder ? encoder->backend : USBPODS_LDAC_SOFTWARE;
}

int usbpods_ldac_encoder_error(const struct usbpods_ldac_encoder *encoder)
{
    return encoder ? encoder->error : -1;
}

#if defined(USBPODS_LDAC_HOST_TEST) && USBPODS_LDAC_HW_FFT
int usbpods_ldac_encoder_check_transform(struct usbpods_ldac_encoder *encoder,
                                        const float *input,
                                        float *software, float *accelerated)
{
    if (!encoder || !encoder->fft) {
        return 0;
    }
    int log2n = encoder->fft->n == 128 ? 7 : 8;
    usbpods_ldac_mdct_software(input, software, log2n);
    int result = mdct_with_workspace(encoder->fft, input, accelerated, log2n,
                                     usbpods_ldac_mdct_window(log2n));
    return result;
}
#endif
