#ifndef USBPODS_H
#define USBPODS_H

#include "generic/typedef.h"
#include "event/event.h"

#define USBPODS_NAME_LEN 32
#define USBPODS_SLOT_COUNT 2

struct usbpods_slot {
    u8 addr[6]; /* Native Jieli address order; do not reverse when dialing. */
    char name[USBPODS_NAME_LEN];
};

struct usbpods_settings {
    u32 magic;
    u16 version;
    u8 slot;
    u8 boot_connect;
    struct usbpods_slot slots[USBPODS_SLOT_COUNT];
    u32 crc;
};

void usbpods_settings_init(void);
void usbpods_settings_get(struct usbpods_settings *out);
void usbpods_settings_select(u8 slot);
void usbpods_settings_remember(u8 slot, const u8 *addr, const char *name);
void usbpods_settings_toggle_boot(void);
void usbpods_settings_clear(void);
void usbpods_settings_tick(void *unused);
int usbpods_slot_valid(const struct usbpods_slot *slot);

void usbpods_console_init(void);
void usbpods_console_input(u8 key);
void usbpods_console_status(void);

int usbpods_bt_init(void);
void usbpods_bt_event(struct sys_event *event);
void usbpods_bt_command(u8 command);
void usbpods_bt_playback(u8 enabled);
void usbpods_bt_status(void);

void usbpods_audio_init(void);
void usbpods_audio_usb_format(u32 rate, u8 channels, u8 bits, u8 enabled);
void usbpods_audio_rx(void *priv, void *data, int len);
void usbpods_audio_volume(u16 left, u16 right);
void usbpods_audio_pump(void *unused);
void usbpods_audio_status(void);
int usbpods_audio_streaming(void);

void usb_start(u8 usb_id, u32 device_class);
void usb_pause(u8 usb_id);
void usbpods_usb_event(void *event);
void usbpods_usb_key(u16 key);
void go_mask_usb_updata(void);

int usbpods_led_init(void);
void usbpods_led_set(u8 on);
void usbpods_led_shutdown(void);

#endif
