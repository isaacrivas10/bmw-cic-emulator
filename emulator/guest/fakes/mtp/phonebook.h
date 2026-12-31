/* phonebook.h -- the CIC's own phone book for HmiMain: 51.01 (its state, the call lists) and ED.01 (the contacts).  In the car CicHighEceUsaRoot and
 * CicHighEceUsaSecond keep it, copied from the Combox; they do not run here (docs/research/COMBOX-EMULATION.md, "The phone book").  The contacts and the
 * lists are the Combox's, from its phone book 51.00; sorting, the windows on the lists and the look-up of a number are made here.
 *
 * A long list ("mother array") is read through windows: 090 opens one with a size, 092 moves it, its own function has the part it shows:
 *   position16 0, number of all16, first16, the entries.  Lists of ED.01: C10 contacts, C20 names, C30 with telephone numbers, C40 addresses.
 * Of 51.00: 450, all numbers of the phone; C00 says when it has changed.  400 dialled, 404 answered, 40A missed calls, 40F 1 = a new missed one.  Formats: car recordings 2026-12-15 and 22; the whole contact (C10): HmiMain's decoder. */
#define PB_MAX 2000
#define PB_PART 16                                                /* entries asked of the Combox at a time: about 1 KB */
typedef struct { unsigned char name[64], number[44]; } contact;
static contact *pb_c, *pb_new; static int pb_n, pb_got, pb_loading, pb_src;      /* pb_src: our window's function in the Combox */
static struct { unsigned fkt; int size, at, from, n; } pb_w[12]; /* fkt 0: free; from, n: the contacts in it, after a search only the matches */
static pthread_mutex_t pb_mx = PTHREAD_MUTEX_INITIALIZER;
#define PB_TAG 0xC001                                             /* a contact from a phone; the next one has the next number */

typedef struct { unsigned char b[2036]; unsigned n; } out;
static void o1(out *o, unsigned v) { if (o->n < sizeof o->b) o->b[o->n++] = v; }
static void o2(out *o, unsigned v) { o1(o, v >> 8); o1(o, v); }
static void ostr(out *o, const unsigned char *s) { o1(o, 2); while (*s) o1(o, *s++); o1(o, 0); }     /* 2: UTF-8 */
static void pb_send(unsigned fb, unsigned fkt, unsigned op, const out *o) { send_tel(fb, 1, fkt, op, o->b, o->n); }

/* The call lists.  An entry of the Combox's: number16, name, telephone number, and for received ones date and time; an empty one, number FFFF, ends the list.
 * The CIC's 405, dialled: the same and 1 (0 in an empty one).  Its C6A, received: 1 before the date, and at the end 1 answered or 0 missed */
