/* sound.h -- the sound of a call, over the stick's interface 1 (isochronous).  16 bit 8 kHz mono both ways. */
#ifndef SOUND_H
#define SOUND_H
#include <stdint.h>
#include <sys/usbdi.h>

/* The link with this HCI handle is up.  heard() is called on the USB library's thread when sound_take() has something to say.  0, or -1: no
 * sound, and why in the log. */
int  sound_start(struct usbd_connection *conn, const usbd_device_instance_t *inst, int handle, void (*heard)(void), void (*log)(const char *fmt, ...));
int  sound_stop(void);                                                  /* also when not started.  -1: transfers never came back: no more sound until the program starts again */
void sound_put(const uint8_t *p, unsigned n);                           /* for the phone; n even */
int  sound_take(uint8_t *p, unsigned max);                              /* from the phone: how many bytes; 0: none now; -1: all taken, and no more will come: the transfers fail */
#endif
