/* sound.h -- the sound of a call, over the stick's interface 1 (isochronous).  16 bit 8 kHz mono both ways. */
#ifndef SOUND_H
#define SOUND_H
#include <stdint.h>
#include <sys/usbdi.h>

/* The link with this HCI handle is up.  heard() is called on the USB library's thread when there is something to take.  0, or -1. */
int  sound_start(struct usbd_connection *conn, const usbd_device_instance_t *inst, int handle, void (*heard)(void));
void sound_stop(void);                                                  /* also when not started */
void sound_put(const uint8_t *p, unsigned n);                           /* for the phone */
unsigned sound_take(uint8_t *p, unsigned max);                          /* from the phone */
#endif
