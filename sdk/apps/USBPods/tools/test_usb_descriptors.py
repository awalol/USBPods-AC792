"""Test the real descriptor and common SDK setup filter after PID mutation.

Checking descriptor.c alone misses the SDK rewriting PID for HUSB/class bits
and replacing product strings before the host can discover WebHID.
"""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

app=Path(__file__).resolve().parents[1]
sdk=app.parents[1]
compiler=next((shutil.which(n) for n in ("gcc","clang","cc") if shutil.which(n)),None)
if not compiler: raise SystemExit("Host C compiler required")
descriptor=re.sub(r"^#include.*$","",(app/"usb/descriptor.c").read_text(encoding="utf-8"),flags=re.M)
setup=(sdk/"apps/common/usb/device/user_setup.c").read_text(encoding="utf-8")
strings=re.search(r"#if USBPODS_WEB_CONFIG\s+static const u8 user_stirng.*?#endif",setup,re.S).group(0)
start=setup.index("static u32 setup_device(")
end=setup.index("\nstatic u32 setup_other(",start)
setup=setup[start:end]
preamble=r"""
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef u8 usb_dev;
#define TCFG_USB_SLAVE_ENABLE 1
#define TCFG_USB_SLAVE_AUDIO_ENABLE 1
#define USB_ROOT2 0
#define USB_SUSPEND_RESUME 0
#define FUSB_MODE 0
#define USB_DT_DEVICE_SIZE 18
#define USB_DT_DEVICE 1
#define USB_DT_STRING 3
#define USB_DT_CONFIG 2
#define USB_DT_CONFIG_SIZE 9
#define USB_REQ_GET_DESCRIPTOR 6
#define USB_REQ_SET_CONFIGURATION 9
#define USB_REQ_SET_ADDRESS 5
#define USB_DEFAULT 0
#define USB_CONFIGURED 1
#define SPEAKER_STR_INDEX 5
#define MIC_STR_INDEX 6
#define HOST_TYPE_UNKNOW 0
#define HOST_TYPE_IOS 1
#define HOST_TYPE_ANDROID 2
#define HOST_TYPE_WINDOWS 3
#define EP0_SETUP_LEN 64
#define BIT(n) (1u<<(n))
#define LOBYTE(x) ((x)&255)
#define HIBYTE(x) (((x)>>8)&255)
#define log_info(...) ((void)0)
struct usb_device_t {u8 setup[768];u8 usb_id,bDeviceStates;u16 wDeviceClass;};
struct usb_ctrlrequest {u8 bRequestType,bRequest;u16 wValue,wIndex,wLength;};
static u8 get_str_desc_flag[2];
static u32 host_type[2],dev_desc_len[2],cfg_desc_len[2],tx_length;
static const u8 *uac_get_string(u32 id){return NULL;}
static usb_dev usb_device2id(struct usb_device_t *d){return d->usb_id;}
static u8 *usb_get_setup_buffer(struct usb_device_t *d){return d->setup;}
static u8 *usb_set_data_payload(struct usb_device_t *d,struct usb_ctrlrequest *r,const void *p,u32 len){
    tx_length=len<r->wLength?len:r->wLength;memmove(d->setup,p,tx_length);return d->setup;
}
"""
tests=r"""
int main(void){
    struct usb_device_t d={0};d.usb_id=1;d.bDeviceStates=USB_CONFIGURED;d.wDeviceClass=0xffff;
    struct usb_ctrlrequest r={0x80,6,0x100,0,18};
    assert(setup_device(&d,&r)==1&&tx_length==18);
    assert(d.setup[8]==0x54&&d.setup[9]==0x36&&d.setup[4]==0xef&&d.setup[5]==2&&d.setup[6]==1);
#if USBPODS_WEB_CONFIG
    assert(d.setup[10]==0x26&&d.setup[11]==0x79); /* actual host PID is stable */
    r.wValue=0x302;r.wLength=255;assert(setup_device(&d,&r)==0); /* product.c owns name */
    get_product_str(d.setup);assert(d.setup[0]==34&&d.setup[2]=='U'&&d.setup[4]=='S'&&d.setup[8]=='P');
    r.wValue=0x305;assert(setup_device(&d,&r)==1&&d.setup[0]==28&&d.setup[8]=='P');
    d.usb_id=0;r.wValue=0x100;r.wLength=18;setup_device(&d,&r);assert(d.setup[10]==0x26&&d.setup[11]==0x79);
#else
    assert(d.setup[10]==0x27&&d.setup[11]==(u8)(0x79+136)); /* other SDK apps retain mapping */
    r.wValue=0x302;r.wLength=255;assert(setup_device(&d,&r)==1&&d.setup[18]=='2');
#endif
    puts("PASS: actual USB setup-filter VID/PID, composite class and product/audio strings");
}
"""
with tempfile.TemporaryDirectory(prefix="usbpods-descriptors-") as directory:
    directory=Path(directory)
    for enabled in (0,1):
        source=directory/f"test-{enabled}.c"
        source.write_text(preamble+strings+"\n"+descriptor+setup+tests,encoding="utf-8")
        exe=directory/f"test-{enabled}.exe"
        subprocess.run([compiler,"-std=c11","-O2","-Wall","-Wextra","-Werror","-Wno-unused-parameter",
                        "-Wno-unused-const-variable",f"-DUSBPODS_WEB_CONFIG={enabled}",str(source),"-o",str(exe)],check=True)
        subprocess.run([str(exe)],check=True)
