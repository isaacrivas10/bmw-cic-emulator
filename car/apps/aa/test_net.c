/* test_net.c -- aa_net.c on this computer (test_net.sh): taking a phone, turning a second one away, silence, a phone that reads nothing. */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "aa_net.h"
int cicaa_wireless(int want);
static char last[300]; static void lg(const char *f, ...) { va_list a; va_start(a, f); vsnprintf(last, sizeof last, f, a); va_end(a); printf("   log: %s\n", last); } static void st(const char *s) { (void)s; }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static int knock(void) { struct sockaddr_in a = { 0 }; int s = socket(AF_INET, SOCK_STREAM, 0); a.sin_family = AF_INET; a.sin_port = htons(5288); a.sin_addr.s_addr = inet_addr("127.0.0.1"); if (connect(s, (void *)&a, sizeof a)) { close(s); return -1; } return s; }
#define OK(c) do { printf("%s %s\n", (c) ? "ok  " : "FAIL", #c); } while (0)
int main(void)
{
    aa_transport_t t; unsigned char b[70000] = { 7 }; int p, q, r; double t0; signal(SIGPIPE, SIG_IGN);
    OK(cicaa_wireless(1) == 0); p = knock(); OK(p >= 0); OK(cicaa_wireless(1) == 1);
    aa_net_wait(lg, 1); OK(cicaa_wireless(1) == 0); OK(aa_net_take(lg, st, 1000, &t) == 1);
    write(p, "hello", 5); OK(t.recv(0, b, 100, 1000) == 5 && !memcmp(b, "hello", 5)); OK(t.recv(0, b, 100, 50) == 0); OK(t.send(0, b, 1000) == 1000 && read(p, b, 1000) == 1000);
    q = knock(); OK(cicaa_wireless(1) == 0 && read(q, b, 1) == 0);
    t0 = now(); while ((r = t.recv(0, b, 100, 500)) == 0 && now() - t0 < 30) ; OK(r < 0 && now() - t0 > 14 && now() - t0 < 18);
    t0 = now(); for (r = 0; r < 2000 && t.send(0, b, sizeof b) > 0; r++) ; printf("   took %.1f s after %d blocks\n", now() - t0, r); OK(now() - t0 > 9 && now() - t0 < 25 && strstr(last, "takes nothing"));     /* a phone that reads nothing */
    aa_net_close(); OK(read(p, b, 1) != 5); close(p);
    p = knock(); OK(cicaa_wireless(1) == 1); aa_net_wait(lg, 1); OK(aa_net_take(lg, st, 1000, &t) == 1); close(p); OK(t.recv(0, b, 100, 2000) < 0); t.send(0, b, 1000); usleep(100000); OK(t.send(0, b, 1000) < 0); aa_net_close();
    OK(cicaa_wireless(0) == 0); OK(knock() < 0);
    unlink("wireless.on"); OK(cicaa_wireless(1) == 0 && knock() < 0); return 0;
}
