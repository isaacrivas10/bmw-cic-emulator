/* btshm.h -- between cicbt (the stick's Bluetooth, always running) and the app's page (car/apps/bt/bt.c).  RAM only, POSIX shm "/cicbt".
 * No locks: every word has one writer. */
#ifndef BTSHM_H
#define BTSHM_H
#define BTSHM          "/cicbt"
#define BTSHM_MAGIC    0x31435442u      /* "BTC1" */
#define BTSHM_VERSION  1
#define BTSHM_PHONES   8
enum { BTC_NONE = 0, BTC_VISIBLE, BTC_HIDE, BTC_YES, BTC_NO, BTC_FORGET };      /* arg: the code for YES and NO, the phone's number for FORGET */
typedef struct {
    unsigned magic, version, size;
    /* cicbt */
    volatile unsigned pid, beat, gen;           /* gen ++ after anything below changed */
    volatile unsigned state;                    /* 0 no stick, 1 starting, 2 ready, 3 failed */
    volatile unsigned visible_s;                /* seconds left */
    volatile unsigned ask, code;                /* a phone wants to pair: the 6 digits */
    struct { volatile unsigned used, connected; char name[32]; } phone[BTSHM_PHONES];
    volatile unsigned cmd_ack;                  /* the last cmd_seq it has done */
    /* the page */
    volatile unsigned page_beat;
    volatile unsigned cmd, arg, cmd_seq;        /* cmd and arg first, then seq ++ */
} BtShm;
#define BTSHM_VALID(s) ((s)->magic == BTSHM_MAGIC && (s)->version == BTSHM_VERSION && (s)->size == sizeof(BtShm))
#endif
