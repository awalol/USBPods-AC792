#include "app_config.h"
#include "system/includes.h"
#include "usb/device/usb_stack.h"
#include "usb/device/hid.h"
#include "usbpods.h"

/* Keep the native 16-bit Consumer bitmap, adding ID 1 on every host. */
static const u8 report_descriptor[] = {
    0x05, 0x0c, 0x09, 0x01, 0xa1, 0x01, 0x85, 0x01,
    0x15, 0x00, 0x25, 0x01,
    0x09, 0xe9, 0x09, 0xea, 0x09, 0xe2, 0x09, 0xcd,
    0x09, 0xb5, 0x09, 0xb6, 0x09, 0xb3, 0x09, 0xb7,
    0x09, 0xf5, 0x09, 0xf6, 0x09, 0xcc, 0x09, 0xe0,
    0x0a, 0x50, 0x01, 0x0a, 0x51, 0x01, 0x09, 0xb0, 0x09, 0xb1,
    0x75, 0x01, 0x95, 0x10, 0x81, 0x42, 0xc0,
    /* Vendor collection, identical upstream report IDs and payload lengths. */
    0x06, 0x00, 0xff, 0x09, 0x01, 0xa1, 0x01,
    0x15, 0x00, 0x26, 0xff, 0x00, 0x75, 0x08,
    0x85, 2, 0x09, 2, 0x95, 8, 0xb1, 0x02,
    0x85, 3, 0x09, 3, 0x95, 40, 0xb1, 0x02,
    0x85, 4, 0x09, 4, 0x95, 16, 0xb1, 0x02,
    0x85, 5, 0x09, 5, 0x95, 80, 0xb1, 0x02,
    0x85, 6, 0x09, 6, 0x95, 126, 0xb1, 0x02,
    0x85, 7, 0x09, 7, 0x95, 16, 0xb1, 0x02,
    0x85, 8, 0x09, 8, 0x95, 241, 0xb1, 0x02,
    0x85, 9, 0x09, 9, 0x95, 121, 0xb1, 0x02,
    0x85, 10, 0x09, 10, 0x95, 24, 0xb1, 0x02,
    0x85, 11, 0x09, 11, 0x95, 189, 0xb1, 0x02,
    0x85, 12, 0x09, 12, 0x95, 16, 0xb1, 0x02,
    0x85, 13, 0x09, 13, 0x95, 64, 0xb1, 0x02,
    0x85, 14, 0x09, 14, 0x95, USBPODS_EDGE2_SIZE, 0xb1, 0x02,
    0x85, 15, 0x09, 15, 0x95, USBPODS_EQ_REPORT_SIZE, 0xb1, 0x02,
    0x85, 16, 0x09, 16, 0x95, USBPODS_EQ_CHUNK_SIZE, 0xb1, 0x02,
    0x85, 17, 0x09, 17, 0x95, USBPODS_GENERAL_REPORT_SIZE, 0xb1, 0x02, 0xc0
};

const u8 *usbpods_hid_report_descriptor(u32 *len)
{
    *len = sizeof(report_descriptor);
    return report_descriptor;
}

/* SET command data fits in one EP0 packet. Never treat a malformed length
 * or an Output report as a Feature command. Windows includes the report ID
 * in HID SET_REPORT; WebUSB sends the payload only. */
