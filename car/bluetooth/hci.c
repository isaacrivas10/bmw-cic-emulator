/* hci.c -- the controller: its start (firmware, name, what it is), one command at a time, visible or not. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "bt.h"

enum {
    HCI_RESET = OP(3, 0x03), HCI_EVENT_MASK = OP(3, 0x01), HCI_NAME = OP(3, 0x13), HCI_SCAN = OP(3, 0x1a), HCI_CLASS = OP(3, 0x24),
    HCI_EIR = OP(3, 0x52), HCI_SSP = OP(3, 0x56), HCI_VERSION = OP(4, 0x01), HCI_ADDR = OP(4, 0x09), HCI_BUFFERS = OP(4, 0x05), HCI_LINK_POLICY = OP(2, 0x0f),
    RTL_DOWNLOAD = OP(0x3f, 0x20), RTL_ROM = OP(0x3f, 0x6d)
};
#define PIECE 252                       /* firmware bytes per command */

void bt_say(struct bt *b, const char *fmt, ...)
{
    char t[200]; va_list a;
    va_start(a, fmt); vsnprintf(t, sizeof t, fmt, a); va_end(a);
    if (b->ops.log) b->ops.log(b, t);
}

static void next(struct bt *b)          /* the next waiting command, if none is on its way */
{
    if (b->busy || !b->qn) return;
    b->busy = 1; b->busy_op = b->q[0].p[0] | b->q[0].p[1] << 8; b->busy_t = b->now;
    b->ops.cmd(b, b->q[0].p, b->q[0].len);
}

void bt_cmd(struct bt *b, unsigned op, const void *par, unsigned len)
{
    if (len > 255 || b->qn == BT_QUEUE) { bt_say(b, "command %04x not sent", op); return; }
    b->q[b->qn].p[0] = op; b->q[b->qn].p[1] = op >> 8; b->q[b->qn].p[2] = len;
    if (len) memcpy(b->q[b->qn].p + 3, par, len);
    b->q[b->qn++].len = 3 + len;
    next(b);
}

static void set_state(struct bt *b, int s) { int was = b->state; b->state = s; if ((s == BT_READY) != (was == BT_READY)) clients_state(b, s == BT_READY); if (b->ops.state) b->ops.state(b); }

static void fail(struct bt *b, const char *why)
{
    bt_say(b, "controller: %s", why);
    b->qn = 0; b->busy = 0; b->visible = 0;
    conn_reset(b);
    set_state(b, BT_FAILED);            /* whoever owns the USB part starts it again */
}

static void scan(struct bt *b, int on) { uint8_t v = on; bt_cmd(b, HCI_SCAN, &v, 1); }     /* 2: paired phones can connect, 3: found as well */

static void piece(struct bt *b)         /* the next 252 bytes of patch + settings file */
{
    uint8_t p[1 + PIECE];
    unsigned nr = b->sent / PIECE, n = b->total - b->sent, i;

    if (n > PIECE) n = PIECE;
    p[0] = nr < 0x80 ? nr : (nr - 1) % 0x7f + 1;        /* 0 1 ... 127 1 2 ... : 0 only for the first */
    if (b->sent + n == b->total) p[0] |= 0x80;          /* the last */
    for (i = 0; i < n; i++) {
        unsigned at = b->sent + i;
        p[1 + i] = at >= b->patchlen ? b->cfg[at - b->patchlen] : at >= b->patchlen - 4 ? b->patchver[at - (b->patchlen - 4)] : b->patch[at];
    }
    b->sent += n;
    bt_cmd(b, RTL_DOWNLOAD, p, 1 + n);
}

