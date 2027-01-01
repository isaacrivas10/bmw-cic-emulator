/* cicnet.h -- what the io-net module (devn-cicnet.so) and the driver process share: the node and its rules.
 *
 * The module makes an Ethernet interface (enN) in io-net and a node, /dev/cicnet.  The driver process opens the
 * node for reading and writing (one at a time, root only) and then:
 *   write()   one whole Ethernet frame (14..1514 bytes, no checksum at the end) = received from the air, goes up to the CIC
 *   read()    one whole Ethernet frame the CIC wants sent; EAGAIN when there is none (the node never blocks)
 *   ionotify()/select()  to wait for a frame to read
 *   devctl(CICNET_SET_LINK)  1 = the radio is up: frames are taken;  0 or close() = frames from the CIC are dropped
 *   devctl(CICNET_GET_MAC)   the interface's address: the driver uses it as the access point's own
 * Opened read-only, the node gives one line of counters (cat /dev/cicnet).
 */
#ifndef CICNET_H
#define CICNET_H

#define CICNET_NODE      "/dev/cicnet"
#define CICNET_MIN       14          /* an Ethernet header */
#define CICNET_MAX       1514        /* header + 1500 */
#define CICNET_RING      128         /* frames waiting for the driver; more are dropped */
#define CICNET_UP_MAX    1024        /* frames handed up and not yet given back by io-net; more are dropped.  The stack
                                        keeps a frame while its data waits in a socket for an app to read it (seen: 128
                                        frames for one UDP socket that nobody reads), so this must be well above that */

#ifdef __QNXNTO__
#include <devctl.h>
#define CICNET_SET_LINK  __DIOT(_DCMD_MISC, 0x43, int)
struct cicnet_mac { unsigned char mac[6]; unsigned char pad[2]; };
#define CICNET_GET_MAC   __DIOF(_DCMD_MISC, 0x44, struct cicnet_mac)
#endif

#endif
