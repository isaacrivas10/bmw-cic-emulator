/* test_sound.c -- the sound of a call: the packets (sco.h) when USB loses some, and the transfers (sound.c) against a pretend stick. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../sco.h"
#include "../sound.h"

static unsigned checks, bad;
#define OK(c) do { checks++; if (!(c)) { bad++; if (bad < 25) printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)
#define CASE(t) printf("  %s\n", t)

/* ---- the pretend stick ---- */
struct usbd_pipe { int out, open; };
struct usbd_urb { uint8_t *p; uint32_t len, got, st; struct usbd_pipe *pipe; void (*f)(struct usbd_urb *, struct usbd_pipe *, void *); void *h; int busy; };
static struct usbd_pipe PI, PO = { 1, 0 };
static struct usbd_urb *line[2][64]; static unsigned nline[2];          /* on their way, the oldest first: [0] in, [1] out */
static int attached, alt, mem, no_attach, no_alt, no_io, keeps;         /* what goes wrong; keeps: aborted transfers never come back */
static unsigned slept;

int usbd_attach(struct usbd_connection *c, usbd_device_instance_t *i, size_t x, struct usbd_device **d) { (void)c; (void)i; (void)x; if (no_attach) return 16; OK(!attached); attached = 1; *d = (struct usbd_device *)&attached; return EOK; }
int usbd_detach(struct usbd_device *d) { (void)d; OK(attached && !PI.open && !PO.open); attached = 0; return EOK; }
int usbd_select_interface(struct usbd_device *d, uint8_t i, uint8_t a) { (void)d; OK(i == 1); if (a && no_alt) return 5; alt = a; return EOK; }
void *usbd_interface_descriptor(struct usbd_device *d, uint8_t c, uint8_t i, uint8_t a, struct usbd_desc_node **n) { (void)d; (void)c; (void)n; return i == 1 && a == 2 ? &PI : NULL; }
usbd_descriptors_t *usbd_parse_descriptors(struct usbd_device *d, struct usbd_desc_node *r, uint8_t t, int nr, struct usbd_desc_node **n)
{
    static usbd_descriptors_t e[2] = { { { 0x03, 1, 17 } }, { { 0x83, 1, 17 } } };
    (void)d; (void)r; (void)n; OK(t == USB_DESC_ENDPOINT); return nr < 2 ? &e[nr] : NULL;
}
int usbd_open_pipe(struct usbd_device *d, usbd_descriptors_t *e, struct usbd_pipe **p) { (void)d; *p = e->endpoint.bEndpointAddress & 0x80 ? &PI : &PO; (*p)->open = 1; return EOK; }
int usbd_close_pipe(struct usbd_pipe *p) { OK(p->open); if (nline[p->out]) return 16; p->open = 0; return EOK; }
struct usbd_urb *usbd_alloc_urb(struct usbd_urb *u) { (void)u; mem++; return calloc(1, sizeof *u); }
struct usbd_urb *usbd_free_urb(struct usbd_urb *u) { OK(!u->busy); mem--; free(u); return NULL; }
void *usbd_alloc(size_t n) { mem++; return malloc(n); }
void usbd_free(void *p) { mem--; free(p); }
int usbd_setup_isochronous(struct usbd_urb *u, uint32_t fl, int32_t fr, void *p, uint32_t n) { (void)fr; OK(!u->busy && (fl & URB_ISOCH_ASAP)); u->p = p; u->len = n; return EOK; }
int usbd_io(struct usbd_urb *u, struct usbd_pipe *p, void (*f)(struct usbd_urb *, struct usbd_pipe *, void *), void *h, uint32_t ms)
{
    (void)ms; OK(p->open && !u->busy && nline[p->out] < 64);
    if (no_io && !--no_io) return 11;
    u->pipe = p; u->f = f; u->h = h; u->busy = 1; line[p->out][nline[p->out]++] = u; return EOK;
}
int usbd_urb_status(struct usbd_urb *u, uint32_t *st, uint32_t *n) { *st = u->st; *n = u->got; return EOK; }
static int back(int out, const uint8_t *d, unsigned n, int good)        /* the oldest comes back; d: what was in it, or NULL */
{
    struct usbd_urb *u = line[out][0];
    if (!nline[out]) return 0;
    nline[out]--; memmove(line[out], line[out] + 1, nline[out] * sizeof line[0][0]);
    u->busy = 0; u->st = good ? USBD_STATUS_CMP : 0x04000000; u->got = good ? n : 0; if (good && d) memcpy(u->p, d, n);
    u->f(u, u->pipe, u->h); return 1;
}
int usbd_abort_pipe(struct usbd_pipe *p) { if (!keeps) while (back(p->out, NULL, 0, 0)) { } return EOK; }
int fake_usleep(unsigned us) { slept += us; return 0; }

