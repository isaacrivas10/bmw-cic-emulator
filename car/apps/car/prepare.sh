#!/bin/sh
# prepare.sh SOURCES OUT -- josemalm32's cic-bmw-diagnostics v0.3.3 + komplett-1.6.2.patch, with a guarded transport, into OUT/src.
# The transport refuses every request, whoever asks, but the five read services, several values of the engine at once (2C, see below) and, only while
# the user's confirmed clearing has it open, "clear the fault memory" (14) to one unit.  Clearing: a report first, never with the engine running.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
rm -rf "$2/src"; mkdir -p "$2/src"
git -C "$1" archive v0.3.3 src third_party/cfw-diag | tar -x -C "$2/src"
patch -s -p1 -d "$2/src" < "$HERE/komplett-1.6.2.patch"
python3 -I - "$2/src" <<'P'
import sys
def edit(path, *changes):
    path = sys.argv[1] + '/' + path
    s = open(path, encoding='utf-8').read()
    for old, new in changes:
        if s.count(old) != 1:
            sys.exit('%s: not exactly once: %s' % (path, old))
        s = s.replace(old, new)
    open(path, 'w', encoding='utf-8').write(s)
path = sys.argv[1] + '/third_party/cfw-diag/moip.c'
s = open(path, encoding='utf-8').read()
if s.count('request_ok(req, n)') != 3:
    sys.exit('moip.c: request_ok is not where it was')
open(path, 'w', encoding='utf-8').write(s.replace('request_ok(req, n)', 'request_ok(target, req, n)'))
edit('third_party/cfw-diag/moip.c',
     ('static int request_ok(const unsigned char *r, unsigned n)', 'int cicfw_clear_open;\nstatic int request_ok(unsigned target, const unsigned char *r, unsigned n)'),
     ('    return cicfw_diag_allowed(r, n) || cicfw_diag_clear_allowed(r, n);',
      '    /* Reading: identification, data by number, fault memory.  No 3E.  14 (clear) only while do_clear() has the connection (allowed by the\n'
      '     * owner on 2026-12-24), whole memory, one unit, never the address of all.  The other exception, allowed by the owner on\n'
      '     * 2026-12-23: the engine computer (12) puts up to eight values into a temporary list in its RAM, F302 or F303 (2C 03 empties it, 2C 01\n'
      '     * fills it with whole values), which 22 then reads in one answer */\n'
      '    if (n && r[0] == 0x14) return cicfw_clear_open && target != 0xdf && target != 0xef && ((n == 3 && r[1] == 0xff && r[2] == 0xff) || (n == 4 && r[1] == 0xff && r[2] == 0xff && r[3] == 0xff));\n'
      '    if (n && r[0] == 0x2c) {\n'
      '        unsigned i;\n'
      '        /* a KWP engine: 2C 10 and up to eight numbers, answered at once, nothing is kept (engines.h) */\n'
      '        if (target == 0x12 && r[1] == 0x10) return n >= 4 && n <= 18 && !(n & 1u);\n'
      '        if (target != 0x12 || n < 4 || r[2] != 0xf3 || (r[3] != 0x02 && r[3] != 0x03)) return 0;\n'
      '        if (r[1] == 0x03) return n == 4;\n'
      '        if (r[1] != 0x01 || n < 8 || n > 36 || n % 4) return 0;\n'
      '        for (i = 4; i < n; i += 4) if (r[i] < 0x40 || r[i] > 0x5f || r[i + 2] != 1 || r[i + 3] < 1 || r[i + 3] > 4) return 0;\n'
      '        return 1;\n'
      '    }\n'
      '    return n && (r[0] == 0x1a || r[0] == 0x22 || r[0] == 0x17 || r[0] == 0x18 || r[0] == 0x19) && cicfw_diag_allowed(r, n);'))
# the gateway the CIC does not list (06/F7 on a 2012 F13) is not asked for an answer when another one we know is listed: 4 s less at every start
edit('third_party/cfw-diag/moip.c',
     ('        reply = probe_route(m);\n', '        if (i < 2u && !(m->models[candidate[i] >> 3] & (1u << (candidate[i] & 7u))) && (m->models[candidate[i ^ 1u] >> 3] & (1u << (candidate[i ^ 1u] & 7u)))) { cicfw_moip_close(m); continue; }\n        reply = probe_route(m);\n'))
