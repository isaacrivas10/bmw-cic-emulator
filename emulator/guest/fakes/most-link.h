/* most-link.h -- the MOST network between two emulated units (EMULATOR ONLY): the CIC (fake-mtp) and the Combox (fake-mlb).  Each has a
 * QEMU cic-hostpipe (patch 0024) at LINK_PHYS, and QEMU joins the two (emulator/cic/features/combox.py).  Lines of text, numbers in hex:
 *   M FB INST FKT OP DATA    one message, to or from the function block FB.INST in the Combox (DATA without spaces, "-" = none)
 *   G FBINST FBINST ..       the function blocks the Combox has announced, all of them, after every change
 *   V OUT VOLUME             how loud the amplifier plays an output of the Combox: its number in QEMU's sound device (0043), 0 to 10000 (65536)
 *   H                        "I have just started": the Combox answers with G
 * A line that was cut (a unit that starts while the other one talks) is left out. */
#include <stdint.h>
#include <pthread.h>
#include <sys/mman.h>
#define LINK_PHYS 0x06000000ul
#define LINK_WIN 0x10000
#define LINK_REG(o) (*(volatile uint32_t *)(link_map + (o)))
static volatile unsigned char *link_map; static uint32_t link_gen;
static int link_open(void)
{
    void *m = mmap_device_memory(0, 3 * LINK_WIN, PROT_READ | PROT_WRITE | PROT_NOCACHE, 0, LINK_PHYS);
    if (m == MAP_FAILED) return -1;
    link_map = m;
    if (LINK_REG(0) != 0x50495048) { munmap_device_memory(m, 3 * LINK_WIN); link_map = 0; return -1; }      /* this machine has none */
    return 0;
}
static int link_up(void) { return link_map && (LINK_REG(8) & 1); }
static void link_send(const char *s, int n)                    /* one line, with its end; without a partner it is lost */
{
    static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER; int i;
    if (!link_up() || n > LINK_WIN) return;
    pthread_mutex_lock(&mx);
    for (i = 0; i < n; i++) link_map[LINK_WIN + i] = s[i];
    LINK_REG(0x10) = n;
    pthread_mutex_unlock(&mx);
}
static void link_message(int fb, int inst, int fkt, int op, const unsigned char *d, int n)
{
    char l[2 * 2048 + 32]; int i, k = sprintf(l, "M %02X %02X %03X %X ", fb, inst, fkt, op);
    if (n > 2048) n = 2048;
    for (i = 0; i < n; i++) k += sprintf(l + k, "%02X", d[i]);
    if (!n) l[k++] = '-';
    l[k++] = '\n'; link_send(l, k);
}
static int link_hex(const char *s, unsigned char *o, int cap) { int n = 0; unsigned v; while (n < cap && s[0] && s[1] && sscanf(s, "%2x", &v) == 1) { o[n++] = v; s += 2; } return n; }
/* what has come: every whole line to line(); up(): a (new) partner is there */
static void link_poll(void (*line)(char *), void (*up)(void))
{
    static char l[2 * 2048 + 64]; static int n; uint32_t got, i;
    if (!link_map) return;
    if (link_up() && LINK_REG(0x20) != link_gen) { link_gen = LINK_REG(0x20); n = 0; up(); }
    while (LINK_REG(0x0c)) {
        LINK_REG(0x14) = LINK_WIN; got = LINK_REG(0x18);
        for (i = 0; i < got; i++) {
            char c = link_map[2 * LINK_WIN + i];
            if (c != '\n') { if (n < (int)sizeof l - 1) l[n++] = c; continue; }
            l[n] = 0; n = 0; line(l);
        }
    }
}
