/* fake-recboard.c -- EMULATOR ONLY: the hardware around BMW's recovery system (fs0p4) that the emulator does not have, for `cic run --recovery`.
 * Runs in place of /usr/bin/pci-sh7785, the first program of the recovery system's boot script, and serves:
 *   /dev/pci                 find, attach and detach by id only: the CIC High's FPGA 10EE:7534, USB 1131:1562, Ethernet 16C6:8842 (what boot_BL.sh asks for)
 *   /dev/ipc/ioc/ch0..ch7    the channels to the IOC (car: dev-ipc).  ch2 (on/off) speaks: 9 byte messages, see ch2_message(); the others are silent
 *   /dev/ipc/ioc/onoff       the Bootloader starts the channels here (devctl 0x503) and retries for ever without it
 *   /dev/mlb/NAME            the MOST bus driver (car: dev-mlb) without a bus: opens, takes every request, never delivers anything
 *   /dev/tunnelipc/NAME      the nodes boot_BL.sh waits for (car: vdev-tunnelipc); the EEPROM behind them is fake-eeprom
 *   /dev/cd0                 an empty DVD drive: opens, everything else fails (boot_BL.sh waits 35 s for it)
 *   /dev/sysregs/NAME        the FPGA registers (car: dev-sysregs): any name, holds what was written
 * ch2, as BMW's Bootloader reads it (0x0816d51a) and as the car sends it (`12 00 00 31 00 7c 00 00 02`, docs/research/CH5-CH2-PROTOCOL-ANALYSIS.md):
 *   [0] 12 protocol  [1] wake-up reason (0 = no news)  [2] event  [3] flags  [4] event data  [5] voltage in 0.1 V  [6] ..  [7] ..  [8] 02
 * The Bootloader writes the same shape twice a second (`12 01 00 00 00 01 01 03 02`): [7] is 3 while it runs, and the kind of reset when it asks for one.
 * Before it reads ch2, the Bootloader waits with select() for out-of-band data ("Got ext. clients") and then asks for the number of clients:
 * the IOC has connected.  Here it always has.
 * Which wake-up reason a real IOC sends after a restart is not known: it is wake= in /etc/emu-recovery.conf (cic run --wake-reason).
 * A reset the Bootloader asks the IOC for is printed as CIC-IOC-RESET; the runner then resets the machine.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <devctl.h>
#include <pthread.h>
#include <stdarg.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/iomgr.h>
#include <sys/iomsg.h>
#include <hw/pci.h>
#include <sys/pci_serv.h>

static const char *node[] = { "ipc/ioc/ch0", "ipc/ioc/ch1", "ipc/ioc/ch2", "ipc/ioc/ch3", "ipc/ioc/ch4", "ipc/ioc/ch5", "ipc/ioc/ch6", "ipc/ioc/ch7",
    "ipc/ioc/onoff", "ipc/ioc/watchdog", "mlb/common", "mlb/mod0", "mlb/mod1", "mlb/mod2", "mlb/mod3" };
#define NCH ((int)(sizeof node / sizeof node[0]))
#define MLB 10                                      /* from here on: the MOST driver's */
#define NREG 160
#define DCMD_IPC(d) (((d) & 0xff00) == 0x0500)

static iofunc_attr_t pci_attr, ch_attr[sizeof node / sizeof node[0]], tun_attr, dir_attr;
static iofunc_notify_t ch_notify[sizeof node / sizeof node[0]][3];
static struct { char name[40]; char val[64]; unsigned n; iofunc_attr_t attr; } reg[NREG];
static int nreg, wake = 10;
static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
static FILE *g_log;

/* ch2: messages waiting, and one blocked reader */
static unsigned char q2[16][9]; static int q2n;
static int rd_rcvid[sizeof node / sizeof node[0]];

static void lg(const char *f, ...)
{
    va_list a; va_start(a, f); vfprintf(g_log, f, a); va_end(a); fflush(g_log);
}

static void ch2_push(const unsigned char *m)            /* mx held */
{
    if (rd_rcvid[2]) { int r = rd_rcvid[2]; rd_rcvid[2] = 0; MsgReply(r, 9, m, 9); return; }
    if (q2n < 16) memcpy(q2[q2n++], m, 9);
    iofunc_notify_trigger(ch_notify[2], 1, IOFUNC_NOTIFY_INPUT);
}

static void ch2_message(unsigned char *m, int reason)
{
    static const unsigned char idle[9] = { 0x12, 0, 0, 0x31, 0, 0x7c, 0, 0, 0x02 };
    memcpy(m, idle, 9); m[1] = reason;
}

