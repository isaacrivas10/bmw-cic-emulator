/* tests/test_car.py: the Car app's read-only sources (car/apps/car/prepare.sh, live.c) on the Mac.  "allow": which first bytes the transport lets through;
 * else stdin: "s N" press row N, "w" wait until idle, "p" print the rows */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include "cicfw/diag.h"
#include "app.h"
#include "transport_moip.h"
#include "live.h"
#include "units.h"
static void nothing(void *c) { (void)c; }
static void snooze(unsigned n) { (void)n; }
int main(int argc, char **argv)
{
    static char row[BD_ROWS_MAX][BD_ROW_MAX]; char l[64]; BdConfig cfg; BdApp *a; int i, n; setvbuf(stdout, 0, _IOLBF, 0);
    { Units u; memset(&u, 0, sizeof u); units_set(&u); }
    if (argc > 1 && !strcmp(argv[1], "allow")) {             /* stdin: TARGET HEX -> 1 let through, 0 refused */
        char h[600]; unsigned to, v; CicFwMoip m; int fd[2];
        if (pipe(fd)) return 1;
        while (scanf("%x %599s", &to, h) == 2) {
            unsigned char q[300]; n = (int)strlen(h) / 2;
            for (i = 0; i < n; i++) { sscanf(h + 2 * i, "%2x", &v); q[i] = (unsigned char)v; }
            memset(&m, 0, sizeof m); m.sock = fd[1]; m.registered = 1; m.tester = 0xf7; m.most_error = 77;
            cicfw_moip_send(&m, to, 0xf7, q, (unsigned)n, cicfw_clock_ms() + 5);
            printf("%d\n", m.most_error != 77);               /* reset only after the check */
        }
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "live")) {              /* stdin: "n ON HUD PAGE" need, "t MS" wait, "g" print, "y 0|1" yield, "r HEX" record */
        Live v; unsigned long long a1, b1;
        live_start();
        while (fgets(l, sizeof l, stdin)) {
            if (sscanf(l, "n %llx %llx %d", &a1, &b1, &i) == 3) live_need(a1, b1, i);
            else if (l[0] == 't') usleep(1000 * atoi(l + 2));
            else if (l[0] == 'y') live_yield(atoi(l + 2));
            else if (sscanf(l, "r %llx", &a1) == 1) live_record(a1);
            else if (l[0] == 'g') {
                static float h[HIST]; live_get(&v);
                if (v.which >= 0 && v.which != engine_now) { Units u; memset(&u, 0, sizeof u); engine_now = v.which; units_set(&u); live_get(&v); }
                printf("{\"which\":\"%s\",\"state\":%d,\"engine\":%lu,\"grouped\":%d,\"rate\":%.1f,\"rec\":%d,\"hist\":%d,\"v\":{", v.which < 0 ? "" : ENGINES[v.which].name, v.state, v.engine, v.grouped, v.rate, v.rec, live_history(0, h));
                for (i = n = 0; i < NV; i++) if (v.now[i] != NOVAL) printf("%s\"%s\":%.3f", n++ ? "," : "", V[i].key, v.now[i]);
                printf("}}\n");
            }
        }
        live_stop();
        return 0;
    }
    memset(&cfg, 0, sizeof cfg); bd_moip_transport(&cfg.transport);
    cfg.refresh = nothing; cfg.sleep_ms = snooze; cfg.data_dir = argv[2]; cfg.catalog_dir = argv[1];
    if (!(a = bd_create(&cfg))) return 1;
    while (fgets(l, sizeof l, stdin)) {
        if (l[0] == 's') bd_select(a, atoi(l + 2));
        else if (l[0] == 'w') { do usleep(20000); while (!bd_idle(a)); }
        else if (l[0] == 'p') { n = bd_rows(a, row, BD_ROWS_MAX); for (i = 0; i < n; i++) printf("%s\n", row[i]); printf("--\n"); }
    }
    bd_destroy(a);
    return 0;
}
