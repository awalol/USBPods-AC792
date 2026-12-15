"""Execute real settings, codec, report queue and USB setup code on a host.

Firmware report fixtures are also consumed by test_web.mjs. This catches
wire offsets, ID framing and native/wire MAC order across C and JavaScript.
"""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

app = Path(__file__).resolve().parents[1]
compiler = next((shutil.which(n) for n in ("gcc", "clang", "cc") if shutil.which(n)), None)
if not compiler:
    raise SystemExit("A host C compiler is required")
header = re.sub(r"^#include.*$", "", (app / "include/usbpods.h").read_text(), flags=re.M)
header += re.sub(r"^#include.*$", "", (app / "include/edge2_rfcomm.h").read_text(), flags=re.M)
preamble = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <assert.h>
#include "codec/sbc_enc.h"
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef u8 usb_dev;
typedef int spinlock_t;
typedef int OS_MUTEX;
#define MIN(a,b) ((a)<(b)?(a):(b))
#define BIT(n) (1u<<(n))
#define ARRAY_SIZE(x) (sizeof(x)/sizeof((x)[0]))
#define spin_lock(x) ((void)(x))
#define spin_unlock(x) ((void)(x))
#define USBPODS_SETTINGS_ID 1
#define USBPODS_LHDC_SOURCE 1
#define USBPODS_LHDC_HW_FFT 1
#define USBPODS_LDAC_SOURCE 1
#define USBPODS_LDAC_HW_FFT 1
#define USB_AUDIO_VERSION 0x10
#define USB_TYPE_CLASS 0x20
#define USB_TYPE_MASK 0x60
#define USB_REQ_GET_REPORT 1
#define USB_REQ_SET_REPORT 9
#define USB_REQ_GET_INTERFACE 10
#define USB_REQ_SET_INTERFACE 11
#define USB_DT_INTERFACE 4
#define USB_EP0_STAGE_SETUP 0
#define USB_EP0_SET_STALL 3
#define ADC_MAX_CH 8
#define ADC_PMU_CH_VBG 0x20000
#define ADC_PMU_CH_VTEMP 0x20003
struct usb_ctrlrequest {u8 bRequestType,bRequest;u16 wValue,wIndex,wLength;};
struct usb_device_t {u8 setup[768];u8 bsetup_phase;};
enum { SYS_BT_EVENT, SYS_DEVICE_EVENT, SYS_KEY_EVENT, DEVICE_EVENT_FROM_UAC,
       KEY_POWER, KEY_EVENT_CLICK, KEY_EVENT_DOUBLE_CLICK, KEY_EVENT_LONG, KEY_EVENT_HOLD };
