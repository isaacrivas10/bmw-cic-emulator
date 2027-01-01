/* bench_air.c -- TEST ONLY, emulator with the real stick: how fast frames get to the stick.  cicwlan-air FIRMWARE FRAMES
 * "gone" after it: to one device that is not there.
 * Starts the radio and sends FRAMES group frames of 1500 bytes (no answer, no repeats: about 0.6 ms each on the air). */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/neutrino.h>
#include <string.h>
#include "../radio_usb.c"             /* also its insides: the loop test sets registers */

static uint8_t fw[200000], mac[6] = { 0x02, 0x43, 0x49, 0x43, 0, 9 };
static unsigned fwlen, up;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

void app_radio_up(void) { up = 1; }
void app_radio_down(void) { up = 0; printf("radio down\n"); }
static unsigned back, wrong, next, gaps; static double t_back;
void app_rx(const uint8_t *f, unsigned len, int opened) { if (!memcmp(f + 4, mac, 6)) { unsigned s = f[22] >> 4 | f[23] << 4; back++; if (len != 1564 || f[1000] != 0x5a) wrong++; if (s != next) { if (gaps++ < 12) printf("  after %u came %u\n", next - 1, s); } next = s + 1; t_back = now(); } }
void app_log(const char *fmt, ...) { va_list a; va_start(a, fmt); vprintf(fmt, a); va_end(a); printf("\n"); fflush(stdout); }
void app_beat(void) { }
unsigned app_channel(void) { return 36; }
const uint8_t *app_mac(void) { return mac; }
const uint8_t *app_firmware(unsigned *len) { *len = fwlen; return fw; }

/* cicwlan-air FIRMWARE FRAMES MODE...: the chip's loopback modes (hexadecimal), frames to our own address come back */
static int loop(int ch, uint8_t *f, unsigned want, int nm, char **m)
{
    struct _pulse p;
    unsigned n = 0, k = 0, set = 0;
    double t0 = 0;
    uint8_t v;
    unsigned window = getenv("WINDOW") ? atoi(getenv("WINDOW")) : 100000;

    f[1] = 0x01; memcpy(f + 4, mac, 6); f[10] = 0x02; f[11] = 0x11;
    while (k < (unsigned)nm) {
        if (MsgReceivePulse(ch, &p, sizeof p, NULL) < 0) continue;
        if (p.code == PULSE_RADIO) radio_pulse(p.value.sival_int);
        if (p.code == PULSE_TICK) radio_tick();
        if (!up) continue;
        if (!set) { v = strtoul(m[k], NULL, 16); io_ctl(NULL, 0, 0x0103, &v, 1); set = 1; n = back = wrong = next = gaps = 0; t0 = now(); }
        while (n < want && radio_room() && n - next < window) { f[22] = n << 4; f[23] = n >> 4; radio_tx(f, 1564, 0); n++; }
        radio_flush();
        if ((back >= want || now() - t0 > (getenv("SECS") ? atoi(getenv("SECS")) : 4) * 1e3)) {
            printf("mode %s: sent %u, back %u (damaged %u) in %.0f ms = %.1f Mbit/s\n", m[k], n, back, wrong, t_back - t0, back ? back * 1500 * 8 / (t_back - t0) / 1e3 : 0);
            radio_debug(); k++; set = 0;
        }
    }
    radio_shutdown();
    return 0;
}

static int tx_waiting(void) { int b; if (R.cur >= 0) return 1; pthread_mutex_lock(&R.out_mu); b = tx_busy_locked(); pthread_mutex_unlock(&R.out_mu); return b; }

int main(int argc, char **argv)
{
    static uint8_t f[1564];
    struct _pulse p;
    struct sigevent ev;
    struct itimerspec it;
    timer_t tm;
    FILE *x = fopen(argv[1], "rb");
    unsigned n = 0, want = atoi(argv[2]);
    double t0 = 0;
    int ch = ChannelCreate(0), co = ConnectAttach(0, 0, ch, _NTO_SIDE_CHANNEL, 0);

    fwlen = fread(fw, 1, sizeof fw, x);
    f[0] = 0x08; f[1] = 0x02; memset(f + 4, 0xff, 6); memcpy(f + 10, mac, 6); memcpy(f + 16, mac, 6);
    SIGEV_PULSE_INIT(&ev, co, SIGEV_PULSE_PRIO_INHERIT, PULSE_TICK, 0);
    timer_create(CLOCK_REALTIME, &ev, &tm);
    memset(&it, 0, sizeof it); it.it_value.tv_nsec = it.it_interval.tv_nsec = 100000000; timer_settime(tm, 0, &it, NULL);
    memset(f + 24, 0x5a, sizeof f - 24);
    if (radio_setup(co)) return 1;
    if (argc > 3 && !strcmp(argv[3], "gone")) f[4] = 0x02;                 /* to one device that is not there: every frame is repeated */
    else if (argc > 3) return loop(ch, f, want, argc - 3, argv + 3);
    while (n < want || tx_waiting()) {
        if (MsgReceivePulse(ch, &p, sizeof p, NULL) < 0) continue;
        if (p.code == PULSE_RADIO) radio_pulse(p.value.sival_int);
        if (p.code == PULSE_TICK) radio_tick();
        if (!up) continue;
        if (!t0) t0 = now();
#ifdef OLD
        while (n < want) {
#else
        while (n < want && radio_room()) {
#endif
            f[22] = n << 4; f[23] = n >> 4; if (radio_tx(f, sizeof f, 0)) { printf("radio_tx failed at %u\n", n); break; } n++; }
#ifndef OLD
        radio_flush();
#endif
    }
    t0 = now() - t0;
    printf("%u frames of 1500 bytes in %.0f ms: %.2f ms each, %.1f Mbit/s\n", n, t0, t0 / n, n * 1500 * 8 / t0 / 1e3);
    radio_debug();
    radio_shutdown();
    return 0;
}
