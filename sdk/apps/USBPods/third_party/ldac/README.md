# Sony LDAC encoder for USBPods

This directory vendors the encoder from AOSP `platform/external/libldac`,
revision `eeee1a3f5f8df1282e3a6d297085885fd886737b`, retrieved on 2026-12-11.
Source: [AOSP platform/external/libldac at the pinned revision](https://android.googlesource.com/platform/external/libldac/+/eeee1a3f5f8df1282e3a6d297085885fd886737b/).
Thanks to Sony Corporation and AOSP for the LDAC implementation. The original
[Apache 2.0 LICENSE](LICENSE), [NOTICE](NOTICE), and file copyright notices
are preserved.

USBPods adds the AC7925BE platform adapter, A2DP Source integration and
optional WL83 FFT acceleration. The Jieli decoder archive is a reference
for the hardware FFT interface; the LDAC encoding algorithm comes from
Sony's implementation above.

Compile `src/ldaclib.c` and `src/ldacBT.c` only. The remaining source files are
included by those two translation units. Add `inc/` to the include path and
link the usual C and mathematics libraries.

`inc/usbpods_ldac_encoder.h` is the application adapter. Software is the default.
The optional `USBPODS_LDAC_HW_FFT` build flag enables the application's WL83 FFT
MDCT adapter in `audio/ldac_encoder.c`. The application supplies the one-byte
LDAC media header and lets the SDK supply RTP. Encoding calls consume 128
samples per channel in interleaved, packed 16- or 24-bit little-endian PCM.
Run all adapter calls on one encoder task.

Local changes to Sony code are the optional hooks and software
validation entry points in `src/mdct_ldac.c`, and an ordered safe divisor
in `src/sigana_ldac.c` for the pi32v2 floating-point centroid. This is an encoder port;
the bundled Jieli `lib_ldac_dec.a` remains a decoder.

Host verification:

```powershell
python sdk/apps/USBPods/tools/test_ldac_encoder.py
```

Investigation and hardware verification records belong in `references/`.