struct key_event { u8 value, action; };
struct sys_event { int type, from; void *payload; };
int syscfg_read(int,void *,int);
int syscfg_write(int,const void *,int);
int os_mutex_create(OS_MUTEX *);
int os_mutex_pend(OS_MUTEX *,int);
int os_mutex_post(OS_MUTEX *);
u32 adc_get_value(u32 ch);
u32 adc_value_to_voltage(u32 vbg, u32 sample);
u32 adc_add_sample_ch(u32 ch);
u8 *get_norflash_uuid(u8 id);
u16 sys_timer_add(void *priv, void (*func)(void *), u32 msec);
u8 usb_device2id(const struct usb_device_t *);
void usb_read_ep0(usb_dev,u8 *,u32);
u32 usb_read_count0(usb_dev);
void usb_ep0_Set_Stall(usb_dev);
void usb_set_setup_phase(struct usb_device_t *,u8);
void *usb_get_setup_buffer(const struct usb_device_t *);
u8 *usb_set_data_payload(struct usb_device_t *,struct usb_ctrlrequest *,const void *,u32);
void usb_set_setup_recv(struct usb_device_t *,void *);
u32 usb_set_interface_hander(usb_dev,u32,u32 (*)(struct usb_device_t *,struct usb_ctrlrequest *));
"""
tests = r"""
struct settings_v2 {
    u32 magic;u16 version;u8 slot,boot_connect;struct usbpods_slot slots[2];
    u8 codec_dis,preferred_codec,connmode,usb_volume,btn_mode,reserved[3];u32 crc;
};
static u8 vm[512], eq_vm[84], rx[64];
u8 usbpods_equalizer_error(void) {return 0;}
static int vm_size, writes, write_fail, bt_calls, irq, key_calls, update_calls, applied_volume;
static const u8 *replay_during_execution;
u8 usbpods_ldac_active_mode(void) { return 0; }
u8 usbpods_lhdc_active_mode(void) { return 2; }
static u32 rx_size, tx_size;
static u32 temp_sample = 1, vbg_sample = 256;
static u8 flash_id[16] = {0x12,0x34,0x56,0x78,0x89,0xab,0xcd,0xef,0x99};
static void (*temperature_timer)(void *);
static struct usbpods_bt_snapshot peer;
static void (*rfcomm_handler)(u8, u16, u8 *, u16);
static int opens, closes, sends;
static u8 sent[61];
void rfcomm_create_channel_internal(void *ctx, void (*handler)(u8,u16,u8*,u16),
                                    u8 (*addr)[6], u8 channel) {
    assert(!irq && channel == 1 && !memcmp(*addr, peer.addr, 6));
    rfcomm_handler = handler;
    opens++;
}
int rfcomm_send_internal(u16 cid, const u8 *data, u16 len) {
    assert(!irq && cid == 0x123 && len <= sizeof(sent) && len == data[3] + 8);
    assert(!memcmp(data, "\xff\x04\x00", 3) && !data[4] && data[5] == 0x1d);
    memcpy(sent, data, len);
    sends++;
    return 0;
}
void rfcomm_disconnect_internal(u16 cid) {
    assert(!irq && cid == 0x123);
    closes++;
}
static void reply(u8 feature, u8 command, const void *payload, u8 length) {
    int before = sends;
    usbpods_control_tick();
    assert(sends == before + 1 && sent[6] == feature * 2 && sent[7] == command);
    u8 data[61] = {0xff,4,0,length,0,0x1d,feature * 2 + 1,command};
    memcpy(data + 8, payload, length);
    rfcomm_handler(7, 0x55, data, 3);
    rfcomm_handler(7, 0x55, data + 3, length + 5);
}
static void settle_write(void) {
    for (int i = 0; i < 3; i++) usbpods_control_tick();
}
static void test_tuning(void) {
    u8 result[USBPODS_EQ_REPORT_SIZE];
    u8 first[53] = {0,6,0xff,0x88};
    u8 last[11] = {7,7,0xff,0x88};
    const u8 band[] = {0x03,0xe8,0x10,0,0,0xff,0xc4};
    for (int i = 0; i < 7; i++) memcpy(first+4+7*i,band,7);
    memcpy(last+4,band,7);
    assert(usbpods_edge2_eq_start(8,0,10,NULL) == USBPODS_OK);
    reply(5,1,"\3\0\1\x3f",4);
    reply(5,2,"\1",1);
    reply(5,4,"\x08",1);
    reply(5,5,first,sizeof(first));
    assert(sent[3]==2 && sent[8]==0 && sent[9]==6);
    reply(5,5,last,sizeof(last));
    assert(sent[8]==7 && sent[9]==7);
    assert(usbpods_control_get(15,result,sizeof(result)) == sizeof(result));
    assert(result[1]==0 && result[10]==8 && result[45]==1 && result[46]==8);
    assert(!memcmp(result+47,first+2,51) && !memcmp(result+98,band,7));

    assert(usbpods_edge2_eq_start(9,4,11,NULL)==USBPODS_OK);
    reply(5,1,"\2\0\1",3);
    usbpods_edge2_eq_report(result);
    assert(result[1]==USBPODS_FAILED); /* unknown preset must never be selected */
    assert(usbpods_edge2_eq_start(9,1,12,NULL)==USBPODS_OK);
    reply(5,1,"\2\0\1",3);
    reply(5,2,"\0",1);
    usbpods_control_tick();
    assert(sent[7]==3 && sent[8]==1);
    settle_write();
    reply(5,2,"\1",1);
    usbpods_edge2_eq_report(result);
    assert(result[1]==0 && result[45]==1 && !result[46]);

    u8 cmd[8]={56,10,8,0,0xab,0xcd,13,0};
    u8 chunk[63]={0};
    memcpy(chunk,cmd,8);
    memcpy(chunk+8,first+2,51);
    chunk[15]=0;
    chunk[16]=60;
    assert(usbpods_control_set(16,chunk,62)==USBPODS_INVALID);
    assert(usbpods_control_set(16,chunk,63)==USBPODS_OK);
    chunk[3]=7;
    chunk[4]++;
    assert(usbpods_control_set(16,chunk,63)==USBPODS_INVALID);
    chunk[4]--;
    memcpy(chunk+8,last+2,9);
    assert(usbpods_control_set(16,chunk,63)==USBPODS_OK);
    assert(usbpods_control_set(2,cmd,8)==USBPODS_PENDING);
    usbpods_control_tick();
    reply(5,1,"\2\0\x3f",3);
    reply(5,2,"\0",1);
    reply(5,4,"\x08",1);
    reply(5,5,first,sizeof(first));
    reply(5,5,last,sizeof(last));
    usbpods_control_tick();
    first[9]=0;
    first[10]=60;
    assert(sent[7]==6 && sent[3]==53 && !memcmp(sent+8,first,53));
    usbpods_control_tick();
    assert(sent[7]==6 && sent[3]==11 && !memcmp(sent+8,last,11));
    settle_write();
    reply(5,5,first,sizeof(first));
    reply(5,5,last,sizeof(last));
    usbpods_control_tick();
    assert(sent[7]==3 && sent[8]==63);
    settle_write();
    reply(5,2,"\x3f",1);
    usbpods_edge2_eq_report(result);
    assert(result[1]==0 && result[2]==13 && result[45]==63 && result[46]==8);

    assert(usbpods_edge2_eq_start(10,1,14,last+2)==USBPODS_OK);
    reply(5,1,"\2\0\x3f",3);
    reply(5,2,"\0",1);
    reply(5,4,"\1",1);
    last[0]=last[1]=0;
    reply(5,5,last,11);
    usbpods_control_tick();
    settle_write();
    last[10]++;
    reply(5,5,last,11);
    usbpods_edge2_eq_report(result);
    assert(result[1]==USBPODS_FAILED && result[45]==0);
}
static void test_edge2(void) {
    u8 buf[40], cmd[8] = {56,0,0,0,0,0,0x34,0x12};
    /* WL83 utils.c.o copies native bytes into RFCOMM events. */
    u8 opened[] = {0x80,14,0,1,2,3,4,5,6,0,0,1,0x23,1,100,0};
    u8 closed[] = {0x81,8,0x23,1,1,2,3,4,5,6};
    usbpods_control_reset();
    peer.linked = peer.encrypted = peer.media_open = 1;
    memcpy(peer.addr, "\1\2\3\4\5\6", 6);
    strcpy(peer.name, "MOONDROP EDGE");
    assert(usbpods_edge2_control(0,0,1) == USBPODS_NOT_READY && !opens);
    strcpy(peer.name, "MOONDROP EDGE 2");
    assert(usbpods_control_get(3,buf,40) == 40 && buf[31] == 2);
    assert(usbpods_edge2_control(1,5,1) == USBPODS_INVALID);
    assert(usbpods_edge2_control(3,101,1) == USBPODS_INVALID);
    assert(usbpods_control_set(2,cmd,8) == USBPODS_PENDING && !opens);
    usbpods_control_tick();
    assert(opens == 1 && usbpods_edge2_control(1,1,2) == USBPODS_BUSY);
    rfcomm_handler(4,0x55,opened,sizeof(opened));
    reply(13,1,"\0\x64",2);
    assert(sent[3] == 1 && sent[8] == 0);
    reply(32,3,"\4",1);
    reply(14,1,"\1\x41\2",3);
    reply(17,1,"\1",1);
    reply(20,1,"\0",1);
    reply(16,2,"\1",1);
    reply(16,5,"\0",1);
    reply(0,5,"1.2.5",5);
    assert(usbpods_control_get(14,buf,40) == 36 && buf[1] == USBPODS_OK);
    assert(!memcmp(buf+2,"\x34\x12\6\5\4\3\2\1",8));
    assert(!memcmp(buf+10,"\x64\4\1\x41\1\0\1\0\2" "1.2.5",14));
    test_tuning();
    assert(usbpods_edge2_control(1,3,2) == USBPODS_OK);
    reply(32,3,"\4",1);
    usbpods_control_tick();
    assert(sent[6] == 64 && sent[7] == 4 && sent[8] == 3);
    for (int i=0;i<3;i++) usbpods_control_tick();
    usbpods_edge2_report(buf);
    assert(buf[1] == USBPODS_PENDING);
    reply(32,3,"\3",1); /* SET never ACKs */
    usbpods_edge2_report(buf);
    assert(buf[1] == USBPODS_OK && buf[11] == 3 && buf[35] == 1);
    assert(usbpods_edge2_control(3,50,3) == USBPODS_OK);
    reply(14,1,"\1\x41\7",3);
    usbpods_control_tick();
    assert(sent[7] == 2 && !memcmp(sent+8,"\1\x32\7",3));
    for (int i=0;i<3;i++) usbpods_control_tick();
    reply(14,1,"\1\x41\7",3);
    usbpods_edge2_report(buf);
    assert(buf[1] == USBPODS_FAILED);
    assert(usbpods_edge2_control(1,0,4) == USBPODS_OK);
    for (int i=0;i<20;i++) usbpods_control_tick();
    usbpods_edge2_report(buf);
    assert(buf[1] == USBPODS_FAILED && closes == 1);
    assert(usbpods_edge2_control(1,0,5) == USBPODS_OK && opens == 2);
    peer.media_open = 0;
    usbpods_control_tick();
    rfcomm_handler(4,0x55,opened,sizeof(opened)); /* stale open */
    usbpods_edge2_report(buf);
    assert(buf[1] == USBPODS_NOT_READY && closes == 2);
    peer.media_open = 1;
    assert(usbpods_edge2_control(0,0,6) == USBPODS_OK && opens == 3);
    memcpy(opened+3, "\6\5\4\3\2\1", 6);
    rfcomm_handler(4,0x55,opened,sizeof(opened));
    assert(closes == 3); /* wire-order impostor cannot satisfy the pending open */
    memcpy(opened+3, peer.addr, 6);
    rfcomm_handler(4,0x55,opened,sizeof(opened));
    closed[4] = 9;
    rfcomm_handler(4,0x55,closed,sizeof(closed));
    reply(13,1,"\0\x46",2);
    closed[4] = peer.addr[0];
    rfcomm_handler(4,0x55,closed,sizeof(closed));
    usbpods_edge2_report(buf);
    assert(buf[1] == USBPODS_NOT_READY && closes == 3);
    assert(usbpods_edge2_eq_start(USBPODS_EQ_READ,0,7,NULL) == USBPODS_OK && opens == 4);
    rfcomm_handler(4,0x55,opened,sizeof(opened));
    reply(5,1,"\1\0",2);
    reply(5,2,"\0",1);
    u8 tuning[USBPODS_EQ_REPORT_SIZE];
    usbpods_edge2_eq_report(tuning);
    assert(tuning[1] == USBPODS_OK && tuning[2] == 7 && tuning[11] == 1);
    assert(!memcmp(tuning+4,"\6\5\4\3\2\1",6));
    rfcomm_handler(4,0x55,closed,sizeof(closed));
    peer.media_open = 0;
}
static u32 (*receive)(struct usb_device_t *, struct usb_ctrlrequest *);
static u32 (*vendor)(struct usb_device_t *, struct usb_ctrlrequest *);
extern int usbpods_hid_setup(struct usb_device_t *,struct usb_ctrlrequest *);
extern const u8 *usbpods_hid_report_descriptor(u32 *);
extern u32 usbpods_webusb_desc_config(usb_dev,u8 *,u32 *);
int os_mutex_create(OS_MUTEX *m){*m=0;return 0;}
int os_mutex_pend(OS_MUTEX *m,int timeout){assert(!irq&&!*m);*m=1;return 0;}
int os_mutex_post(OS_MUTEX *m){assert(*m);*m=0;return 0;}
u32 adc_add_sample_ch(u32 ch){assert(ch==ADC_PMU_CH_VTEMP);return 0;}
u8 *get_norflash_uuid(u8 id){assert(!irq&&id==0);return flash_id;}
u32 adc_get_value(u32 ch){
    assert(!irq&&(ch==ADC_PMU_CH_VTEMP||ch==ADC_PMU_CH_VBG));
    return ch==ADC_PMU_CH_VTEMP?temp_sample:vbg_sample;
}
u32 adc_value_to_voltage(u32 vbg,u32 sample){assert(!irq&&vbg&&sample>1);return sample*800/vbg;}
u16 sys_timer_add(void *priv,void (*func)(void *),u32 msec){
    assert(!priv&&msec==1000);temperature_timer=func;return 1;
}
int syscfg_read(int id,void *out,int len){
    if (id==2) {assert(len==sizeof(eq_vm));memcpy(out,eq_vm,len);return len;}
    assert(id==1);if(len!=vm_size)return -1;memcpy(out,vm,len);return len;
}
int syscfg_write(int id,const void *in,int len){
    if (id==2) {
        assert(!irq && len==sizeof(eq_vm));
        if (write_fail) return -1;
        memcpy(eq_vm,in,len);
        return len;
    }
    assert(!irq&&id==1);writes++;if(write_fail)return -1;
    assert(len<=sizeof(vm));memcpy(vm,in,len);vm_size=len;return len;
}
void usbpods_bt_get(struct usbpods_bt_snapshot *out){*out=peer;}
void usbpods_bt_event(struct sys_event *event){assert(0);}
void usbpods_usb_event(void *event){assert(0);}
static u8 dispatched;
void usbpods_console_input(u8 key){assert(!dispatched);dispatched=key;}
static void press(u8 action,u8 expected){
    struct key_event key={KEY_POWER,action};
    struct sys_event event={SYS_KEY_EVENT,0,&key};
    dispatched=0;
    app_default_event_handler(&event);
    assert(dispatched==expected);
}
void uac_speaker_stream_get_rx_diagnostics(struct usbpods_uac_rx_diagnostics *out){
    *out=(struct usbpods_uac_rx_diagnostics){.magic=0x58524155};
}
void usbpods_audio_get(struct usbpods_audio_snapshot *out){
    usbpods_codec_get(out);
    out->packets=12;
    out->usb_format=USBPODS_PCM_FORMAT(96000,24);
}
u32 usbpods_codec_requested_format(u8 codec){return USBPODS_PCM_DEFAULT;}
void usbpods_audio_software_volume(u8 volume){assert(!irq);applied_volume=volume;}
int usbpods_bt_control(u8 op,u8 value,u8 extra){
    assert(!irq);
    bt_calls++;
    if (op == USBPODS_CMD_RF_SWITCH) {
        int result = usbpods_settings_option(op,value,extra);
        if (result == USBPODS_OK) peer.rf_switch = value + 1;
        return result;
    }
    if (op == USBPODS_CMD_LHDC_RATE || op == USBPODS_CMD_LHDC_MODE || op == USBPODS_CMD_LDAC_MODE ||
        op == USBPODS_CMD_LDAC_QUALITY || op == USBPODS_CMD_TX_POWER) return usbpods_settings_option(op,value,extra);
    if (replay_during_execution) {
        const u8 *retry=replay_during_execution;
        replay_during_execution=NULL;
        irq=1;
        assert(usbpods_control_set(2,retry,8)==USBPODS_PENDING);
        irq=0;
    }
    return USBPODS_OK;
}
void usbpods_usb_key(u16 key){assert(!irq&&key);key_calls++;}
int usbpods_usb_key_submit(u16 key){usbpods_usb_key(key);return 0;}
void go_mask_usb_updata(void){assert(!irq);update_calls++;}
int usbpods_update_request(void){go_mask_usb_updata();return 0;}
u8 usb_device2id(const struct usb_device_t *d){return 1;}
void usb_read_ep0(usb_dev id,u8 *out,u32 len){assert(id==1&&len<=rx_size);memcpy(out,rx,len);}
u32 usb_read_count0(usb_dev id){assert(id==1);return rx_size;}
void usb_ep0_Set_Stall(usb_dev id){assert(id==1);}
void usb_set_setup_phase(struct usb_device_t *d,u8 phase){d->bsetup_phase=phase;}
void *usb_get_setup_buffer(const struct usb_device_t *d){return (void *)d->setup;}
u8 *usb_set_data_payload(struct usb_device_t *d,struct usb_ctrlrequest *r,const void *data,u32 len){
    tx_size=MIN(len,r->wLength);assert(tx_size<=768);memmove(d->setup,data,tx_size);d->bsetup_phase=1;return d->setup;
}
void usb_set_setup_recv(struct usb_device_t *d,void *fn){receive=fn;}
u32 usb_set_interface_hander(usb_dev id,u32 itf,u32(*fn)(struct usb_device_t *,struct usb_ctrlrequest *)){
    assert(id==1&&itf==3);vendor=fn;return itf;
}
static u32 crc(const void *buf,unsigned int len){
    const u8 *p=buf;u32 c=~0u;
    while(len--){c^=*p++;for(int i=0;i<8;i++)c=(c>>1)^(0xedb88320u&(0u-(c&1)));}
    return ~c;
}
static void save_fixture(const char *path,u8 id){
    u8 buf[256];u16 n=usbpods_control_get(id,buf,sizeof(buf));
    FILE *f=fopen(path,"wb");assert(f);assert(fwrite(buf,1,n,f)==n);fclose(f);
}
static void get_ack(u8 *buf){assert(usbpods_control_get(13,buf,64)==64);}
int main(int argc,char **argv){
    assert(argc==2);
    /* v1 is read again at its old size: real SDK VM may reject a larger read. */
    struct old_settings {u32 magic;u16 version;u8 slot,boot;struct usbpods_slot slots[2];u32 checksum;};
    struct old_settings old={0};
    old.magic=0x55504253;old.version=1;old.slot=1;old.boot=1;
    memcpy(old.slots[1].addr,"\1\2\3\4\5\6",6);
    strcpy(old.slots[1].name,"MOONDROP EDGE 2");
    old.checksum=crc(&old,offsetof(struct old_settings,checksum));
    memcpy(vm,&old,sizeof(old));vm_size=sizeof(old);
    usbpods_settings_init();
    struct usbpods_settings cfg;
    usbpods_settings_get(&cfg);
    assert(cfg.version==8&&cfg.slot==1&&cfg.usb_volume==100&&cfg.connmode==1&&cfg.lhdc_rate==USBPODS_LHDC_RATE_400);
    press(KEY_EVENT_CLICK,'/');press(KEY_EVENT_LONG,'p');
    assert(USBPODS_LDAC_MODE(cfg)==1&&USBPODS_LHDC_MODE(cfg)==1);
    assert(!memcmp(cfg.slots[1].addr,old.slots[1].addr,6));
    assert(!strcmp(cfg.slots[1].name,"MOONDROP EDGE 2"));
    usbpods_settings_tick(NULL);assert(writes==1&&vm_size==sizeof(cfg));
    struct settings_v2 old2={0};
    old2.magic=old.magic;old2.version=2;old2.slot=1;old2.boot_connect=1;
    memcpy(old2.slots,old.slots,sizeof(old2.slots));
    old2.codec_dis=8;old2.preferred_codec=5;old2.connmode=3;old2.usb_volume=77;old2.btn_mode=4;
    memset(old2.reserved,0xff,sizeof(old2.reserved));
    old2.crc=crc(&old2,offsetof(struct settings_v2,crc));
    memcpy(vm,&old2,sizeof(old2));vm_size=sizeof(old2);
    usbpods_settings_init();usbpods_settings_get(&cfg);
    assert(cfg.version==8&&cfg.slot==1&&cfg.boot_connect==1&&cfg.preferred_codec==5&&cfg.codec_dis==8&&
           cfg.connmode==3&&cfg.usb_volume==77&&USBPODS_SHORT_BUTTON(cfg)==4&&cfg.lhdc_rate==USBPODS_LHDC_RATE_400);
    press(KEY_EVENT_CLICK,0);press(KEY_EVENT_LONG,'p');
    assert(USBPODS_LDAC_MODE(cfg)==1);
    assert(!memcmp(cfg.slots,old.slots,sizeof(cfg.slots)));
    /* v3 reserved bytes are not options; preserve its LHDC setting and keys. */
    cfg.version=3;cfg.btn_mode=4;cfg.lhdc_rate=5;cfg.encoder_modes=cfg.ldac_quality=255;
    cfg.crc=crc(&cfg,offsetof(struct usbpods_settings,crc));
    memcpy(vm,&cfg,sizeof(cfg));vm_size=sizeof(cfg);
    usbpods_settings_init();usbpods_settings_get(&cfg);
    assert(cfg.version==8&&cfg.lhdc_rate==5&&USBPODS_LDAC_MODE(cfg)==1&&USBPODS_LHDC_MODE(cfg)==1&&!cfg.ldac_quality);
    assert(!memcmp(cfg.slots,old.slots,sizeof(cfg.slots)));
    assert(usbpods_settings_option(USBPODS_CMD_LHDC_RATE,1,0)==USBPODS_OK);
    assert(usbpods_settings_option(USBPODS_CMD_LDAC_MODE,2,0)==USBPODS_INVALID);
    assert(usbpods_settings_option(USBPODS_CMD_LDAC_QUALITY,3,0)==USBPODS_INVALID);
    assert(usbpods_settings_option(USBPODS_CMD_LDAC_MODE,1,0)==USBPODS_OK);
    assert(usbpods_settings_option(USBPODS_CMD_LDAC_QUALITY,2,0)==USBPODS_OK);
    assert(usbpods_settings_option(49,4,0)==USBPODS_OK);
    assert(usbpods_settings_option(43,0x3c,0)==USBPODS_OK);
    assert(usbpods_settings_option(43,2,0)==USBPODS_INVALID); /* mandatory SBC */
    assert(usbpods_settings_option(24,4,0)==USBPODS_UNSUPPORTED); /* UAC is compile-time */
    assert(usbpods_settings_option(25,2,0)==USBPODS_UNSUPPORTED);
    u32 current,saved;usbpods_settings_revisions(&current,&saved);assert(current!=saved);
    write_fail=1;assert(usbpods_settings_flush()<0);
    usbpods_settings_revisions(&current,&saved);assert(current!=saved);
    write_fail=0;assert(!usbpods_settings_flush());
    usbpods_settings_revisions(&current,&saved);assert(current==saved);
    usbpods_settings_init();usbpods_settings_get(&cfg);
    assert(cfg.preferred_codec==4&&cfg.codec_dis==0x3c&&cfg.lhdc_rate==1&&USBPODS_LDAC_MODE(cfg)==1&&cfg.ldac_quality==2);

    /* Negotiation is independent of encoder START, preference and masks. */
    sbc_t sbc={0};sbc.frequency=3;sbc.blocks=3;sbc.subbands=1;sbc.mode=3;sbc.bitpool=53;
    assert(!usbpods_codec_negotiated(&sbc));
    struct usbpods_audio_snapshot live;usbpods_codec_get(&live);
    assert(live.codec==1&&live.rate==48000&&live.channels==2&&live.bitpool==53&&live.frame_samples==128);
    assert(live.bitrate==357000&&live.fallback&&!live.active);
    u32 g=live.generation;assert(!usbpods_codec_negotiated(&sbc));
    usbpods_codec_get(&live);assert(live.generation==g);
    assert(usbpods_settings_option(49,0,0)==0);assert(!usbpods_codec_negotiated(&sbc));
    usbpods_codec_get(&live);assert(live.negotiation_preference==4&&live.fallback);
    usbpods_codec_stream(1);usbpods_codec_stream(0);usbpods_codec_get(&live);assert(live.codec==1&&!live.active);
    sbc.frequency=2;assert(!usbpods_codec_negotiated(&sbc));usbpods_codec_get(&live);assert(live.rate==44100&&live.generation>g);
    assert(live.negotiation_preference==4&&live.fallback); /* Reconfigure on the same connection. */
    assert(usbpods_settings_option(49,4,0)==0);
    sbc.allocation=2;assert(usbpods_codec_negotiated(&sbc)<0);usbpods_codec_get(&live);assert(!live.codec&&!live.rate);
    sbc.allocation=0;sbc.frequency=3;assert(!usbpods_codec_negotiated(&sbc));
    peer.ready=peer.linked=peer.media_open=1;peer.channels=0x2004;
    peer.rf_switch=1;
    peer.battery_percent=0xff;
    memcpy(peer.addr,old.slots[1].addr,6);strcpy(peer.name,old.slots[1].name);
    peer.scan_count=1;peer.scan[0].rssi=-25;
    memcpy(peer.scan[0].addr,peer.addr,6);strcpy(peer.scan[0].name,peer.name);
    usbpods_codec_log(peer.name);
    u8 buf[256];
    assert(usbpods_control_get(5,buf,sizeof(buf))==80&&buf[0]==2&&buf[40]==1);
    assert(!memcmp(buf+41,"\6\5\4\3\2\1",6)); /* native order is reversed ONCE */
    assert(usbpods_control_get(8,buf,sizeof(buf))==241&&buf[0]==1);
    assert(usbpods_control_get(12,buf,sizeof(buf))==16&&buf[0]==1&&buf[1]==3&&buf[2]==3);
    assert((buf[5]&15)==0); /* no false AAC/LDAC/ELD/LHDC capability */
    for(int id=3;id<=15;id++){
        unsigned int full=usbpods_control_get(id,buf,sizeof(buf));assert(full);
        for(unsigned int n=1;n<=full;n++){
            memset(buf,0xa5,sizeof(buf));assert(usbpods_control_get(id,buf,n)==n);assert(buf[n]==0xa5);
        }
    }
    assert(!usbpods_control_get(99,buf,256));
    assert(usbpods_control_get(3,buf,sizeof(buf))==40 && buf[8]==0xff);
    peer.battery_percent=70;
    assert(usbpods_control_get(3,buf,sizeof(buf))==40 && buf[8]==70);
    peer.media_open=0;
    assert(usbpods_control_get(3,buf,sizeof(buf))==40 && buf[8]==0xff);
    peer.media_open=1;
    peer.battery_percent=0xff;

    usbpods_core_temperature_init();
    assert(temperature_timer);
    irq=1;
    assert(usbpods_control_get(12,buf,sizeof(buf))==16&&!memcmp(buf+8,flash_id,8));
    irq=0;
    temperature_timer(NULL);
    assert(usbpods_control_get(3,buf,sizeof(buf))==40&&buf[24]==0&&buf[25]==0);
    temp_sample=200;
    temperature_timer(NULL);
    irq=1;
    assert(usbpods_control_get(3,buf,sizeof(buf))==40&&buf[24]==0x71&&buf[25]==0x02);
    irq=0;
    vbg_sample=0;
    temperature_timer(NULL);
    assert(usbpods_control_get(3,buf,sizeof(buf))==40&&buf[24]==0&&buf[25]==0);

    /* SET only copies to a bounded queue, with exact lengths and dedup. */
    usbpods_control_reset();u8 cmd[8]={16,0,0,0,0,0,1,0};
    irq=1;assert(usbpods_control_set(2,cmd,8)==USBPODS_PENDING);
    assert(usbpods_control_set(2,cmd,8)==USBPODS_PENDING);
    assert(usbpods_control_set(2,cmd,7)==USBPODS_INVALID);
    assert(usbpods_control_set(11,cmd,8)==USBPODS_INVALID);assert(!bt_calls);
    replay_during_execution=cmd;
    irq=0;usbpods_control_tick();assert(bt_calls==1);get_ack(buf);assert(buf[1]==0&&buf[40]==1);
    assert(usbpods_control_set(2,cmd,8)==USBPODS_OK);usbpods_control_tick();assert(bt_calls==1);
    usbpods_control_reset();
    for(int i=0;i<8;i++){cmd[6]=i+1;assert(usbpods_control_set(2,cmd,8)==USBPODS_PENDING);}
    cmd[6]=9;assert(usbpods_control_set(2,cmd,8)==USBPODS_BUSY);
    usbpods_control_tick();assert(bt_calls==5); /* drain budget is four */
    usbpods_control_reset();usbpods_control_tick();assert(bt_calls==5); /* stale USB session dropped */
    memset(cmd,0,8);cmd[0]=46;cmd[6]=12;assert(usbpods_control_set(2,cmd,8)==1);
    usbpods_control_tick();get_ack(buf);assert(buf[1]==USBPODS_UNSUPPORTED&&buf[2]==46&&buf[40]==12);
    cmd[0]=26;cmd[1]=50;cmd[6]=13;assert(usbpods_control_set(2,cmd,8)==1);
    usbpods_control_tick();assert(applied_volume==50);get_ack(buf);assert(buf[32]!=buf[36]);
    usbpods_settings_tick(NULL);get_ack(buf);assert(!memcmp(buf+32,buf+36,4));

    int bt_before=bt_calls;
    cmd[0]=USBPODS_CMD_LHDC_RATE;cmd[1]=6;cmd[6]=16;
    assert(usbpods_control_set(2,cmd,8)==USBPODS_PENDING);
    assert(bt_calls==bt_before);
    usbpods_control_tick();get_ack(buf);
    assert(buf[1]==USBPODS_INVALID&&buf[62]==USBPODS_LHDC_RATE_256);
    cmd[1]=USBPODS_LHDC_RATE_1000;cmd[6]++;
    assert(usbpods_control_set(2,cmd,8)==USBPODS_PENDING);
    get_ack(buf);assert(buf[62]==USBPODS_LHDC_RATE_256);
    usbpods_control_tick();get_ack(buf);
    assert(buf[1]==USBPODS_OK&&buf[2]==USBPODS_CMD_LHDC_RATE&&buf[40]==17&&
           buf[62]==USBPODS_LHDC_RATE_1000&&buf[63]==USBPODS_LHDC_RATE_1000&&buf[6]==USBPODS_CODEC_SBC);
    assert(bt_calls==bt_before+2);
    assert(usbpods_control_set(2,cmd,8)==USBPODS_OK);
    usbpods_control_tick();assert(bt_calls==bt_before+2); /* No second reconnect on USB replay. */
    usbpods_settings_tick(NULL);get_ack(buf);assert(!memcmp(buf+32,buf+36,4));
    usbpods_settings_init();get_ack(buf);assert(buf[62]==USBPODS_LHDC_RATE_1000);

    /* New LDAC commands run on the same bounded task drain, never in IRQ. */
    for (int op=USBPODS_CMD_LDAC_MODE;op<=USBPODS_CMD_LDAC_QUALITY;op++) {
        memset(cmd,0,8);cmd[0]=op;cmd[1]=0;cmd[6]=op;
        bt_before=bt_calls;
        irq=1;assert(usbpods_control_set(2,cmd,8)==USBPODS_PENDING);
        assert(bt_calls==bt_before);irq=0;
        usbpods_control_tick();get_ack(buf);
        assert(buf[1]==USBPODS_OK&&buf[2]==op&&bt_calls==bt_before+1);
        assert(usbpods_control_set(2,cmd,8)==USBPODS_OK);
        usbpods_control_tick();assert(bt_calls==bt_before+1);
    }
    assert(usbpods_settings_option(USBPODS_CMD_LDAC_MODE,1,0)==USBPODS_OK);
    assert(usbpods_settings_option(USBPODS_CMD_LDAC_QUALITY,2,0)==USBPODS_OK);
    usbpods_settings_tick(NULL);
    assert(usbpods_control_get(3,buf,sizeof(buf))==40&&buf[19]==1&&buf[20]==2&&buf[21]==3&&buf[22]==0);
    assert(buf[23]==2&&buf[26]==1&&buf[27]==3);
    memset(cmd,0,8);cmd[0]=USBPODS_CMD_LHDC_MODE;cmd[1]=0;cmd[6]=54;
    irq=1;assert(usbpods_control_set(2,cmd,8)==USBPODS_PENDING);irq=0;
    usbpods_control_tick();get_ack(buf);assert(buf[1]==USBPODS_OK);
    assert(usbpods_control_get(3,buf,sizeof(buf))==40&&buf[19]==1&&buf[26]==0);
    assert(usbpods_settings_option(USBPODS_CMD_LHDC_MODE,1,0)==USBPODS_OK);
    usbpods_settings_tick(NULL);

    /* Exercise actual HID/EP0 setup handlers, not just report builders. */
    unsigned char diag[122];
    memset(diag, 0xa5, sizeof(diag));
    assert(usbpods_control_get(9, diag, sizeof(diag)) == 121);
    assert(!memcmp(diag, "UARX", 4) && diag[120] == 0 && diag[121] == 0xa5);
    struct usb_device_t device={0};
    struct usb_ctrlrequest req={0xa1,1,0x303,2,41};
    assert(usbpods_hid_setup(&device,&req)==1&&tx_size==41&&device.setup[0]==3&&device.setup[8]==1);
    req.wLength=4;assert(usbpods_hid_setup(&device,&req)==1&&tx_size==4);
    req.wValue=0x103;assert(usbpods_hid_setup(&device,&req)==1&&device.bsetup_phase==3);
    req=(struct usb_ctrlrequest){0x21,9,0x302,2,9};
    assert(usbpods_hid_setup(&device,&req)==1&&receive);
    memset(rx,0,sizeof(rx));rx[0]=2;rx[1]=9;rx[2]=1;rx[7]=14;rx_size=9;irq=1;
    assert(receive(&device,&req)==0&&key_calls==0);irq=0;usbpods_control_tick();assert(key_calls==1);
    rx_size=8;assert(receive(&device,&req)==3);rx_size=9;rx[0]=3;assert(receive(&device,&req)==3);
    req.wLength=8;assert(usbpods_hid_setup(&device,&req)==1&&device.bsetup_phase==3);
    u8 desc[9];u32 itf=3;assert(usbpods_webusb_desc_config(1,desc,&itf)==9&&itf==4&&desc[2]==3&&desc[4]==0);
    req=(struct usb_ctrlrequest){0xc1,16,3,3,256};vendor(&device,&req);
    assert(tx_size==40&&device.setup[0]==1); /* WebUSB does NOT prepend ID */
    req=(struct usb_ctrlrequest){0x41,17,2,3,8};vendor(&device,&req);
    memset(rx,0,8);rx[0]=9;rx[1]=2;rx[6]=15;rx_size=8;irq=1;
    assert(receive(&device,&req)==0&&key_calls==1);irq=0;usbpods_control_tick();assert(key_calls==2);
    u32 desc_len;const u8 *report=usbpods_hid_report_descriptor(&desc_len);assert(desc_len<512&&report[6]==0x85&&report[7]==1);

    char path[1024];int ids[]={3,4,5,6,8,12,13};
    for(int i=0;i<7;i++){snprintf(path,sizeof(path),"%s/report-%d.bin",argv[1],ids[i]);save_fixture(path,ids[i]);}
    usbpods_settings_get(&cfg);
    cfg.version=6;cfg.btn_mode=0x45;
    cfg.crc=crc(&cfg,offsetof(struct usbpods_settings,crc));
    memcpy(vm,&cfg,sizeof(cfg));
    usbpods_settings_init();usbpods_settings_get(&cfg);
    assert(cfg.version==8 && cfg.btn_mode==0x45 && usbpods_tx_power(&cfg)==255);
    assert(!memcmp(cfg.slots,old.slots,sizeof(cfg.slots)));
    const u8 levels[]={0,10,7,255};
    for (unsigned i=0; i<sizeof(levels); i++) {
        u8 power_cmd[8]={USBPODS_CMD_TX_POWER,levels[i],0,0,0,0,80+i};
        irq=1;assert(usbpods_control_set(2,power_cmd,8)==USBPODS_PENDING);irq=0;
        usbpods_control_tick();get_ack(buf);assert(buf[1]==USBPODS_OK);
        assert(usbpods_control_get(3,buf,sizeof(buf))==40);
        assert(buf[16]==(levels[i]==255?255:levels[i]+1) && buf[19]==1 && buf[26]==1);
        assert(usbpods_settings_option(USBPODS_CMD_LDAC_MODE,0,0)==USBPODS_OK);
        assert(!usbpods_settings_flush());
        usbpods_settings_init();usbpods_settings_get(&cfg);
        assert(usbpods_tx_power(&cfg)==levels[i] && !USBPODS_LDAC_MODE(cfg) && USBPODS_LHDC_MODE(cfg));
        usbpods_settings_revisions(&current,&saved);assert(current==saved);
        assert(usbpods_settings_option(USBPODS_CMD_TX_POWER,levels[i],0)==USBPODS_OK);
        assert(usbpods_settings_option(USBPODS_CMD_TX_POWER,11,0)==USBPODS_INVALID);
        usbpods_settings_revisions(&current,&saved);assert(current==saved);
        assert(usbpods_settings_option(USBPODS_CMD_LDAC_MODE,1,0)==USBPODS_OK);
    }
    /* A v7 fixed-power record migrates with the default external antenna. */
    cfg.version=7;cfg.encoder_modes=0xb3;
    cfg.crc=crc(&cfg,offsetof(struct usbpods_settings,crc));
    memcpy(vm,&cfg,sizeof(cfg));
    usbpods_settings_init();usbpods_settings_get(&cfg);
    assert(cfg.version==8 && usbpods_tx_power(&cfg)==10 && !USBPODS_RF_SWITCH(cfg));
    assert(cfg.btn_mode==0x45 && !memcmp(cfg.slots,old.slots,sizeof(cfg.slots)));
    for (unsigned antenna=0; antenna<2; antenna++) {
        u8 antenna_cmd[8]={USBPODS_CMD_RF_SWITCH,antenna,0,0,0,0,90+antenna};
        irq=1;assert(usbpods_control_set(2,antenna_cmd,8)==USBPODS_PENDING);irq=0;
        usbpods_control_tick();get_ack(buf);assert(buf[1]==USBPODS_OK);
        assert(usbpods_control_get(3,buf,sizeof(buf))==40 && buf[4]==antenna+1);
        assert(usbpods_settings_option(USBPODS_CMD_TX_POWER,3,0)==USBPODS_OK);
        assert(usbpods_settings_option(USBPODS_CMD_LDAC_MODE,0,0)==USBPODS_OK);
        assert(!usbpods_settings_flush());
        usbpods_settings_init();usbpods_settings_get(&cfg);
        assert(USBPODS_RF_SWITCH(cfg)==antenna && usbpods_tx_power(&cfg)==3);
        assert(!USBPODS_LDAC_MODE(cfg) && USBPODS_LHDC_MODE(cfg) && cfg.btn_mode==0x45);
        usbpods_settings_revisions(&current,&saved);assert(current==saved);
        assert(usbpods_settings_option(USBPODS_CMD_RF_SWITCH,antenna,0)==USBPODS_OK);
        assert(usbpods_settings_option(USBPODS_CMD_RF_SWITCH,2,0)==USBPODS_INVALID);
        usbpods_settings_revisions(&current,&saved);assert(current==saved);
        assert(usbpods_settings_option(USBPODS_CMD_LDAC_MODE,1,0)==USBPODS_OK);
    }
    cfg.version=5;cfg.btn_mode=1;cfg.encoder_modes=0;
    cfg.crc=crc(&cfg,offsetof(struct usbpods_settings,crc));
    memcpy(vm,&cfg,sizeof(cfg));
    usbpods_settings_init();usbpods_settings_get(&cfg);
    assert(cfg.version==8&&!cfg.encoder_modes&&!memcmp(cfg.slots,old.slots,sizeof(cfg.slots)));
    peer.media_open=1;
    press(KEY_EVENT_CLICK,'[');press(KEY_EVENT_LONG,']');
    peer.media_open=0;press(KEY_EVENT_LONG,'p');
    usbpods_control_reset();
    u8 buttons[][8]={{37,5},{55,3}};
    for(int index=0;index<2;index++){
        assert(usbpods_control_set(2,buttons[index],8)==USBPODS_PENDING);
        usbpods_control_tick();get_ack(buf);assert(buf[1]==USBPODS_OK);
        assert(usbpods_control_get(3,buf,sizeof(buf))==40);
        assert(buf[18]==5&&buf[17]==(index?3:2));
    }
    assert(usbpods_settings_option(37,2,0)==USBPODS_UNSUPPORTED);
    assert(usbpods_settings_option(55,0,0)==USBPODS_UNSUPPORTED);
    assert(usbpods_settings_option(55,5,0)==USBPODS_UNSUPPORTED);
    assert(!usbpods_settings_flush());usbpods_settings_init();
    press(KEY_EVENT_LONG,'U');press(KEY_EVENT_HOLD,0);press(KEY_EVENT_CLICK,'t');
    peer.media_open=1;
    press(KEY_EVENT_LONG,'U');press(KEY_EVENT_CLICK,'t');press(KEY_EVENT_DOUBLE_CLICK,'1');
    assert(usbpods_settings_option(37,4,0)==USBPODS_OK);
    press(KEY_EVENT_CLICK,0);press(KEY_EVENT_LONG,'U');
    assert(usbpods_settings_option(55,4,0)==USBPODS_OK);
    peer.media_open=0;press(KEY_EVENT_LONG,0);
    usbpods_codec_clear();usbpods_codec_get(&live);assert(!live.codec&&!live.rate&&live.generation>g);
    req=(struct usb_ctrlrequest){0x21,9,0x310,0,64};
    assert(usbpods_hid_setup(&device,&req)==1);
    memset(rx,0,sizeof(rx)); rx_size=64;
    rx[0]=16;rx[1]=56;rx[2]=10;rx[3]=1;rx[7]=4;
    irq=1;
    assert(receive(&device,&req)==0);
    rx[0]=2;
    assert(receive(&device,&req)==USB_EP0_SET_STALL);
    req=(struct usb_ctrlrequest){0x41,17,16,3,63};
    vendor(&device,&req);
    memmove(rx,rx+1,63);rx_size=63;
    assert(receive(&device,&req)==0);
    irq=0;
    test_edge2();
    usbpods_control_reset();
    assert(usbpods_control_get(3,buf,sizeof(buf))==40 && buf[39]==1);
    assert(usbpods_control_get(17,buf,sizeof(buf))==76 && !buf[1] && buf[2]==10);
    assert(buf[7]==31 && buf[8]==16 && buf[69]==0x3e && buf[70]==0x80);
    u8 general[8]={57,1,10,0,1,2,3,4}, part[63]={0};
    memcpy(part,general,8);
    buf[4]=0xff;buf[5]=0x88; /* -2 dB */
    buf[12]=120;
    memcpy(part+8,buf+4,51);
    assert(usbpods_control_set(16,part,63)==0);
    part[3]=7;
    memcpy(part+10,buf+55,21);
    part[0]=56;part[1]=10;
    assert(usbpods_control_set(16,part,63)==USBPODS_INVALID);
    part[0]=57;part[1]=1;
    assert(usbpods_control_set(16,part,63)==0);
    assert(usbpods_control_set(2,general,8)==1);
    usbpods_control_tick();
    get_ack(buf);assert(buf[1]==0 && buf[2]==57);
    write_fail=1;assert(usbpods_settings_flush()<0);
    usbpods_settings_revisions(&current,&saved);assert(current!=saved);
    write_fail=0;assert(!usbpods_settings_flush());
    usbpods_settings_revisions(&current,&saved);assert(current==saved);
    usbpods_settings_init();
    assert(usbpods_control_get(17,buf,76)==76 && buf[1] && buf[12]==120 && buf[5]==0x88);
    buf[10]=3; /* unsupported filter */
    assert(usbpods_equalizer_set(1,buf+4)==USBPODS_INVALID);
    eq_vm[5]^=1;
    usbpods_settings_init();
    assert(usbpods_control_get(17,buf,76)==76 && !buf[1] && !buf[12]);
    puts("PASS: Edge 2 RFCOMM/GAIA readback, v1/v2/v3 migration, persisted codec/LDAC/LHDC modes/bitrate options/CRC/failure retry, final SBC state, "
         "wire reports/MAC/short GET, bounded IRQ queue/replay/reset, unsupported commands, "
         "HID ID/Feature/length checks and WebUSB EP0 payload");
}
"""
fixtures = app / "tools" / "fixtures"
fixtures.mkdir(exist_ok=True)
with tempfile.TemporaryDirectory(prefix="usbpods-protocol-") as directory:
    directory = Path(directory)
    paths = []
    for name in ("settings.c", "audio/codec.c", "usb/control.c", "usb/web_config.c",
                 "edge2.c", "edge2_rfcomm.c"):
        source = re.sub(r"^#include.*$", "", (app / name).read_text(), flags=re.M)
        path = directory / (Path(name).stem + ".c")
        path.write_text(preamble + header + source)
        paths.append(str(path))
    stubs = directory / "stubs.c"
    main = (app / "app_main.c").read_text()
    handler = main[main.index("void app_default_event_handler"):main.index("void app_main(")]
    stubs.write_text(preamble + header + handler + tests)
    exe = directory / "test.exe"
    subprocess.run([compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-parameter", "-Wno-sign-compare", "-I",
                    str(app.parents[1] / "include_lib/media"), *paths, str(stubs),
                    "-o", str(exe)], check=True)
    subprocess.run([str(exe), str(fixtures)], check=True)