#define PB_CALLS 20
typedef struct { int missed; unsigned char t[4][64]; } call;     /* name, number, date, time */
static call pb_rec[PB_CALLS]; static int pb_nrec; static out pb_dialled; static int pb_missed;
static const unsigned char *pb_text(const unsigned char **p, const unsigned char *end)         /* a text: kind, characters, 0 */
{
    const unsigned char *s = *p + 1, *e = s;
    while (e < end && *e) e++;
    if (e >= end) return NULL;
    *p = e + 1; return s;
}
static int pb_calls(const unsigned char *d, int n, int texts, call *c)
{
    const unsigned char *p = d + 3, *e = d + n, *s; int i, k;
    for (i = 0; i < PB_CALLS && p + 2 < e && (p[0] << 8 | p[1]) != 0xFFFF; i++)
        for (memset(&c[i], 0, sizeof *c), p += 2, k = 0; k < texts; k++) { if (p >= e || !(s = pb_text(&p, e))) return i; strncpy((char *)c[i].t[k], (const char *)s, 63); }
    return i;
}
static void pb_received(void)
{
    out o; int i, k; o.n = 0; o1(&o, 0); o2(&o, 0);
    for (i = 0; i < pb_nrec; i++) { o2(&o, i + 1); for (k = 0; k < 4; k++) { if (k == 2) o1(&o, 1); ostr(&o, pb_rec[i].t[k]); } o1(&o, !pb_rec[i].missed); }
    if (i < PB_CALLS) { o2(&o, 0xFFFF); for (k = 0; k < 4; k++) { if (k == 2) o1(&o, 0); o1(&o, 1); o1(&o, 0); } o1(&o, 0); }
    pb_send(0x51, 0xC6A, 0xC, &o);
}
static void pb_calls_from(const unsigned char *d, int n, int missed)      /* the answered or the missed ones have changed: what is new goes to the top, what is not in them any more goes */
{
    static call c[PB_CALLS]; int i, k, m = pb_calls(d, n, 4, c);
    for (i = 0; i < m; i++) c[i].missed = missed;
    for (i = 0; i < pb_nrec; ) {
        for (k = 0; k < m && memcmp(&c[k], &pb_rec[i], sizeof *c); k++) ;
        if (pb_rec[i].missed == missed && k == m) memmove(&pb_rec[i], &pb_rec[i + 1], (--pb_nrec - i) * sizeof *c); else i++;
    }
    for (i = m - 1; i >= 0; i--) {
        for (k = 0; k < pb_nrec && memcmp(&c[i], &pb_rec[k], sizeof *c); k++) ;
        if (k < pb_nrec) continue;
        if (pb_nrec < PB_CALLS) pb_nrec++;
        memmove(&pb_rec[1], &pb_rec[0], (pb_nrec - 1) * sizeof *c); pb_rec[0] = c[i];
    }
    pb_received();
}
static void pb_dialled_from(const unsigned char *d, int n)
{
    static call c[PB_CALLS]; int i, m = d ? pb_calls(d, n, 2, c) : 0; out *o = &pb_dialled; o->n = 0; o1(o, 0); o2(o, 0);
    for (i = 0; i < m; i++) { o2(o, i + 1); ostr(o, c[i].t[0]); ostr(o, c[i].t[1]); o1(o, 1); }
    if (i < PB_CALLS) { o2(o, 0xFFFF); o1(o, 1); o1(o, 0); o1(o, 1); o1(o, 0); o1(o, 0); }
    pb_send(0x51, 0x405, 0xC, o);
}
static void pb_window(int w)                                      /* what a window shows now */
{
    static const unsigned char none[] = ""; out o; unsigned mother = pb_w[w].fkt & 0xFF0; int i, k, all = mother == 0xC40 ? 0 : pb_w[w].n; o.n = 0;
    if (pb_w[w].at > all - pb_w[w].size) pb_w[w].at = all - pb_w[w].size;
    if (pb_w[w].at < 0) pb_w[w].at = 0;
    o1(&o, 0); o1(&o, 0); o1(&o, 0); o2(&o, all); o2(&o, pb_w[w].at);
    for (i = pb_w[w].at; i < all && i < pb_w[w].at + pb_w[w].size && o.n < sizeof o.b - 400; i++) {
        const contact *c = &pb_c[pb_w[w].from + i];
        o2(&o, PB_TAG + pb_w[w].from + i);
        if (mother == 0xC20) { ostr(&o, c->name); o1(&o, 1); o1(&o, 4); o1(&o, 1); ostr(&o, none); ostr(&o, none); }
        else if (mother == 0xC30) { ostr(&o, c->name); o1(&o, 4); o1(&o, 1); ostr(&o, c->number); }
        else {                                                    /* 25 texts (1 the name, 22 to 25 the numbers), kinds of the numbers, a note, two addresses, the rest */
            for (k = 1; k <= 25; k++) ostr(&o, k == 1 ? c->name : k == 22 ? c->number : none);
            o1(&o, 1); o1(&o, 0); o1(&o, 0); o1(&o, 0); ostr(&o, none);
            for (k = 0; k < 2; k++) { int j; for (j = 0; j < 8; j++) o1(&o, 0); for (j = 0; j < 5; j++) ostr(&o, none); o2(&o, 0); o1(&o, 0); o2(&o, 0); }
            o2(&o, 0); o1(&o, 4); for (k = 0; k < 17; k++) o1(&o, 0);
        }
    }
    pb_send(0xED, pb_w[w].fkt, 0xC, &o);
}
static void pb_windows(void)                                      /* 094: which windows there are, "- list window" each */
{
    out o; int i; o.n = 0;
    for (i = 0; i < 12; i++) if (pb_w[i].fkt) { o2(&o, 0); o2(&o, pb_w[i].fkt & 0xFF0); o2(&o, pb_w[i].fkt); }
    pb_send(0xED, 0x094, 0xC, &o);
}
static void pb_state(unsigned fb, unsigned fkt)                   /* a value the HMI subscribes to */
{
    out o; int i, there = pb_loading || pb_n; o.n = 0;
    if (fb == 0x51 && fkt == 0xD01) {                            /* the telephone: its name, 1 = there */
        ostr(&o, (const unsigned char *)(there ? "Telephone" : "")); o.b[0] = 1; o1(&o, there ? 1 : 2); o1(&o, 0); o1(&o, 2);
    } else if (fb == 0x51 && fkt == 0xD02) {                      /* how far it is copied, per kind: 0 no telephone, 3 at it, 5 done */
        o2(&o, 0); for (i = 0; i < 8; i++) { o1(&o, i); o1(&o, !there ? 0 : pb_loading ? 3 : 5); }
    } else if (fb == 0xED && fkt == 0xC51) { o2(&o, pb_n); o2(&o, pb_n); for (i = 0; i < 12; i++) o1(&o, 0); }      /* contacts in memory */
    else if (fb == 0x51 && fkt == 0x40F) o1(&o, pb_missed);      /* a missed call not looked at yet */
    else if (fb == 0x51 && fkt == 0x405) { if (!pb_dialled.n) pb_dialled_from(NULL, 0); else pb_send(fb, fkt, 0xC, &pb_dialled); return; }
    else if (fb == 0x51 && fkt == 0xC6A) { pb_received(); return; }
    else { if (fkt != 0xD00 && fkt != 0xC75) return; o1(&o, 3); o2(&o, fkt); pb_send(fb, fkt, 0xF, &o); return; }       /* not here (MOST error 3) */
    pb_send(fb, fkt, 0xC, &o);
}
static void pb_tell(void)                                         /* everything that depends on the contacts */
{
    int i;
    pb_state(0x51, 0xD01); pb_state(0x51, 0xD02); pb_state(0xED, 0xC51);
    for (i = 0; i < 12; i++) if (pb_w[i].fkt) { pb_w[i].from = 0; pb_w[i].n = pb_n; pb_window(i); }
}
/* ---- the Combox's side ---- */
static void pb_ask(void)                                          /* the next part of its list */
{
    unsigned char m[9] = { 1, 1, 0, 0, 0, 0, 0, 0xFF, 0xFF }, open[7] = { 1, 1, 0x04, 0x50, 0, 0, PB_PART };
    if (!pb_src) { link_message(0x51, 0, 0x090, 6, open, 7); return; }
    m[2] = pb_src >> 8; m[3] = pb_src; if (pb_got) { m[4] = 3; m[6] = PB_PART; } link_message(0x51, 0, 0x092, 6, m, 9);
}
static int pb_order(const void *a, const void *b) { return strcasecmp((const char *)((const contact *)a)->name, (const char *)((const contact *)b)->name); }
static void pb_gone(void) { int had = pb_n || pb_loading; pb_n = pb_got = pb_loading = 0; if (had) pb_tell(); }
static void pb_combox(int there)                                  /* the Combox's phone book is on the network, or not (any more) */
{
    static const unsigned char all[3] = { 0, 1, 0 }; static int was;       /* subscribe to everything */
    pthread_mutex_lock(&pb_mx);
    if (there != was) { pb_src = 0; pb_gone(); }
    if (!there && was) { pb_nrec = pb_missed = 0; pb_received(); pb_dialled_from(NULL, 0); }
    if (there && !was) link_message(0x51, 0, 0x001, 0, all, 3);
    was = there;
    pthread_mutex_unlock(&pb_mx);
}
static void pb_from(unsigned fkt, unsigned op, const unsigned char *d, int n)                  /* a message from 51.00 */
{
    const unsigned char *p, *e = d + n, *a, *b; int i, all, first;
    pthread_mutex_lock(&pb_mx);
    if (fkt != 0xC10) { char h[161]; hexs(d, n < 80 ? n : 80, h); logf_("MTP info phonebook: 51.00 %03X op %X %d bytes %s\n", fkt, op, n, h); }
    if (op != 0xC && op != 0xD) ;
    else if (fkt == 0x400) pb_dialled_from(d, n);
    else if (fkt == 0x404 || fkt == 0x40A) pb_calls_from(d, n, fkt == 0x40A);
    else if (fkt == 0x40F && n) { pb_missed = d[0]; send_tel(0x51, 1, 0x40F, 0xC, d, 1); }
    else if (fkt == 0xC00) {                                      /* per list: list16, 00 00, event (1 nothing there, 2 all new), tag16 */
        for (i = 2; i + 7 <= n; i += 7) if (d[i] == 4 && d[i + 1] == 0x50) {
            if (d[i + 4] != 2) { pb_gone(); continue; }
            if (!pb_new) pb_new = malloc(PB_MAX * sizeof *pb_new);
            if (!pb_c) pb_c = malloc(PB_MAX * sizeof *pb_c);
            if (pb_new && pb_c) { pb_loading = 1; pb_got = 0; pb_tell(); pb_ask(); }
        }
    } else if (fkt == 0x090 && op == 0xD && n >= 4) pb_src = d[2] << 8 | d[3];           /* the window; its content comes by itself */
    else if (pb_src && fkt == (unsigned)pb_src && n >= 7 && pb_loading) {
        all = d[3] << 8 | d[4]; first = d[5] << 8 | d[6]; if (all > PB_MAX) all = PB_MAX;
        if (first <= pb_got) {                                    /* the last part begins before what is there: the window stops at the end */
            int had = pb_got;
            for (i = first, p = d + 7; p + 2 < e && pb_got < all && (p[0] << 8 | p[1]) != 0xFFFF; i++) {
                p += 2; if (!(a = pb_text(&p, e)) || p >= e || !(b = pb_text(&p, e))) break;
                if (i < pb_got) continue;
                memset(&pb_new[pb_got], 0, sizeof *pb_new); strncpy((char *)pb_new[pb_got].name, (const char *)a, sizeof pb_new->name - 1); strncpy((char *)pb_new[pb_got++].number, (const char *)b, sizeof pb_new->number - 1);
            }
            if (pb_got < all && pb_got > had) pb_ask();
            else {
                contact *x = pb_c; pb_c = pb_new; pb_new = x; pb_n = pb_got; pb_loading = 0; qsort(pb_c, pb_n, sizeof *pb_c, pb_order);
                logf_("MTP info phonebook: %d contacts of %d\n", pb_n, all); pb_tell();
            }
        }
    }
    pthread_mutex_unlock(&pb_mx);
}
/* ---- HmiMain's side ---- */
static int pb_find(const unsigned char *number)                   /* the same last digits: +49 30 ... and 030 ... are one number */
{
    int i, a, b, k, n = strlen((const char *)number);
    for (i = 0; i < pb_n; i++) {
        a = strlen((const char *)pb_c[i].number); b = n;
        for (k = 0; k < 8 && a > 0 && b > 0 && pb_c[i].number[a - 1] == number[b - 1]; k++) a--, b--;
        if (k == 8 || (k && !a && !b)) return i;
    }
    return -1;
}
static void pb_spell(const unsigned char *d, int n)               /* A-Z search: sender16, window16, what is typed; the window has only the matches then, all with an empty text */
{
    const unsigned char *p = d + 4, *s = pb_text(&p, d + n), *name = NULL; unsigned char valid[64]; int i, w, first = 0, len, same = 0, found = 0, k = 0; out o;
    if (!s) return;
    len = strlen((const char *)s);
    for (i = 0; i < pb_n; i++) if (!strncasecmp((const char *)pb_c[i].name, (const char *)s, len)) {
        if (!found++) { first = i; name = pb_c[i].name; same = strlen((const char *)name); }
        else { int j; for (j = 0; j < same && toupper(name[j]) == toupper(pb_c[i].name[j]); j++) ; same = j; }
    }
    for (i = first; i < first + found; i++) { unsigned char c = toupper(pb_c[i].name[same]); if (c && c < 0x80 && k < 63 && !memchr(valid, c, k)) valid[k++] = c; }
    valid[k] = 0; o.n = 0;                                        /* answer: sender16, the text all matches begin with, the letters that can follow, 1 = only one, tag16, how many16, 0 */
    o1(&o, d[0]); o1(&o, d[1]); o1(&o, 2); for (i = 0; i < (found ? same : len); i++) o1(&o, (found ? name : s)[i]); o1(&o, 0);
    ostr(&o, valid); o1(&o, found == 1); o2(&o, found ? PB_TAG + first : 0xFFFF); o2(&o, found); o1(&o, 0);
    for (w = 0; w < 12; w++) if (found && pb_w[w].fkt == (unsigned)(d[2] << 8 | d[3])) { pb_w[w].from = first; pb_w[w].n = found; pb_w[w].at = 0; pb_window(w); }
    pb_send(0xED, 0xC50, 0xD, &o);
}
static int pb_in(const unsigned char *t, int n)                   /* a telegram for 51.01 or ED.01; 0: not for us */
{
    unsigned fb = t[6], fkt = t[8] << 8 | t[9], op = t[10] & 15; const unsigned char *d = t + 12; int i, w; out o;
    if ((fb != 0x51 && fb != 0xED) || t[7] != 1) return 0;
    n -= 12; o.n = 0;
    pthread_mutex_lock(&pb_mx);
    if (fkt == 0x001 && op == 0 && n >= 3) { for (i = 3; i + 1 < n; i += 2) if (d[0] == 1) pb_state(fb, d[i] << 8 | d[i + 1]); }
    else if (fb == 0xED && fkt == 0x090 && op == 6 && n >= 7) {   /* open: sender16, list16, 0, size16.  Every list has 15 numbers for windows; the car's gives 3 */
        unsigned f = d[2] << 8 | d[3];
        for (w = 0; w < 12 && pb_w[w].fkt; w++) ;
        { unsigned g; for (g = f + 1; g < f + 15; g++) { for (i = 0; i < 12 && pb_w[i].fkt != g; i++) ; if (i == 12) break; } f = g; }
        if (w < 12) {
            pb_w[w].fkt = f; pb_w[w].size = d[5] << 8 | d[6]; pb_w[w].at = pb_w[w].from = 0; pb_w[w].n = pb_n;
            o1(&o, d[0]); o1(&o, d[1]); o2(&o, f); pb_send(fb, fkt, 0xD, &o); pb_windows(); pb_window(w);
        }
    } else if (fb == 0xED && (fkt == 0x091 || fkt == 0x092) && n >= 4) {      /* close, move: sender16, window16; how (0 top, 1 end, 2 up, 3 down, 4 to the tag), steps16, tag16 */
        for (w = 0; w < 12 && pb_w[w].fkt != (unsigned)(d[2] << 8 | d[3]); w++) ;
        if (op == 6) { o1(&o, d[0]); o1(&o, d[1]); if (fkt == 0x091) o2(&o, d[2] << 8 | d[3]); pb_send(fb, fkt, 0xD, &o); }
        if (w < 12 && fkt == 0x091) { pb_w[w].fkt = 0; pb_windows(); }
        else if (w < 12 && n >= 9) {
            int steps = d[5] << 8 | d[6], tag = (d[7] << 8 | d[8]) - PB_TAG - pb_w[w].from, *at = &pb_w[w].at;
            *at = d[4] == 0 ? 0 : d[4] == 1 ? pb_w[w].n : d[4] == 2 ? *at - steps : d[4] == 3 ? *at + steps : tag >= 0 && tag < pb_w[w].n ? tag : pb_w[w].n;
            pb_window(w);
        }
    } else if (fb == 0xED && fkt == 0xC53 && op == 6 && n >= 4) {             /* whose number is it: sender16, text -> sender16, tag16, name, from where (4: a phone) */
        const unsigned char *p = d + 2, *s = pb_text(&p, d + n); i = s ? pb_find(s) : -1;
        o1(&o, d[0]); o1(&o, d[1]);
        if (i < 0) { o2(&o, 0xFFFF); o1(&o, 1); o1(&o, 0); o1(&o, 0xFF); } else { o2(&o, PB_TAG + i); ostr(&o, pb_c[i].name); o1(&o, 4); }
        pb_send(fb, fkt, 0xD, &o);
    } else if (fb == 0xED && fkt == 0xC50 && op == 6 && n >= 6) pb_spell(d, n);
    else if (fb == 0xED && fkt == 0xC04 && op == 6 && n >= 4) { for (i = 0; i < 4; i++) o1(&o, d[i]); o1(&o, 7); pb_send(fb, fkt, 0xD, &o); }      /* a picture: 7, none */
    else if (fb == 0x51 && fkt == 0x40F && op == 0) link_message(0x51, 0, fkt, 0, d, n);      /* the user has seen the missed calls */
    else logf_("MTP info phonebook: not answered: %02X.01 %03X op %X, %d bytes\n", fb, fkt, op, n);
    pthread_mutex_unlock(&pb_mx);
    return 1;
}
