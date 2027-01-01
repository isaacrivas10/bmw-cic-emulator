/* test_net_phone.c -- TEST ONLY, runs on the unit: the first steps of a phone on Wi-Fi.  test_net_phone SECONDS_SILENT
 * connects to 192.168.50.1:5288, answers the version, looks at the start of the encryption, knocks a second time, then says nothing. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static int knock(void) { struct sockaddr_in a; int s = socket(AF_INET, SOCK_STREAM, 0); memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(5288); a.sin_addr.s_addr = inet_addr("192.168.50.1"); if (connect(s, (struct sockaddr *)&a, sizeof a)) { close(s); return -1; } return s; }
static int get(int s, unsigned char *b, int n, double secs) { double end = now() + secs; int k = 0; while (k < n && now() < end) { fd_set r; struct timeval tv = { 0, 200000 }; int g; FD_ZERO(&r); FD_SET(s, &r); if (select(s + 1, &r, 0, 0, &tv) > 0) { g = recv(s, b + k, n - k, 0); if (g <= 0) return -1; k += g; } } return k; }
int main(int c, char **v)
{
    unsigned char b[4096]; int s, s2, n, len; double t0 = now(), t;
    while ((s = knock()) < 0 && now() - t0 < 60) usleep(500000);
    printf("PHONE connected after %.1f s: %s\n", now() - t0, s < 0 ? "NO" : "yes"); if (s < 0) return 1;
    t = now(); n = get(s, b, 4, 40); len = n == 4 ? b[2] << 8 | b[3] : 0; if (len > 0 && len < 100) n = get(s, b + 4, len, 5); else n = 0;
    printf("PHONE version request: %s after %.1f s (channel %d, message %d)\n", n == len && len >= 6 && b[4] == 0 && b[5] == 1 ? "yes" : "NO", now() - t, b[0], b[4] << 8 | b[5]);
    send(s, "\x00\x03\x00\x08\x00\x02\x00\x01\x00\x07\x00\x00", 12, 0);
    n = get(s, b, 4, 20); len = n == 4 ? b[2] << 8 | b[3] : 0; n = len > 0 && len < 4000 ? get(s, b + 4, len, 5) : 0;
    printf("PHONE start of the encryption: %s (message %d, %d bytes, TLS record %02x)\n", n == len && len > 40 && b[5] == 3 && b[6] == 0x16 ? "yes" : "NO", b[4] << 8 | b[5], len, b[6]);
    s2 = knock(); n = s2 < 0 ? 0 : get(s2, b, 1, 6); printf("PHONE second one turned away: %s\n", n == -1 || s2 < 0 ? "yes" : "NO"); if (s2 >= 0) close(s2);
    t = now(); n = get(s, b, 4096, atoi(v[1])); printf("PHONE silent: the car ended it after %.0f s: %s\n", now() - t, n == -1 ? "yes" : "NO");
    return 0;
}