edit('src/transport_moip.c',
     ('static int t_open(void *ctx, int allow_clear)', 'extern int cicfw_clear_open;               /* moip.c */\nstatic int t_open(void *ctx, int allow_clear)'),
     ('    (void)ctx; (void)allow_clear;   /* CFW always allows clear-all; app.c gates it */\n', '    (void)ctx; cicfw_clear_open = allow_clear;\n'),
     ('    (void)ctx;\n    if (g_open) cicfw_moip_close(&g_moip);\n', '    (void)ctx; cicfw_clear_open = 0;\n    if (g_open) cicfw_moip_close(&g_moip);\n'))
edit('src/app.c',
     ('#include "app.h"\n', '#include "app.h"\n#include "engines.h"\n'),
     ('contacto dado", "Vehicle stopped, ignition on"));', 'contacto dado", "Vehicle stopped, ignition on, engine off"));'),
     ('    save_report(a, "before-clear.txt");\n    if ((rc = open_transport(a, 1)) != 0) {\n',
      '    {                                                       /* no report, no clearing */\n'
      '        char path[400]; FILE *f; int ok = 0;\n'
      '        snprintf(path, sizeof path, "%s/before-clear.txt", a->cfg.data_dir ? a->cfg.data_dir : ".");\n'
      '        remove(path);\n'
      '        if ((f = fopen(path, "r")) != NULL) fclose(f);              /* an old one that stays would pass for the new one */\n'
      '        else { save_report(a, "before-clear.txt"); if ((f = fopen(path, "r")) != NULL) { ok = fgetc(f) != EOF; fclose(f); } }\n'
      '        if (!ok) { pthread_mutex_lock(&a->mu); cpy(a->msg, sizeof a->msg, T(a, "Nada borrado: no se pudo guardar el informe", "Nothing cleared: the report could not be saved")); pthread_mutex_unlock(&a->mu); return; }\n'
      '    }\n'
      '    if ((rc = open_transport(a, 1)) != 0) {\n'),
     ('    from = which < 0 ? 0u : (unsigned)which; to = which < 0 ? a->n : (unsigned)which + 1u;\n    pthread_mutex_unlock(&a->mu);\n',
      '    from = which < 0 ? 0u : (unsigned)which; to = which < 0 ? a->n : (unsigned)which + 1u;\n'
      '    static unsigned char q[24]; int at = 0, qn = 0;\n'
      '    for (i = 0; i < a->n; i++) {                            /* the engine, if it is one we can ask */\n'
      '        BdEcu *u = &a->ecu[i];\n'
      '        if (u->addr == 0x12 && (qn = engine_speed(u->proto, u->proto == \'K\' ? (u->def ? strtoul(u->def->var, 0, 16) << 16 : 0ul) | u->diag : u->diag, q, &at)) != 0) break;\n'
      '    }\n'
      '    pthread_mutex_unlock(&a->mu);\n'
      '    if (i < a->n) {                                         /* its speed must be 0 */\n'
      '        unsigned char e[512u]; unsigned en = 0, nn = 0;\n'
      '        int r = bd_query(a, 0x12, q, (unsigned)qn, e, &en, &nn, 1500u);\n'
      '        if (r || (int)en < at + 2 || e[at] || e[at + 1]) {\n'
      '            a->cfg.transport.close(a->cfg.transport.ctx);\n'
      '            pthread_mutex_lock(&a->mu);\n'
      '            cpy(a->msg, sizeof a->msg, r || (int)en < at + 2 ? T(a, "Nada borrado: el motor no contesta", "Nothing cleared: no answer from the engine") : T(a, "Nada borrado: motor en marcha", "Nothing cleared: the engine is running"));\n'
      '            pthread_mutex_unlock(&a->mu);\n'
      '            return;\n'
      '        }\n'
      '    }\n'))
P
