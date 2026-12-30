#ifndef AA_NET_H
#define AA_NET_H
#include "aa_core.h"
void aa_net_wait(aa_log_fn lg, int on);
int  aa_net_take(aa_log_fn lg, aa_status_fn st, int ms, aa_transport_t *t);
void aa_net_session(void);
void aa_net_close(void);
#endif
