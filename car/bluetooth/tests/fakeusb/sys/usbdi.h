/* fakeusb/sys/usbdi.h -- just enough of QNX's USB library for sound.c on this computer; test_sound.c plays the stick. */
#ifndef FAKE_USBDI_H
#define FAKE_USBDI_H
#include <stddef.h>
#include <stdint.h>
#define EOK 0
#define URB_DIR_IN 1
#define URB_DIR_OUT 2
#define URB_SHORT_XFER_OK 4
#define URB_ISOCH_ASAP 0x10
#define USBD_TIME_INFINITY 0xffffffffu
#define USBD_URB_STATUS_MASK 0xff000000u
#define USBD_STATUS_CMP 0x01000000u
#define USB_DESC_ENDPOINT 5
#define USB_ATTRIB_ISOCHRONOUS 1
#define USB_ENDPOINT_IN 0x80
struct usbd_connection; struct usbd_device; struct usbd_pipe; struct usbd_urb; struct usbd_desc_node;
typedef struct { int iface, config; } usbd_device_instance_t;
typedef union { struct { uint8_t bEndpointAddress, bmAttributes; uint16_t wMaxPacketSize; } endpoint; } usbd_descriptors_t;
int usbd_attach(struct usbd_connection *c, usbd_device_instance_t *i, size_t extra, struct usbd_device **d);
int usbd_detach(struct usbd_device *d);
int usbd_select_interface(struct usbd_device *d, uint8_t iface, uint8_t alt);
void *usbd_interface_descriptor(struct usbd_device *d, uint8_t config, uint8_t iface, uint8_t alt, struct usbd_desc_node **n);
usbd_descriptors_t *usbd_parse_descriptors(struct usbd_device *d, struct usbd_desc_node *root, uint8_t type, int nr, struct usbd_desc_node **n);
int usbd_open_pipe(struct usbd_device *d, usbd_descriptors_t *e, struct usbd_pipe **p);
int usbd_close_pipe(struct usbd_pipe *p);
int usbd_abort_pipe(struct usbd_pipe *p);
struct usbd_urb *usbd_alloc_urb(struct usbd_urb *u);
struct usbd_urb *usbd_free_urb(struct usbd_urb *u);
void *usbd_alloc(size_t n);
void usbd_free(void *p);
int usbd_setup_isochronous(struct usbd_urb *u, uint32_t flags, int32_t frame, void *p, uint32_t len);
int usbd_io(struct usbd_urb *u, struct usbd_pipe *p, void (*f)(struct usbd_urb *, struct usbd_pipe *, void *), void *h, uint32_t ms);
int usbd_urb_status(struct usbd_urb *u, uint32_t *st, uint32_t *len);
#endif
