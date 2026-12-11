"""Check actual UAC1/UAC2 registration against the observed HUSB two-slot DMA.

This is an allocation regression with SDK stubs, not a USB controller emulator.
"""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

sdk = Path(__file__).resolve().parents[3]
compiler = next((shutil.which(name) for name in ("gcc", "clang", "cc")
                 if shutil.which(name)), None)
if not compiler:
    raise SystemExit("A host C compiler is required")


def function(source, name):
    match = re.search(r"^static u32 " + name + r"\([^\n]*\)\n\{", source, re.M)
    if not match:
        raise RuntimeError("Function not found: " + name)
    return source[match.start():source.index("\n}", match.start()) + 2]


fixture = r"""
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t u8, usb_dev;
typedef uint16_t u16;
typedef uint32_t u32;
#define SPK_CHANNEL 2
#define SPK_AUDIO_RES 16
#define SPK_AUDIO_RES_2 24
#define SPK_AUDIO_RATE_2 48000
#define SPK_ISO_EP_OUT 3
#define MAX(a,b) ((a) > (b) ? (a) : (b))
struct spk_info_t {
    u8 *spk_dma_buffer;
    u32 spk_sampling_rate;
    u16 spk_def_vol, spk_left_vol, spk_right_vol, spk_max_vol, spk_min_vol, spk_vol_res;
    u8 spk_mute, ps4_mode;
};
static struct spk_info_t *spk_info[2];
static u32 rate, requested[2], allocated[2];
static u32 spk_get_max_sampling_rate(void) { return rate; }
static void *zalloc(u32 bytes) { return calloc(1, bytes); }
static u16 vol_convert(u16 value) { return value; }
static u16 get_uac_spk_def_vol(void) { return 100; }
static void *usb_alloc_ep_dmabuffer(usb_dev id, u32 ep, u32 bytes) {
    assert(id < 2 && ep == SPK_ISO_EP_OUT);
    requested[id] = bytes;
    /* The native allocator adds two four-byte CRC tails for FUSB. */
    allocated[id] = bytes + (id == 0 ? 8 : 0);
    return malloc(allocated[id]);
}
"""

tests = r"""
int main(void) {
    const u32 rates[] = {44100, 48000, 96000};
    for (unsigned index = 0; index < 3; index++) {
        rate = rates[index];
        u32 sample_bytes = UAC_24BIT_IN_4BYTE ? 4 : 3;
        u32 packet = (rate + 999) / 1000 * 2 * sample_bytes;
        assert(spk_get_max_frame_len() == packet);
        for (usb_dev id = 0; id < 2; id++) {
            assert(uac_spk_register(id) == 0);
#if USBPODS_WEB_CONFIG
            u32 needed = 2 * packet;
            if (USB_EP_PROTECT && needed < 1024) needed = 1024;
            assert(requested[id] == needed);
            /* HUSB board evidence: a 576-byte RX count modified bytes 576..1151.
             * Check both slots fit before modelling those writes. */
            assert(allocated[id] >= 2 * (packet + (id == 0 ? 4 : 0)));
            memset(spk_info[id]->spk_dma_buffer, 0x11, packet);
            memset(spk_info[id]->spk_dma_buffer + packet + (id == 0 ? 4 : 0), 0x22, packet);
            assert(spk_info[id]->spk_dma_buffer[2 * packet - 1] == 0x22);
            assert(spk_info[id]->spk_sampling_rate == 48000);
#else
            /* Preserve the SDK's original allocation for other applications. */
            assert(requested[id] == (USB_EP_PROTECT ? 1024 : packet));
#endif
            u8 *buffer = spk_info[id]->spk_dma_buffer;
            assert(uac_spk_register(id) == 0 && spk_info[id]->spk_dma_buffer == buffer);
            free(buffer);
            free(spk_info[id]);
            spk_info[id] = NULL;
        }
    }
    return 0;
}
"""

with tempfile.TemporaryDirectory(prefix="usbpods-uac-dma-") as directory:
    directory = Path(directory)
    for version in (1, 2):
        source = (sdk / f"apps/common/usb/device/uac{version}.c").read_text(encoding="utf-8")
        code = fixture + function(source, "spk_get_max_frame_len") + "\n"
        code += function(source, "uac_spk_register") + "\n" + tests
        path = directory / "test.c"
        path.write_text(code, encoding="utf-8")
        executable = directory / "test.exe"
        for app in (0, 1):
            for protect in (0, 1):
                for container in (0, 1):
                    subprocess.run([compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                                    f"-DUSBPODS_WEB_CONFIG={app}", f"-DUSB_EP_PROTECT={protect}",
                                    f"-DUAC_24BIT_IN_4BYTE={container}",
                                    str(path), "-o", str(executable)], check=True)
                    subprocess.run([str(executable)], check=True)
print("PASS: actual UAC1/UAC2 two-slot DMA capacity, FUSB CRC tails, "
      "44.1/48/96 kHz, packed/container S24, protection and unchanged SDK allocations")
