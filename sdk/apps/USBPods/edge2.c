#include "app_config.h"
#include "system/includes.h"
#include "system/spinlock.h"
#include "usbpods.h"
#include "edge2_rfcomm.h"

/* GAIA v3 over classic RFCOMM. All state belongs to btstack except the
 * published copy read by EP0. Action numbers are also offsets in values. */
enum {
    REFRESH, ANC, VOICE, VOLUME, WEAR, DUAL, LDAC, LHDC, FIRMWARE
};
static const struct {
    u8 feature, get, set, maximum;
} fields[] = {
    [REFRESH]  = {13, 1, 0, 100}, /* whole-headset battery */
    [ANC]      = {32, 3, 4, 4},
    [VOICE]    = {14, 1, 2, 1},
    [VOLUME]   = {14, 1, 2, 100},
    [WEAR]     = {17, 1, 2, 1},
    [DUAL]     = {20, 1, 2, 1},
    [LDAC]     = {16, 2, 4, 1},
    [LHDC]     = {16, 5, 6, 1},
    [FIRMWARE] = {0, 5, 0, 0},
};

struct edge2_report {
    u8 version, result, token_lo, token_hi, address[6];
    u8 values[8], tone, firmware[16], action;
};
_Static_assert(sizeof(struct edge2_report) == USBPODS_EDGE2_SIZE, "Edge 2 HID size");
static spinlock_t report_lock;
static struct edge2_report published, report;
static u8 remote[6], connected, field, target[3], requested;
static u8 frame[8 + 255];
static u16 received;
static u32 epoch, now, deadline;
static enum { IDLE, OPENING, READ, WAIT_READ, WRITE, SETTLE, VERIFY, WAIT_VERIFY } phase;

static void publish(u8 result)
{
    report.result = result;
    spin_lock(&report_lock);
    published = report;
    spin_unlock(&report_lock);
}

void usbpods_edge2_report(u8 *data)
{
    spin_lock(&report_lock);
    memcpy(data, &published, sizeof(published));
    for (unsigned i = 0; i < 6; i++) data[4 + i] = published.address[5 - i];
    spin_unlock(&report_lock);
    data[0] = 1;
}

int usbpods_edge2_available(const struct usbpods_bt_snapshot *bt)
{
    if (!bt->linked || !bt->encrypted || !bt->media_open || bt->disconnecting) return 0;
    /* Match the full model, allowing case and spacing variants. */
    const char *model = "MOONDROPEDGE2";
    for (unsigned i = 0; i < sizeof(bt->name) && bt->name[i]; i++) {
        char c = bt->name[i];
        if (c == ' ') continue;
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
        if (c != *model++) return 0;
    }
    return !*model;
}

static void finish(u8 result)
{
    phase = IDLE;
    deadline = now + 200; /* release the phone's control channel after 10 s idle */
    publish(result);
}

static void close_channel(void)
{
    connected = 0;
    received = 0;
    edge2_rfcomm_close();
}

void edge2_rfcomm_state(u8 open)
{
    connected = open;
    received = 0;
    if (!open) {
        if (phase != IDLE) finish(USBPODS_NOT_READY);
    } else if (phase == OPENING) {
        phase = READ;
        deadline = now + 20;
    }
}

int usbpods_edge2_control(u8 action, u8 value, u16 token)
{
    if (action >= FIRMWARE || (action == REFRESH ? value != 0 : value > fields[action].maximum))
        return USBPODS_INVALID;
    if (phase != IDLE) return USBPODS_BUSY;
    struct usbpods_bt_snapshot bt;
    usbpods_bt_get(&bt);
    if (!usbpods_edge2_available(&bt)) return USBPODS_NOT_READY;
    if (memcmp(remote, bt.addr, 6)) {
        if (connected) close_channel();
        memcpy(remote, bt.addr, 6);
    }
    if (action == REFRESH || !report.version || memcmp(report.address, bt.addr, 6)) {
        memset(&report, 0, sizeof(report));
        memset(report.values, 0xff, sizeof(report.values));
    }
    report.version = 1;
    memcpy(report.address, bt.addr, 6);
    report.token_lo = token;
    report.token_hi = token >> 8;
    report.action = field = action;
    requested = value;
    received = 0;
    publish(USBPODS_PENDING);
    if (connected) {
        phase = READ;
        deadline = now + 20;
    } else {
        phase = OPENING;
        deadline = now + 100;
        int result = edge2_rfcomm_open(remote);
        if (result != USBPODS_OK) finish(result);
    }
    return USBPODS_OK; /* Report 14 carries the asynchronous result and token. */
}

static int voice_field(void)
{
    return field == VOICE || field == VOLUME;
}

