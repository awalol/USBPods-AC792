#include <string.h>
#include "usbpods.h"
#include "edge2_rfcomm.h"

/* WL83 btstack.a uses these internal exports in its own HFP AG and SPP
 * clients. btstack_v21_main initializes RFCOMM independently of SPP SDP. */
typedef void (*rfcomm_handler_t)(u8 type, u16 channel, u8 *packet, u16 size);
extern void rfcomm_create_channel_internal(void *context, rfcomm_handler_t handler,
                                           u8 (*addr)[6], u8 server_channel);
extern int rfcomm_send_internal(u16 cid, const u8 *data, u16 len);
extern void rfcomm_disconnect_internal(u16 cid);

enum {
    EDGE2_SERVER_CHANNEL = 1,
    WL83_EVENT_PACKET = 4,
    WL83_RFCOMM_DATA = 7,
    WL83_RFCOMM_OPENED = 0x80,
    WL83_RFCOMM_CLOSED = 0x81,
    WL83_NO_CREDITS = 114,
    WL83_NO_CHANNEL = 115,
};

static u8 remote[6];
static u8 opening;
static u16 l2cap_cid;
static u16 rfcomm_cid;
static u16 mtu;

static u16 read_le16(const u8 *p)
{
    return p[0] | ((u16)p[1] << 8);
}

static int same_remote(const u8 *event_addr)
{
    /* WL83 btstack.a implements bt_flip_addr as a six-byte copy for both
     * RFCOMM events. Only the USB reports use reversed address order. */
    return memcmp(remote, event_addr, sizeof(remote)) == 0;
}

static void channel_lost(void)
{
    opening = 0;
    rfcomm_cid = 0;
    edge2_rfcomm_state(0);
}

static void packet_handler(u8 type, u16 channel, u8 *packet, u16 size)
{
    if (!packet || !size) return;
    /* WL83 passes multiplexer->core.l2cap_cid to the per-channel handler.
     * The separate RFCOMM CID in the open event is used to send/close. */
    if (type == WL83_RFCOMM_DATA) {
        if (rfcomm_cid && channel == l2cap_cid) edge2_rfcomm_rx(packet, size);
        return;
    }
    if (type != WL83_EVENT_PACKET) return;

    if (packet[0] == WL83_RFCOMM_OPENED && size >= 16) {
        u16 cid = read_le16(packet + 12);
        if (!opening || !same_remote(packet + 3) || packet[11] != EDGE2_SERVER_CHANNEL) {
            /* The SDK only exposes a CID after the asynchronous open. */
            if (!packet[2] && cid && cid != rfcomm_cid) rfcomm_disconnect_internal(cid);
            return;
        }
        if (packet[2] || !cid) {
            channel_lost();
            return;
        }
        opening = 0;
        l2cap_cid = channel;
        rfcomm_cid = cid;
        mtu = read_le16(packet + 14);
        edge2_rfcomm_state(1);
    } else if (packet[0] == WL83_RFCOMM_CLOSED && size >= 10 &&
               same_remote(packet + 4) &&
               rfcomm_cid && channel == l2cap_cid && read_le16(packet + 2) == rfcomm_cid) {
        channel_lost();
    }
}

int edge2_rfcomm_open(const u8 *addr)
{
    if (!addr) return USBPODS_INVALID;
    if (opening || rfcomm_cid) return USBPODS_BUSY;
    memcpy(remote, addr, sizeof(remote));
    opening = 1;
    rfcomm_create_channel_internal(NULL, packet_handler, &remote, EDGE2_SERVER_CHANNEL);
    return USBPODS_OK;
}

int edge2_rfcomm_send(const u8 *data, u16 len)
{
    if (!rfcomm_cid) return USBPODS_NOT_READY;
    /* Avoid partial transmission when the SDK runs out of credits. */
    if (!data || !len || len > mtu) return USBPODS_INVALID;
    int result = rfcomm_send_internal(rfcomm_cid, data, len);
    if (!result) return USBPODS_OK;
    if (result == WL83_NO_CREDITS) return USBPODS_BUSY;
    if (result == WL83_NO_CHANNEL) {
        channel_lost();
        return USBPODS_NOT_READY;
    }
    return USBPODS_FAILED;
}

void edge2_rfcomm_close(void)
{
    u16 cid = rfcomm_cid;
    opening = 0;
    rfcomm_cid = 0;
    if (cid) rfcomm_disconnect_internal(cid);
}
