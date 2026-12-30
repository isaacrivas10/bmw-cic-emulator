/* fakebt.c -- TEST ONLY, in place of cicbt: a controller with two phones; 6 s after "make visible" a third wants to pair (code 004217). */
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>
#include <sys/mman.h>
#include "../btshm.h"
static volatile int stop; static void on_term(int s) { stop = 1; }
int main(void)
{
    int fd = shm_open(BTSHM, O_RDWR, 0), t = 0, ask_at = 0; unsigned seq; BtShm *h;
    if (fd < 0) return 1;
    h = mmap(0, sizeof *h, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); signal(SIGTERM, on_term);
    h->pid = getpid(); seq = h->cmd_seq; h->state = 2; h->visible_s = h->ask = 0;
    memset((void *)h->phone, 0, sizeof h->phone);
    strcpy(h->phone[0].name, "First phone"); h->phone[0].used = h->phone[0].connected = 1; strcpy(h->phone[2].name, "Second phone, a long name here"); h->phone[2].used = 1; h->gen++;
    while (!stop) {
        h->beat++;
        if (h->cmd_seq != seq) {
            seq = h->cmd_seq; fprintf(stderr, "FAKEBT got %u %u\n", h->cmd, h->cmd == BTC_FORGET ? h->arg : 0);
            if (h->cmd == BTC_VISIBLE) h->visible_s = 180, ask_at = t + 60; if (h->cmd == BTC_HIDE) h->visible_s = 0, ask_at = 0;
            if (h->cmd == BTC_YES || h->cmd == BTC_NO) { if (h->cmd == BTC_YES && h->arg == 4217) { strcpy(h->phone[1].name, "New phone"); h->phone[1].used = h->phone[1].connected = 1; } h->ask = 0; h->visible_s = 0; }
            if (h->cmd == BTC_FORGET) h->phone[h->arg & 7].used = 0;
            h->cmd_ack = seq; h->gen++;
        }
        if (++t % 10 == 0 && h->visible_s) { h->visible_s--; h->gen++; }
        if (ask_at && t == ask_at) { ask_at = 0; h->code = 4217; h->ask = 1; h->gen++; }
        usleep(100000);
    }
    h->state = 0; h->pid = 0; return 0;
}
