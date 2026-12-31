/* units.h -- shows the values in the units the user has set in BMW's menu (Settings, Language/Units).  The app reads and records in the units of values.h
 * (and engines.h); only what is shown is converted.  Tested on the Mac: tests/test_units.py */
#ifndef CAR_UNITS_H
#define CAR_UNITS_H
#include "engines.h"
/* BMW's numbers.  0 or one we do not know: as in BASE */
typedef struct { int temp, dist, press, power, torque; } Units;      /* 1 C 2 F; 1 km 2 miles; 1 bar 2 kPa 3 psi; 1 kW 2 hp; 1 Nm 2 lb-ft */
extern Value V[NV];                              /* BASE as shown: unit, scale, orange from, decimals */
extern int engine_now;                           /* the engine whose values and scales V shows; units_set after a change */
extern int units_gen;                            /* counts the changes */
void   units_set(const Units *u);
int    offered(int v);                           /* has this engine the value? */
unsigned long long offered_bits(void);
double shown(int v, double x);                   /* a value of BASE in the unit of V */
int    units_file(const char *dir, Units *u);    /* BMW's saved settings, only read: temp, dist, press.  0: none */
int    units_line(const char *l, Units *u);      /* a line of the message trace: 1 and all five after a change in the menu, else 0 */
int    units_poll(Units *u);                     /* call often, never waits: 1 when the user has changed a unit.  Listens to 127.0.0.1:7331, never sends */
#endif
