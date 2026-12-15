#include "app_config.h"
#include "system/includes.h"
#include "app_core.h"
#include "event/key_event.h"
#include "event/device_event.h"
#include "usbpods.h"

const struct irq_info irq_info_table[] = {
#if CPU_CORE_NUM == 1
    {IRQ_SOFT5_IDX, 6, 0},
    {IRQ_SOFT4_IDX, 6, 1},
    {-2, -2, -2},
#endif
    {-1, -1, -1},
};

#if defined(CONFIG_NO_SDRAM_ENABLE) && (USBPODS_LHDC_SOURCE || USBPODS_LDAC_SOURCE)
#if USBPODS_LDAC_SOURCE
#define CODEC_STACK_WORDS 4096
#else
#define CODEC_STACK_WORDS 2048
#endif
static u8 codec_stack[sizeof(struct thread_parm) + CODEC_STACK_WORDS * sizeof(u32)] ALIGNE(8);
#endif

const struct task_info task_info_table[] = {
    {"app_core", 15, 2048, 1024},
    {"sys_event", 29, 512, 0},
    {"systimer", 14, 256, 0},
    {"sys_timer", 9, 512, 128},
    {"btencry", 14, 512, 128},
    {"btctrler", 19, 768, 384},
    {"btstack", 18, 2048, 512},
#ifdef CONFIG_NO_SDRAM_ENABLE
#if USBPODS_LHDC_SOURCE || USBPODS_LDAC_SOURCE
    {"usbpods_codec", 17, CODEC_STACK_WORDS, 0, codec_stack},
#endif
#else
#if USBPODS_LHDC_SOURCE
    {"usbpods_lhdc", 17, 2048, 0},
#endif
#if USBPODS_LDAC_SOURCE
    {"usbpods_ldac", 17, 4096, 0},
#endif
#endif
    {0, 0, 0, 0, 0},
};

void app_default_event_handler(struct sys_event *event)
{
    switch (event->type) {
    case SYS_BT_EVENT:
        usbpods_bt_event(event);
        break;
    case SYS_DEVICE_EVENT:
        if (event->from == DEVICE_EVENT_FROM_UAC) {
            usbpods_usb_event(event->payload);
        }
        break;
    case SYS_KEY_EVENT: {
        struct key_event *key = (struct key_event *)event->payload;
        if (key->value == KEY_POWER) {
            struct usbpods_settings cfg;
            usbpods_settings_get(&cfg);
            if (key->action == KEY_EVENT_CLICK) {
                switch (USBPODS_SHORT_BUTTON(cfg)) {
                case USBPODS_SHORT_VOLUME_UP: usbpods_console_input('['); break;
                case USBPODS_SHORT_PLAY_PAUSE: usbpods_console_input('/'); break;
                case USBPODS_SHORT_TOGGLE_CONNECTION: usbpods_console_input('t'); break;
                }
            } else if (key->action == KEY_EVENT_DOUBLE_CLICK) {
                usbpods_console_input(cfg.slot ? '1' : '2');
            } else if (key->action == KEY_EVENT_LONG) {
                u8 action = USBPODS_LONG_BUTTON(cfg);
                if (action == USBPODS_LONG_UPGRADE) {
                    usbpods_console_input('U');
                } else if (action != USBPODS_LONG_NONE) {
                    struct usbpods_bt_snapshot bt;
                    usbpods_bt_get(&bt);
                    if (!bt.media_open) usbpods_console_input('p');
                    else if (action == USBPODS_LONG_VOLUME_DOWN_OR_PAIR) usbpods_console_input(']');
                }
            }
        }
        break;
    }
    default:
        break;
    }
}

void app_main(void)
{
    printf("\nUSBPods AC7925BE / %s %s\n", __DATE__, __TIME__);
    usbpods_led_init();
    usbpods_settings_init();
    usbpods_audio_init();
    usbpods_console_init();
    usbpods_bt_init();
    usbpods_core_temperature_init();
    /* HUSB is the PC-facing connector on the DS5Dongle hardware. */
    usb_start(1, 0);
    if (!sys_timer_add(NULL, usbpods_settings_tick, 200)) {
        puts("USBPods: failed to create settings timer\n");
    }
}
