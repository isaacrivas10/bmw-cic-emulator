/* engines.h -- the engine computers we can read, one row each (engines.c; made by engines.py from BMW's own tables), and how each is asked.  The row is
 * chosen by what the engine computer says it is; every other one is left alone. */
#ifndef CAR_ENGINES_H
#define CAR_ENGINES_H
#include "values.h"
typedef struct {
    unsigned short did; signed char bytes; double mul, add;      /* BMW's number (0: this engine has no such value), size (negative: signed), factor, offset */
    unsigned short diff; double dmul; unsigned short times;      /* another number, subtracted with its own factor (boost = manifold - outside) or multiplied (power) */
    double lo, hi, warn;                                         /* the scale, when not that of values.h (hi 0) */
    unsigned char at, of, sign;                                  /* at: the answer to 22 did is a block with many values, this one begins at its byte AT (0: not a block);
                                                                  * of: the byte that is its 100 %; sign: the top bit is a minus, the others the amount */
} Read;
/* how: U  UDS, the F-series: 22 number, and lists in F302/F303 (live.c).  id: 22 F1 50's index
 *      K  KWP2000, the diesels of the E-series: 2C 10 number number ... answers all of them at once and leaves nothing in the engine computer, as BMW's own
 *         jobs do (STATUS_MOTORDREHZAHL, STATUS_MESSWERTBLOCK_LESEN).  id: 1A 80's variant and index, 4C53 0050 */
typedef struct { const char *name; char how; const unsigned long *id; const Read *r; } Engine;
extern const Engine ENGINES[];                   /* the first: MSD85, the N63 of an F13 */
extern const int NENGINES;
#define KWP_AT_ONCE 8                            /* numbers in one 2C 10 */
int engine_find(char how, unsigned long id);     /* -1: not one we know */
int engine_kwp_id(const unsigned char *a, unsigned n, unsigned long *id);    /* from the answer to 1A 80; 0: too short */
/* the request for N numbers: its length; *at: where the values begin in the answer.  U: one number only */
int engine_ask(int e, const unsigned *did, int n, unsigned char *q, int *at);
/* the request for the engine speed of the unit that said it is ID, 0: not one we know.  Its answer has two bytes at *at */
int engine_speed(char how, unsigned long id, unsigned char *q, int *at);
#endif
