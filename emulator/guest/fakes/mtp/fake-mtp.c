/* fake-mtp.c -- QNX 6.3.2 stand-in for the MTP server half of CicHighEceUsaSecond
 * (names mtp00-in / mtp00-out), for the CIC QEMU emulator.  Spec: docs/research/emulator/m4-notes/mtp-protocol.md
 * section 6; behaviour and evidence labels: docs/research/emulator/m4-notes/fake-mtp.md.
 *
 *   mtp00-in  : HmiMain -> fake.  One MsgSend = one telegram; reply status 0 + LE int32 = length.
 *   mtp00-out : fake -> HmiMain long-poll.  Client MsgSends 4 bytes (max size); the reply IS the
 *               next downstream telegram (queue first, else a heartbeat request every -H ms).
 *
 * usage: fake-mtp [-n port] [-q queuefile] [-H ms] [-l logfile] [-v] [-i injectfile] [-R rules].. [-S statefile]
 *   -n port   port number in the names (default 0 -> mtp00-in/mtp00-out)
 *   -q file   startup queue, one telegram per line as hex bytes ('#' comments, blanks ignored);
 *             default is the built-in 4 telegram sequence
 *   -H ms     heartbeat interval when idle (default 2000, min 100, max 4000)
 *   -l file   telegram/event log (default stdout)
 *   -v        also log _IO_* messages and pulses
 *   -S file   settings state file, written after every 'set' rule hit (see the rules comment)
 *   -R file   answer rules for FBlocks that have no server in the emulator (format: see load_rules(); used for the Android Auto
 *             video route, docs/research/emulator/aa-notes/aa-route.md, and the CIC settings devices, emulator/guest/fakes/mtp/rules/cic-most.txt).  Up to 4 files, loaded
 *             in order; only the first must exist.  Without -R nothing changes.
 *   -W ms     HMI watchdog model (off by default; the car's value is 30000): the MTP server's heartbeat watchdog
 *             (CicHighEceUsaSecond MTPMgr) + CicHighEceUsaRoot's CMtpStateFSM / CPMtpWrapper::handleWDError reset path.
 *             A decided reset is printed on stderr (console) as 'CIC-IOC-RESET reason=2 (MtpHmi)'; the host (cic) performs it.
 *             See the '-W' section below and docs/research/emulator/m4-notes/watchdog-model.md.
 *   -X ms     -W: CMtpStateFSM WDTimer (car 0xea60 = 60000)
 *   -C file   the coding block Telefon_Telematik_Online.  PHONE_TYPE combox in it: the Combox is part of this car; 'CIC-COMBOX coded' on the
 *             console asks the host for it, and what its function blocks and HmiMain say to each other passes through here ("the Combox")
 *   -N path   -W: the NO_HMI_WATCHDOG flag file (car: /mnt/HBpersistence/NO_HMI_WATCHDOG, absent on this car)
 * SIGUSR1 prints counters; SIGTERM/SIGINT print counters and exit.
 *
 * Log line format (one per telegram, stable):
 *   MTP <in|out> len=<n> type=<t> sub=<s> hex=<aabb..> [decoded fields] t=<ms>
 * Other lines start with "MTP info|err|stat|cfg".
 * Never writes anything except stdout/-l file. No flash, no /dev access.
 */
#include <sys/mman.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#include <pthread.h>
#include <sys/neutrino.h>
#include <sys/iomsg.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/stat.h>
#include <sys/slog.h>
#include <sys/slogcodes.h>

#define MAXTEL 0xFFFF
typedef struct pkt { struct pkt *next; unsigned len; unsigned char d[1]; } pkt_t;

static FILE *g_log;
static pthread_mutex_t g_logmx = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_qmx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_qcv = PTHREAD_COND_INITIALIZER;
static pkt_t *g_qh, *g_qt;
static const char *g_injfile;
static unsigned g_cnt = 0x40, g_c06;
/* number of a controller message, as the car counts: 01..FE, then 01 again (private/captures/dir-seq.log: FD FE 01 02).  HmiMain ignores a
 * message with FF: every 254th knob step or key was lost */
static unsigned char cnt_next(void) { unsigned c = g_cnt; g_cnt = c >= 0xFE ? 1 : c + 1; return (unsigned char)c; }
static unsigned g_hb_ms = 2000;
static int g_verbose, g_port, g_all_fb, g_regsent;
static struct timespec g_t0;

static struct {
    unsigned long in_msgs, in_bytes, in_bad, in_cfg, in_most, in_hb_rsp, in_other;
    unsigned long out_msgs, out_bytes, out_queued, out_hb, polls, poll_bad, reply_fail;
    unsigned long io_connect, io_other, pulses;
} g_c;

static long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (t.tv_sec - g_t0.tv_sec) * 1000L + (t.tv_nsec - g_t0.tv_nsec) / 1000000L;
}

