#ifndef USBPODS_EDGE2_RFCOMM_H
#define USBPODS_EDGE2_RFCOMM_H

#include "generic/typedef.h"

/* All calls run on btstack. The caller checks the encrypted Edge 2 ACL
 * before opening and owns the asynchronous open timeout. */
int edge2_rfcomm_open(const u8 *addr);
int edge2_rfcomm_send(const u8 *data, u16 len);
void edge2_rfcomm_close(void);

/* Implemented by the GAIA client. Explicit local close is silent. */
void edge2_rfcomm_state(u8 connected);
void edge2_rfcomm_rx(const u8 *data, u16 len);

#endif