static int decode(const u8 *payload, u8 length)
{
    if (field == FIRMWARE) {
        if (!length || length > sizeof(report.firmware)) return 0;
        memcpy(report.firmware, payload, length);
    } else if (field == REFRESH) {
        if (length != 2 || payload[0] || payload[1] > 100) return 0;
        report.values[REFRESH] = payload[1];
    } else if (voice_field()) {
        if (length != 3 || payload[0] > 1 || payload[1] > 100) return 0;
        report.values[VOICE] = payload[0];
        report.values[VOLUME] = payload[1];
        report.tone = payload[2];
    } else {
        if (length != 1 || payload[0] > fields[field].maximum) return 0;
        report.values[field] = payload[0];
    }
    return 1;
}

static void read_complete(int valid)
{
    if (report.action == REFRESH) {
        /* A firmware revision may omit individual features. Keep them unknown. */
        if (field == FIRMWARE) {
            for (unsigned i = 0; i < sizeof(report.values); i++) {
                if (report.values[i] != 0xff) {
                    finish(USBPODS_OK);
                    return;
                }
            }
            finish(USBPODS_FAILED);
            return;
        }
        field = field == VOICE ? WEAR : field + 1;
        phase = READ;
    } else if (!valid) {
        finish(USBPODS_FAILED);
        return;
    } else if (phase == WAIT_VERIFY) {
        int match = voice_field() ?
            report.values[VOICE] == target[0] && report.values[VOLUME] == target[1] &&
            report.tone == target[2] : report.values[field] == target[0];
        finish(match ? USBPODS_OK : USBPODS_FAILED);
        return;
    } else {
        target[0] = requested;
        if (voice_field()) {
            target[0] = field == VOLUME ? report.values[VOICE] : requested;
            target[1] = field == VOLUME ? requested : report.values[VOLUME];
            target[2] = report.tone;
        }
        phase = WRITE;
    }
    deadline = now + 20;
}

static void handle_frame(void)
{
    u8 type = ((frame[6] & 1) << 1) | (frame[7] >> 7);
    u8 command = frame[7] & 0x7f;
    if (frame[6] >> 1 != fields[field].feature || type < 2) return;
    if (type == 3 && command == fields[field].set &&
        (phase == SETTLE || phase == VERIFY || phase == WAIT_VERIFY)) {
        finish(USBPODS_FAILED);
    } else if (command == fields[field].get && (phase == WAIT_READ || phase == WAIT_VERIFY)) {
        read_complete(type == 2 && decode(frame + 8, frame[3]));
    }
}

void edge2_rfcomm_rx(const u8 *data, u16 len)
{
    /* Stream framing survives split headers/payloads and coalesced replies. */
    while (len-- && connected && phase != IDLE) {
        u8 byte = *data++;
        if ((!received && byte != 0xff) || (received == 1 && byte != 4) ||
            (received == 2 && byte) || (received == 4 && byte) ||
            (received == 5 && byte != 0x1d)) {
            received = byte == 0xff ? 1 : 0;
            continue;
        }
        frame[received++] = byte;
        if (received >= 8 && received == 8 + frame[3]) {
            received = 0;
            handle_frame();
        }
    }
}

void usbpods_edge2_tick(u32 usb_epoch)
{
    now++;
    if (epoch != usb_epoch) {
        epoch = usb_epoch;
        if (connected || phase != IDLE) close_channel();
        phase = IDLE;
        memset(&report, 0, sizeof(report));
        publish(USBPODS_NOT_READY);
    }
    if (!connected && phase == IDLE) return;
    struct usbpods_bt_snapshot bt;
    usbpods_bt_get(&bt);
    if (!usbpods_edge2_available(&bt) || memcmp(bt.addr, remote, 6)) {
        close_channel();
        memset(&report, 0, sizeof(report));
        finish(USBPODS_NOT_READY);
        return;
    }
    if ((int)(now - deadline) >= 0) {
        if (phase == SETTLE) {
            phase = VERIFY;
            deadline = now + 20;
        } else if (phase == WAIT_READ && report.action == REFRESH) {
            received = 0;
            read_complete(0);
            return;
        } else {
            close_channel();
            if (phase != IDLE) finish(USBPODS_FAILED);
            return;
        }
    }
    if (phase != READ && phase != WRITE && phase != VERIFY) return;
    u8 tx[11] = {0xff, 4, 0, 0, 0, 0x1d, fields[field].feature << 1, fields[field].get};
    if (phase == WRITE) {
        tx[7] = fields[field].set;
        tx[3] = voice_field() ? 3 : 1;
        memcpy(tx + 8, target, tx[3]);
    } else if (field == REFRESH) {
        tx[3] = 1; /* battery type 0 */
    }
    int result = edge2_rfcomm_send(tx, 8 + tx[3]);
    if (result == USBPODS_BUSY) return;
    if (result != USBPODS_OK) {
        finish(result);
    } else if (phase == WRITE) {
        /* ANC SET has no ACK. Wait for the headset before querying it again. */
        phase = SETTLE;
        deadline = now + 4;
    } else {
        phase = phase == VERIFY ? WAIT_VERIFY : WAIT_READ;
        deadline = now + 16;
    }
}