static char logs[4000]; static unsigned told;
static void say(const char *f, ...) { va_list a; unsigned n = strlen(logs); va_start(a, f); vsnprintf(logs + n, sizeof logs - n, f, a); va_end(a); }
static void heard(void) { told++; }
static usbd_device_instance_t I1 = { 1, 1 };
static int start(int handle) { logs[0] = 0; told = 0; return sound_start(NULL, &I1, handle, heard, say); }

/* ---- the phone's sound, as the stick sends it: packets of 48 bytes, cut into 17 a millisecond; each sample's two bytes tell which half they are ---- */
static uint8_t pkt[51]; static unsigned at; static unsigned smp;
static void frame(uint8_t *o, int handle)
{
    unsigned i, k;
    for (i = 0; i < 17; i++) {
        if (!at) { pkt[0] = handle; pkt[1] = handle >> 8; pkt[2] = 48; for (k = 0; k < 24; k++, smp++) { pkt[3 + 2 * k] = (smp * 7 & 0x3f) << 1; pkt[4 + 2 * k] = (smp & 0x3f) << 1 | 1; } }      /* low half even, high half odd */
        o[i] = pkt[at]; at = (at + 1) % 51;
    }
}
static unsigned long in_n, in_wrong;
static void pcm(void *u, const uint8_t *p, size_t n) { size_t i; (void)u; OK(n && !(n & 1)); for (i = 0; i < n; i++) in_wrong += (p[i] & 1) != ((in_n + i) & 1); in_n += n; }

static void packets(void)
{
    static const int H[] = { 0x02, 0x09, 0x30, 0x104 }; static const unsigned every[] = { 0, 1000, 100, 10 };
    unsigned h, e, ms; uint8_t f[17]; struct bt_sco s;
    CASE("packets: lost pieces cost their own samples only, never a shift by one byte");
    for (h = 0; h < 4; h++) for (e = 0; e < 4; e++) {
        srand(1); bt_sco_init(&s, H[h]); at = smp = 0; in_n = in_wrong = 0;
        for (ms = 0; ms < 30000; ms++) { frame(f, H[h]); if (every[e] && rand() % every[e] == 0) continue; bt_sco_in(&s, f, 17, pcm, NULL); }
        OK(!(in_n & 1) && in_n > 30000u * 16 * (every[e] == 10 ? 7 : 9) / 10);
        OK(every[e] ? in_wrong < in_n / 10 : !in_wrong && in_n == 30000u * 16);        /* a packet that lost a piece is damaged, the next ones are not */
    }
    CASE("packets: noise stays inside its bounds");
    bt_sco_init(&s, 0x30); for (ms = 0; ms < 200000; ms++) { for (e = 0; e < 17; e++) f[e] = rand() % 4 ? rand() : e & 1 ? 0 : 0x30; bt_sco_in(&s, f, 1 + rand() % 17, pcm, NULL); OK(s.rx_len < sizeof s.rx); }
}

