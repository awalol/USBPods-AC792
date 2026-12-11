#include "app_config.h"
#include "system/includes.h"
#include "device/uart.h"
#include "usbpods.h"

static u8 uart_rx[1024] __attribute__((aligned(32)));

void usbpods_console_status(void)
{
    struct usbpods_settings cfg;
    usbpods_settings_get(&cfg);
    printf("\nUSBPods AC7925BE: UAC%d, Source supported=0x%02x preference=%s\n",
           USB_AUDIO_VERSION == 0x20 ? 2 : 1, usbpods_codec_supported_mask(),
           usbpods_codec_name(cfg.preferred_codec));
    printf("Selected slot: %u; boot connect: %s\n", cfg.slot + 1,
           cfg.boot_connect ? "on" : "off");
#if USBPODS_LDAC_SOURCE
    printf("LDAC: requested FFT=%s quality=%s\n", USBPODS_LDAC_MODE(cfg) ? "WL83" : "software",
           cfg.ldac_quality == 0 ? "HQ" : cfg.ldac_quality == 1 ? "SQ" : "MQ");
#endif
#if USBPODS_LHDC_SOURCE
    printf("LHDC: requested FFT=%s\n", USBPODS_LHDC_MODE(cfg) ? "WL83" : "software");
#endif
    for (int i = 0; i < USBPODS_SLOT_COUNT; i++) {
        const struct usbpods_slot *slot = &cfg.slots[i];
        printf("%d: %s", i + 1, usbpods_slot_valid(slot) ? slot->name : "<empty>");
        if (usbpods_slot_valid(slot)) {
            printf(" [%02x:%02x:%02x:%02x:%02x:%02x]", slot->addr[5],
                   slot->addr[4], slot->addr[3], slot->addr[2], slot->addr[1], slot->addr[0]);
        }
        putchar('\n');
    }
    usbpods_bt_status();
    usbpods_audio_status();
    struct usbpods_bt_snapshot bt;
    usbpods_bt_get(&bt);
    usbpods_codec_log(bt.name);
    puts("h/Enter=status; p=pair; c=connect; d=disconnect; 1/2=slot;\n"
         "w=boot connect; r=forget; /=play/pause; ,=next; .=previous;\n"
         "[/]=host volume up/down; U=USB bootloader\n");
}

static void console_dispatch(void *arg)
{
    u8 key = (u32)arg;
    switch (key) {
    case '\r':
    case '\n':
    case 'h':
    case 'l':
        usbpods_console_status();
        break;
    case 'w':
        usbpods_settings_toggle_boot();
        usbpods_console_status();
        break;
    case 'U':
        /* The common entry also handles USB requests arriving in IRQ context. */
        go_mask_usb_updata();
        break;
    default:
        usbpods_bt_command(key);
        break;
    }
}

void usbpods_console_input(u8 key)
{
    int msg[] = {(int)console_dispatch, 1, key};
    int err = os_taskq_post_type("app_core", Q_CALLBACK, ARRAY_SIZE(msg), msg);
    if (err) {
        printf("USBPods command queue full: %d\n", err);
    }
}

static void console_task(void *unused)
{
    u8 packet[64];
    void *uart = dev_open("uart0", NULL);
    if (!uart) {
        puts("USBPods: uart0 open failed\n");
        return;
    }
    if (dev_ioctl(uart, IOCTL_UART_SET_CIRCULAR_BUFF_ADDR, (u32)uart_rx) ||
        dev_ioctl(uart, IOCTL_UART_SET_CIRCULAR_BUFF_LENTH, sizeof(uart_rx)) ||
        dev_ioctl(uart, IOCTL_UART_SET_RECV_BLOCK, 1) ||
        dev_ioctl(uart, IOCTL_UART_SET_RECV_TIMEOUT, 1000) ||
        dev_ioctl(uart, IOCTL_UART_START, 0)) {
        puts("USBPods: uart0 setup failed\n");
        dev_close(uart);
        return;
    }
    usbpods_console_input('h');
    while (1) {
        int len = dev_read(uart, packet, sizeof(packet));
        if (len > 0) {
            for (int i = 0; i < len; i++) {
                usbpods_console_input(packet[i]);
            }
        } else if (len == UART_CIRCULAR_BUFFER_WRITE_OVERLAY) {
            dev_ioctl(uart, IOCTL_UART_FLUSH, 0);
        } else if (len != UART_RECV_TIMEOUT) {
            os_time_dly(10);
        }
    }
}

void usbpods_console_init(void)
{
    int err = os_task_create(console_task, NULL, 10, 1024, 0, "usbpods_uart");
    if (err) {
        printf("USBPods UART task failed: %d\n", err);
    }
}
