/* live.h -- reads the ticked values of the engine computer while somebody needs them, keeps their last five minutes and records them.
 * One thread, one connection; it steps aside for the fault reader (live_yield). */
#ifndef CAR_LIVE_H
#define CAR_LIVE_H
#include "engines.h"
#define HIST 300                                 /* one point a second */
#define RECS 12                                  /* rec-01.csv .. rec-12.csv; the oldest is written over */
#define NOVAL (-1e9)
enum { L_OFF, L_CONNECTING, L_NO_SERVICE, L_NO_ENGINE, L_OTHER_ENGINE, L_READING, L_PARKED };
typedef struct {
    int state; unsigned long engine;             /* what an engine we do not know says it is */
    int which;                                   /* the engine being read: ENGINES; -1 none so far */
    int grouped; double rate;                    /* several values per answer; readings per second (of the head-up display's values, when they are read more often) */
    double now[NV], hi[NV], lo[NV];              /* NOVAL: none */
    unsigned rec_s, rec_kb; int rec, rec_err;    /* rec: file being written, 0 none */
} Live;
int  live_start(void);
void live_need(unsigned long long shown, unsigned long long hud, int page);  /* bits of V; page: somebody looks at it */
void live_yield(int on);                         /* 1: returns once the connection is closed, and it stays closed until 0 */
void live_get(Live *to);
unsigned live_count(void);                       /* another number after every reading */
int  live_history(int v, float *to);             /* oldest first, HIST at most; NOVAL where there was none */
void live_record(unsigned long long what);       /* 0: stop */
void live_reset(int v);                          /* highest and lowest from now on */
void live_stop(void);
#endif
