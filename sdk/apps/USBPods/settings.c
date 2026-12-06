#include "app_config.h"
#include "system/includes.h"
#include "system/spinlock.h"
#include "syscfg/syscfg_id.h"
#include "usbpods.h"

#define SETTINGS_MAGIC 0x55504253u
#define SETTINGS_VERSION 1

static struct usbpods_settings settings;
static spinlock_t settings_lock;
static u32 revision;
static u32 saved_revision;

static u32 settings_crc(const void *data, unsigned int size)
{
    const u8 *p = data;
    u32 crc = ~0u;
    while (size--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++) {
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
        }
    }
    return ~crc;
}

static void settings_defaults(void)
{
    memset(&settings, 0, sizeof(settings));
    settings.magic = SETTINGS_MAGIC;
    settings.version = SETTINGS_VERSION;
    settings.boot_connect = 1;
}

int usbpods_slot_valid(const struct usbpods_slot *slot)
{
    u8 any = 0;
    u8 all = 0xff;
    for (unsigned int i = 0; i < sizeof(slot->addr); i++) {
        any |= slot->addr[i];
        all &= slot->addr[i];
    }
    return any && all != 0xff;
}

void usbpods_settings_init(void)
{
    int len = syscfg_read(USBPODS_SETTINGS_ID, &settings, sizeof(settings));
    if (len != sizeof(settings) || settings.magic != SETTINGS_MAGIC ||
        settings.version != SETTINGS_VERSION ||
        settings.slot >= USBPODS_SLOT_COUNT || settings.boot_connect > 1 ||
        settings.crc != settings_crc(&settings, offsetof(struct usbpods_settings, crc))) {
        settings_defaults();
        revision++;
    }
    for (int i = 0; i < USBPODS_SLOT_COUNT; i++) {
        settings.slots[i].name[USBPODS_NAME_LEN - 1] = 0;
    }
}

void usbpods_settings_get(struct usbpods_settings *out)
{
    spin_lock(&settings_lock);
    *out = settings;
    spin_unlock(&settings_lock);
}

void usbpods_settings_select(u8 slot)
{
    if (slot >= USBPODS_SLOT_COUNT) {
        return;
    }
    spin_lock(&settings_lock);
    if (settings.slot != slot) {
        settings.slot = slot;
        revision++;
    }
    spin_unlock(&settings_lock);
}

void usbpods_settings_remember(u8 slot, const u8 *addr, const char *name)
{
    if (slot >= USBPODS_SLOT_COUNT) {
        return;
    }
    spin_lock(&settings_lock);
    /* A peer belongs to one slot, matching upstream Lite's ownership. */
    for (int i = 0; i < USBPODS_SLOT_COUNT; i++) {
        if (i != slot && !memcmp(settings.slots[i].addr, addr, 6)) {
            memset(&settings.slots[i], 0, sizeof(settings.slots[i]));
        }
    }
    memcpy(settings.slots[slot].addr, addr, 6);
    snprintf(settings.slots[slot].name, USBPODS_NAME_LEN, "%s", name ? name : "");
    revision++;
    spin_unlock(&settings_lock);
}

void usbpods_settings_toggle_boot(void)
{
    spin_lock(&settings_lock);
    settings.boot_connect ^= 1;
    revision++;
    spin_unlock(&settings_lock);
}

void usbpods_settings_clear(void)
{
    spin_lock(&settings_lock);
    settings_defaults();
    revision++;
    spin_unlock(&settings_lock);
}

void usbpods_settings_tick(void *unused)
{
    struct usbpods_settings snapshot;
    u32 commit_revision;
    spin_lock(&settings_lock);
    commit_revision = revision;
    snapshot = settings;
    spin_unlock(&settings_lock);
    if (commit_revision == saved_revision) {
        return;
    }
    snapshot.crc = settings_crc(&snapshot, offsetof(struct usbpods_settings, crc));
    /* syscfg owns VM allocation and power-fail handling. Never write in IRQ/BT. */
    int len = syscfg_write(USBPODS_SETTINGS_ID, &snapshot, sizeof(snapshot));
    if (len == sizeof(snapshot)) {
        saved_revision = commit_revision;
    } else {
        printf("USBPods settings save failed: %d\n", len);
    }
}
