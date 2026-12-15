"""Check v4/v5 FFT modes preserve settings across software-only firmware switches."""
from pathlib import Path
import re
import shutil
import subprocess

app = Path(__file__).resolve().parents[1]
root = app.parents[2]
out = root / "tmp/ldac-port/settings-test"
out.mkdir(parents=True, exist_ok=True)
cc = shutil.which("gcc") or shutil.which("clang")
if not cc:
    raise SystemExit("A host C compiler is required")
header = re.sub(r"^#include.*$", "", (app / "include/usbpods.h").read_text(), flags=re.M)
source = re.sub(r"^#include.*$", "", (app / "settings.c").read_text(), flags=re.M)
preamble = r"""
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int spinlock_t;
typedef int OS_MUTEX;
struct sys_event;
#define spin_lock(x) ((void)(x))
#define spin_unlock(x) ((void)(x))
#define USBPODS_SETTINGS_ID 1
#define USBPODS_LDAC_SOURCE 1
#define USBPODS_LHDC_SOURCE 1
static u8 vm[96];
static int writes;
int syscfg_read(int id, void *dest, int len) {
    if (id == 2) return -1;
    assert(id==1);
    if (len != sizeof(vm)) return -1;
    memcpy(dest,vm,sizeof(vm));return sizeof(vm);
}
int syscfg_write(int id, const void *data, int len) {
    if (id == 2) return len;
    assert(id==1&&len==sizeof(vm));memcpy(vm,data,len);writes++;return len;
}
int os_mutex_create(OS_MUTEX *lock) {*lock=0;return 0;}
int os_mutex_pend(OS_MUTEX *lock,int timeout) {assert(!*lock);*lock=1;return 0;}
int os_mutex_post(OS_MUTEX *lock) {assert(*lock);*lock=0;return 0;}
"""
tests = r"""
int main(void) {
    /* Empty VM, factory defaults and reset share capability-aware defaults. */
    settings_defaults();
    assert(settings.lhdc_rate==USBPODS_LHDC_RATE_400&&!settings.ldac_quality);
    assert(USBPODS_LDAC_MODE(settings)==USBPODS_LDAC_HW_FFT);
    assert(USBPODS_LHDC_MODE(settings)==USBPODS_LHDC_HW_FFT);
    usbpods_settings_init();
    assert(settings.lhdc_rate==USBPODS_LHDC_RATE_400);
    assert(USBPODS_LDAC_MODE(settings)==USBPODS_LDAC_HW_FFT);
    assert(USBPODS_LHDC_MODE(settings)==USBPODS_LHDC_HW_FFT);
    struct usbpods_settings saved=settings;
    saved.version=4; /* Previous firmware stores only LDAC in the mode byte. */
    saved.btn_mode=3;saved.encoder_modes=1;saved.ldac_quality=2;saved.lhdc_rate=5;
    saved.preferred_codec=3;saved.usb_volume=77;
    memcpy(saved.slots[0].addr,"\1\2\3\4\5\6",6);
    strcpy(saved.slots[0].name,"preserved headset");
    saved.crc=settings_crc(&saved,offsetof(struct usbpods_settings,crc));
    memcpy(vm,&saved,sizeof(vm));
    usbpods_settings_init();
    struct usbpods_settings readback;
    usbpods_settings_get(&readback);
    assert(readback.version==8&&USBPODS_LDAC_MODE(readback)==USBPODS_LDAC_HW_FFT);
    assert(USBPODS_LHDC_MODE(readback)==USBPODS_LHDC_HW_FFT);
    assert(readback.ldac_quality==2&&readback.lhdc_rate==5&&readback.preferred_codec==3);
    assert(readback.usb_volume==77&&!memcmp(readback.slots,saved.slots,sizeof(saved.slots)));
    assert(!usbpods_settings_flush());
    assert(writes==1);
    memcpy(&readback,vm,sizeof(readback));
    assert(readback.crc==settings_crc(&readback,offsetof(struct usbpods_settings,crc)));
    int result=usbpods_settings_option(USBPODS_CMD_LDAC_MODE,1,0);
    assert(result==(USBPODS_LDAC_HW_FFT?USBPODS_OK:USBPODS_UNSUPPORTED));
    assert(USBPODS_LHDC_MODE(readback)==USBPODS_LHDC_HW_FFT);
    result=usbpods_settings_option(USBPODS_CMD_LHDC_MODE,1,0);
    assert(result==(USBPODS_LHDC_HW_FFT?USBPODS_OK:USBPODS_UNSUPPORTED));
    assert(usbpods_settings_option(USBPODS_CMD_LHDC_MODE,2,0)==USBPODS_INVALID);
    assert(usbpods_settings_option(USBPODS_CMD_LDAC_MODE,2,0)==USBPODS_INVALID);
    assert(usbpods_settings_option(USBPODS_CMD_LDAC_QUALITY,3,0)==USBPODS_INVALID);
    assert(usbpods_settings_option(USBPODS_CMD_LDAC_QUALITY,0,0)==USBPODS_OK);
    assert(!usbpods_settings_flush());
    usbpods_settings_init();usbpods_settings_get(&readback);
    assert(!readback.ldac_quality&&!memcmp(readback.slots,saved.slots,sizeof(saved.slots)));

    /* New settings coexist across every software/hardware FFT combination. */
    assert(usbpods_settings_option(USBPODS_CMD_RF_SWITCH,1,0)==USBPODS_OK);
    assert(usbpods_settings_option(USBPODS_CMD_TX_POWER,0,0)==USBPODS_OK);
    assert(!usbpods_settings_flush());
    usbpods_settings_init();usbpods_settings_get(&readback);
    assert(USBPODS_RF_SWITCH(readback)==1 && usbpods_tx_power(&readback)==0);
    assert(USBPODS_LDAC_MODE(readback)==USBPODS_LDAC_HW_FFT && USBPODS_LHDC_MODE(readback)==USBPODS_LHDC_HW_FFT);

    /* Existing explicit software/256 kbps choices survive both v4 and v5. */
    saved.encoder_modes=0;saved.lhdc_rate=USBPODS_LHDC_RATE_256;
    saved.crc=settings_crc(&saved,offsetof(struct usbpods_settings,crc));
    memcpy(vm,&saved,sizeof(vm));
    usbpods_settings_init();usbpods_settings_get(&readback);
    assert(!USBPODS_LDAC_MODE(readback)&&readback.lhdc_rate==USBPODS_LHDC_RATE_256);
    assert(USBPODS_LHDC_MODE(readback)==USBPODS_LHDC_HW_FFT);
    assert(!memcmp(readback.slots,saved.slots,sizeof(saved.slots)));
    assert(!usbpods_settings_flush());
    assert(usbpods_settings_option(USBPODS_CMD_LHDC_MODE,0,0)==USBPODS_OK);
    assert(!usbpods_settings_flush());
    usbpods_settings_init();usbpods_settings_get(&readback);
    assert(!USBPODS_LDAC_MODE(readback)&&!USBPODS_LHDC_MODE(readback));
    assert(readback.lhdc_rate==USBPODS_LHDC_RATE_256);
    assert(!memcmp(readback.slots,saved.slots,sizeof(saved.slots)));

    usbpods_settings_clear();
    assert(!usbpods_settings_flush());
    usbpods_settings_init();usbpods_settings_get(&readback);
    assert(readback.lhdc_rate==USBPODS_LHDC_RATE_400&&!readback.ldac_quality);
    assert(USBPODS_LDAC_MODE(readback)==USBPODS_LDAC_HW_FFT);
    assert(USBPODS_LHDC_MODE(readback)==USBPODS_LHDC_HW_FFT);
    printf("PASS: defaults/reset and saved choices, LDAC_HW_FFT=%d LHDC_HW_FFT=%d\n",
           USBPODS_LDAC_HW_FFT,USBPODS_LHDC_HW_FFT);
}
"""
path = out / "test.c"
path.write_text(preamble + header + source + tests, encoding="utf-8")
for ldac_enabled in (0, 1):
    for lhdc_enabled in (0, 1):
        exe = out / f"settings-{ldac_enabled}-{lhdc_enabled}.exe"
        subprocess.run([cc, "-std=c11", "-O2", f"-DUSBPODS_LDAC_HW_FFT={ldac_enabled}",
                        f"-DUSBPODS_LHDC_HW_FFT={lhdc_enabled}",
                        str(path), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
