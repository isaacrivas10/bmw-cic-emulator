/* seal_air.c -- TEST ONLY, emulator or bench with the real stick, no phone: does the chip encrypt and check as 802.11 wants?  cicwlan-seal FIRMWARE
 * Loopback mode 0x0b: what we send comes back through the chip's receiver.  A pretend device has a key in the chip.
 *   0  the device to us, not encrypted               -> comes back at all
 *   1  we to the device, encrypted by the chip       -> our own software must open it, with the right content
 *   2  the device to us, encrypted by our software   -> the chip must open it, with the right content
 *   3  as 2, one bit wrong, at any place             -> must never arrive as opened, whatever the bit
 *   4  as 2, with a key the chip does not have       -> must never arrive as opened
 * Only 0 and 1 say something: in loopback nothing arrives from a device whose key the chip has (2 to 4), so receiving was checked with a phone (../README.md) */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/neutrino.h>
#include "../chip.h"
static int look; static int rx_next(const uint8_t *buf, unsigned len, unsigned *off, const uint8_t **frame, unsigned *flen);
#define chip_rx_next rx_next
#include "../radio_usb.c"
#undef chip_rx_next
#include "../wl.h"

void gate_up(struct wl *w, struct wl_sta *s, uint8_t *e, unsigned l, uint32_t n) { }
void mlme_stranger(struct wl *w, const uint8_t *m) { }
void mlme_waiting(struct wl *w) { }
void wpa_rx(struct wl *w, struct wl_sta *s, const uint8_t *e, unsigned l, uint32_t n) { }
struct wl_sta *sta_find(struct wl *w, const uint8_t *m) { return NULL; }