static void logf_(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#include <stdarg.h>
static void logf_(const char *fmt, ...)
{
    va_list ap;
    pthread_mutex_lock(&g_logmx);
    va_start(ap, fmt); vfprintf(g_log, fmt, ap); va_end(ap);
    fflush(g_log);
    pthread_mutex_unlock(&g_logmx);
}

static void hexs(const unsigned char *b, unsigned n, char *o)
{
    static const char *h = "0123456789abcdef";
    unsigned i;
    for (i = 0; i < n; i++) { o[2 * i] = h[b[i] >> 4]; o[2 * i + 1] = h[b[i] & 15]; }
    o[2 * n] = 0;
}

/* decoded fields per spec section 6 */
static void decode(const unsigned char *b, unsigned n, char *o, size_t osz)
{
    unsigned type = n > 2 ? b[2] : 0, sub = n > 3 ? b[3] : 0;
    o[0] = 0;
    switch (type) {
    case 1:
        if (n >= 8) {
            const char *nm = (sub == 0 && b[4] == 5) ? "REG_PROXY" : (sub == 0 && b[4] == 2) ? "REG_STUB" :
                             (sub == 1 && b[4] == 2) ? "DEREG_STUB" : "CFG";
            snprintf(o, osz, "%s sub=%u b4=%02X FB=%02X INST=%02X b7=%02X", nm, sub, b[4], b[5], b[6], b[7]);
        } else snprintf(o, osz, "%s", (n == 4 && sub == 9) ? "type1/sub9" : "CFG short");
        break;
    case 2:
        if (n >= 12) {
            unsigned i; char pl[80]; unsigned pn = n - 12;
            if (pn > 16) pn = 16;
            for (i = 0; i < pn; i++) sprintf(pl + 3 * i, "%02X ", b[12 + i]);
            if (pn) pl[3 * pn - 1] = 0; else pl[0] = 0;
            snprintf(o, osz, "MOST dev=%02X%02X fb=%02X inst=%02X fkt=%02X%02X op=%X flags=%02X payload[%u]=%s%s",
                     b[4], b[5], b[6], b[7], b[8], b[9], b[10] & 15, b[11], n - 12, pl, n - 12 > 16 ? ".." : "");
        } else snprintf(o, osz, "MOST short");
        break;
    case 3: snprintf(o, osz, "SHUTDOWN"); break;
    case 4: if (n >= 6) snprintf(o, osz, "DEVICE_ID %02X%02X", b[4], b[5]); break;
    case 5: snprintf(o, osz, sub == 1 ? "HEARTBEAT_RSP" : "HEARTBEAT_REQ"); break;
    case 7: if (n >= 8) snprintf(o, osz, "REGISTRY_CHANGED nNew=%u nInvalid=%u", (b[4] << 8) | b[5], (b[6] << 8) | b[7]); break;
    case 10: snprintf(o, osz, sub == 1 ? "COMM_STATE OK" : "COMM_STATE NOTOK"); break;
    case 11: if (n >= 6) snprintf(o, osz, "REAL_DEVICE_ID %02X%02X", b[4], b[5]); break;
    default: snprintf(o, osz, "UNKNOWN_TYPE"); break;
    }
}

static void log_tel(const char *dir, const unsigned char *b, unsigned n)
{
    char *hx = (char *)malloc(2 * n + 1);
    char dec[200];
    if (!hx) return;
    hexs(b, n, hx);
    decode(b, n, dec, sizeof dec);
    logf_("MTP %s len=%u type=%u sub=%u hex=%s%s%s t=%ld\n", dir, n, n > 2 ? b[2] : 0, n > 3 ? b[3] : 0,
          hx, dec[0] ? " " : "", dec, now_ms());
    free(hx);
}

/* ---- queue ---- */
static void q_push(const unsigned char *d, unsigned n, int front)
{
    pkt_t *p = (pkt_t *)malloc(sizeof(pkt_t) + n);
    if (!p) return;
    p->len = n; memcpy(p->d, d, n); p->next = NULL;
    pthread_mutex_lock(&g_qmx);
    if (front) { p->next = g_qh; g_qh = p; if (!g_qt) g_qt = p; }
    else { if (g_qt) g_qt->next = p; else g_qh = p; g_qt = p; }
    pthread_cond_signal(&g_qcv);
    pthread_mutex_unlock(&g_qmx);
}

/* pop, waiting up to ms; NULL on timeout */
static pkt_t *q_pop(unsigned ms)
{
    struct timespec ts; pkt_t *p;
    pthread_mutex_lock(&g_qmx);
    if (!g_qh) {
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += ms / 1000; ts.tv_nsec += (long)(ms % 1000) * 1000000L;
        if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
        while (!g_qh) if (pthread_cond_timedwait(&g_qcv, &g_qmx, &ts) == ETIMEDOUT) break;
    }
    p = g_qh;
    if (p) { g_qh = p->next; if (!g_qh) g_qt = NULL; }
    pthread_mutex_unlock(&g_qmx);
    return p;
}

static int hexv(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int validate(const unsigned char *d, unsigned n, const char *what)
{
    if (n < 4 || ((d[0] << 8) | d[1]) != n) {
        logf_("MTP err %s: BE16 length %u != byte count %u (telegram dropped)\n", what, n >= 2 ? (d[0] << 8) | d[1] : 0, n);
        return -1;
    }
    return 0;
}

static int load_queue(const char *path)
{
    FILE *f = fopen(path, "r"); static char line[3 * 4096]; int ln = 0, cnt = 0;   /* the FM station list is 1280 bytes */
    if (!f) { logf_("MTP err cannot open queue file %s: %s\n", path, strerror(errno)); return -1; }
    while (fgets(line, sizeof line, f)) {
        unsigned char b[MAXTEL]; unsigned n = 0; char *p = line; ln++;
        for (;;) {
            int hi, lo;
            while (*p == ' ' || *p == '\t') p++;
            if (!*p || *p == '#' || *p == '\n' || *p == '\r') break;
            hi = hexv(p[0]); lo = hexv(p[1]);
            if (hi < 0 || lo < 0) { logf_("MTP err %s:%d bad hex\n", path, ln); n = 0; break; }
            if (n < sizeof b) b[n++] = (unsigned char)((hi << 4) | lo);
            p += 2;
        }
        if (!n) continue;
        if (validate(b, n, "queue file")) continue;
        q_push(b, n, 0); cnt++;
    }
    fclose(f);
    logf_("MTP cfg queue file %s: %d telegrams\n", path, cnt);
    return 0;
}

static void default_queue(void)
{
    static const unsigned char t0[] = { 0x00, 0x06, 0x0B, 0x00, 0x01, 0x00 };
    static const unsigned char t1[] = { 0x00, 0x06, 0x04, 0x00, 0x01, 0x00 };
    static const unsigned char t2[] = { 0x00, 0x04, 0x0A, 0x01 };
    static const unsigned char t3[] = { 0x00, 0x08, 0x07, 0xDB, 0x00, 0x00, 0x00, 0x00 };
    q_push(t0, sizeof t0, 0); q_push(t1, sizeof t1, 0); q_push(t2, sizeof t2, 0); q_push(t3, sizeof t3, 0);
    logf_("MTP cfg built-in startup queue: 4 telegrams\n");
}

static void stats(const char *why)
{
    logf_("MTP stat (%s) in_msgs=%lu in_bytes=%lu in_bad=%lu in_cfg=%lu in_most=%lu in_hb_rsp=%lu in_other=%lu "
          "polls=%lu poll_bad=%lu out_msgs=%lu out_bytes=%lu out_queued=%lu out_hb=%lu reply_fail=%lu "
          "io_connect=%lu io_other=%lu pulses=%lu t=%ld\n", why,
          g_c.in_msgs, g_c.in_bytes, g_c.in_bad, g_c.in_cfg, g_c.in_most, g_c.in_hb_rsp, g_c.in_other,
          g_c.polls, g_c.poll_bad, g_c.out_msgs, g_c.out_bytes, g_c.out_queued, g_c.out_hb, g_c.reply_fail,
          g_c.io_connect, g_c.io_other, g_c.pulses, now_ms());
}

/* ---- -W: HMI watchdog model (docs/research/emulator/m4-notes/watchdog-model.md).  Only active with -W; without it nothing below runs. ----
 * Second side (CicHighEceUsaSecond CGMTPManager, timer handler 0x825c5f4, ctor 0x825dec0, config vtable 0x994fd48 slot 6 = 0x7530):
 *   one CHBTimer, period 30000 (ms inferred), re-armed every tick.  Armed only after the client's first message
 *   ('MTPMgr::processEvent(): Received first message.', 0x8260d78: mgr+0x264 = 1).  Tick with no request outstanding:
 *   'Watchdog restart (or first start!)', send MT_HEARTBEAT request (0x8264a90), outstanding = 1 (mgr+0x268).  Tick with a request
 *   still outstanding: NoWatchdogFailures = n+1 (property update, 'Watchdog failure %d.'), no new request.  A heartbeat response
 *   clears outstanding (0x8260b74).  A channel DISCONNECT while armed: NoClientDisconnects = n+1, disarm (0x8260cd4).
 * Root side (CicHighEceUsaRoot): CPMtpWrapper::onNoWatchdogFailuresUpdate 0x82f04fc / onNoClientDisconnectsUpdate 0x82f0580
 *   (value != 0) -> CMtpStateFSM::wdError 0x838dc08 / clientDisconnected 0x838d9f0.  States 2 WaitForMTP, 3 FullyOperable
 *   (rdyMTP: 'Channel available'), 4 ClientConnected (regComplete: 'Registration complete'), 5 SingleWatchdogError (entry starts the
 *   0xea60 WDTimer; expiry -> back to 4), 6 MTPError (entry -> CPMtpWrapper::handleWDError 0x82f0720).  wdError: 4->5, 5->6;
 *   clientDisconnected: 4/5->6; anything else 'Not processed in state %s'.  handleWDError: stat(NO_HMI_WATCHDOG) -> 'ignoring',
 *   else 'performing reset!' -> OnOffDevCtrl requestReset(2) -> IPC to the IOC (0x82e96ec / 0x82e95b4) = reset of the unit.
 * Emulator stand-ins (inferred): regComplete = HmiMain's type 1/sub 9 telegram ('00 04 01 09'); the IOC reset = the host's QMP
 * system_reset, requested by the console line 'CIC-IOC-RESET'. */
static unsigned g_wd_tick, g_wd_grace = 60000;
static const char *g_wd_flag = "/mnt/HBpersistence/NO_HMI_WATCHDOG";
static pthread_mutex_t g_wdmx = PTHREAD_MUTEX_INITIALIZER;
static int g_wd_armed, g_wd_outst, g_fsm = 2;
static unsigned g_wd_fail, g_wd_disc;
static long g_fsm_tdl = -1;                       /* WDTimer deadline (now_ms), -1 = stopped */
static const char *fsm_name(int s)
{
    static const char *n[] = { "MtpState_0", "Unloaded_1", "WaitForMTP_0", "FullyOperable_0", "ClientConnected_2", "SingleWatchdogError_4", "MTPError_8" };
    return s >= 0 && s <= 6 ? n[s] : "?";
}
/* one line to the mtp log, the console (stderr, 'CIC-WD ...') and slog; the quoted text is the car's string where one exists */
static void wd_say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void wd_say(const char *fmt, ...)
{
    char b[256]; va_list ap;
    va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    logf_("MTP wd %s t=%ld\n", b, now_ms());
    fprintf(stderr, "CIC-WD %s t=%ld\n", b, now_ms());
    slogf(_SLOG_SETCODE(_SLOGC_TEST, 0), _SLOG_ERROR, "%s", b);
}
static void wrapper_handle_wd_error(void)     /* CPMtpWrapper::handleWDError 0x82f0720 for 'MtpHmi' */
{
    struct stat st;
    if (stat(g_wd_flag, &st) == 0) { wd_say("CPMtpWrapper: MTP 'MtpHmi' watchdog error, ignoring (%s exists)!", g_wd_flag); return; }
    wd_say("CPMtpWrapper: MTP 'MtpHmi' watchdog error, performing reset!");
    wd_say("(core of HmiMain to /mnt/hbdebug/core: not modelled)");
    wd_say("CGOnOffDevCtrl: requestReset = 2");
    fprintf(stderr, "CIC-IOC-RESET reason=2 (MtpHmi) t=%ld\n", now_ms());
}
static void fsm_go(int to)                     /* CMtpStateFSM transition 0x838d8a4: exit action, entry action */
{
    wd_say("CMtpStateFSM: Transition %s --> %s (substates of MtpState_0)", fsm_name(g_fsm), fsm_name(to));
    if (g_fsm == 5) g_fsm_tdl = -1;            /* exit of SingleWatchdogError stops the WDTimer */
    g_fsm = to;
    if (to == 3) wd_say("STRT_MP: PMtpHmiWrapper::FullyOperable");
    if (to == 5) { g_fsm_tdl = now_ms() + g_wd_grace; wd_say("(notify pulse 0xdac to the wrapper; WDTimer %u ms started)", g_wd_grace); }
    if (to == 6) wrapper_handle_wd_error();
}
static void fsm_trigger(const char *trig)      /* called with g_wdmx held */
{
    wd_say("CMtpStateFSM: Trigger %s was called", trig);
    if (!strcmp(trig, "rdyMTP( )") && g_fsm == 2) fsm_go(3);
    else if (!strcmp(trig, "regComplete( )") && g_fsm == 3) fsm_go(4);
    else if (!strcmp(trig, "wdError( )") && (g_fsm == 4 || g_fsm == 5)) fsm_go(g_fsm == 4 ? 5 : 6);
    else if (!strcmp(trig, "clientDisconnected( )") && (g_fsm == 4 || g_fsm == 5)) fsm_go(6);
    else wd_say("CMtpStateFSM: Not processed in state %s", fsm_name(g_fsm));
}
/* hooks from the channel threads */
static void wd_on_attach(void)
{
    if (!g_wd_tick) return;
    pthread_mutex_lock(&g_wdmx);
    wd_say("STRT_MP: MtpHmi::Channel available");
    fsm_trigger("rdyMTP( )");
    pthread_mutex_unlock(&g_wdmx);
}
static void wd_on_in(const unsigned char *d, unsigned n)
{
    if (!g_wd_tick) return;
    pthread_mutex_lock(&g_wdmx);
    if (!g_wd_armed) { g_wd_armed = 1; wd_say("MTPMgr::processEvent(): Received first message."); }
    if (d[2] == 5 && d[3] == 1 && g_wd_outst) { g_wd_outst = 0; wd_say("MTPMgr::traceHeartbeatEvent(): Processed Heartbeat Response Message"); }
    if (d[2] == 1 && d[3] == 9 && n == 4) { wd_say("STRT_MP: MtpHmi::Registration complete"); fsm_trigger("regComplete( )"); }
    pthread_mutex_unlock(&g_wdmx);
}
static void wd_on_pulse(int is_in, int code)
{
    if (!g_wd_tick || code == _PULSE_CODE_UNBLOCK) return;
    pthread_mutex_lock(&g_wdmx);
    wd_say("%s channel pulse code=%d", is_in ? "in" : "out", code);
    if (code == _PULSE_CODE_DISCONNECT) {
        wd_say("MTPMgr::processEvent(): Received ChannelDisconnected message.");
        if (g_wd_armed) {
            g_wd_armed = 0; g_wd_disc++;
            wd_say("MTPMgr::processEvent(): Operation state %d, Number client disconnects %u.", 2, g_wd_disc);
            wd_say("CPMtpWrapper: MTP 'MtpHmi' onNoClientDisconnectsUpdate=%u!", g_wd_disc);
            fsm_trigger("clientDisconnected( )");
        }
        g_wd_outst = 0;
    }
    pthread_mutex_unlock(&g_wdmx);
}
static void *thr_wd(void *arg)
{
    static const unsigned char hb[4] = { 0x00, 0x04, 0x05, 0x00 };
    long next = now_ms() + g_wd_tick; (void)arg;
    for (;;) {
        long t;
        usleep(50000); t = now_ms();
        pthread_mutex_lock(&g_wdmx);
        if (g_fsm_tdl >= 0 && t >= g_fsm_tdl) {            /* onTimerWDTimer 0x838d940: in state 5 back to ClientConnected */
            g_fsm_tdl = -1;
            wd_say("CMtpStateFSM: Timer WDTimer has expired");
            if (g_fsm == 5) fsm_go(4); else wd_say("CMtpStateFSM: Not processed in state %s", fsm_name(g_fsm));
        }
        if (t >= next) {
            next += g_wd_tick;
            if (g_wd_armed && !g_wd_outst) {
                wd_say("MTPMgr::processEvent(CHBTimerEvent): Watchdog restart (or first start!).");
                q_push(hb, sizeof hb, 0); g_wd_outst = 1;
            } else if (g_wd_armed) {
                g_wd_fail++;
                wd_say("MTPMgr::processEvent(CHBTimerEvent): Watchdog failure %u.", g_wd_fail);
                wd_say("CPMtpWrapper: MTP 'MtpHmi' onNoWatchdogFailuresUpdate=%u!", g_wd_fail);
                fsm_trigger("wdError( )");
            }
        }
        pthread_mutex_unlock(&g_wdmx);
    }
    return NULL;
}

/* Classify and run one dispatch round.  Returns the telegram view if ctp holds a non-_IO_ message
 * (data/len valid, caller must reply), else handles pulse/_IO_* via the dispatch layer and returns 0. */
static unsigned char g_bigbuf_in[MAXTEL + 1];

static int next_msg(dispatch_context_t **pctp, int is_in, const unsigned char **data, unsigned *len)
{
    dispatch_context_t *ctp = dispatch_block(*pctp);
    unsigned srclen; unsigned short t;
    *pctp = ctp;
    if (!ctp) return -1;
    if (ctp->resmgr_context.rcvid == 0) {          /* pulse: COIDDEATH / DISCONNECT / UNBLOCK ... handled by dispatch */
        g_c.pulses++;
        if (g_verbose) logf_("MTP info %s pulse code=%d\n", is_in ? "in" : "out", ((struct _pulse *)ctp->resmgr_context.msg)->code);
        wd_on_pulse(is_in, ((struct _pulse *)ctp->resmgr_context.msg)->code);     /* -W only */
        dispatch_handler(ctp);
        return 0;
    }
    srclen = ctp->resmgr_context.info.srcmsglen;
    t = ctp->resmgr_context.msg ? *(unsigned short *)ctp->resmgr_context.msg : 0;
    if (is_in) {
        /* telegram iff BE16 length == message size; _IO_CONNECT starts 00 01 (BE16 = 1) */
        unsigned char *m = (unsigned char *)ctp->resmgr_context.msg;
        int tel = 0;
        if (srclen >= 4 && srclen <= MAXTEL) {
            if (ctp->resmgr_context.info.msglen == srclen) { *data = m; tel = (((m[0] << 8) | m[1]) == srclen); }
            else if (MsgRead(ctp->resmgr_context.rcvid, g_bigbuf_in, srclen, 0) == (int)srclen) {
                *data = g_bigbuf_in; tel = (((g_bigbuf_in[0] << 8) | g_bigbuf_in[1]) == srclen);
            }
        }
        if (tel) { *len = srclen; return 1; }
        if (!(t >= _IO_BASE && t <= _IO_MAX)) {      /* not a resmgr message and not a valid telegram */
            *data = (const unsigned char *)ctp->resmgr_context.msg; *len = srclen > ctp->resmgr_context.info.msglen ? ctp->resmgr_context.info.msglen : srclen;
            return 2;
        }
    } else {
        if (!(t >= _IO_BASE && t <= _IO_MAX)) {      /* poll: 4 byte max-size request */
            *data = (unsigned char *)ctp->resmgr_context.msg; *len = ctp->resmgr_context.info.msglen;
            return 1;
        }
    }
    if (t == _IO_CONNECT) g_c.io_connect++; else g_c.io_other++;
    if (g_verbose) logf_("MTP info %s _IO msg type=0x%04x len=%u\n", is_in ? "in" : "out", t, srclen);
    dispatch_handler(ctp);                            /* resmgr layer answers _IO_CONNECT/_IO_CLOSE/... correctly */
    return 0;
}

/* -A: after HmiMain's registration-complete telegram (00 04 01 09) send COMM OK + a REGISTRY_CHANGED announcing every FBlock
 * 0x01..0xFE, instances 0 and 1 (discovery mode: HmiMain's reaction lists the FBlocks it has proxies for). */
static void post_registration(void)
{
    static const unsigned char ok[] = { 0x00, 0x04, 0x0A, 0x01 };
    unsigned char b[8 + 4 * 2 * 254]; unsigned n = 8, fb, in, key = 1;
    g_regsent = 1;
    for (fb = 1; fb < 0xFF; fb++)
        for (in = 0; in < 2; in++) { b[n] = (unsigned char)fb; b[n + 1] = (unsigned char)in; b[n + 2] = (unsigned char)fb; b[n + 3] = (unsigned char)in; n += 4; key++; }
    b[0] = (unsigned char)(n >> 8); b[1] = (unsigned char)n; b[2] = 7; b[3] = 0xDB;
    b[4] = (unsigned char)((key - 1) >> 8); b[5] = (unsigned char)(key - 1); b[6] = 0; b[7] = 0;
    q_push(ok, sizeof ok, 0); q_push(b, n, 0);
    logf_("MTP info post-registration: COMM OK + REGISTRY(%u entries) queued\n", key - 1);
}


/* ---- -R rules: minimal servers for FBlocks HmiMain talks to that have no counterpart in the emulator ----
 * One rule per line ('#' comments).  FB INST FKT OP are hex, payload tokens hex bytes or H (the request's sender handle = its first
 * two payload bytes) or R (the whole request payload):
 *   stat FB INST FKT PAYLOAD..          Notification.Set (fkt 0x0001 op 0, '01 dev16 fkt16') naming FKT, or a Get (op 1) of FKT ->
 *                                       Status (op C) FKT PAYLOAD
 *   echo FB INST                        Set (op 0) / SetGet (op 2) of any other FKT of FB.INST -> Status (op C) with the same payload
 *   res  FB INST FKT OPIN OPOUT PAYLOAD..  method request FKT with OpType OPIN -> answer OpType OPOUT PAYLOAD
 *                                       (FKT '*' = any FKT without its own res rule)
 *   cm   FB INST                        audio ConnectionMaster: 0x053 BuildSyncConnection / 0x054 RemoveSyncConnection (StartResultAck,
 *                                       payload 'handle16 conn16') keep a set of active connections; each change sends Status 0xC03
 *                                       '00 00' + {conn16, 00} per connection, then ResultAck 'handle16' (order and layout as in
 *                                       private/captures/cic7331-*.log 03:00); Notification.Set of 0xC03 gets the current list
 *   set  FB INST FKTIN FKTOUT PAYLOAD.. Set (op 0) / SetGet (op 2) of FKTIN -> Status (op C) FKTOUT PAYLOAD, where token Pn is byte n of
 *                                       the request payload; the value sent becomes the payload of every 'stat FB INST FKTOUT' rule,
 *                                       so later notifications/Gets report it (a device that keeps a setting, e.g. the CID monitor:
 *                                       MonitorControl 0x410 -> OffsetBrightnessFront 0x4F0, docs/research/emulator/m4-notes/hmi-fidelity.md)
 *   sset FB INST FKTIN FKTOUT PAYLOAD.. as 'set', but the value lives only for this session: no CIC-STATE line, and the stat rules of
 *                                       FKTOUT are left out of the -S file (a property whose server keeps it in RAM in the emulator,
 *                                       e.g. D1.02 UserMonitorControl 0x432, docs/research/emulator/m4-notes/display-off.md)
 * A later 'stat' line for the same FB INST FKT replaces the earlier one (so a state file can be loaded after the defaults).
 * -S file: after every 'set' hit, all 'stat' rules are written to file (rules format) and the changed one is printed on stderr as
 * 'CIC-STATE stat FB INST FKT PAYLOAD..' -- cic keeps those lines on the host and feeds them back as a later -R file at the next boot.
 * Replies use devid 0100 like every other downstream telegram here.  Rule hits are logged as "MTP info rule ...". */
enum { R_STAT = 1, R_ECHO, R_RES, R_CM, R_SET };
static unsigned g_conn[32], g_nconn;
typedef struct { int kind, eph; unsigned fb, inst, fkt, opin, opout, n; short tok[48]; } rule_t;   /* eph: sset (session only) */   /* tok: 0..255 byte, -1 H, -2 R, -16-n Pn */
static rule_t g_rules[128]; static int g_nrules;
static const char *g_statefile;
#define TOK_P(n) (-16 - (n))
static int load_rules(const char *path)
{
    FILE *f = fopen(path, "r"); char line[512]; int ln = 0;
    if (!f) { logf_("MTP err cannot open rules file %s: %s\n", path, strerror(errno)); return -1; }
    while (fgets(line, sizeof line, f) && g_nrules < 128) {
        rule_t r; char *w, *c = strchr(line, '#'); unsigned v[5]; int i, need;
        ln++; if (c) *c = 0;
        memset(&r, 0, sizeof r);
        if (!(w = strtok(line, " \t\r\n"))) continue;
        r.kind = !strcmp(w, "stat") ? R_STAT : !strcmp(w, "echo") ? R_ECHO : !strcmp(w, "res") ? R_RES : !strcmp(w, "cm") ? R_CM :
                 !strcmp(w, "set") || !strcmp(w, "sset") ? R_SET : 0;
        r.eph = !strcmp(w, "sset");
        need = r.kind == R_STAT ? 3 : r.kind == R_ECHO || r.kind == R_CM ? 2 : r.kind == R_RES ? 5 : r.kind == R_SET ? 4 : -1;
        if (need < 0) { logf_("MTP err %s:%d unknown rule '%s'\n", path, ln, w); continue; }
        for (i = 0; i < need; i++) { char *t = strtok(NULL, " \t\r\n"); if (!t) break; v[i] = strcmp(t, "*") ? strtoul(t, NULL, 16) : 0xFFFFFFFFu; }
        if (i < need) { logf_("MTP err %s:%d short rule\n", path, ln); continue; }
        r.fb = v[0]; r.inst = v[1]; if (need > 2) r.fkt = v[2];
        if (r.kind == R_SET) r.opout = v[3];                    /* set: opout holds FKTOUT */
        else if (need > 3) { r.opin = v[3]; r.opout = v[4]; }
        while ((w = strtok(NULL, " \t\r\n")) && r.n < 48)
            r.tok[r.n++] = !strcmp(w, "H") ? -1 : !strcmp(w, "R") ? -2 : (w[0] == 'P' && w[1]) ? TOK_P((short)(strtoul(w + 1, NULL, 10) & 31)) : (short)strtoul(w, NULL, 16);
        if (r.kind == R_STAT) {                                 /* a later stat for the same function replaces the earlier one */
            for (i = 0; i < g_nrules; i++)
                if (g_rules[i].kind == R_STAT && g_rules[i].fb == r.fb && g_rules[i].inst == r.inst && g_rules[i].fkt == r.fkt) break;
            if (i < g_nrules) { g_rules[i] = r; continue; }
        }
        g_rules[g_nrules++] = r;
    }
    fclose(f);
    logf_("MTP cfg rules file %s: %d rules\n", path, g_nrules);
    return 0;
}
static int stat_eph(const rule_t *s)                           /* a stat rule whose value an 'sset' rule owns (not persisted) */
{
    int k;
    for (k = 0; k < g_nrules; k++)
        if (g_rules[k].kind == R_SET && g_rules[k].eph && g_rules[k].fb == s->fb && g_rules[k].inst == s->inst && g_rules[k].opout == s->fkt) return 1;
    return 0;
}
static void send_tel(unsigned fb, unsigned inst, unsigned fkt, unsigned op, const unsigned char *pl, unsigned pn)
{
    unsigned char b[12 + 2048]; unsigned n;
    if (pn > sizeof b - 12) pn = sizeof b - 12;
    n = 12 + pn;
    b[0] = n >> 8; b[1] = n; b[2] = 2; b[3] = 0; b[4] = 1; b[5] = 0; b[6] = fb; b[7] = inst; b[8] = fkt >> 8; b[9] = fkt; b[10] = op; b[11] = 0;
    memcpy(b + 12, pl, pn); q_push(b, n, 0);
}
static void rule_send(const rule_t *r, unsigned fkt, unsigned op, const unsigned char *rq, unsigned rn, const char *why)
{
    unsigned char o[1000]; unsigned n = 0, i;
    for (i = 0; i < r->n && n < sizeof o - 2; i++) {
        if (r->tok[i] == -1) { o[n++] = rn > 0 ? rq[0] : 0; o[n++] = rn > 1 ? rq[1] : 0; }
        else if (r->tok[i] == -2) { unsigned k = rn < sizeof o - n ? rn : sizeof o - n; memcpy(o + n, rq, k); n += k; }
        else if (r->tok[i] <= TOK_P(0)) { unsigned j = (unsigned)(TOK_P(0) - r->tok[i]); o[n++] = j < rn ? rq[j] : 0; }
        else o[n++] = (unsigned char)r->tok[i];
    }
    send_tel(r->fb, r->inst, fkt, op, o, n);
    if (r->kind == R_SET) {                                     /* remember the value: it is the payload of the stat rules of FKTOUT */
        int k; unsigned j; FILE *f;
        for (k = 0; k < g_nrules; k++) {
            rule_t *s = &g_rules[k];
            if (s->kind != R_STAT || s->fb != r->fb || s->inst != r->inst || s->fkt != fkt) continue;
            s->n = n < 48 ? n : 48; for (j = 0; j < s->n; j++) s->tok[j] = o[j];
        }
        if (g_statefile && !r->eph) {                           /* one console line per change: the host side (cic) keeps it */
            char l[200]; int m = snprintf(l, sizeof l, "CIC-STATE stat %02X %02X %03X", r->fb, r->inst, fkt);
            for (j = 0; j < n && m < (int)sizeof l - 4; j++) m += snprintf(l + m, sizeof l - m, " %02X", o[j]);
            fprintf(stderr, "%s\n", l);
        }
        if (g_statefile && !r->eph && (f = fopen(g_statefile, "w"))) {
            fprintf(f, "# fake-mtp settings state (rules format), written after every 'set' hit\n");
            for (k = 0; k < g_nrules; k++) {
                const rule_t *s = &g_rules[k];
                if (s->kind != R_STAT || stat_eph(s)) continue;
                fprintf(f, "stat %02X %02X %03X", s->fb, s->inst, s->fkt);
                for (j = 0; j < s->n; j++) {
                    if (s->tok[j] >= 0) fprintf(f, " %02X", s->tok[j]);
                    else if (s->tok[j] <= TOK_P(0)) fprintf(f, " P%d", TOK_P(0) - s->tok[j]);
                    else fprintf(f, " %s", s->tok[j] == -1 ? "H" : "R");
                }
                fprintf(f, "\n");
            }
            fclose(f);
        }
    }
    logf_("MTP info rule %s: %02X.%02X fkt %03X -> op %X (%u bytes)\n", why, r->fb, r->inst, fkt, op, n);
}
/* The amplifier (22.01), as far as it is here: an output of the CIC is heard while the ConnectionMaster holds a connection from it to the
 * speakers (archive/analysis/most/connections.txt).  QEMU's sound device (0043) has a volume per output, 0 to 65536.  FABSys1, FABSys2 and
 * FABDMB: which connections they belong to is not known yet, so they stay silent.
 * The volume is BMW's CAudioMixer in CicHighEceUsaRoot, which does not run here: one for entertainment, one for navigation, one for speech, one for
 * the telephone; the knob changes the one that is heard, the telephone first, entertainment last.  Entertainment is silent during a call.  How loud a step is, in dB: BMW's own table, from its tuning file
 * for this car with the Hifi speakers (docs/research/SOUND.md).  OURS: the top of the knob (in the car it is coded) is where the table ends, and
 * it starts at 50, 12 dB below it: BMW's highest volume at switching on, 25, is too quiet for a computer. */
#define AMP_PHYS 0x06BFF000u
#define VOL_TOP 62
static const unsigned char vol_db[VOL_TOP + 1] = {                 /* F13_Hifi.bin, at 0x152 */
    0, 1, 7, 12, 15, 18, 21, 24, 28, 31, 33, 35, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56,
    57, 58, 59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70, 71, 72, 73, 74, 75, 76, 77, 78, 79, 80, 81, 82, 83, 84, 85, 86, 87 };
enum { V_ENT, V_NAV, V_SPEECH, V_TEL };
static int g_vol[4] = { 50, 50, 50, 50 }, g_mute;                        /* mute: entertainment only */
static unsigned vol_gain(int kind)
{
    float g = 65536; int i;
    if (!g_vol[kind] || (kind == V_ENT && g_mute)) return 0;
    for (i = vol_db[g_vol[kind]]; i < vol_db[VOL_TOP]; i++) g *= 0.8912509f;        /* 1 dB */
    return g + 0.5f;
}
/* the telephones in the Combox, 50.INST: the connections that ring and talk (connections.txt); they are the speakers' input 3 */
static const struct { unsigned inst, ring, talk; } tels[] = { { 1, 0x65, 0x48 }, { 2, 0x93, 0x90 }, { 3, 0x163, 0x160 } };
static int tel_of(unsigned c) { unsigned i; for (i = 0; i < 3; i++) if (tels[i].ring == c || tels[i].talk == c) return tels[i].inst; return 0; }
static int tel_on(void) { unsigned i; for (i = 0; i < g_nconn; i++) if (tel_of(g_conn[i])) return 1; return 0; }
static void cbx_volume(void);                                      /* the Combox's outputs are at the same amplifier */
static void cbx_source(unsigned conn, int on);                     /* ... and its sources start and stop with their connection */
static void amp(void)
{
    static const struct { unsigned conn, out; int kind; } heard[] = { { 0x58, 0, V_NAV }, { 0x30, 1, V_SPEECH }, { 0x31, 1, V_SPEECH }, { 0x33, 1, V_SPEECH } };
    static volatile unsigned *vol; unsigned v[5] = { 0 }, i, k;
    if (!vol) { void *m = mmap_device_memory(0, 0x1000, PROT_READ | PROT_WRITE | PROT_NOCACHE, 0, AMP_PHYS); if (m == MAP_FAILED) return; vol = m; }
    for (i = 0; i < g_nconn; i++) for (k = 0; k < sizeof heard / sizeof *heard; k++) if (heard[k].conn == g_conn[i]) v[heard[k].out] = vol_gain(heard[k].kind);
    for (i = 0; i < 5; i++) if (vol[i] != v[i]) { vol[i] = v[i]; logf_("MTP info amplifier: output %u volume %u\n", i, v[i]); }
    cbx_volume();
}
static void volume(int steps)
{
    unsigned i; int kind = V_ENT;
    for (i = 0; i < g_nconn; i++) if (g_conn[i] == 0x58) kind = V_NAV; else if (g_conn[i] >= 0x30 && g_conn[i] <= 0x33) { kind = V_SPEECH; break; }
    if (tel_on()) kind = V_TEL;
    if (kind == V_ENT && steps > 0) g_mute = 0;
    g_vol[kind] += steps; if (g_vol[kind] < 0) g_vol[kind] = 0; if (g_vol[kind] > VOL_TOP) g_vol[kind] = VOL_TOP;
    logf_("MTP info volume: %s %d\n", kind == V_ENT ? "entertainment" : kind == V_NAV ? "navigation" : kind == V_TEL ? "telephone" : "speech", g_vol[kind]);
    amp();
}
/* the entertainment sources: the connections to the speakers' input 2 (connections.txt); one takes the place of another */
static int is_ent(unsigned c)
{
    static const unsigned short ent[] = { 0x01, 0x0B, 0x12, 0x20, 0x24, 0x27, 0x28, 0x38, 0x4D, 0x50, 0x53, 0x62, 0x68, 0x6B, 0x77, 0x7D, 0x80, 0x86, 0x9A, 0x9D,
        0xA0, 0xA3, 0xB4, 0xB7, 0xBB, 0xBE, 0xC1, 0xC7, 0xD0, 0xDF, 0xE0, 0xE3, 0xE4, 0xEA, 0xED, 0xF0, 0xF3, 0xF6, 0xF9, 0x100,
        0x109, 0x10C, 0x110, 0x119, 0x11C, 0x124, 0x127, 0x12A, 0x12D, 0x166, 0x169, 0x16C, 0x16F };
    unsigned i;
    for (i = 0; i < sizeof ent / sizeof *ent; i++) if (ent[i] == c) return 1;
    return 0;
}
static void cm_status(unsigned fb, unsigned inst)
{
    unsigned char o[2 + 3 * 32]; unsigned n = 2, i;
    o[0] = o[1] = 0;
    for (i = 0; i < g_nconn; i++) { o[n++] = g_conn[i] >> 8; o[n++] = g_conn[i]; o[n++] = is_ent(g_conn[i]) && tel_on(); }     /* 1: held, as in the car */
    send_tel(fb, inst, 0xC03, 0xC, o, n);
    logf_("MTP info rule cm: %02X.%02X 0xC03 status, %u connection(s)\n", fb, inst, g_nconn);
    {   FILE *f = fopen("/dev/shmem/emu-conn", "w"); unsigned i;     /* for the sound devices (fakes/asound) */
        if (f) { for (i = 0; i < g_nconn; i++) fprintf(f, "%X\n", g_conn[i]); fclose(f); } }
    amp();
}
static int cm_in(unsigned fb, unsigned inst, unsigned fkt, unsigned op, const unsigned char *pl, unsigned pn)
{
    unsigned c, i;
    if (fkt == 0x0001 && op == 0 && pn >= 5) {
        for (i = 3; i + 1 < pn; i += 2) if (((pl[i] << 8) | pl[i + 1]) == 0xC03) { cm_status(fb, inst); return 1; }
        return 0;
    }
    if ((fkt != 0x053 && fkt != 0x054) || op != 6 || pn < 4) return 0;
    c = (pl[2] << 8) | pl[3];
    for (i = 0; i < g_nconn && g_conn[i] != c; i++) ;
    if (fkt == 0x053 && i == g_nconn) {
        if (is_ent(c)) for (i = 0; i < g_nconn; ) if (is_ent(g_conn[i])) { cbx_source(g_conn[i], 0); g_conn[i] = g_conn[--g_nconn]; } else i++;
        if (g_nconn < 32) { g_conn[g_nconn++] = c; cbx_source(c, 1); }
    }
    if (fkt == 0x054 && i < g_nconn) { cbx_source(c, 0); g_conn[i] = g_conn[--g_nconn]; }
    cm_status(fb, inst);
    send_tel(fb, inst, fkt, 0xD, pl, 2);
    logf_("MTP info rule cm: %02X.%02X %s connection %X -> ResultAck\n", fb, inst, fkt == 0x053 ? "build" : "remove", c);
    return 1;
}
static void rules_in(const unsigned char *d, unsigned n)
{
    unsigned fb = d[6], inst = d[7], fkt = (d[8] << 8) | d[9], op = d[10] & 15, pn = n - 12, i; const unsigned char *pl = d + 12;
    int k, hit = 0;
    for (k = 0; k < g_nrules; k++)
        if (g_rules[k].kind == R_CM && g_rules[k].fb == fb && g_rules[k].inst == inst && cm_in(fb, inst, fkt, op, pl, pn)) return;
    for (k = 0; k < g_nrules; k++) {
        const rule_t *r = &g_rules[k];
        if (r->fb != fb || r->inst != inst) continue;
        if (r->kind == R_STAT && fkt == 0x0001 && op == 0 && pn >= 5) {
            for (i = 3; i + 1 < pn; i += 2) if (((pl[i] << 8) | pl[i + 1]) == r->fkt) { rule_send(r, r->fkt, 0xC, pl, 0, "notification"); hit = 1; }
        } else if (r->kind == R_STAT && fkt == r->fkt && op == 1) { rule_send(r, fkt, 0xC, pl, 0, "get"); hit = 1; }
        else if (r->kind == R_RES && fkt == r->fkt && op == r->opin) { rule_send(r, fkt, r->opout, pl, pn, "method"); hit = 1; }
        else if (r->kind == R_SET && fkt == r->fkt && (op == 0 || op == 2)) { rule_send(r, r->opout, 0xC, pl, pn, "set"); hit = 1; }
    }
    if (hit || fkt == 0x0001) return;
    for (k = 0; k < g_nrules; k++) {
        const rule_t *r = &g_rules[k];
        if (r->kind == R_RES && r->fkt == 0xFFFFFFFFu && r->fb == fb && r->inst == inst && op == r->opin) { rule_send(r, fkt, r->opout, pl, pn, "method*"); return; }
    }
    for (k = 0; k < g_nrules; k++) {
        const rule_t *r = &g_rules[k];
        if (r->kind == R_ECHO && r->fb == fb && r->inst == inst && (op == 0 || op == 2)) {
            rule_t e = *r; e.n = 1; e.tok[0] = -2; rule_send(&e, fkt, 0xC, pl, pn, "set-echo"); return;
        }
    }
}

/* ---- mirror state (shadow mode, car/tools/mirror/notes/mirror.md).  The car's MOST statuses (trace port :7331, live or recorded) reach
 * this process from the host bridge emulator/cic/features/mirror_bridge.py through the -i inject file and are the authoritative state for FBlocks
 * that no emulator process serves.  Latest status wins.  Inject commands:
 *   mst FB INST FKT OP HEX     store (OP C = Status only) and queue the telegram to HmiMain as the car's server sent it
 *   mss FB INST FKT HEX        store only (state known before HmiMain is ready)
 *   mrq FB INST FKT REQ        the car's menu just sent this request (op 6, StartResultAck): its reply is on the way
 *   mrp FB INST FKT OP REQ HEX [MS]  the car's reply (OP D = ResultAck, 9 = ErrorAck) to that request, given after MS ms; latest wins
 *   mdump                      log every stored function ('MTP mirror state ...') and the counters
 * HEX is the payload without spaces.  HmiMain's Get (op 1) or Notification.Set (fkt 0x0001 op 0) of a stored function that no 'stat'
 * rule covers is answered with a Status from the store; a stored value also replaces the payload of a matching 'stat' rule (so the
 * rules answer with the car's value).  HmiMain's own op 6 request with the same FB INST FKT and payload REQ gets the car's reply HEX,
 * before any 'res' rule; both are without the 2-byte sender handle in front ('-' = empty), the answer carries the handle of HmiMain's
 * request and comes after the same MS: HmiMain repeats some requests until the state changes (54:00 0xC11, 2 s on the car), and at once
 * would be 300 times a second.  A request that comes after mrq and before its mrp waits for that mrp, at most until MRP_WAIT_MS after
 * mrq: the stored reply is older than the change that made both menus ask (the next track).  FBlock E5 (controller) is never stored: the -i controller model owns it.  Nothing here sends
 * anything anywhere but HmiMain's own mtp00-out queue; without these commands nothing changes. */
#define MST_MAX 512
#define MST_PL 2048                       /* the largest payload seen is 1264 bytes (station list 40:01 0xC02) */
typedef struct { unsigned fb, inst, fkt, n, cap, upd, ans; unsigned char *p; } mst_t;
static mst_t g_mst[MST_MAX]; static int g_nmst;
static unsigned long g_mst_fwd, g_mst_ans, g_mst_drop;
static pthread_mutex_t g_mstmx = PTHREAD_MUTEX_INITIALIZER;      /* guards g_mst and the rules table (rules_in, mst_store) */
static mst_t *mst_find(unsigned fb, unsigned inst, unsigned fkt)
{
    int i;
    for (i = 0; i < g_nmst; i++) if (g_mst[i].fb == fb && g_mst[i].inst == inst && g_mst[i].fkt == fkt) return &g_mst[i];
    return NULL;
}
static int mst_ruled(unsigned fb, unsigned inst, unsigned fkt)
{
    int k;
    for (k = 0; k < g_nrules; k++) if (g_rules[k].kind == R_STAT && g_rules[k].fb == fb && g_rules[k].inst == inst && g_rules[k].fkt == fkt) return 1;
    return 0;
}
static int mst_set(unsigned char **p, unsigned *cap, const unsigned char *d, unsigned n)
{
    if (n > *cap) { unsigned char *q = (unsigned char *)realloc(*p, n); if (!q) return -1; *p = q; *cap = n; }
    if (n) memcpy(*p, d, n);
    return 0;
}
static void mst_store(unsigned fb, unsigned inst, unsigned fkt, const unsigned char *p, unsigned n)
{
    mst_t *m; int k; unsigned j;
    if (fb == 0xE5 || n > MST_PL) { g_mst_drop++; return; }
    pthread_mutex_lock(&g_mstmx);
    m = mst_find(fb, inst, fkt);
    if (!m && g_nmst < MST_MAX) { m = &g_mst[g_nmst++]; memset(m, 0, sizeof *m); m->fb = fb; m->inst = inst; m->fkt = fkt; }
    if (m && !mst_set(&m->p, &m->cap, p, n)) {
        m->n = n; m->upd++;
        for (k = 0; k < g_nrules; k++) {
            rule_t *s = &g_rules[k];
            if (s->kind != R_STAT || s->fb != fb || s->inst != inst || s->fkt != fkt) continue;
            if (n > 48) { logf_("MTP err mirror: %02X.%02X fkt %03X payload %u > 48, stat rule keeps its value\n", fb, inst, fkt, n); continue; }
            s->n = n; for (j = 0; j < n; j++) s->tok[j] = p[j];
            logf_("MTP info mirror: stat rule %02X.%02X fkt %03X now carries the car value\n", fb, inst, fkt);
        }
    } else g_mst_drop++;
    pthread_mutex_unlock(&g_mstmx);
}
/* the car's replies to op 6 requests, one entry per request; a full table reuses the oldest entry */
#define MRP_MAX 256
#define MRP_WAIT_MS 3000
#define MRP_HELD 8
typedef struct { unsigned fb, inst, fkt, op, ms, rn, rcap, n, cap, nheld; long asked; unsigned char *rq, *p; struct { long due; unsigned char h[2]; } held[MRP_HELD]; } mrp_t;   /* op 0 = no reply yet; asked: now_ms() of mrq, -1 = none open */
static mrp_t g_mrp[MRP_MAX]; static unsigned g_nmrp, g_mrpnext;
static mrp_t *mrp_find(unsigned fb, unsigned inst, unsigned fkt, const unsigned char *rq, unsigned rn, int add)
{
    unsigned i; mrp_t *m;
    for (i = 0; i < g_nmrp; i++) {
        m = &g_mrp[i];
        if (m->fb == fb && m->inst == inst && m->fkt == fkt && m->rn == rn && !memcmp(m->rq, rq, rn)) return m;
    }
    if (!add) return NULL;
    if (g_nmrp < MRP_MAX) m = &g_mrp[g_nmrp++]; else { m = &g_mrp[g_mrpnext]; g_mrpnext = (g_mrpnext + 1) % MRP_MAX; }
    m->fb = fb; m->inst = inst; m->fkt = fkt; m->op = 0; m->ms = 0; m->nheld = 0; m->asked = -1; m->rn = 0;
    if (mst_set(&m->rq, &m->rcap, rq, rn)) return NULL;
    m->rn = rn;
    return m;
}
static void mrp_send(mrp_t *m, const unsigned char *handle)
{
    unsigned char o[MST_PL];
    o[0] = handle[0]; o[1] = handle[1]; if (m->n) memcpy(o + 2, m->p, m->n);
    send_tel(m->fb, m->inst, m->fkt, m->op, o, m->n + 2); g_mst_ans++;
    logf_("MTP info mirror answer request %02X.%02X fkt %03X (%u bytes)\n", m->fb, m->inst, m->fkt, m->n + 2);
}
static int mrp_in(const unsigned char *d, unsigned n)                    /* 1 = gets its answer from mrp_due() */
{
    mrp_t *m; long now = now_ms(); int wait;
    if (n < 14 || (d[10] & 15) != 6 || !(m = mrp_find(d[6], d[7], (d[8] << 8) | d[9], d + 14, n - 14, 0))) return 0;
    wait = m->asked >= 0 && now - m->asked < MRP_WAIT_MS;
    if ((!wait && !m->op) || m->nheld == MRP_HELD) return 0;
    m->held[m->nheld].due = wait ? m->asked + MRP_WAIT_MS : now + (long)m->ms;
    memcpy(m->held[m->nheld++].h, d + 12, 2);
    return 1;
}
static void mrp_due(void)                                                /* every INJ_POLL_MS: send the answers whose time has come */
{
    unsigned i, j, k; long now = now_ms();
    pthread_mutex_lock(&g_mstmx);
    for (i = 0; i < g_nmrp; i++) {
        mrp_t *m = &g_mrp[i];
        for (j = k = 0; j < m->nheld; j++)
            if (m->held[j].due > now) m->held[k++] = m->held[j]; else if (m->op) mrp_send(m, m->held[j].h);
        m->nheld = k;
    }
    pthread_mutex_unlock(&g_mstmx);
}
static void mirror_in(const unsigned char *d, unsigned n)
{
    unsigned fb = d[6], inst = d[7], fkt = (d[8] << 8) | d[9], op = d[10] & 15, pn = n - 12, i; const unsigned char *pl = d + 12;
    mst_t *m;
    if (fb == 0xE5) return;
    pthread_mutex_lock(&g_mstmx);
    if (op == 1 && (m = mst_find(fb, inst, fkt)) && !mst_ruled(fb, inst, fkt)) {
        send_tel(fb, inst, fkt, 0xC, m->p, m->n); m->ans++; g_mst_ans++;
        logf_("MTP info mirror answer get %02X.%02X fkt %03X (%u bytes)\n", fb, inst, fkt, m->n);
    } else if (fkt == 0x0001 && op == 0 && pn >= 5) {
        for (i = 3; i + 1 < pn; i += 2) {
            unsigned f = (pl[i] << 8) | pl[i + 1];
            if ((m = mst_find(fb, inst, f)) && !mst_ruled(fb, inst, f)) {
                send_tel(fb, inst, f, 0xC, m->p, m->n); m->ans++; g_mst_ans++;
                logf_("MTP info mirror answer notification %02X.%02X fkt %03X (%u bytes)\n", fb, inst, f, m->n);
            }
        }
    }
    pthread_mutex_unlock(&g_mstmx);
}
static unsigned mst_hex(const char *t, unsigned char *o, unsigned cap)
{
    unsigned n = 0;
    while (t && t[0] && t[1] && n < cap) {
        int hi = hexv(t[0]), lo = hexv(t[1]);
        if (hi < 0 || lo < 0) break;
        o[n++] = (unsigned char)((hi << 4) | lo); t += 2;
    }
    return n;
}
static void mrp_cmd(int reply)                           /* mrq (reply 0) | mrp (reply 1); the rest of the line via strtok(NULL) */
{
    unsigned char rq[MST_PL], p[MST_PL]; unsigned v[4] = { 0, 0, 0, 0 }, i, k = reply ? 4 : 3, rn, n; char *t; mrp_t *m;
    for (i = 0; i < k; i++) { if (!(t = strtok(NULL, " \t\r\n"))) { logf_("MTP err mirror: short request/reply\n"); return; } v[i] = strtoul(t, NULL, 16); }
    rn = mst_hex(strtok(NULL, " \t\r\n"), rq, sizeof rq);
    n = reply ? mst_hex(strtok(NULL, " \t\r\n"), p, sizeof p - 2) : 0;
    t = reply ? strtok(NULL, " \t\r\n") : NULL;
    pthread_mutex_lock(&g_mstmx);
    if (!(m = mrp_find(v[0], v[1], v[2], rq, rn, 1))) g_mst_drop++;
    else if (!reply) m->asked = now_ms();
    else if (mst_set(&m->p, &m->cap, p, n)) g_mst_drop++;
    else {
        if (m->asked >= 0) for (i = 0; i < m->nheld; i++) m->held[i].due = 0;     /* they waited for this reply */
        m->n = n; m->op = v[3] & 15; m->ms = t ? strtoul(t, NULL, 10) : 0; m->asked = -1;
    }
    pthread_mutex_unlock(&g_mstmx);
}
/* the clock: every second the value a new subscriber gets, sent as often as in the car.  While a car's own comes (mirror) this one is quiet */
#include "../clock.h"
static long g_carclock = -1;
static void *thr_clock(void *arg)
{
    unsigned char v[11]; unsigned t, sent = 0; (void)arg;
    for (;; usleep(200000)) {
        if (g_carclock >= 0 && now_ms() - g_carclock < 60000) continue;
        if (!(t = clock_message(v))) return NULL;
        mst_store(0xE0, 0, 0x515, v, sizeof v);
        if (t / CLOCK_EVERY != sent) { sent = t / CLOCK_EVERY; send_tel(0xE0, 0, 0x515, 0xC, v, sizeof v); }
    }
}
static void mirror_cmd(const char *w)                    /* w = mst | mss | mdump; the rest of the line via strtok(NULL) */
{
    unsigned char p[MST_PL]; unsigned v[4] = { 0, 0, 0, 0xC }, n, i, k = !strcmp(w, "mst") ? 4 : 3; char *t;
    if (!strcmp(w, "mdump")) {
        int j;
        pthread_mutex_lock(&g_mstmx);
        for (j = 0; j < g_nmst; j++) {
            char hx[2 * MST_PL + 1]; hexs(g_mst[j].p, g_mst[j].n, hx);
            logf_("MTP mirror state %02X %02X %03X %s upd=%u ans=%u\n", g_mst[j].fb, g_mst[j].inst, g_mst[j].fkt, hx, g_mst[j].upd, g_mst[j].ans);
        }
        logf_("MTP mirror stat functions=%d forwarded=%lu answered=%lu dropped=%lu replies=%u t=%ld\n", g_nmst, g_mst_fwd, g_mst_ans, g_mst_drop, g_nmrp, now_ms());
        pthread_mutex_unlock(&g_mstmx);
        return;
    }
    for (i = 0; i < k; i++) { if (!(t = strtok(NULL, " \t\r\n"))) { logf_("MTP err mirror: short %s\n", w); return; } v[i] = strtoul(t, NULL, 16); }
    if (k == 3) v[3] = 0xC;
    t = strtok(NULL, " \t\r\n");
    n = mst_hex(t, p, sizeof p);
    if (v[0] == 0xE0 && v[2] == 0x515) g_carclock = now_ms();
    if (v[3] == 0xC) mst_store(v[0] & 255, v[1] & 255, v[2] & 0xFFFF, p, n);
    if (k == 4) { send_tel(v[0] & 255, v[1] & 255, v[2] & 0xFFFF, v[3] & 15, p, n); g_mst_fwd++; }
}

/* ---- the Combox (-C): another emulated unit on the network, running its own software (docs/research/COMBOX-EMULATION.md), reached through
 * most-link.h.  Its function blocks (it says which) get HmiMain's messages, and no rule here answers for them; what they send goes to HmiMain.
 * HmiMain only asks who is in the registry (02.00 0xA01): the last one given to it (inject `hex`) is kept, and given again with the Combox's
 * blocks each time they change, as the car's NetworkMaster does when a device comes or goes.  The network driver's own message about it
 * (type 7: new and gone blocks) makes HmiMain subscribe again, without which it stays deaf to a Combox that has started anew. ---- */
#include "../most-link.h"
#define CBX_DEV 0x60                                              /* its place in the registry's device numbers (01 60), free there */
static pthread_mutex_t g_cbxmx = PTHREAD_MUTEX_INITIALIZER;
static int g_combox, g_ncbx, g_nreg, g_cbxvol = -1, g_telvol = -1; static unsigned char g_cbx[64][2], g_reg[2048];
static int cbx_has(unsigned fb, unsigned inst)
{
    int i, r = 0;
    pthread_mutex_lock(&g_cbxmx);
    for (i = 0; i < g_ncbx; i++) if (g_cbx[i][0] == fb && g_cbx[i][1] == inst) r = 1;
    pthread_mutex_unlock(&g_cbxmx);
    return r;
}
/* Bluetooth music (connection 0xC7) comes from the Combox's outputs AuxOut and Aux2Out (numbers 5 and 7 of QEMU's sound device), which play for
 * its media player; ringing and the other end of a call from its MicOut (6).  The ConnectionMaster starts a source as MOST has it: Allocate, and
 * when that is done SourceActivity on (PROVEN-EMU: the Combox does both; the second one sent at once is lost). */
static void cbx_volume(void)
{
    char l[32]; unsigned i; int v = 0, tel = tel_on() ? vol_gain(V_TEL) : 0;
    for (i = 0; i < g_nconn; i++) if (g_conn[i] == 0xC7 && !tel_on()) v = vol_gain(V_ENT);
    if (!g_combox || !link_up()) return;
    if (v != g_cbxvol) { g_cbxvol = v; link_send(l, sprintf(l, "V 5 %X\n", v)); link_send(l, sprintf(l, "V 7 %X\n", v)); }
    if (tel != g_telvol) { g_telvol = tel; link_send(l, sprintf(l, "V 6 %X\n", tel)); }
}
static void cbx_source(unsigned conn, int on)
{
    static const unsigned char act[2] = { 1, 2 }, off[2] = { 1, 0 };
    unsigned inst = conn == 0xC7 ? 0x0E : tel_of(conn), fb = conn == 0xC7 ? 0x24 : 0x50;
    if (!inst || !g_combox || !cbx_has(fb, inst)) return;
    logf_("MTP info combox: source %02X.%02X %s\n", fb, inst, on == 2 ? "on" : on ? "allocated" : "off");
    if (on == 2) link_message(fb, inst, 0x103, 2, act, 2);
    else if (on) link_message(fb, inst, 0x101, 2, act, 1);
    else { link_message(fb, inst, 0x103, 2, off, 2); link_message(fb, inst, 0x102, 2, off, 1); }
}
/* The connections of a call.  The HMI does not ask for them: the CIC's main program makes them when the state of the call changes (car recording
 * 2026-12-22: 1 rings and 3 dials, the connection for ringing; 2 talks, the one for the call; 0 none), and the music is held as long.  Both are one source of
 * the Combox, which stays allocated from the first to the last; with it the Combox takes its microphones and the Bluetooth chip into use */
static void tel_state(unsigned inst, int state)
{
    unsigned t, i, k, had = 0, c;
    for (t = 0; t < 3 && tels[t].inst != inst; t++) ;
    if (t == 3) return;
    c = state == 2 ? tels[t].talk : state == 1 || state == 3 ? tels[t].ring : 0;
    pthread_mutex_lock(&g_mstmx);
    for (i = 0; i < g_nconn && g_conn[i] != c; i++) ;
    if (i == g_nconn || !c) {
        for (i = k = 0; i < g_nconn; i++) if (tel_of(g_conn[i]) == (int)inst) had = g_conn[i]; else g_conn[k++] = g_conn[i];
        g_nconn = k;
        if (c && g_nconn < 32) g_conn[g_nconn++] = c;
        if (c && !had) cbx_source(c, 1);
        if (!c && had) cbx_source(had, 0);
        if (c != had) { logf_("MTP info combox: call state %d, connection %X\n", state, c); cm_status(3, 0); }
    }
    pthread_mutex_unlock(&g_mstmx);
}
static void cbx_registry(void)                                   /* the registry, the Combox's blocks, and the CIC's phone book */
{
    static const unsigned char pb[8] = { 1, CBX_DEV - 2, 0x51, 1, 1, CBX_DEV - 1, 0xED, 1 };
    unsigned char o[2048]; int n = 0, i;
    memcpy(o, pb, n = sizeof pb);
    pthread_mutex_lock(&g_cbxmx);
    for (i = 0; i + 3 < g_nreg; i += 4) if (g_reg[i + 2] != 0x50) { memcpy(o + n, g_reg + i, 4); n += 4; }       /* 50.02 in it stands in for a phone module in runs without a Combox */
    for (i = 0; i < g_ncbx && n + 4 <= (int)sizeof o; i++) { o[n++] = 1; o[n++] = CBX_DEV; o[n++] = g_cbx[i][0]; o[n++] = g_cbx[i][1]; }
    pthread_mutex_unlock(&g_cbxmx);
    send_tel(2, 0, 0xA01, 0xC, o, n);
}
#include "phonebook.h"
static void cbx_changed(unsigned char (*was)[2], int nwas)       /* type 7: length16, 7, DB, new16, gone16, number16, block */
{
    int i, k, turn;
    for (turn = 0; turn < 2; turn++) {                           /* the new ones, then the gone ones; one telegram each */
        unsigned char (*x)[2] = turn ? was : g_cbx, (*y)[2] = turn ? g_cbx : was; int nx = turn ? nwas : g_ncbx, ny = turn ? g_ncbx : nwas;
        for (i = 0; i < nx; i++) {
            unsigned char b[12] = { 0, 12, 7, 0xDB, 0, !turn, 0, turn, 1, CBX_DEV + i, x[i][0], x[i][1] };
            for (k = 0; k < ny && memcmp(x[i], y[k], 2); k++) ;
            if (k == ny) q_push(b, sizeof b, 0);
        }
    }
}
static void cbx_line(char *l)
{
    static unsigned char d[2048], was[64][2]; static char hex[4100]; unsigned fb, inst, fkt, op, g; int n = 0, nwas = g_ncbx; char *t;
    if (*l == 'M' && sscanf(l, "M %x %x %x %x %4099s", &fb, &inst, &fkt, &op, hex) == 5) {
        if ((fb == 0x24 || fb == 0x50) && fkt >= 0x101 && fkt <= 0x103) {           /* the answers to the ConnectionMaster, not for the HMI */
            unsigned i;
            logf_("MTP info combox: source %02X.%02X, %03X -> op %X %s\n", fb, inst, fkt, op, hex);
            if (fkt == 0x101 && op == 0xC) for (i = 0; i < g_nconn; i++) if (fb == 0x24 ? g_conn[i] == 0xC7 : tel_of(g_conn[i]) == (int)inst) { cbx_source(g_conn[i], 2); break; }
            return;
        }
        if (fb == 0x51) { pb_from(fkt, op, d, link_hex(hex, d, sizeof d)); return; }      /* its phone book: the HMI has the CIC's */
        if (fb == 0x50 && fkt == 0x253 && op == 0xC && link_hex(hex, d, sizeof d) >= 3) tel_state(inst, d[2]);
        send_tel(fb, inst, fkt, op, d, link_hex(hex, d, sizeof d)); return; }
    if (*l != 'G') return;
    g_cbxvol = g_telvol = -1;
    memcpy(was, g_cbx, sizeof was);
    pthread_mutex_lock(&g_cbxmx);
    for (t = strtok(l + 1, " "); t && n < 64; t = strtok(NULL, " ")) if (sscanf(t, "%x", &g) == 1) { g_cbx[n][0] = g >> 8; g_cbx[n++][1] = g; }
    g_ncbx = n;
    pthread_mutex_unlock(&g_cbxmx);
    logf_("MTP info combox: %d function blocks t=%ld\n", n, now_ms());
    { unsigned t; for (t = 0; t < 3; t++) if (!cbx_has(0x50, tels[t].inst)) tel_state(tels[t].inst, 0); }      /* a call does not outlive its telephone */
    cbx_volume();
    pb_combox(cbx_has(0x51, 0));
    if (g_nreg) { static const unsigned char ok = 2; cbx_changed(was, nwas); cbx_registry(); send_tel(2, 0, 0xA00, 0xC, &ok, 1); }
}
static void cbx_up(void) { link_send("H\n", 2); }
static void *thr_cbx(void *arg)
{
    int was = 0; (void)arg;
    for (;; usleep(5000)) {
        link_poll(cbx_line, cbx_up);
        if (was && !link_up()) { char none[] = "G"; cbx_line(none); }      /* it is gone */
        was = link_up();
    }
    return NULL;
}
static void cbx_start(const char *coding)                        /* byte 0 of the block = PHONE_TYPE, 6 = combox (coding-review.md) */
{
    FILE *f = fopen(coding, "rb"); int v = f ? fgetc(f) : -1; pthread_t t;
    if (f) fclose(f);
    g_combox = v == 6 && !link_open();
    fprintf(stderr, "CIC-COMBOX %s\n", g_combox ? "coded" : v == 6 ? "coded, but this machine has no link" : "not coded");
    if (g_combox) pthread_create(&t, NULL, thr_cbx, NULL);
}

static unsigned g_pos = 0x8000;   /* knob position; replaced by the start position of each C30 config */
static void send_most(unsigned fb, unsigned inst, unsigned fkt, const unsigned char *pl, unsigned pn);
static void *thr_in(void *arg)
{
    dispatch_context_t *ctp = (dispatch_context_t *)arg;
    for (;;) {
        const unsigned char *d = NULL; unsigned n = 0; int r = next_msg(&ctp, 1, &d, &n);
        if (r < 0) { logf_("MTP err in: dispatch_block: %s\n", strerror(errno)); return NULL; }
        if (r == 0) continue;
        if (r == 2) {
            int32_t z = 0;
            g_c.in_bad++;
            logf_("MTP err in: malformed message (%u bytes, not a valid telegram, not _IO_*) -> reply -1\n", n);
            MsgReply(ctp->resmgr_context.rcvid, -1, &z, 4);
            continue;
        }
        g_c.in_msgs++; g_c.in_bytes += n;
        log_tel("in", d, n);
        wd_on_in(d, n);                                                         /* -W only */
        if (d[2] == 1 && d[3] == 9 && n == 4 && g_all_fb && !g_regsent) post_registration();
        if (g_combox && d[2] == 2 && n >= 12 && cbx_has(d[6], d[7])) link_message(d[6], d[7], (d[8] << 8) | d[9], d[10] & 15, d + 12, n - 12);
        else if (g_combox && d[2] == 2 && n >= 12 && pb_in(d, n)) ;
        else if ((g_nrules || g_nmrp) && d[2] == 2 && n >= 12) { pthread_mutex_lock(&g_mstmx); if (!mrp_in(d, n)) rules_in(d, n); pthread_mutex_unlock(&g_mstmx); }
        if (g_nmst && d[2] == 2 && n >= 12) mirror_in(d, n);                   /* mirror state (shadow mode) */
        if (g_injfile && d[2] == 2 && n >= 21 && d[6] == 0xE5 && d[7] == 1 && (d[10] & 15) == 0 &&
            (((d[8] << 8) | d[9]) == 0xC30 || ((d[8] << 8) | d[9]) == 0xC31)) {
            /* ZBE config handshake (captures: HMI=>E5:01 0xC30 op0 '1D 01 cnt ..' -> E5:01=>HMI 0xC30 opC '01 1D cnt 00', same cnt) */
            unsigned char p[4] = { 0x01, 0x1D, d[14], 0x00 };
            send_most(0xE5, 1, (d[8] << 8) | d[9], p, 4);
            /* RotaryEncoderConfig carries the start position s (payload '1D 01 h m 00 00 sHi sLo 1E'; HmiMain trace
             * '(ePU, h, #d, s, o, id)=(1, h, 0, 32767, 0, 0)').  The car's ZBE restarts counting from s: capture cic7331-run.log has
             * position 0x800C before a config with s=0x7FFF and 0x8000 for the first detent after it.  Keeping our own 0x8000 base made
             * the first detent 0x8001 = two steps from s (M5 'rot 1 moves two rows'). */
            if (((d[8] << 8) | d[9]) == 0xC30) { g_pos = (d[18] << 8) | d[19]; logf_("MTP info C30 config: position base %04X\n", g_pos); }
        }
        if (g_injfile && d[2] == 2 && n >= 17 && d[6] == 0xE5 && ((d[8] << 8) | d[9]) == 0x0001 && (d[10] & 15) == 0) {
            /* Notification.Set (payload '01 01 00 <fkt16>'): server answers with the current STATUS of that function (neutral values from
             * captures: C10 current position, C20 released, C30 ack, E5:0F C06 counter) */
            unsigned f = (d[15] << 8) | d[16]; unsigned char p[7];
            p[0] = 1; p[1] = 0x1D; p[2] = cnt_next();
            if (d[7] == 1 && f == 0xC10) { p[3] = g_pos >> 8; p[4] = g_pos & 255; p[5] = 0x1E; p[6] = 0; send_most(0xE5, 1, f, p, 7); }
            else if (d[7] == 1 && f == 0xC20) { p[3] = 0; p[4] = 0; p[5] = 0x1E; p[6] = 1; send_most(0xE5, 1, f, p, 7); }
            else if (d[7] == 1 && f == 0xC30) { p[3] = 0; send_most(0xE5, 1, f, p, 4); }
            else if (d[7] == 0x0F && f == 0xC06) { p[0] = 1; p[1] = 0x0A; p[3] = 1; send_most(0xE5, 0x0F, f, p, 4); g_c06 = 1; }
        }
        switch (d[2]) {
        case 1: g_c.in_cfg++; break;
        case 2: g_c.in_most++; break;
        case 5: if (d[3] == 1) g_c.in_hb_rsp++; else g_c.in_other++; break;
        default: g_c.in_other++; break;
        }
        {   int32_t rl = (int32_t)n;
            if (MsgReply(ctp->resmgr_context.rcvid, 0, &rl, 4) == -1) { g_c.reply_fail++; logf_("MTP err in: MsgReply: %s\n", strerror(errno)); }
        }
    }
}

static void *thr_out(void *arg)
{
    dispatch_context_t *ctp = (dispatch_context_t *)arg;
    static const unsigned char hb[4] = { 0x00, 0x04, 0x05, 0x00 };
    for (;;) {
        const unsigned char *d = NULL; unsigned n = 0, cap = 0x10000; int r = next_msg(&ctp, 0, &d, &n);
        pkt_t *p; const unsigned char *out; unsigned olen; int is_hb = 0, rcvid;
        if (r < 0) { logf_("MTP err out: dispatch_block: %s\n", strerror(errno)); return NULL; }
        if (r == 0) continue;
        rcvid = ctp->resmgr_context.rcvid;
        g_c.polls++;
        if (n >= 4) { memcpy(&cap, d, 4); if (!cap || cap > 0x10000) cap = 0x10000; }
        else { g_c.poll_bad++; logf_("MTP err out: poll of %u bytes (<4)\n", n); }
        p = q_pop(g_hb_ms);
        if (p) { out = p->d; olen = p->len; } else { out = hb; olen = 4; is_hb = 1; }
        if (olen > cap) { logf_("MTP err out: telegram %u > poll cap %u, dropped\n", olen, cap); MsgError(rcvid, EMSGSIZE); free(p); continue; }
        log_tel("out", out, olen);
        if (MsgReply(rcvid, 0, out, olen) == -1) {
            g_c.reply_fail++;
            logf_("MTP err out: MsgReply: %s%s\n", strerror(errno), p ? " (telegram re-queued)" : "");
            if (p) q_push(p->d, p->len, 1);
        } else {
            g_c.out_msgs++; g_c.out_bytes += olen;
            if (is_hb) g_c.out_hb++; else g_c.out_queued++;
        }
        free(p);
    }
}


/* ---- input injection (M5): tail a command file, queue controller telegrams downstream ----
 * File (-i path) is polled every INJ_POLL_MS (10 ms) for appended lines; each line is one command:
 *   vol STEPS | mute (the volume knob)
 *   conn HEX [off] (a sound connection of 03.00, held or given back)
 *   rot N | press | release | click | pad up|right|down|left | pad0 | key K | hex AA BB.. | wait MS | at MS CMD
 *   (# comments).  'at MS' waits until MS after fake-mtp start; 'wait MS' sleeps.  Telegram layouts (docs/research/CH4-WIRE-FORMAT.md,
 *   private/captures/cic7331-*.log, E5:01 -> HMI, OpType 0xC): C10 knob position 01 1D cnt posHi posLo 1E 00 (absolute, 0x8000 = zero),
 *   C20 knob press 01 1D cnt s 00 1E 01, pad 01 1D cnt s MASK 1D 01, key 01 1D cnt s 00 00 K. */
static void send_most(unsigned fb, unsigned inst, unsigned fkt, const unsigned char *pl, unsigned pn)
{
    unsigned char b[64]; unsigned n = 12 + pn;
    b[0] = n >> 8; b[1] = n; b[2] = 2; b[3] = 0; b[4] = 1; b[5] = 0; b[6] = fb; b[7] = inst; b[8] = fkt >> 8; b[9] = fkt; b[10] = 0xC; b[11] = 0;
    memcpy(b + 12, pl, pn); q_push(b, n, 0);
}
/* ---- the car's navigation program as car/apps/hud/hudlink.c and car/tools/hudread.c read it: 8 bytes of its code at their address, and
 * its head-up display object with this car's areas (docs/hud.md).  Commands to the display (block 0x82) are logged like every telegram.
 * Inject command `hudguide 1|0`: BMW's own guidance on / off ---- */
static unsigned char *g_hud;
static void hud_w(unsigned o, unsigned long v) { memcpy(g_hud + o, &v, 4); }
static void hud_stand_in(void)
{
    static const unsigned char code[8] = { 0x86, 0x2f, 0x53, 0x68, 0x96, 0x2f, 0x63, 0x69 };
    unsigned i; unsigned char *c = mmap((void *)0x089cd000, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, NOFD, 0);
    g_hud = mmap(0, 16384, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, NOFD, 0);
    if (c != (unsigned char *)0x089cd000 || g_hud == MAP_FAILED) { g_hud = 0; logf_("MTP err no head-up display object: %s\n", strerror(errno)); return; }
    memcpy(c + 0xa2c, code, 8);
    hud_w(0, 0x09ad6238); hud_w(24, 0x09ad63ec); hud_w(76, 0x09ad6418);
    hud_w(2848, 1); g_hud[2948] = 2;                                       /* connected; kind 2 */
    for (i = 0; i < 6; i++) hud_w(2988 + 4 * i, i + 1);                    /* frame, street, distance, unit, two arrows */
    hud_w(2824, (unsigned long)(g_hud + 4096)); hud_w(4096 + 1932 + 172, (unsigned long)(g_hud + 8192));
    g_hud[8192 + 16] = 0x82; g_hud[8192 + 18] = 0x11;                      /* the terminal: block, device 0x0011 */
}

static void inj_cmd(char *l)
{
    char *w = strtok(l, " \t\r\n"); long v;
    if (!w || *w == '#') return;
    if (!strcmp(w, "at")) { char *t = strtok(NULL, " \t\r\n"); long target = t ? atol(t) : 0; long d = target - now_ms(); if (d > 0) usleep(d * 1000); w = strtok(NULL, " \t\r\n"); if (!w) return; }
    if (!strcmp(w, "wait")) { char *t = strtok(NULL, " \t\r\n"); if (t) usleep(atol(t) * 1000); return; }
    if (!strcmp(w, "vol")) { char *a = strtok(NULL, " \t\r\n"); volume(a ? atoi(a) : 0); return; }
    if (!strcmp(w, "mute")) { g_mute = !g_mute; logf_("MTP info volume: mute %d\n", g_mute); amp(); return; }
    if (!strcmp(w, "conn")) {                                      /* a connection of the ConnectionMaster, as if the HMI had asked */
        unsigned char pl[4] = { 0, 0, 0, 0 }; char *a = strtok(NULL, " \t\r\n"), *o = strtok(NULL, " \t\r\n"); unsigned c = a ? strtoul(a, NULL, 16) : 0;
        pl[2] = c >> 8; pl[3] = c; cm_in(3, 0, o && !strcmp(o, "off") ? 0x054 : 0x053, 6, pl, 4); return;
    }
    if (!strcmp(w, "rot")) {
        char *t = strtok(NULL, " \t\r\n"); long n = t ? atol(t) : 1, st = n < 0 ? -1 : 1, i;
        for (i = 0; i != n; i += st) { g_pos = (g_pos + st) & 0xFFFF; unsigned char p[7] = { 1, 0x1D, cnt_next(), g_pos >> 8, g_pos & 255, 0x1E, 0 }; send_most(0xE5, 1, 0xC10, p, 7); usleep(120000); }
        return;
    }
    if (!strcmp(w, "press") || !strcmp(w, "release") || !strcmp(w, "click")) {
        int dn = strcmp(w, "release"), up = strcmp(w, "press");
        if (dn) { unsigned char p[7] = { 1, 0x1D, cnt_next(), 1, 0, 0x1E, 1 }; send_most(0xE5, 1, 0xC20, p, 7); }
        if (dn && up) usleep(150000);
        if (up) { unsigned char p[7] = { 1, 0x1D, cnt_next(), 0, 0, 0x1E, 1 }; send_most(0xE5, 1, 0xC20, p, 7); }
        return;
    }
    if (!strcmp(w, "pad") || !strcmp(w, "pad0")) {
        char *t = strtok(NULL, " \t\r\n"); unsigned m = 0;
        if (!strcmp(w, "pad") && t) m = !strcmp(t, "up") ? 1 : !strcmp(t, "right") ? 2 : !strcmp(t, "down") ? 4 : !strcmp(t, "left") ? 8 : 0;
        { unsigned char p[7] = { 1, 0x1D, cnt_next(), 1, m, 0x1D, 1 }; send_most(0xE5, 1, 0xC20, p, 7); }
        usleep(150000);
        { unsigned char p[7] = { 1, 0x1D, cnt_next(), 0, 0, 0x1D, 1 }; send_most(0xE5, 1, 0xC20, p, 7); }
        return;
    }
    if (!strcmp(w, "key")) {
        char *t = strtok(NULL, " \t\r\n"); unsigned k = t ? strtoul(t, NULL, 0) : 0;
        unsigned char p[7] = { 1, 0x1D, cnt_next(), 1, 0, 0, k }; send_most(0xE5, 1, 0xC20, p, 7); usleep(150000);
        p[2] = cnt_next(); p[3] = 0; send_most(0xE5, 1, 0xC20, p, 7); return;
    }
    if (!strcmp(w, "hudguide")) { char *t = strtok(NULL, " \t\r\n"); if (g_hud) hud_w(2852, t && *t == '1'); return; }
    if (!strcmp(w, "hex")) {
        unsigned char b[MAXTEL]; unsigned n = 0; char *t;
        while ((t = strtok(NULL, " \t\r\n")) && n < sizeof b) b[n++] = (unsigned char)strtoul(t, NULL, 16);
        if (validate(b, n, "inject")) return;
        if (g_combox && n >= 12 && b[2] == 2 && b[6] == 2 && b[8] == 0x0A && b[9] == 1 && n - 12 <= sizeof g_reg) {
            pthread_mutex_lock(&g_cbxmx); g_nreg = n - 12; memcpy(g_reg, b + 12, g_nreg); pthread_mutex_unlock(&g_cbxmx);
            cbx_registry(); return;
        }
        q_push(b, n, 0);
        return;
    }
    if (!strcmp(w, "mst") || !strcmp(w, "mss") || !strcmp(w, "mdump")) { mirror_cmd(w); return; }   /* mirror state */
    if (!strcmp(w, "mrq") || !strcmp(w, "mrp")) { mrp_cmd(w[2] == 'p'); return; }
    (void)v; logf_("MTP err inject: unknown command '%s'\n", w);
}
/* Inject poll (reply scheduling / latency, docs/research/emulator/m1-notes/responsiveness.md section 5): the file stays open and is read every
 * INJ_POLL_MS.  It used to be reopened every 50 ms, which put up to 50 ms (25 ms mean) between a key event and its telegram; the car
 * delivers a controller telegram to HmiMain within 1-2 ms (private/captures/cic7331-*.log).  A partial last line is re-read at the next poll. */
#define INJ_POLL_MS 10
static void *thr_inj(void *arg)
{
    static char buf[3 * MST_PL * 2]; long off = 0, last06 = 0; FILE *f = NULL; (void)arg;   /* a mirror line carries up to MST_PL payload bytes, mrp also its request */
    for (;;) {
        if (!f) f = fopen(g_injfile, "r");
        if (f) {
            clearerr(f); fseek(f, off, SEEK_SET);
            while (fgets(buf, sizeof buf, f)) {
                size_t n = strlen(buf);
                if (!n || buf[n - 1] != '\n') break;       /* partial line, retry next poll */
                off += n; logf_("MTP info inject: %s", buf); inj_cmd(buf);
            }
        }
        usleep(INJ_POLL_MS * 1000);
        if (g_nmrp) mrp_due();
        if (g_c06 && now_ms() - last06 >= 2000) { unsigned char p[4] = { 1, 0x0A, 0, 1 }; p[2] = cnt_next(); send_most(0xE5, 0x0F, 0xC06, p, 4); last06 = now_ms(); }
    }
    return NULL;
}

static dispatch_context_t *attach(const char *nm)
{
    dispatch_t *dpp = dispatch_create();
    name_attach_t *na;
    dispatch_context_t *ctp;
    if (!dpp) { logf_("MTP err dispatch_create(%s): %s\n", nm, strerror(errno)); return NULL; }
    na = name_attach(dpp, nm, 0);
    if (!na) { logf_("MTP err name_attach(%s): %s\n", nm, strerror(errno)); return NULL; }
    ctp = dispatch_context_alloc(dpp);
    if (!ctp) { logf_("MTP err dispatch_context_alloc(%s): %s\n", nm, strerror(errno)); return NULL; }
    logf_("MTP info attached %s chid=%d t=%ld\n", nm, na->chid, now_ms());
    return ctp;
}

int main(int argc, char **argv)
{
    const char *qf = NULL, *lf = NULL, *coding = NULL, *rf[4] = { 0 }; int c, nrf = 0; char nin[32], nout[32];
    dispatch_context_t *cin, *cout; pthread_t t1, t2; sigset_t ss; int sig;
    { static char b[1024]; setvbuf(stderr, b, _IOLBF, sizeof b); }       /* whole lines: stderr is unbuffered otherwise */
    g_log = stdout; clock_gettime(CLOCK_MONOTONIC, &g_t0);
    while ((c = getopt(argc, argv, "n:q:H:l:vAi:R:S:W:X:N:C:")) != -1) {
        switch (c) {
        case 'n': g_port = atoi(optarg); break;
        case 'q': qf = optarg; break;
        case 'H': g_hb_ms = (unsigned)atoi(optarg); if (g_hb_ms < 100) g_hb_ms = 100; if (g_hb_ms > 4000) g_hb_ms = 4000; break;
        case 'l': lf = optarg; break;
        case 'v': g_verbose = 1; break;
        case 'A': g_all_fb = 1; break;
        case 'i': g_injfile = optarg; break;
        case 'R': if (nrf < 4) rf[nrf++] = optarg; break;
        case 'S': g_statefile = optarg; break;
        case 'W': g_wd_tick = (unsigned)atoi(optarg); break;
        case 'X': g_wd_grace = (unsigned)atoi(optarg); break;
        case 'N': g_wd_flag = optarg; break;
        case 'C': coding = optarg; break;
        default: fprintf(stderr, "usage: fake-mtp [-n port] [-q file] [-H ms] [-l file] [-v] [-i file] [-R rules].. [-S statefile] [-W ms [-X ms] [-N flagfile]] [-C codingblock]\n"); return 2;
        }
    }
    if (lf) { g_log = fopen(lf, "w"); if (!g_log) { perror(lf); return 1; } }
    sigemptyset(&ss); sigaddset(&ss, SIGUSR1); sigaddset(&ss, SIGTERM); sigaddset(&ss, SIGINT);
    pthread_sigmask(SIG_BLOCK, &ss, NULL);
    sprintf(nin, "mtp%02X-in", g_port); sprintf(nout, "mtp%02X-out", g_port);
    logf_("MTP cfg heartbeat=%ums port=%d\n", g_hb_ms, g_port);
    if (qf) { if (load_queue(qf)) return 1; } else default_queue();
    for (c = 0; c < nrf; c++) if (load_rules(rf[c]) && c == 0) return 1;   /* later -R files (saved settings state) may be missing */
    hud_stand_in();
    if (!(cin = attach(nin)) || !(cout = attach(nout))) return 1;
    if (pthread_create(&t1, NULL, thr_in, cin) || pthread_create(&t2, NULL, thr_out, cout)) { logf_("MTP err pthread_create\n"); return 1; }
    if (g_injfile) { pthread_t t3; pthread_create(&t3, NULL, thr_inj, NULL); logf_("MTP cfg inject file %s\n", g_injfile); }
    if (coding) cbx_start(coding);
    { pthread_t t5; pthread_create(&t5, NULL, thr_clock, NULL); }
    if (g_wd_tick) {                                                           /* -W: HMI watchdog model */
        pthread_t t4;
        logf_("MTP cfg watchdog model: tick %u ms, WDTimer %u ms, flag %s\n", g_wd_tick, g_wd_grace, g_wd_flag);
        wd_on_attach(); pthread_create(&t4, NULL, thr_wd, NULL);
    }
    logf_("MTP info ready\n");
    for (;;) {
        if (sigwait(&ss, &sig) != 0) continue;
        if (sig == SIGUSR1) { stats("SIGUSR1"); continue; }
        stats(sig == SIGTERM ? "exit SIGTERM" : "exit SIGINT");
        _exit(0);
    }
}