static void transfers(void)
{
    uint8_t f[17], p[640]; unsigned i, k; int n; unsigned long sum = 0;
    CASE("transfers: both ways, what comes back is sent again");
    OK(start(0x30) == 0 && alt == 2 && nline[0] == 32 && nline[1] == 32); at = smp = 0; in_n = in_wrong = 0;
    for (i = 0; i < 3000; i++) { frame(f, 0x30); OK(back(0, f, 17, 1) && nline[0] == 32); while ((n = sound_take(p, sizeof p)) > 0) { pcm(NULL, p, n); sum += n; } OK(n == 0); }
    OK(sum == 48000 && !in_wrong && told == 142);
    for (i = 0; i < 64; i++) { OK(back(1, NULL, 17, 1)); }               /* silence while the program sends nothing */
    while (sound_take(p, sizeof p) > 0) { }
    memset(p, 0x55, sizeof p); sound_put(p, sizeof p);
    for (i = k = 0; i < 64; i++) { struct usbd_urb *u = line[1][0]; unsigned j; for (j = 0; j < 17; j++) k += u->p[j] == 0x55; back(1, NULL, 17, 1); }
    for (i = 0; i < 32; i++) { unsigned j; for (j = 0; j < 17; j++) k += line[1][i]->p[j] == 0x55; }
    OK(k == 624);                                                       /* 13 whole packets of the 640 bytes; the rest waits for more */
    OK(!sound_stop() && !attached && !mem && alt == 0 && strstr(logs, "48000 bytes from the phone") && strstr(logs, "0 of 3000"));

    CASE("transfers: some that fail do not end a call, however long it is; they are counted in the log");
    OK(start(0x30) == 0); at = smp = 0;
    for (i = 0; i < 9000; i++) { frame(f, 0x30); OK(back(0, f, 17, i % 10 != 3)); while ((n = sound_take(p, sizeof p)) > 0) { } OK(n == 0 && nline[0] == 32); }
    OK(!sound_stop() && !mem && strstr(logs, "900 of 9000") && strstr(logs, "04000000"));

    for (k = 0; k < 2; k++) {
        CASE(k ? "transfers: none gets through to the phone any more: said, once all sound is taken" : "transfers: none comes from the phone any more: said, once all sound is taken");
        OK(start(0x30) == 0); at = smp = 0; for (i = 0; i < 21; i++) { frame(f, 0x30); back(0, f, 17, 1); } told = 0;
        for (i = 0; i < 199; i++) back(k, NULL, 0, 0);
        OK(sound_take(p, 1) == 1); while ((n = sound_take(p, sizeof p)) > 0) { } OK(n == 0 && !told);
        for (i = 0; i < 40; i++) back(k, NULL, 0, 0);
        OK(!nline[k] && told && sound_take(p, sizeof p) == -1 && sound_take(p, sizeof p) == -1);
        OK(!sound_stop() && !mem && sound_take(p, sizeof p) == 0);
    }
    CASE("transfers: one that cannot be sent again: said too");
    OK(start(0x30) == 0); no_io = 1; frame(f, 0x30); back(0, f, 17, 1); while (back(0, f, 0, 1)) { } while ((n = sound_take(p, sizeof p)) > 0) { } OK(n == -1 && told); OK(!sound_stop() && !mem);

    CASE("transfers: a stick without sound: no start, nothing left behind, and a later one works");
    no_attach = 1; OK(start(0x30) == -1 && !mem && *logs); no_attach = 0;
    no_alt = 1; OK(start(0x30) == -1 && !attached && !mem && *logs); no_alt = 0;
    for (i = 1; i <= 64; i += 21) { no_io = i; OK(start(0x30) == -1 && !attached && !mem && *logs); } no_io = 0;
    OK(start(0x30) == 0 && !sound_stop() && !mem && !sound_stop());

    CASE("transfers: some never come back: the program is told to start again");
    OK(start(0x30) == 0); keeps = 1; slept = 0; OK(sound_stop() == -1 && slept <= 3000000 && sound_stop() == -1 && start(0x30) == -1);
}

int main(void)
{
    packets(); transfers();
    printf(bad ? "FAILED: %u of %u checks\n" : "Sound of calls: all %2$u checks ok\n", bad, checks);
    return bad != 0;
}
