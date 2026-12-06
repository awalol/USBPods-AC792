#include "app_config.h"
#include "system/includes.h"
#include "usb/device/usb_stack.h"
#include "usb/device/hid.h"
#include "usb/device/uac_audio.h"
#include "usb/device/uac_stream.h"
#include "event/device_event.h"
#include "usbpods.h"

static u8 active_usb = 1;
static u16 key_release_timer;

static void key_release(void *unused)
{
    key_release_timer = 0;
    hid_key_handler_send_one_packet(active_usb, 0);
}

static void key_dispatch(void *arg)
{
    u16 key = (u32)arg;
    if (key_release_timer) {
        sys_timeout_del(key_release_timer);
    }
    hid_key_handler_send_one_packet(active_usb, key);
    key_release_timer = sys_timeout_add(NULL, key_release, 20);
}

int usbpods_usb_key_submit(u16 key)
{
    /* SDK HID TX may wait for the IN endpoint; keep that off btstack. */
    int msg[] = {(int)key_dispatch, 1, key};
    return os_taskq_post_type("app_core", Q_CALLBACK, ARRAY_SIZE(msg), msg);
}

void usbpods_usb_key(u16 key)
{
    if (usbpods_usb_key_submit(key)) {
        puts("USBPods: Consumer HID queue full\n");
    }
}

void usb_start(u8 usb_id, u32 device_class)
{
    if (usb_id >= USB_MAX_HW_NUM) {
        return;
    }
    active_usb = usb_id;
    usb_device_mode(usb_id, device_class ? device_class : USB_DEVICE_CLASS_CONFIG_2_0);
}

void usb_pause(u8 usb_id)
{
    usb_device_mode(usb_id, 0);
    usbpods_audio_usb_format(0, 0, 0, 0);
    usbpods_bt_playback(0);
}

void usbpods_usb_event(void *arg)
{
    struct device_event *event = arg;
    u8 usb_id = (u32)event->arg;
    if (usb_id != active_usb) {
        return;
    }
    switch (event->event) {
    case USB_AUDIO_PLAY_OPEN:
    case USB_AUDIO_PLAY_RESTART:
        usbpods_audio_usb_format(event->value & 0xfffff,
                                (event->value >> 28) & 0xf,
                                (event->value >> 20) & 0xff, 1);
        set_uac_speaker_rx_handler(usb_id, NULL, usbpods_audio_rx);
        u16 left = 100, right = 100;
        uac_speaker_stream_get_volume(usb_id, &left, &right);
        usbpods_audio_volume(left, right);
        usbpods_bt_playback(1);
        break;
    case USB_AUDIO_PLAY_CLOSE:
        set_uac_speaker_rx_handler(usb_id, NULL, NULL);
        usbpods_audio_usb_format(0, 0, 0, 0);
        usbpods_bt_playback(0);
        break;
    case USB_AUDIO_SET_PLAY_VOL:
        usbpods_audio_volume(event->value & 0xffff, (event->value >> 16) & 0xffff);
        break;
    default:
        break;
    }
}
