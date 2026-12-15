#ifndef USBPODS_LDAC_ENCODER_H
#define USBPODS_LDAC_ENCODER_H

enum usbpods_ldac_backend {
    USBPODS_LDAC_SOFTWARE = 0,
    USBPODS_LDAC_WL83_FFT = 1,
};

struct usbpods_ldac_encoder;

/* mtu_payload excludes RTP and the one-byte LDAC media header. Each encode
 * consumes 128 samples/channel in interleaved, packed little-endian PCM.
 * Complete transport frames are regrouped to fit mtu_payload; output can
 * be empty. No frame is fragmented. NULL PCM drains encoder/FIFO on close.
 * All calls must run on the single application's LDAC encoder task. */
#ifdef CONFIG_NO_SDRAM_ENABLE
#define USBPODS_LDAC_STORAGE_BYTES (42 * 1024)
#endif
struct usbpods_ldac_encoder *usbpods_ldac_encoder_create(
    unsigned rate, unsigned bits, unsigned channels, unsigned mode,
    unsigned quality, unsigned mtu_payload);
void usbpods_ldac_encoder_destroy(struct usbpods_ldac_encoder *encoder);
int usbpods_ldac_encoder_encode(struct usbpods_ldac_encoder *encoder,
    const void *pcm, unsigned char *out, unsigned capacity,
    unsigned *pcm_used, unsigned *bytes, unsigned *frames);
unsigned usbpods_ldac_encoder_bitrate(const struct usbpods_ldac_encoder *encoder);
unsigned usbpods_ldac_encoder_active_backend(const struct usbpods_ldac_encoder *encoder);
unsigned usbpods_ldac_encoder_backend_supported_mask(void);
int usbpods_ldac_encoder_error(const struct usbpods_ldac_encoder *encoder);

#endif