#define N 600
static uint8_t fw[200000], us[6] = { 0x02, 0x43, 0x49, 0x43, 0, 9 }, dev[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 }, tk[16] = "a key of 16 byte", other[16] = "another 16 bytes";
static unsigned fwlen, up, part = 9, arrived, good, opened, plain, wrongtext; static uint8_t sent_[1700];
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static void text(uint8_t *o, unsigned n, unsigned len) { unsigned i; for (i = 0; i < len; i++) o[i] = n * 7 + i * 13 + (i >> 8); }
static unsigned size_of(unsigned n) { return 1 + (n * 37) % 1500; }
void app_radio_up(void) { up = 1; }
void app_radio_down(void) { up = 0; printf("radio down\n"); }
void app_log(const char *fmt, ...) { va_list a; va_start(a, fmt); vprintf(fmt, a); va_end(a); printf("\n"); fflush(stdout); }
void app_beat(void) { }
unsigned app_channel(void) { return 36; }
const uint8_t *app_mac(void) { return us; }
const uint8_t *app_firmware(unsigned *len) { *len = fwlen; return fw; }
void app_rx(const uint8_t *f, unsigned len, int op)
{
    uint8_t b[1700], want[1600]; uint64_t pn; unsigned n, sz; int r;
    arrived++;
    if (part == 0) { if (!memcmp(f + 4, us, 6) && !memcmp(f + 10, dev, 6)) good++; return; }
    if (len < 40 || len > sizeof b || (f[0] & 0x0c) != 0x08) return;
    n = f[24] | f[25] << 8 | f[28] << 16; sz = size_of(n); text(want, n, sz);
    if (part == 1) {                                    /* to the device: opened by our software */
        if (memcmp(f + 4, dev, 6)) return;
        if (op) { opened++; return; }
        memcpy(b, f, len); if (!(f[1] & 0x40) || !memcmp(f + 32, want, sz < 16 ? sz : 16)) plain += sz > 8;
        if ((r = ccmp_decrypt(tk, b, 24, len, &pn)) == (int)(24 + sz) && !memcmp(b + 24, want, sz)) good++; else wrongtext++;
        return;
    }
    if (memcmp(f + 4, us, 6) || memcmp(f + 10, dev, 6)) return;
    if (!op) { plain++; return; }
    opened++;
    if (len == 24 + 8 + sz + 8 && !memcmp(f + 32, want, sz)) good++; else wrongtext++;
}
static unsigned make(uint8_t *f, unsigned n)
{
    unsigned sz = size_of(n), bit; int r;
    memset(f, 0, 24); f[0] = 0x08; f[22] = n << 4; f[23] = n >> 4;
    if (part == 1) {
        f[1] = 0x42; memcpy(f + 4, dev, 6); memcpy(f + 10, us, 6); memcpy(f + 16, us, 6);
        f[24] = n; f[25] = n >> 8; f[26] = 0; f[27] = 0x20; f[28] = n >> 16; f[29] = f[30] = f[31] = 0; text(f + 32, n, sz); return 32 + sz;
    }
    f[1] = 0x01; memcpy(f + 4, us, 6); memcpy(f + 10, dev, 6); memcpy(f + 16, us, 6); text(f + 24, n, sz);
    if (part == 0) return 24 + sz;
    if ((r = ccmp_encrypt(part == 4 ? other : tk, n, f, 24, 24 + sz, 1700)) < 0) return 0;
    if (part == 3) { bit = (n * 7919u) % ((r - 32) * 8); f[32 + bit / 8] ^= 1 << bit % 8; }          /* in the content or in the check value */
    return r;
}
static int rx_next(const uint8_t *buf, unsigned len, unsigned *off, const uint8_t **frame, unsigned *flen)
{
    const uint8_t *d = buf + *off; unsigned had = len > *off ? len - *off : 0, i; int r = chip_rx_next(buf, len, off, frame, flen);
    if (part >= 2 && part < 9 && look < 3 * (int)(part - 1) && r >= 0 && r != 2 && had > 24) {
        const uint8_t *f = *frame; look++; printf("  unit kind %d: descriptor %02x%02x%02x%02x, frame", r, d[3], d[2], d[1], d[0]); for (i = 0; i < 52 && f + i < buf + len; i++) printf("%s%02x", i == 24 || i == 32 || i == 40 ? " " : "", f[i]); printf("\n");
    }
    if (r < 0 && had >= 24 && look < 12) { look++; printf("  NOT UNDERSTOOD, %u bytes left of %u:", had, len); for (i = 0; i < 64 && i < had; i++) printf("%s%02x", i % 4 ? "" : " ", d[i]); printf("\n"); }
    return r;
}
int main(int argc, char **argv)
{
    struct _pulse p; struct sigevent ev; struct itimerspec it; timer_t tm; FILE *x = fopen(argv[1], "rb"); unsigned n = 0, len; double t0 = 0; int bad = 0; uint8_t v = 0x0b;
    int ch = ChannelCreate(0), co = ConnectAttach(0, 0, ch, _NTO_SIDE_CHANNEL, 0);
    fwlen = fread(fw, 1, sizeof fw, x);
    SIGEV_PULSE_INIT(&ev, co, SIGEV_PULSE_PRIO_INHERIT, PULSE_TICK, 0); timer_create(CLOCK_REALTIME, &ev, &tm);
    memset(&it, 0, sizeof it); it.it_value.tv_nsec = it.it_interval.tv_nsec = 100000000; timer_settime(tm, 0, &it, NULL);
    if (radio_setup(co)) return 1;
    if (argc > 2) {                                     /* cicwlan-seal FIRMWARE CONFIG:FROM ...: 60 frames as in 2 for each: security register (hex), sender d = the device, x = nobody the chip knows */
        int k = 2, set = 0; static unsigned kinds[5];
        while (k < argc) {
            unsigned i; uint8_t q[4], sender[6]; struct timespec z = { 0, 0 };
            if (MsgReceivePulse(ch, &p, sizeof p, NULL) < 0) continue;
            if (p.code == PULSE_RADIO) radio_pulse(p.value.sival_int);
            if (p.code == PULSE_TICK) radio_tick();
            if (!up) continue;
            if (!set) {
                io_ctl(NULL, 1, 0x0608, q, 4); q[0] |= 1; q[1] |= 2; q[3] |= 0x70; q[2] |= 0x10;
                if (strchr(argv[k], 'm')) q[3] &= ~0x40;
                if (strchr(argv[k], 'i')) q[3] &= ~0x20;
                if (strchr(argv[k], 'l')) q[2] &= ~0x10;
                { uint8_t o = strchr(argv[k], 'b') ? 0x80 : 0x98; io_ctl(NULL, 0, 0x07d4, &o, 1); }         /* rtw88: WLAN_MAC_OPT_LB_FUNC1, NORM_FUNC1 */
                io_ctl(NULL, 0, 0x0608, q, 4); { uint8_t lv = strchr(argv[k], '3') ? 0x03 : v; io_ctl(NULL, 0, 0x0103, &lv, 1); }
                radio_key(0, dev, tk);
                q[0] = strtoul(argv[k], NULL, 16); q[1] = 0; io_ctl(NULL, 0, 0x0680, q, 2); set = 1; part = 2; look = 0; good = opened = plain = wrongtext = arrived = R.chip.bad_seal = 0; t0 = now(); n = 0; (void)kinds; (void)z;
            }
            memcpy(sender, dev, 6); if (strchr(argv[k], 'x')) sender[5] = 0x99;
            while (n < 60 && radio_room()) { n++; len = make(sent_, n); if (strchr(argv[k], 'x')) { memcpy(sent_ + 10, sender, 6); } if (strchr(argv[k], 'u')) sent_[1] &= ~0x40; radio_tx(sent_, len, 0); for (i = 0; i < 1; i++) ; }
            radio_flush();
            if (now() - t0 > 1500) { printf("%-6s arrived %u: right %u, wrong content %u, not opened %u, forged %u\n", argv[k], arrived, good, wrongtext, plain, R.chip.bad_seal); fflush(stdout); k++; set = 0; }
        }
        printf("PASS\n"); radio_shutdown(); return 0;
    }
    while (part < 5 || part == 9) {
        if (MsgReceivePulse(ch, &p, sizeof p, NULL) < 0) continue;
        if (p.code == PULSE_RADIO) radio_pulse(p.value.sival_int);
        if (p.code == PULSE_TICK) radio_tick();
        if (!up) continue;
        if (part == 9) {
            uint8_t q[4]; io_ctl(NULL, 1, 0x0608, q, 4); q[0] |= 1; if (getenv("BAD")) q[1] |= 2;                       /* receive what is for others too; BAD: also what the chip finds forged */
            printf("receiver %02x%02x%02x%02x", q[3], q[2], q[1], q[0]); io_ctl(NULL, 0, 0x0608, q, 4);
            io_ctl(NULL, 1, 0x0680, q, 4); if (getenv("SEC")) { q[0] = strtoul(getenv("SEC"), NULL, 16); io_ctl(NULL, 0, 0x0680, q, 2); } printf("  security %02x%02x\n", q[1], q[0]);
            io_ctl(NULL, 0, 0x0103, &v, 1); part = 0; n = 0; t0 = now();
        }
        if (part == 1 && !n && radio_key(0, dev, tk)) { printf("the key was not taken\n"); return 1; }
        while (n < N && radio_room() && n < 4 + good + opened + plain + wrongtext + R.chip.bad_seal + (unsigned)((now() - t0) / 12)) { n++; if ((len = make(sent_, n))) radio_tx(sent_, len, part == 1); }
        radio_flush();
        if (now() - t0 > (n >= N ? 5000 : 30000) || (n >= N && good + plain + wrongtext + R.chip.bad_seal >= N)) {
            int ok = !part ? good > N * 9 / 10 : part == 1 ? good > N * 9 / 10 && !wrongtext && !plain && !opened : part == 2 ? good > N * 9 / 10 && !wrongtext && !R.chip.bad_seal : !opened && plain + R.chip.bad_seal > N * 9 / 10;
            static const char *const W[] = { "not encrypted", "encrypted by the chip, opened by our software", "encrypted by our software, opened by the chip", "one bit wrong", "a key the chip does not have" };
            printf("%s %u %s: %u sent, %u right, %u wrong content, %u passed on as not opened, %u found forged by the chip, %u opened by the chip; frames in all %u, other units %u\n", ok ? "ok  " : "FAIL", part, W[part], n, good, wrongtext, plain, R.chip.bad_seal, opened, arrived, R.rx_other); fflush(stdout);
            bad += !ok; part++; arrived = n = good = opened = plain = wrongtext = R.chip.bad_seal = 0; t0 = now();
        }
    }
    printf(bad ? "FAILED\n" : "PASS\n"); radio_shutdown(); return bad != 0;
}