/* one UUID (high byte first) into the list from START to END, if it is not there yet (low byte first on the air); 1: no room */
static int uuid_in(uint8_t *o, unsigned start, unsigned *end, const uint8_t *u, unsigned size)
{
    unsigned j, n;
    for (j = start; j < *end; j += size) {
        for (n = 0; n < size && o[j + n] == u[size - 1 - n]; n++) { }
        if (n == size) return 0;
    }
    if (*end + size > 240) return 1;
    for (n = 0; n < size; n++) o[(*end)++] = u[size - 1 - n];
    return 0;
}
/* the UUIDs of one length that the services' records name (their first property, services.c), into the response */
static unsigned uuids(struct bt *b, uint8_t *o, unsigned at, unsigned size)
{
    unsigned s, i, k, start = at + 2, end = start; int cut = 0;
    for (s = 0; s < b->svc_n; s++) {
        const uint8_t *r = b->svc[s].rec;
        for (i = 5; i < 5u + r[4]; i += 1 + k) { k = r[i] == 0x19 ? 2 : 16; if (k == size) cut |= uuid_in(o, start, &end, r + i + 1, size); }
        for (i = 0; size == 16 && i < b->svc[s].ns; i++) cut |= uuid_in(o, start, &end, b->svc[s].search[i], 16);
    }
    if (end == start) return at;
    o[at] = end - at - 1; o[at + 1] = (size == 2 ? 3 : 7) - cut;        /* the list: complete, or not */
    return end;
}
/* what a phone reads while it searches: our name and what we offer; set again when that changes */
static void inquiry_response(struct bt *b, int always)
{
    uint8_t e[241];
    unsigned n = strlen(b->name), at;
    memset(e, 0, sizeof e); e[1] = 1 + n; e[2] = 9; memcpy(e + 3, b->name, n);      /* the first byte: no error correction asked */
    at = uuids(b, e, 1 + 2 + n, 16);
    uuids(b, e, at, 2);
    if (!always && (!memcmp(e, b->eir, sizeof e) || b->qn == BT_QUEUE)) return;          /* no room for the command: at the next tick */
    memcpy(b->eir, e, sizeof e); bt_cmd(b, HCI_EIR, e, 241);
}

static void setup(struct bt *b)         /* everything after the firmware */
{
    static const uint8_t mask[8] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x3d };
    static const uint8_t car[3] = { 0x08, 0x04, 0x24 };         /* audio, hands-free device: phones show a car or a headset */
    uint8_t name[248], one = 1;
    unsigned n = strlen(b->name);

    bt_cmd(b, HCI_EVENT_MASK, mask, 8);
    memset(name, 0, sizeof name); memcpy(name, b->name, n); bt_cmd(b, HCI_NAME, name, 248);
    bt_cmd(b, HCI_CLASS, car, 3);
    bt_cmd(b, HCI_SSP, &one, 1);
    inquiry_response(b, 1);
    scan(b, 2);
    bt_cmd(b, HCI_LINK_POLICY, "\x05\x00", 2);       /* may change who leads, may sleep between packets */
    bt_cmd(b, HCI_BUFFERS, NULL, 0);
    bt_cmd(b, HCI_ADDR, NULL, 0);          /* last: its answer makes us ready */
}

static void answer(struct bt *b, unsigned op, const uint8_t *r, unsigned n)     /* r: status and values */
{
    if (n < 1) { fail(b, "an answer without a status"); return; }
    if (b->state != BT_STARTING) { if (r[0]) bt_say(b, "command %04x: error %02x", op, r[0]); return; }
    if (r[0]) { bt_say(b, "command %04x: error %02x", op, r[0]); fail(b, "start failed"); return; }
    switch (op) {
    case HCI_RESET:
        bt_cmd(b, HCI_VERSION, NULL, 0);
        break;
    case HCI_VERSION:
        if (n < 9) { fail(b, "version answer too short"); return; }
        b->hci_rev = r[2] | r[3] << 8; b->lmp_sub = r[7] | r[8] << 8;
        bt_say(b, "controller: Bluetooth version %u, maker %u, revision %04x/%04x", r[1], r[5] | r[6] << 8, b->hci_rev, b->lmp_sub);
        if (b->lmp_sub == 0x8821 && !b->loaded) bt_cmd(b, RTL_ROM, NULL, 0);       /* as it left the factory: it needs the firmware */
        else if (b->lmp_sub == 0x8821) { fail(b, "it did not take the firmware"); return; }
        else setup(b);
        break;
    case RTL_ROM:
        if (n < 2) { fail(b, "ROM answer too short"); return; }
        b->rom = r[1];
        if (rtlfw_find(b->fw, b->fwlen, b->rom, &b->patch, &b->patchlen, b->patchver)) { bt_say(b, "no firmware for ROM version %u in the file", b->rom); fail(b, "start failed"); return; }
        b->total = b->patchlen + b->cfglen; b->sent = 0;
        bt_say(b, "controller: ROM version %u, sending %u bytes of firmware", b->rom, b->total);
        piece(b);
        break;
    case RTL_DOWNLOAD:
        if (b->sent < b->total) piece(b);
        else { b->loaded = 1; bt_cmd(b, HCI_RESET, NULL, 0); }
        break;
    case HCI_BUFFERS:
        if (n < 8) { fail(b, "buffer answer too short"); return; }
        b->acl_len = r[1] | r[2] << 8; b->acl_n = b->acl_free = r[4] | r[5] << 8;
        if (b->acl_len > BT_ACL_MAX) b->acl_len = BT_ACL_MAX;
        if (b->acl_n > 12) b->acl_n = b->acl_free = 12;         /* no more than main.c has buffers for */
        if (b->acl_len < 27 || !b->acl_n) { fail(b, "no packet buffers"); return; }
        break;
    case HCI_ADDR:
        if (n < 7) { fail(b, "address answer too short"); return; }
        memcpy(b->addr, r + 1, 6);
        conn_reset(b);
        set_state(b, BT_READY);
        bt_say(b, "ready; paired phones can connect, nobody can find the CIC until \"make visible\"");
        break;
    }
}

