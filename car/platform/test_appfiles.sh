#!/bin/sh
# test_appfiles.sh -- appfiles.h on this computer, with the thread sanitizer; about 12 s (it looks every second here)
set -eu
HERE=$(cd "$(dirname "$0")" && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; cd "$T"
cat > t.c <<'C'
#define APPFILES_S 1
#include "appfiles.h"
#include <stdlib.h>
static volatile int calls; static void changed(void) { __sync_fetch_and_add(&calls, 1); }
static int seen(void) { return __sync_fetch_and_add(&calls, 0); }
static int bad, all; static void ok(const char *w, int c) { all++; bad += !c; printf("%s  %s\n", c ? "ok  " : "FAIL", w); }
static void list(char *o, size_t max) { unsigned n, i; const struct appfile *f = appfiles_lock(&n); *o = 0; for (i = 0; i < n; i++) snprintf(o + strlen(o), max - strlen(o), "%s%s%s:%.20s|", f[i].app, f[i].off ? "-" : "", f[i].boot ? "+" : "", f[i].text); appfiles_unlock(); }
static void step(const char *w, const char *cmd, const char *want, int news) { char o[2000]; int c = seen(); if (*cmd && system(cmd)) ok("command", 0); sleep(2); list(o, sizeof o); if (strcmp(o, want)) printf("      got %s\n", o); ok(w, !strcmp(o, want) && seen() == c + news); }
int main(void)
{
    ok("starts", !appfiles_start("apps", "x.conf", changed)); sleep(1);
    step("no directory yet: an empty list, said once", "", "", 0); ok("said", seen() == 1);
    step("two apps, one without the file", "mkdir -p apps/b apps/a apps/none; printf one > apps/b/x.conf; printf two > apps/a/x.conf; : > apps/b/BOOT", "a:two|b+:one|", 1);
    step("nothing new: not said again", "", "a:two|b+:one|", 0);
    step("a file changes, with the same length", "printf six > apps/a/x.conf", "a:six|b+:one|", 1);
    step("switched off", ": > apps/a/DISABLE", "a-:six|b+:one|", 1);
    step("an app goes; a file that is too long; one that is a directory", "rm -r apps/a; mkdir apps/c apps/c/x.conf apps/d; head -c 9000 /dev/zero | tr '\\0' z > apps/d/x.conf", "b+:one|c:|d:zzzzzzzzzzzzzzzzzzzz|", 1);
    printf(bad ? "FAILED: %d of %d\n" : "appfiles: all %2$d checks ok\n", bad, all); return bad != 0;
}
C
cc -g -std=gnu99 -Wall -Wextra -Wno-format-extra-args -fsanitize=thread -I"$HERE" -o t t.c && ./t
