#include "app_config.h"
#include "system/includes.h"
#include "system/spinlock.h"
#include "usbpods.h"

/* Unchanged SDK CPU/boot-state transition in our local msd_upgrade.c. */
extern void usbpods_sdk_mask_usb_update(void);

static spinlock_t update_lock;
static u8 update_queued;

static void update_enter(void *unused)
{
    if (usbpods_settings_flush()) {
        spin_lock(&update_lock);
        update_queued = 0;
        spin_unlock(&update_lock);
        puts("USBPods: update cancelled: settings save failed\n");
        return;
    }
    usbpods_led_shutdown();
    usbpods_sdk_mask_usb_update();
}

int usbpods_update_request(void)
{
    /* UART and USB setup/SCSI commands all use this entry. USB can call it
     * from IRQ, so defer the blocking LEDC transaction to an RTOS task. */
    spin_lock(&update_lock);
    if (update_queued) {
        spin_unlock(&update_lock);
        return 0;
    }
    update_queued = 1;
    spin_unlock(&update_lock);

    int msg[] = {(int)update_enter, 1, 0};
    int err = os_taskq_post_type("app_core", Q_CALLBACK, ARRAY_SIZE(msg), msg);
    if (err) {
        spin_lock(&update_lock);
        update_queued = 0;
        spin_unlock(&update_lock);
        printf("USBPods: update command queue failed: %d\n", err);
    }
    return err;
}

void go_mask_usb_updata(void)
{
    usbpods_update_request();
}
