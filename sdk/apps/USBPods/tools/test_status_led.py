"""Test the real WS2812 and update-entry code with host SDK/device stubs."""
from pathlib import Path
import shutil
import subprocess
import tempfile

app = Path(__file__).resolve().parents[1]
compiler = next((shutil.which(name) for name in ("gcc", "clang", "cc") if shutil.which(name)), None)
if not compiler:
    raise SystemExit("A host C compiler is required")

source = "\n".join((app / name).read_text() for name in ("status_led.c", "update.c"))
for header in ("app_config.h", "system/includes.h", "device/device.h", "asm/ledc.h",
               "gpio.h", "usbpods.h", "system/spinlock.h"):
    source = source.replace(f'#include "{header}"', "")

preamble = r"""
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
typedef uint8_t u8;
typedef struct { int held; } OS_MUTEX;
typedef struct { int held; } spinlock_t;
#define TCFG_STATUS_LED_IO 14
/* Distinct components verify GRB ordering even though the board default is white. */
#define TCFG_STATUS_LED_RED 7
#define TCFG_STATUS_LED_GREEN 11
#define TCFG_STATUS_LED_BLUE 13
#define TCFG_STATUS_LED_LATCH_US 500
#define IOCTL_LEDC_SET_LOOP_TIMES 1
#define IOCTL_LEDC_SET_TX_ASYNC 2
#define Q_CALLBACK 1
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
static int irq_context;
static int device_token;
static int device_open;
static int tx_pending;
static int sync_enabled;
static int frame_count;
static u8 frames[32][3];
static int latch_count;
static int gpio_low;
static int queued_callbacks;
static int pending_callback;
static int queue_fail;
static int settings_saved;
static int save_error;
static int mask_entered;
static int write_error;
static int os_mutex_create(OS_MUTEX *lock);
static int os_mutex_pend(OS_MUTEX *lock, int timeout);
static int os_mutex_post(OS_MUTEX *lock);
static void spin_lock(spinlock_t *lock);
static void spin_unlock(spinlock_t *lock);
static void *dev_open(const char *name, void *arg);
static int dev_ioctl(void *device, int command, unsigned int value);
static int dev_write(void *device, const void *data, int len);
static int dev_close(void *device);
static void udelay(unsigned int usec);
static int gpio_direction_output(int pin, int level);
static int os_taskq_post_type(const char *task, int type, int argc, int *argv);
static int usbpods_settings_flush(void);
void usbpods_sdk_mask_usb_update(void);
"""

tests = r"""
static int os_mutex_create(OS_MUTEX *lock) {
    assert(!irq_context);
    lock->held = 0;
    return 0;
}
static int os_mutex_pend(OS_MUTEX *lock, int timeout) {
    assert(!irq_context && !lock->held);
    lock->held = 1;
    return 0;
}
static int os_mutex_post(OS_MUTEX *lock) {
    assert(!irq_context && lock->held);
    lock->held = 0;
    return 0;
}
static void spin_lock(spinlock_t *lock) {
    assert(!lock->held);
    lock->held = 1;
}
static void spin_unlock(spinlock_t *lock) {
    assert(lock->held);
    lock->held = 0;
}
static void *dev_open(const char *name, void *arg) {
    assert(!irq_context && !strcmp(name, "ledc1"));
    device_open = 1;
    return &device_token;
}
static int dev_ioctl(void *device, int command, unsigned int value) {
    assert(!irq_context && device == &device_token && device_open);
    assert(value == 0);
    if (command == IOCTL_LEDC_SET_TX_ASYNC) sync_enabled = 1;
    else assert(command == IOCTL_LEDC_SET_LOOP_TIMES);
    return 0;
}
static int dev_write(void *device, const void *data, int len) {
    assert(!irq_context && sync_enabled && device_open && !tx_pending);
    assert(device == &device_token && len == 3);
    assert(((uintptr_t)data & 3) == 0);
    if (write_error) return write_error;
    memcpy(frames[frame_count++], data, 3);
    tx_pending = 1; /* DMA ended but the reset-low latch interval remains. */
    return 0; /* The real SDK also returns zero, not the byte count. */
}
static void udelay(unsigned int usec) {
    assert(!irq_context && tx_pending && usec >= 500);
    tx_pending = 0;
    latch_count++;
}
static int dev_close(void *device) {
    assert(!irq_context && device_open && !tx_pending);
    device_open = 0;
    return 0;
}
static int gpio_direction_output(int pin, int level) {
    assert(!irq_context && !device_open && pin == 14 && level == 0);
    gpio_low = 1;
    return 0;
}
static int os_taskq_post_type(const char *task, int type, int argc, int *argv) {
    assert(!strcmp(task, "app_core") && type == Q_CALLBACK);
    assert(argc == 3 && argv[0] == (int)(uintptr_t)update_enter);
    assert(argv[1] == 1 && argv[2] == 0);
    if (queue_fail) return -1;
    pending_callback = 1;
    queued_callbacks++;
    return 0;
}
static int usbpods_settings_flush(void) {
    assert(!irq_context);
    if (save_error) return -1;
    settings_saved++;
    return 0;
}
void usbpods_sdk_mask_usb_update(void) {
    assert(!irq_context && settings_saved && inhibited && gpio_low && !device_open);
    assert(!memcmp(frames[frame_count - 1], "\0\0\0", 3));
    mask_entered++;
}
int main(void) {
    assert(usbpods_led_init() == 0);
    assert(frame_count == 2 && latch_count == 2 && sync_enabled);
    assert(!memcmp(frames[0], "\0\0\0", 3));
    assert(frames[1][0] == 11 && frames[1][1] == 7 && frames[1][2] == 13);
    usbpods_led_set(1);
    assert(frame_count == 2); /* Repeated BT ticks do not resend unchanged color. */
    usbpods_led_set(0);
    usbpods_led_set(0);
    assert(frame_count == 3);
    usbpods_led_set(1);
    assert(frame_count == 4);

    irq_context = 1;
    queue_fail = 1;
    go_mask_usb_updata();
    assert(!update_queued && !pending_callback && frame_count == 4);
    queue_fail = 0;
    go_mask_usb_updata();
    go_mask_usb_updata();
    assert(queued_callbacks == 1 && pending_callback && frame_count == 4);
    assert(!mask_entered && !settings_saved); /* No blocking LED work in USB IRQ. */
    irq_context = 0;
    pending_callback = 0;
    save_error = 1;
    update_enter(NULL);
    assert(!mask_entered && !inhibited && !update_queued && frame_count == 4);
    save_error = 0;
    go_mask_usb_updata();
    assert(queued_callbacks == 2);
    update_enter(NULL);
    assert(frame_count == 5 && latch_count == 5);
    assert(mask_entered == 1 && settings_saved == 1 && gpio_low);
    usbpods_led_set(1);
    usbpods_led_set(0);
    go_mask_usb_updata();
    assert(frame_count == 5 && queued_callbacks == 2); /* Cannot relight during update. */
    puts("PASS: GRB frame, synchronous LEDC, latch-before-close, unchanged-state "
         "deduplication, IRQ deferral, queue retry, update black frame and relight inhibition");
    return 0;
}
"""

with tempfile.TemporaryDirectory(prefix="usbpods-led-test-") as directory:
    directory = Path(directory)
    test_c = directory / "test.c"
    test_c.write_text(preamble + source + tests)
    executable = directory / "test.exe"
    subprocess.run([compiler, "-std=c11", "-O2", "-Wall", "-Wextra",
                    "-Werror", "-Wno-unused-parameter", "-Wno-pointer-to-int-cast",
                    str(test_c), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