static void *ioc(void *x)
{
    unsigned char m[9]; int n;
    (void)x;
    for (n = 0; ; n++) {
        delay(1000);
        ch2_message(m, wake);
        pthread_mutex_lock(&mx); if (n > 1) ch2_push(m); pthread_mutex_unlock(&mx);
    }
    return 0;
}

static int which(iofunc_ocb_t *ocb) { int i; for (i = 0; i < NCH; i++) if (ocb->attr == &ch_attr[i]) return i; return -1; }

/* ---- /dev/pci ---- */
static int pci_msg(resmgr_context_t *ctp, io_msg_t *msg, iofunc_ocb_t *ocb)
{
    struct _pci_message *p = (struct _pci_message *)msg;
    static const unsigned short dev[][2] = { { 0x10ee, 0x7534 }, { 0x1131, 0x1562 }, { 0x16c6, 0x8842 } };
    unsigned i, sub = msg->i.subtype;
    (void)ocb;
    if (msg->i.mgrid != _IOMGR_PCI) return ENOSYS;
    p->rep_hdr.reply_status = PCI_DEVICE_NOT_FOUND;
    if (sub == IOM_PCI_FIND_DEVICE && p->msg.device.index == 0)
        for (i = 0; i < 3; i++) if (dev[i][0] == p->msg.device.vendorid && dev[i][1] == p->msg.device.deviceid) {
            p->rep_hdr.reply_status = PCI_SUCCESS; p->msg.device.busnum = 0; p->msg.device.devfuncnum = (i + 1) << 3;
        }
    if (sub == IOM_PCI_ATTACH_DEVICE)                   /* the Bootloader asks for any 10EE device and takes the board type from its id */
        for (i = 0; i < 3; i++) if (dev[i][0] == p->msg.lock.configbuffer.VendorId && (!p->msg.lock.configbuffer.DeviceId || dev[i][1] == p->msg.lock.configbuffer.DeviceId)) {
            p->rep_hdr.reply_status = PCI_SUCCESS; p->msg.lock.handle = (void *)(i + 1); p->msg.lock.configbuffer.DeviceId = dev[i][1];
            p->msg.lock.configbuffer.DevFunc = (i + 1) << 3;
        }
    if (sub == IOM_PCI_DETACH_DEVICE) p->rep_hdr.reply_status = PCI_SUCCESS;
    lg("PCI %u %04x:%04x -> %lx\n", sub, p->msg.device.vendorid, p->msg.device.deviceid, (unsigned long)p->rep_hdr.reply_status);
    p->rep_hdr.reply_length = sizeof p->msg.device;
    return _RESMGR_PTR(ctp, p, sizeof *p);
}

/* ---- everything with a name: channels, tunnel nodes, registers ---- */
static resmgr_connect_funcs_t cf; static resmgr_io_funcs_t iof;

static int reg_open(resmgr_context_t *ctp, io_open_t *msg, RESMGR_HANDLE_T *h, void *extra)
{
    int i; const char *p = msg->connect.path;
    (void)extra;
    if (!*p) return iofunc_open_default(ctp, msg, h, extra);
    for (i = 0; i < nreg && strcmp(reg[i].name, p); i++) {}
    if (i == nreg) {
        if (nreg == NREG || strlen(p) >= sizeof reg[0].name) return ENOENT;
        strcpy(reg[i].name, p); strcpy(reg[i].val, "0x00000000\n"); reg[i].n = 11;
        iofunc_attr_init(&reg[i].attr, S_IFCHR | 0666, NULL, NULL); nreg++;
    }
    return iofunc_open_default(ctp, msg, &reg[i].attr, extra);
}

static int read_(resmgr_context_t *ctp, io_read_t *msg, iofunc_ocb_t *ocb)
{
    int st = iofunc_read_verify(ctp, msg, ocb, NULL), c = which(ocb), i, n;
    if (st != EOK) return st;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    if (c >= 0) {
        pthread_mutex_lock(&mx);
        if (c == 2 && q2n) {
            unsigned char m[9]; memcpy(m, q2[0], 9); memmove(q2, q2 + 1, --q2n * 9);
            pthread_mutex_unlock(&mx); MsgReply(ctp->rcvid, 9, m, 9); return _RESMGR_NOREPLY;
        }
        if (ocb->ioflag & O_NONBLOCK) { pthread_mutex_unlock(&mx); return EAGAIN; }
        rd_rcvid[c] = ctp->rcvid; pthread_mutex_unlock(&mx);
        return _RESMGR_NOREPLY;
    }
    for (i = 0; i < nreg && ocb->attr != &reg[i].attr; i++) {}
    n = i == nreg || ocb->offset >= reg[i].n ? 0 : reg[i].n - (int)ocb->offset;
    if (n > msg->i.nbytes) n = msg->i.nbytes;
    if (n) { MsgReply(ctp->rcvid, n, reg[i].val + ocb->offset, n); ocb->offset += n; return _RESMGR_NOREPLY; }
    _IO_SET_READ_NBYTES(ctp, 0);
    return _RESMGR_NPARTS(0);
}

