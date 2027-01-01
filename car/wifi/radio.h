/* radio.h -- what brings the client's Ethernet frames: radio_rtl.c (the stick) or tests/radio_test.c (a TCP connection, emulator only).
 * SPDX-License-Identifier: GPL-3.0-only */
#ifndef RADIO_H
#define RADIO_H
#include <stddef.h>
#include <stdint.h>
struct radio_cfg {
    const char *dir;                       /* wifi.conf's directory: fw/rtw8821c_fw.bin, efuse.bin */
    const char *ssid, *password;
    int channel, width;
    volatile int *stop;
    void (*client)(const uint8_t *mac);    /* joined, NULL: left */
    void (*eth)(const uint8_t *frame, size_t len);
    void (*random)(uint8_t *out, size_t len);
};
int radio_open(const struct radio_cfg *c, uint8_t mac[6]);   /* waits for the stick, starts the access point; 0, or -1: try again later */
void radio_run(void);                                        /* until *stop or the stick is gone */
void radio_send(const uint8_t *eth, size_t len);             /* from any thread, never waits */
void radio_close(void);
#endif
