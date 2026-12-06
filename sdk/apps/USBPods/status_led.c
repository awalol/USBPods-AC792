#include "app_config.h"
#include "system/includes.h"
#include "device/device.h"
#include "asm/ledc.h"
#include "gpio.h"
#include "usbpods.h"

static OS_MUTEX led_lock;
static u8 lock_ready;
static u8 inhibited;
static u8 previous_on;
static u8 previous_valid;
static void *led_device;
/* The LEDC DMA reads a word-aligned buffer; transmit exactly one GRB pixel. */
static u8 pixel[4] __attribute__((aligned(4)));

static int write_pixel(u8 on)
{
    pixel[0] = on ? TCFG_STATUS_LED_GREEN : 0;
    pixel[1] = on ? TCFG_STATUS_LED_RED : 0;
    pixel[2] = on ? TCFG_STATUS_LED_BLUE : 0;
    /* LEDC dev_write returns 0 on success, rather than the byte count. */
    int err = dev_write(led_device, pixel, 3);
    if (err) {
        printf("USBPods WS2812 write failed: %d\n", err);
        return err;
    }
    /* The DMA-complete interrupt can precede the entire reset-low interval.
     * Keep the line idle long enough to latch before another frame or close. */
    udelay(TCFG_STATUS_LED_LATCH_US);
    previous_on = on;
    previous_valid = 1;
    return 0;
}

int usbpods_led_init(void)
{
    int err = os_mutex_create(&led_lock);
    if (err) {
        printf("USBPods WS2812 mutex creation failed: %d\n", err);
        return err;
    }
    lock_ready = 1;
    led_device = dev_open("ledc1", NULL);
    if (!led_device) {
        puts("USBPods WS2812: ledc1 open failed\n");
        return -1;
    }
    if ((err = dev_ioctl(led_device, IOCTL_LEDC_SET_LOOP_TIMES, 0)) ||
        (err = dev_ioctl(led_device, IOCTL_LEDC_SET_TX_ASYNC, 0))) {
        printf("USBPods WS2812 setup failed: %d\n", err);
        dev_close(led_device);
        led_device = NULL;
        return err;
    }
    /* Begin with a black frame, then the same idle-on indication as before. */
    if ((err = write_pixel(0)) || (err = write_pixel(1))) {
        dev_close(led_device);
        led_device = NULL;
    }
    return err;
}

void usbpods_led_set(u8 on)
{
    if (!lock_ready) {
        return;
    }
    if (os_mutex_pend(&led_lock, 0)) {
        return;
    }
    on = !!on;
    if (!inhibited && led_device && (!previous_valid || on != previous_on)) {
        write_pixel(on);
    }
    os_mutex_post(&led_lock);
}

void usbpods_led_shutdown(void)
{
    /* This runs on app_core with interrupts enabled, never in the USB ISR. */
    if (lock_ready && !os_mutex_pend(&led_lock, 0)) {
        /* Latch this before the black frame so queued BT ticks cannot relight it. */
        inhibited = 1;
        if (led_device) {
            write_pixel(0);
            dev_close(led_device);
            led_device = NULL;
        }
        os_mutex_post(&led_lock);
    }
    /* After LEDC is detached, keep DIN low through the bootloader handoff. */
    gpio_direction_output(TCFG_STATUS_LED_IO, 0);
}