static int write_(resmgr_context_t *ctp, io_write_t *msg, iofunc_ocb_t *ocb)
{
    int st = iofunc_write_verify(ctp, msg, ocb, NULL), c = which(ocb), i, n = msg->i.nbytes, k; unsigned char b[256];
    if (st != EOK) return st;
    if (n > (int)sizeof b) n = sizeof b;
    if (n) resmgr_msgread(ctp, b, n, sizeof msg->i);
    if (c >= 0) {
        static unsigned char last[9];
        if (c != 2 || n != 9 || memcmp(last, b, 9)) { lg("%s write", node[c]); for (k = 0; k < n; k++) lg(" %02x", b[k]); lg("\n"); }
        if (c == 2 && n == 9) {
            if (b[7] != 3 && b[7] != last[7]) printf("CIC-IOC-RESET recovery mode=%d\n", b[7]);
            memcpy(last, b, 9);
        }
    } else {
        for (i = 0; i < nreg && ocb->attr != &reg[i].attr; i++) {}
        if (i < nreg) { reg[i].n = n < (int)sizeof reg[i].val ? n : sizeof reg[i].val; memcpy(reg[i].val, b, reg[i].n); lg("REG %s = %.*s\n", reg[i].name, (int)reg[i].n, reg[i].val); }
    }
    _IO_SET_WRITE_NBYTES(ctp, msg->i.nbytes);
    return _RESMGR_NPARTS(0);
}

static int notify_(resmgr_context_t *ctp, io_notify_t *msg, iofunc_ocb_t *ocb)
{
    int c = which(ocb), r;
    if (c < 0) return ENOSYS;
    pthread_mutex_lock(&mx);
    r = iofunc_notify(ctp, msg, ch_notify[c], _NOTIFY_COND_OUTPUT | _NOTIFY_COND_OBAND | (c == 2 && q2n ? _NOTIFY_COND_INPUT : 0), NULL, NULL);
    pthread_mutex_unlock(&mx);
    return r;
}

static int unblock_(resmgr_context_t *ctp, io_pulse_t *msg, iofunc_ocb_t *ocb)
{
    int c = which(ocb), was = 0;
    if (c >= 0) { pthread_mutex_lock(&mx); if ((was = rd_rcvid[c] == ctp->rcvid)) rd_rcvid[c] = 0; pthread_mutex_unlock(&mx); }
    if (was) { MsgError(ctp->rcvid, EINTR); return _RESMGR_NOREPLY; }
    return iofunc_unblock_default(ctp, msg, ocb);
}

static int close_(resmgr_context_t *ctp, void *reserved, iofunc_ocb_t *ocb)
{
    int c = which(ocb);
    if (c >= 0) iofunc_notify_remove(ctp, ch_notify[c]);
    return iofunc_close_ocb_default(ctp, reserved, ocb);
}

