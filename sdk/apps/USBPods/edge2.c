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

enum { EQ_LIST = 1, EQ_ACTIVE, EQ_SELECT, EQ_COUNT, EQ_CURVE, EQ_SET, EQ_USER = 63 };
struct eq_report {
    u8 version, result, token_lo, token_hi, address[6], action;
    u8 count, presets[33], active, bands, curve[USBPODS_EQ_CURVE_SIZE];
};
_Static_assert(sizeof(struct eq_report) == USBPODS_EQ_REPORT_SIZE, "EDGE 2 EQ HID size");
static struct eq_report eq, published_eq;
static u8 eq_command, eq_start, eq_requested_count, eq_target[USBPODS_EQ_CURVE_SIZE];

static void publish(u8 result)
{
    if (eq_command) {
        eq.result = result;
        spin_lock(&report_lock);
        published_eq = eq;
        spin_unlock(&report_lock);
        return;
    }
    report.result = result;
    spin_lock(&report_lock);
    published = report;
    spin_unlock(&report_lock);
}

void usbpods_edge2_eq_report(u8 *data)
{
    spin_lock(&report_lock);
    memcpy(data, &published_eq, sizeof(published_eq));
    spin_unlock(&report_lock);
    data[0] = 1;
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
    eq_command = 0;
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

static int begin_request(u8 action, u8 value, u16 token, const u8 *curve)
{
    if (phase != IDLE) return USBPODS_BUSY;
    struct usbpods_bt_snapshot bt;
    usbpods_bt_get(&bt);
    if (!usbpods_edge2_available(&bt)) return USBPODS_NOT_READY;
    if (memcmp(remote, bt.addr, 6)) {
        if (connected) close_channel();
        memcpy(remote, bt.addr, 6);
    }
    if (action >= USBPODS_EQ_READ) {
        memset(&eq, 0, sizeof(eq));
        eq.version = 1;
        eq.action = action;
        eq.token_lo = token;
        eq.token_hi = token >> 8;
        for (unsigned i = 0; i < 6; i++) eq.address[i] = bt.addr[5 - i];
        eq_command = EQ_LIST;
        eq_start = 0;
        if (curve) {
            eq_requested_count = value;
            memcpy(eq_target, curve, 2 + value * 7);
        }
    } else {
        if (action == REFRESH || !report.version || memcmp(report.address, bt.addr, 6)) {
            memset(&report, 0, sizeof(report));
            memset(report.values, 0xff, sizeof(report.values));
        }
        report.version = 1;
        memcpy(report.address, bt.addr, 6);
        report.token_lo = token;
        report.token_hi = token >> 8;
        report.action = field = action;
    }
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
    return USBPODS_OK; /* Reports 14/15 carry the asynchronous result and token. */
}

int usbpods_edge2_control(u8 action, u8 value, u16 token)
{
    if (action >= FIRMWARE || (action == REFRESH ? value != 0 : value > fields[action].maximum))
        return USBPODS_INVALID;
    return begin_request(action, value, token, NULL);
}

static int eq_word(const u8 *data)
{
    return (data[0] << 8) | data[1];
}

static int valid_curve(const u8 *curve, u8 count)
{
    int preamp = (short)eq_word(curve);
    if (preamp < -1440 || preamp > 720) return 0;
    for (u8 i = 0; i < count; i++) {
        const u8 *band = curve + 2 + 7 * i;
        int frequency = eq_word(band), gain = (short)eq_word(band + 5);
        if (frequency < 20 || frequency > 20000 || !eq_word(band + 2) ||
            band[4] > 13 || gain < -720 || gain > 720) return 0;
    }
    return 1;
}

int usbpods_edge2_eq_start(u8 action, u8 value, u16 token, const u8 *curve)
{
    if (action < USBPODS_EQ_READ || action > USBPODS_EQ_WRITE ||
        (action == USBPODS_EQ_READ && value) ||
        (action == USBPODS_EQ_WRITE && (!curve || !value || value > USBPODS_EQ_MAX_BANDS ||
                                         !valid_curve(curve, value)))) return USBPODS_INVALID;
    return begin_request(action, value, token, action == USBPODS_EQ_WRITE ? curve : NULL);
}

static int has_preset(u8 id)
{
    for (u8 i = 0; i < eq.count; i++) {
        if (eq.presets[i] == id) return 1;
    }
    return 0;
}

static u8 chunk_end(void)
{
    return MIN(eq_start + 7, eq.bands) - 1;
}

static void eq_next(u8 command)
{
    eq_command = command;
    phase = command == EQ_SELECT || command == EQ_SET ? WRITE : READ;
    deadline = now + 20;
}

static void eq_curve_unavailable(void)
{
    eq.bands = 0;
    finish(eq.action == USBPODS_EQ_WRITE ? USBPODS_FAILED : USBPODS_OK);
}

static void eq_reply(const u8 *payload, u8 length)
{
    switch (eq_command) {
    case EQ_LIST:
        if (length < 2 || payload[0] != length - 1 || payload[0] > sizeof(eq.presets)) break;
        for (u8 i = 1; i < length; i++) {
            u8 id = payload[i];
            if ((id > 31 && id != EQ_USER) || has_preset(id)) {
                finish(USBPODS_UNSUPPORTED);
                return;
            }
            eq.presets[eq.count++] = id;
        }
        if ((eq.action == USBPODS_EQ_SELECT && !has_preset(requested)) ||
            (eq.action == USBPODS_EQ_WRITE && !has_preset(EQ_USER))) break;
        eq_next(EQ_ACTIVE);
        return;
    case EQ_ACTIVE:
        if (length != 1 || !has_preset(payload[0])) break;
        eq.active = payload[0];
        if (phase == WAIT_VERIFY && eq.active != requested) break;
        if (eq.action == USBPODS_EQ_SELECT && phase != WAIT_VERIFY) {
            eq_next(EQ_SELECT);
        } else if (has_preset(EQ_USER) && !eq.bands) {
            eq_next(EQ_COUNT);
        } else {
            finish(USBPODS_OK);
        }
        return;
    case EQ_COUNT:
        if (length != 1 || !payload[0] || payload[0] > USBPODS_EQ_MAX_BANDS) {
            eq_curve_unavailable();
            return;
        }
        eq.bands = payload[0];
        if (eq.action == USBPODS_EQ_WRITE && eq.bands != eq_requested_count) break;
        eq_next(EQ_CURVE);
        return;
    case EQ_CURVE: {
        u8 end = chunk_end();
        u8 bytes = (end + 1 - eq_start) * 7;
        if (length != bytes + 4 || payload[0] != eq_start || payload[1] != end ||
            (eq_start && memcmp(eq.curve, payload + 2, 2))) {
            eq_curve_unavailable();
            return;
        }
        memcpy(eq.curve, payload + 2, 2);
        memcpy(eq.curve + 2 + eq_start * 7, payload + 4, bytes);
        eq_start = end + 1;
        if (eq_start < eq.bands) {
            int verifying = phase == WAIT_VERIFY;
            eq_next(EQ_CURVE);
            if (verifying) phase = VERIFY;
            return;
        }
        eq_start = 0;
        if (!valid_curve(eq.curve, eq.bands)) {
            eq_curve_unavailable();
        } else if (eq.action != USBPODS_EQ_WRITE) {
            finish(USBPODS_OK);
        } else if (phase == WAIT_VERIFY) {
            if (memcmp(eq.curve, eq_target, 2 + 7 * eq.bands)) break;
            requested = EQ_USER;
            eq_next(EQ_SELECT);
        } else {
            eq_next(EQ_SET);
        }
        return;
    }
    }
    finish(USBPODS_FAILED);
}

static void eq_receive(u8 type, u8 command)
{
    if (type == 3 && (command == EQ_SET || command == EQ_SELECT) &&
        (command == eq_command || (phase == WAIT_VERIFY && command == eq_command + 1))) {
        finish(USBPODS_FAILED);
    } else if (command == eq_command && (phase == WAIT_READ || phase == WAIT_VERIFY)) {
        eq_reply(frame + 8, type == 2 ? frame[3] : 0);
    }
}

static u8 eq_packet(u8 *tx)
{
    tx[6] = 5 << 1;
    tx[7] = eq_command;
    if (eq_command == EQ_SELECT) {
        tx[8] = requested;
        return 1;
    }
    if (eq_command != EQ_CURVE && eq_command != EQ_SET) return 0;
    tx[8] = eq_start;
    tx[9] = chunk_end();
    if (eq_command == EQ_CURVE) return 2;
    u8 bytes = (tx[9] + 1 - eq_start) * 7;
    memcpy(tx + 10, eq_target, 2);
    memcpy(tx + 12, eq_target + 2 + 7 * eq_start, bytes);
    return 4 + bytes;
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
    if (type < 2) return;
    if (eq_command) {
        if (frame[6] >> 1 == 5) eq_receive(type, command);
        return;
    }
    if (frame[6] >> 1 != fields[field].feature) return;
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
        eq_command = 0;
        memset(&eq, 0, sizeof(eq));
        spin_lock(&report_lock);
        memset(&published_eq, 0, sizeof(published_eq));
        spin_unlock(&report_lock);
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
            if (eq_command == EQ_SET) eq_command = EQ_CURVE;
            if (eq_command == EQ_SELECT) eq_command = EQ_ACTIVE;
            phase = VERIFY;
            deadline = now + 20;
        } else if (phase == WAIT_READ && (eq_command == EQ_COUNT || eq_command == EQ_CURVE)) {
            received = 0;
            eq_curve_unavailable();
            return;
        } else if (phase == WAIT_READ && !eq_command && report.action == REFRESH) {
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
    u8 tx[61] = {0xff, 4, 0, 0, 0, 0x1d, fields[field].feature << 1, fields[field].get};
    if (eq_command) {
        tx[3] = eq_packet(tx);
    } else if (phase == WRITE) {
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
        if (eq_command == EQ_SET) {
            eq_start = chunk_end() + 1;
            if (eq_start < eq.bands) {
                deadline = now + 20;
                return;
            }
            eq_start = 0;
        }
        /* ANC SET has no ACK. Wait for the headset before querying it again. */
        phase = SETTLE;
        deadline = now + 4;
    } else {
        phase = phase == VERIFY ? WAIT_VERIFY : WAIT_READ;
        deadline = now + 16;
    }
}
