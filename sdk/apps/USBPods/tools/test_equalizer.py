"""Run the USBPods PCM adapter with instrumented replacements for pi32v2 DSP calls."""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

app = Path(__file__).resolve().parents[1]
cc = shutil.which("gcc") or shutil.which("clang")
if not cc:
    raise SystemExit("A host C compiler is required")


def body(path):
    return re.sub(r"^#include.*$", "", path.read_text(), flags=re.M)


types = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef int16_t s16;
typedef uint32_t u32;
typedef int32_t s32;
struct sys_event;
#define MIN(a,b) ((a)<(b)?(a):(b))
#define EFx_BW_32t32 8
"""

mock = r"""
static struct usbpods_equalizer setting;
static u32 revision = 1, calls, points, init_count, rate_seen, frequency;
static int oversized, design_type;
static float magnitude, design_q, design_gain;
u32 usbpods_equalizer_get(struct usbpods_equalizer *out, u32 generation) {
    if (revision != generation) *out = setting;
    return revision;
}
static void design(int type, int hz, int rate, float gain, float q, float *coeff) {
    frequency = hz;
    rate_seen = rate;
    design_type = type;
    design_q = q;
    design_gain = gain;
    memset(coeff, 0, sizeof(float) * 5);
    coeff[0] = 1;
}
void design_pe(int hz,int rate,float gain,float q,float *c) {design(0,hz,rate,gain,q,c);}
void design_ls_Q(int hz,int rate,float gain,float q,float *c) {design(1,hz,rate,gain,q,c);}
void design_hs_Q(int hz,int rate,float gain,float q,float *c) {design(2,hz,rate,gain,q,c);}
int eq_stable_check(float *c) {return 0;}
float eq_db2mag(float db) {
    assert(db == 0 || db == -6);
    return db == 0 ? 1 : 0.5f;
}
int need_fix_iir_filter_buf(struct iir_filter_param *p) {
    return oversized ? 9999 : 28 + p->n_section * (20 + 16 * p->channel);
}
int fix_iir_filter_init(void *work, struct iir_filter_param *p) {
    assert(p->pcm_info.IndataBit == DATA_INT_32BIT && p->pcm_info.OutdataBit == DATA_INT_32BIT);
    assert(p->pcm_info.IndataInc == p->channel && p->pcm_info.OutdataInc == p->channel);
    assert(p->pcm_info.Qval == 23 && p->n_section > 0);
    *(int *)work = p->channel;
    magnitude = p->sos_matrix[0];
    init_count++;
    return 0;
}
int fix_iir_filter_run(void *work, void *in, void *out, int count) {
    assert(count > 0 && count <= 32 && in == out);
    points += count;
    calls++;
    for (int i=0; i<count * *(int *)work; i++) {
        s32 *sample = (s32 *)out + i;
        *sample = magnitude == 1 ? *sample * 2 : *sample / 2;
    }
    return 0;
}
"""
checks = r"""
int main(void) {
    struct usbpods_eq_filter state = {0};
    s16 mono[] = {32767, -32768, -500, 500};
    usbpods_equalizer_process(&state, mono, 4, 48000, 16, 1);
    assert(!init_count && !calls && mono[2] == -500);
    setting.enabled = 1;
    revision++;
    usbpods_equalizer_process(&state, mono, 4, 48000, 16, 1);
    assert(!init_count && !calls && mono[2] == -500); /* flat */
    setting.curve[0] = 0xfe;
    setting.curve[1] = 0x98; /* -6 dB */
    revision++;
    usbpods_equalizer_process(&state, mono, 4, 48000, 16, 1);
    assert(init_count == 1 && mono[2] == -250 && mono[3] == 250);
    memset(&setting.curve, 0, sizeof(setting.curve));
    u8 band[] = {3,232,16,0,0,0xff,0x88};
    memcpy(setting.curve+2, band, sizeof(band));
    revision++;
    usbpods_equalizer_process(&state, mono, 4, 44100, 16, 1);
    assert(design_type==0 && frequency==1000 && design_q==1 && design_gain==-2 && rate_seen==44100);
    assert(mono[0]==32766 && mono[1]==-32768 && mono[2]==-500);
    usbpods_equalizer_process(&state, mono, 4, 44100, 16, 1);
    assert(mono[0]==32767 && mono[1]==-32768 && init_count==2);
    struct usbpods_eq_filter stereo = {0};
    u8 packed[480*6+1] = {0};
    memcpy(packed+1,"\xff\xff\x7f\0\0\x80",6);
    memcpy(packed+1+479*6,"\1\0\0\xff\xff\xff",6);
    points=0;
    usbpods_equalizer_process(&stereo, packed+1, 480, 96000, 24, 2);
    assert(points==480 && rate_seen==96000 && init_count==3);
    assert(!memcmp(packed+1,"\xff\xff\x7f\0\0\x80",6));
    assert(!memcmp(packed+1+479*6,"\2\0\0\xfe\xff\xff",6));
    for (int i=1; i<=2; i++) {
        setting.curve[6]=i;
        revision++;
        usbpods_equalizer_process(&stereo, packed+1, 1, 96000, 24, 2);
        assert(design_type==i);
    }
    oversized=1;
    revision++;
    usbpods_equalizer_process(&state, mono, 4, 48000, 16, 1);
    assert(usbpods_equalizer_error() && mono[2]==-1000);
    setting.enabled=0;
    revision++;
    usbpods_equalizer_process(&state, mono, 4, 48000, 16, 1);
    assert(!usbpods_equalizer_error() && mono[2]==-1000);
    puts("PASS: PCM packing, clipping, bypass, rates, filters and workspace bounds (host IIR stub)");
}
"""
effects = app.parents[1] / "include_lib/media/effects"
with tempfile.TemporaryDirectory(prefix="usbpods-eq-") as directory:
    path = Path(directory) / "eq.c"
    path.write_text("\n".join([
        types, body(app / "include/usbpods.h"), body(effects / "AudioEffect_DataType.h"),
        body(effects / "fix_iir_filter_api.h"), mock, body(app / "audio/equalizer.c"), checks,
    ]))
    exe = path.with_suffix(".exe")
    subprocess.run([cc, "-std=c11", "-O2", str(path), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
