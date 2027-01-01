#ifndef AA_NET_H
#define AA_NET_H
#include "aa_core.h"
void aa_net_wait(aa_log_fn lg, int on);
void aa_net_hold(int on);       /* 1: nobody is let in now, a phone is on the cable */
int  aa_net_take(aa_log_fn lg, aa_status_fn st, int ms, aa_transport_t *t);
void aa_net_session(void);
void aa_net_result(int stage);  /* how far a session came; -1: no phone is on the cable */
int  aa_net_bad_cable(void);
void aa_net_close(void);
#endif
