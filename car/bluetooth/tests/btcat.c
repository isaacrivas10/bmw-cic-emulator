/* btcat.c -- the smallest program at the Bluetooth driver's entrance, for tests and as an example: btcat "serve NAME", btcat "call 1 serial 1112",
 * btcat events.  What comes is written out, what is typed goes to the device. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/un.h>

int main(int argc, char **argv)
{
    struct sockaddr_un a; char b[2048]; int s, n, in = 1;
    memset(&a, 0, sizeof a); a.sun_family = AF_LOCAL; strcpy(a.sun_path, "/dev/shmem/bluetooth"); a.sun_len = SUN_LEN(&a);
    if (argc != 2) { fprintf(stderr, "btcat \"serve NAME\" | \"call DEVICE serial UUID\" | \"call DEVICE channel PSM\" | events\n"); return 2; }
    if ((s = socket(AF_LOCAL, SOCK_STREAM, 0)) < 0 || connect(s, (struct sockaddr *)&a, sizeof a)) { perror("btcat: /dev/shmem/bluetooth"); return 1; }
    snprintf(b, sizeof b, "%s\n", argv[1]); send(s, b, strlen(b), 0);
    for (;;) {
        fd_set f; FD_ZERO(&f); FD_SET(s, &f); if (in) FD_SET(0, &f);
        if (select(s + 1, &f, NULL, NULL, NULL) < 0) return 1;
        if (FD_ISSET(s, &f)) { if ((n = recv(s, b, sizeof b, 0)) <= 0) return 0; write(1, b, n); }
        if (in && FD_ISSET(0, &f)) { if ((n = read(0, b, sizeof b)) > 0) send(s, b, n, 0); else in = 0; }
    }
}