static int devctl_(resmgr_context_t *ctp, io_devctl_t *msg, iofunc_ocb_t *ocb)
{
    int st = iofunc_devctl_default(ctp, msg, ocb), nb = 0; unsigned d = msg->i.dcmd, len = (d >> 16) & 0x3fff; unsigned char *data = _DEVCTL_DATA(msg->i);
    if (st != _RESMGR_DEFAULT) return st;
    if (which(ocb) >= MLB) {
        static int said; if (said < 40) { said++; lg("MLB %s devctl 0x%08x\n", node[which(ocb)], d); }
        nb = d & 0x40000000 ? (int)len : 0; if (nb > 2048) nb = 2048;
        memset(data, 0, nb); msg->o.ret_val = 0; msg->o.nbytes = nb;
        return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o + nb);
    }
    if (which(ocb) < 0 && (d == 0x80040502 || d == 0x40040501)) {       /* an FPGA register: write, read a 32 bit value */
        int i; for (i = 0; i < nreg && ocb->attr != &reg[i].attr; i++) {}
        if (i < nreg) {
            if (d == 0x80040502) { reg[i].n = sprintf(reg[i].val, "0x%08x\n", *(unsigned *)data); lg("REG %s = %s", reg[i].name, reg[i].val); }
            else { *(unsigned *)data = strtoul(reg[i].val, NULL, 0); nb = 4; }
            msg->o.ret_val = 0; msg->o.nbytes = nb;
            return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o + nb);
        }
    }
    if (which(ocb) < 0 || !DCMD_IPC(d)) { lg("devctl 0x%08x ENOSYS\n", d); return ENOSYS; }
    switch (d) {                                        /* as fake-ch4 */
    case 0x80010507: case 0x80010502: case 0x503: case 0x504: break;
    case 0x40010501: data[0] = 100; nb = 1; break;
    case 0x40040505: *(unsigned *)data = 1; nb = 4; break;
    case 0x40040506: *(unsigned *)data = 0xfe; nb = 4; break;
    default: lg("%s devctl 0x%08x len %u ENOSYS\n", node[which(ocb)], d, len); return ENOSYS;
    }
    msg->o.ret_val = 0; msg->o.nbytes = nb;
    return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o + nb);
}

int main(void)
{
    dispatch_t *dpp = dispatch_create(); dispatch_context_t *ctp; resmgr_attr_t ra; resmgr_connect_funcs_t pcf, rcf; resmgr_io_funcs_t piof;
    static const char *tun[] = { "tuner_str", "dab_ctrl", "e2p_ctrl", "tuner_ctrl", "thermal_ctrl" };
    char path[64]; int i; pthread_t t; FILE *f;
    setvbuf(stdout, NULL, _IOLBF, 0);
    if ((f = fopen("/etc/emu-recovery.conf", "r"))) { while (fgets(path, sizeof path, f)) sscanf(path, "wake=%d", &wake); fclose(f); }
    if (daemon(0, 1) == -1) perror("daemon");           /* the boot script starts pci-sh7785 in the foreground: the car's detaches too */
    if (!(g_log = fopen("/dev/shmem/recboard.log", "w"))) g_log = stderr;
    memset(&ra, 0, sizeof ra); ra.nparts_max = 1; ra.msg_max_size = 4096;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &pcf, _RESMGR_IO_NFUNCS, &piof); piof.msg = pci_msg;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cf, _RESMGR_IO_NFUNCS, &iof);
    iof.read = read_; iof.write = write_; iof.notify = notify_; iof.unblock = unblock_; iof.close_ocb = close_; iof.devctl = devctl_;
    rcf = cf; rcf.open = reg_open;
    iofunc_attr_init(&pci_attr, S_IFCHR | 0666, NULL, NULL); iofunc_attr_init(&tun_attr, S_IFCHR | 0666, NULL, NULL);
    iofunc_attr_init(&dir_attr, S_IFDIR | 0777, NULL, NULL);
    for (i = 0; i < NCH; i++) {
        iofunc_attr_init(&ch_attr[i], S_IFCHR | 0666, NULL, NULL); IOFUNC_NOTIFY_INIT(ch_notify[i]);
        sprintf(path, "/dev/%s", node[i]);
        if (resmgr_attach(dpp, &ra, path, _FTYPE_ANY, 0, &cf, &iof, &ch_attr[i]) == -1) perror(path);
    }
    for (i = 0; i < 5; i++) { sprintf(path, "/dev/tunnelipc/%s", tun[i]); if (resmgr_attach(dpp, &ra, path, _FTYPE_ANY, 0, &cf, &iof, &tun_attr) == -1) perror(path); }
    if (resmgr_attach(dpp, &ra, "/dev/cd0", _FTYPE_ANY, 0, &cf, &iof, &tun_attr) == -1) perror("/dev/cd0");
    if (resmgr_attach(dpp, &ra, "/dev/sysregs", _FTYPE_ANY, _RESMGR_FLAG_DIR, &rcf, &iof, &dir_attr) == -1) perror("/dev/sysregs");
    pthread_create(&t, NULL, ioc, NULL);
    if (resmgr_attach(dpp, &ra, "/dev/pci", _FTYPE_ANY, 0, &pcf, &piof, &pci_attr) == -1) perror("/dev/pci");     /* last: boot_BL.sh waits for it */
    printf("CIC-RECOVERY-BOARD wake=%d\n", wake);
    ctp = dispatch_context_alloc(dpp);
    for (;;) { if (!(ctp = dispatch_block(ctp))) { perror("dispatch_block"); return 1; } dispatch_handler(ctp); }
}