void bt_event(struct bt *b, const uint8_t *e, unsigned len, uint32_t now)
{
    unsigned op;

    b->now = now;
    if (len < 2 || 2u + e[1] > len || b->state == BT_OFF || b->state == BT_FAILED) return;
    len = e[1];
    switch (e[0]) {
    case 0x0e:                          /* command complete: how many it takes, which, status and values */
        if (len < 3) return;
        op = e[3] | e[4] << 8;
        if (!b->busy || op != b->busy_op) return;       /* also "0000": only a count */
        b->busy = 0;
        b->qn--; memmove(b->q, b->q + 1, b->qn * sizeof b->q[0]);
        answer(b, op, e + 5, len - 3);
        next(b);
        break;
    case 0x0f:                          /* command status: status, how many, which */
        if (len < 4) return;
        op = e[4] | e[5] << 8;
        if (!b->busy || op != b->busy_op) return;
        b->busy = 0;
        b->qn--; memmove(b->q, b->q + 1, b->qn * sizeof b->q[0]);
        if (e[2]) answer(b, op, e + 2, 1);
        next(b);
        break;
    default:
        if (b->state == BT_READY) conn_event(b, e[0], e + 2, len);
        break;
    }
}

void bt_init(struct bt *b, const struct bt_ops *ops, const uint8_t *fw, unsigned fwlen, const uint8_t *cfg, unsigned cfglen, const char *name)
{
    memset(b, 0, sizeof *b);
    b->ops = *ops; b->fw = fw; b->fwlen = fwlen; b->cfg = cfg; b->cfglen = cfglen;
    strncpy(b->name, name, BT_NAME_MAX);
}

void bt_start(struct bt *b, uint32_t now)
{
    b->now = now; b->qn = 0; b->busy = 0; b->loaded = 0; b->visible = 0;
    conn_reset(b);
    set_state(b, BT_STARTING);
    bt_cmd(b, HCI_RESET, NULL, 0);
}

void bt_stop(struct bt *b) { b->qn = 0; b->busy = 0; b->visible = 0; conn_reset(b); set_state(b, BT_OFF); }

void bt_make_visible(struct bt *b, unsigned seconds)
{
    if (b->state != BT_READY) return;
    if (seconds) b->visible_end = b->now + seconds * 1000;
    if (!!seconds == b->visible) return;
    b->visible = !!seconds;
    scan(b, seconds ? 3 : 2);
    bt_say(b, seconds ? "visible as \"%s\" for %u s" : "hidden again", b->name, seconds);
    if (b->ops.state) b->ops.state(b);
}

void bt_tick(struct bt *b, uint32_t now)
{
    b->now = now;
    if (b->busy && now - b->busy_t >= BT_CMD_MS) { bt_say(b, "command %04x: no answer", b->busy_op); fail(b, "it stopped answering"); return; }
    if (b->visible && (int32_t)(now - b->visible_end) >= 0) bt_make_visible(b, 0);
    if (b->state == BT_READY) { inquiry_response(b, 0); conn_tick(b); }
}
