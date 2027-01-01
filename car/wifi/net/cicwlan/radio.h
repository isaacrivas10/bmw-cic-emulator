/* radio.h -- what main.c needs from "the radio": the stick (radio_usb.c), or for tests a TCP connection that carries
 * the same 802.11 frames (tests/radio_tcp.c).
 *
 * Threads: a radio may have threads of its own (libusbdi's, a reader).  They never call into main.c or wl.c.  They
 * put what happened into a fixed queue behind one mutex and send a pulse; the main thread calls radio_pulse() and
 * everything else happens there.  The mutex is held for the queue operation only, never during a call.
 */
#ifndef RADIO_H
#define RADIO_H
#include <stdint.h>

#define PULSE_RADIO   (_PULSE_CODE_MINAVAIL + 1)     /* something for radio_pulse() */
#define PULSE_TICK    (_PULSE_CODE_MINAVAIL + 2)
#define PULSE_NODE    (_PULSE_CODE_MINAVAIL + 3)
#define PULSE_QUIT    (_PULSE_CODE_MINAVAIL + 4)
#define PULSE_DEBUG   (_PULSE_CODE_MINAVAIL + 5)
#define PULSE_PORTS   (_PULSE_CODE_MINAVAIL + 6)
#define PULSE_SIX     (_PULSE_CODE_MINAVAIL + 7)     /* the program with IPv6: it wrote something, or has room */

/* main.c gives: */
void app_radio_up(void);                               /* the radio sends and receives: start the access point */
void app_radio_down(void);                             /* it is gone or failed */
void app_rx(const uint8_t *frame, unsigned len, int opened);       /* one 802.11 frame from the air; opened: decrypted and checked by the chip */
void app_log(const char *fmt, ...);
void app_beat(void);                                   /* main thread: still working (starting the stick takes long) */
unsigned app_channel(void);
const uint8_t *app_mac(void);
const uint8_t *app_firmware(unsigned *len);

/* the radio gives: */
int  radio_setup(int coid);                            /* start looking for it; 0 or -1 */
void radio_pulse(int value);                           /* main thread, for each PULSE_RADIO */
void radio_tick(void);                                 /* main thread, ten times a second */
int  radio_tx(const uint8_t *frame, unsigned len, int seal);     /* data frames are collected: radio_flush() sends them; seal: the chip encrypts it */
int  radio_key(unsigned nr, const uint8_t mac[6], const uint8_t tk[16]);           /* 0: the chip has it */
void radio_flush(void);                                /* after each round of the main loop */
int  radio_room(void);                                 /* 0: busy, no more frames from the CIC now; PULSE_RADIO comes when there is room */
int  radio_beacon(const uint8_t *frame, unsigned len);
void radio_report(char *out, unsigned size);           /* how well it went since the last call, for the log */
void radio_debug(void);                                /* main thread: a look at the radio for the log */
void radio_shutdown(void);                             /* radio off, for a clean exit */
#endif