static u32 receive_command(struct usb_device_t *device, struct usb_ctrlrequest *req)
{
    u8 data[1 + USBPODS_EQ_CHUNK_SIZE];
    u8 report = req->wValue;
    u8 expected = report == 16 ? USBPODS_EQ_CHUNK_SIZE : 8;
    u16 size = req->wLength;
    if (size > sizeof(data)) {
        usb_set_setup_phase(device, USB_EP0_SET_STALL);
        usb_ep0_Set_Stall(usb_device2id(device));
        return USB_EP0_SET_STALL;
    }
    usb_dev id = usb_device2id(device);
    u32 received = usb_read_count0(id);
    usb_read_ep0(id, data, MIN(received, size));
    u8 hid = (req->bRequestType & USB_TYPE_MASK) == USB_TYPE_CLASS;
    if (received != size || size != expected + hid || (hid && data[0] != report)) {
        usb_set_setup_phase(device, USB_EP0_SET_STALL);
        usb_ep0_Set_Stall(id);
        return USB_EP0_SET_STALL;
    }
    int result = usbpods_control_set(report, data + hid, expected);
    if (result != USBPODS_PENDING && result != USBPODS_OK) {
        usb_set_setup_phase(device, USB_EP0_SET_STALL);
        usb_ep0_Set_Stall(id);
        return USB_EP0_SET_STALL;
    }
    return USB_EP0_STAGE_SETUP;
}

int usbpods_hid_setup(struct usb_device_t *device, struct usb_ctrlrequest *req)
{
    if ((req->bRequestType & USB_TYPE_MASK) != USB_TYPE_CLASS ||
        (req->bRequest != USB_REQ_GET_REPORT && req->bRequest != USB_REQ_SET_REPORT)) {
        return 0;
    }
    if ((req->wValue >> 8) != 3) {
        usb_set_setup_phase(device, USB_EP0_SET_STALL);
        return 1;
    }
    u8 id = req->wValue;
    if (req->bRequest == USB_REQ_GET_REPORT && req->bRequestType == 0xa1) {
        u8 *data = usb_get_setup_buffer(device);
        data[0] = id;
        u16 len = usbpods_control_get(id, data + 1, 241);
        if (!len || !req->wLength) usb_set_setup_phase(device, USB_EP0_SET_STALL);
        else usb_set_data_payload(device, req, data, len + 1);
    } else if (req->bRequest == USB_REQ_SET_REPORT && req->bRequestType == 0x21 &&
               ((id == 2 && req->wLength == 9) ||
                (id == 16 && req->wLength == 1 + USBPODS_EQ_CHUNK_SIZE))) {
        usb_set_setup_recv(device, receive_command);
    } else {
        usb_set_setup_phase(device, USB_EP0_SET_STALL);
    }
    return 1;
}

static u32 vendor_setup(struct usb_device_t *device, struct usb_ctrlrequest *req)
{
    u8 *data = usb_get_setup_buffer(device);
    if (req->bRequestType == 0xc1 && req->bRequest == 0x10 && req->wValue <= 255) {
        u16 len = usbpods_control_get(req->wValue, data, 241);
        if (len && req->wLength) usb_set_data_payload(device, req, data, len);
        else usb_set_setup_phase(device, USB_EP0_SET_STALL);
    } else if (req->bRequestType == 0x41 && req->bRequest == 0x11 &&
               ((req->wValue == 2 && req->wLength == 8) ||
                (req->wValue == 16 && req->wLength == USBPODS_EQ_CHUNK_SIZE))) {
        usb_set_setup_recv(device, receive_command);
    } else if (req->bRequestType == 0x81 && req->bRequest == USB_REQ_GET_INTERFACE &&
               req->wValue == 0 && req->wLength == 1) {
        data[0] = 0;
        usb_set_data_payload(device, req, data, 1);
    } else if (req->bRequestType == 0x01 && req->bRequest == USB_REQ_SET_INTERFACE &&
               req->wValue == 0 && req->wLength == 0) {
        usb_set_setup_phase(device, USB_EP0_STAGE_SETUP);
    } else {
        usb_set_setup_phase(device, USB_EP0_SET_STALL);
    }
    return 0;
}

u32 usbpods_webusb_desc_config(usb_dev id, u8 *out, u32 *itf)
{
    /* No endpoint consumed, so UAC and Consumer HID stay available. */
    const u8 descriptor[] = {9, USB_DT_INTERFACE, *itf, 0, 0, 0xff, 0, 0, 0};
    memcpy(out, descriptor, sizeof(descriptor));
    usb_set_interface_hander(id, *itf, vendor_setup);
    (*itf)++;
    return sizeof(descriptor);
}
