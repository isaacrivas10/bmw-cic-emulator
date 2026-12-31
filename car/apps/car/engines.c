/* engines.c -- see engines.h */
#include <string.h>
#include "engines.h"
#include "engines_tab.h"

int engine_find(char how, unsigned long id)
{
    int e; const unsigned long *p;
    for (e = 0; e < NENGINES; e++) if (ENGINES[e].how == how) for (p = ENGINES[e].id; *p; p++) if (*p == id) return e;
    return -1;
}
int engine_kwp_id(const unsigned char *a, unsigned n, unsigned long *id)
{
    if (n < 14 || a[0] != 0x5a || a[1] != 0x80) return 0;
    *id = (unsigned long)a[12] << 24 | (unsigned long)a[13] << 16 | (unsigned long)a[10] << 8 | a[11];
    return 1;
}
int engine_ask(int e, const unsigned *did, int n, unsigned char *q, int *at)
{
    int i, k = ENGINES[e].how == 'K' ? 2 : 1;
    if (k == 2) { q[0] = 0x2c; q[1] = 0x10; *at = 2; } else { q[0] = 0x22; *at = 3; n = 1; }
    for (i = 0; i < n; i++) { q[k++] = did[i] >> 8; q[k++] = did[i]; }
    return k;
}
int engine_speed(char how, unsigned long id, unsigned char *q, int *at)
{
    int e = engine_find(how, id); unsigned did;
    if (e < 0) return 0;
    did = ENGINES[e].r[RPM].did;
    return engine_ask(e, &did, 1, q, at);
}
