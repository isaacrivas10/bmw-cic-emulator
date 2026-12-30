/* fake-eeprom.c -- logs and serves /dev/eeprom/... from backing files, for the CIC emulator.
 * The car's vdev-eeprom serves /dev/eeprom/Coding/Cod_Master (HmiMain reads the coding there).  This fake attaches the
 * prefix /dev/eeprom, serves a path if its LAST component names a file in the backing directory (default /etc/coding),
 * answers anything else with ENOENT, and logs every open/read/write/close to the log file, so the emulator run shows
 * HOW HmiMain reads the coding.  Writes behave as the disassembly of the car's vdev-eeprom shows (docs/research/CODING-WRITE-PATH.md 2.2):
 * no check of name, content, CPS or Signature; the byte is in the store (here: the file in the backing directory) when write() returns;
 * the file position does not move; what goes past the end is cut off, with the full length reported; an offset past the end ends the
 * server; the RAM copy (the car's cache) takes the bytes before the store does.  Devctls: "Invalidate Cache", anything else ENOSYS (the
 * car's 0xc0050501, a write with the data in the devctl, is not modelled).
 * usage: fake-eeprom [-d backingdir] [-l logfile] [-p /dev/eeprom] [-r]
 *   -r   the prefix itself can be opened (the recovery system's boot script waits for /dev/eeprom) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>

#define MAXF 32
#define CLEAR_CACHE 0xc0050504u   /* the car's "Invalidate Cache" */
static FILE *g_log;
static struct { char name[64]; char path[256]; unsigned char *data; unsigned len; iofunc_attr_t attr; } F[MAXF];
static int nf, g_root;
static resmgr_connect_funcs_t cf; static resmgr_io_funcs_t iof; static iofunc_attr_t dirattr;

static int open_(resmgr_context_t *ctp, io_open_t *msg, RESMGR_HANDLE_T *h, void *extra)
{
    const char *p = msg->connect.path; const char *b = strrchr(p, '/'); int i, rc;
    b = b ? b + 1 : p;
    fprintf(g_log, "EEP open path='%s' ioflag=0x%x mode=0%o\n", p, msg->connect.ioflag, msg->connect.mode); fflush(g_log);
    if (!*p && g_root) return iofunc_open_default(ctp, msg, h, extra);
    if (!*p) {   /* the prefix itself or a directory: say not found (no directory service) */
        fprintf(g_log, "EEP   -> ENOENT (directory/prefix)\n"); fflush(g_log); return ENOENT;
    }
    for (i = 0; i < nf; i++) if (!strcmp(F[i].name, b)) break;
    if (i == nf) { fprintf(g_log, "EEP   -> ENOENT\n"); fflush(g_log); return ENOENT; }
    if ((rc = iofunc_open(ctp, msg, &F[i].attr, NULL, NULL)) != EOK) return rc;
    if ((rc = iofunc_ocb_attach(ctp, msg, NULL, &F[i].attr, &iof)) != EOK) return rc;
    return EOK;
}

static int read_(resmgr_context_t *ctp, io_read_t *msg, iofunc_ocb_t *ocb)
{
    int st = iofunc_read_verify(ctp, msg, ocb, NULL); int i, n; unsigned off = ocb->offset;
    if (st != EOK) return st;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    for (i = 0; i < nf; i++) if (&F[i].attr == ocb->attr) break;
    if (i == nf) return EBADF;
    n = off >= F[i].len ? 0 : F[i].len - off; if ((unsigned)n > msg->i.nbytes) n = msg->i.nbytes;
    fprintf(g_log, "EEP read  %s off=%u req=%u -> %d\n", F[i].name, off, (unsigned)msg->i.nbytes, n); fflush(g_log);
    _IO_SET_READ_NBYTES(ctp, n);
    if (n) { MsgReply(ctp->rcvid, n, F[i].data + off, n); ocb->offset += n; return _RESMGR_NOREPLY; }
    return _RESMGR_NPARTS(0);
}

static int store(int i, unsigned off, unsigned n)   /* bytes of the RAM copy into the backing file, there when this returns: EOK or an errno */
{
    int e = EOK, fd = open(F[i].path, O_WRONLY);
    if (fd == -1) return errno;
    errno = EOK;
    if (lseek(fd, off, SEEK_SET) == -1 || write(fd, F[i].data + off, n) != (int)n || fsync(fd) == -1) e = errno ? errno : EIO;
    close(fd);
    return e;
}

static int write_(resmgr_context_t *ctp, io_write_t *msg, iofunc_ocb_t *ocb)
{
    int st = iofunc_write_verify(ctp, msg, ocb, NULL); int i; unsigned k, off = ocb->offset, nb = msg->i.nbytes, n = nb;
    unsigned char buf[4096];
    if (st != EOK) return st;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    for (i = 0; i < nf; i++) if (&F[i].attr == ocb->attr) break;
    if (i == nf) return EBADF;
    if (nb > sizeof buf) return ENOSPC;
    if (off > F[i].len) { fprintf(g_log, "EEP write %s off=%u past the end (%u): the server ends, as the car's does\n", F[i].name, off, F[i].len); fflush(g_log); abort(); }
    if (nb && resmgr_msgread(ctp, buf, nb, sizeof msg->i) != (int)nb) return EIO;
    if (n > F[i].len - off) n = F[i].len - off;
    for (k = 0; k < n && buf[k] == F[i].data[off + k]; k++) {}
    if (k < n) fprintf(g_log, "EEP write %s off=%u len=%u of %u (byte %u %02x->%02x)", F[i].name, off, n, nb, off + k, F[i].data[off + k], buf[k]);
    else fprintf(g_log, "EEP write %s off=%u len=%u of %u (no change)", F[i].name, off, n, nb);
    memcpy(F[i].data + off, buf, n);
    st = n ? store(i, off, n) : EOK;
    fprintf(g_log, st == EOK ? " stored\n" : " FAILED: %s\n", strerror(st)); fflush(g_log);
    if (st != EOK) return st;
    _IO_SET_WRITE_NBYTES(ctp, nb);
    return _RESMGR_NPARTS(0);
}

static int load(int i)   /* the RAM copy from the store */
{
    FILE *f = fopen(F[i].path, "rb"); unsigned n;
    if (!f) return errno;
    n = fread(F[i].data, 1, F[i].len, f); fclose(f);
    return n == F[i].len ? EOK : EIO;
}

static int devctl_(resmgr_context_t *ctp, io_devctl_t *msg, iofunc_ocb_t *ocb)
{
    int i, st = iofunc_devctl_default(ctp, msg, ocb);
    if (st != _RESMGR_DEFAULT) return st;       /* a standard devctl (e.g. an iofunc one) was handled */
    if ((unsigned)msg->i.dcmd != CLEAR_CACHE) return ENOSYS;      /* isatty() asks too (0x318), on every open by stdio and ftpd */
    for (i = 0, st = EOK; i < nf; i++) { int e = load(i); if (e != EOK) st = e; }
    fprintf(g_log, "EEP invalidate cache: %s\n", st == EOK ? "read again" : strerror(st)); fflush(g_log);
    if (st != EOK) return st;
    memset(&msg->o, 0, sizeof msg->o);
    return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o);
}

static int close_(resmgr_context_t *ctp, void *reserved, iofunc_ocb_t *ocb)
{
    int i; for (i = 0; i < nf; i++) if (&F[i].attr == ocb->attr) break;
    fprintf(g_log, "EEP close %s\n", i < nf ? F[i].name : "?"); fflush(g_log);
    return iofunc_close_ocb_default(ctp, reserved, ocb);
}

int main(int argc, char **argv)
{
    const char *lf = "/dev/shmem/eeprom.log", *path = "/dev/eeprom", *bd = "/etc/coding"; int c;
    dispatch_t *dpp; resmgr_attr_t attr; dispatch_context_t *ctp; DIR *d; struct dirent *de;
    while ((c = getopt(argc, argv, "l:p:d:r")) != -1) { if (c == 'r') g_root = 1; else if (c == 'l') lf = optarg; else if (c == 'p') path = optarg; else if (c == 'd') bd = optarg; else return 2; }
    g_log = fopen(lf, "w"); if (!g_log) { perror(lf); return 1; }
    d = opendir(bd); if (!d) { perror(bd); return 1; }
    while ((de = readdir(d)) && nf < MAXF) {
        char full[256]; struct stat st; FILE *f;
        if (de->d_name[0] == '.') continue;
        snprintf(full, sizeof full, "%s/%s", bd, de->d_name);
        if (stat(full, &st) || !S_ISREG(st.st_mode)) continue;
        f = fopen(full, "rb"); if (!f) continue;
        F[nf].data = malloc(st.st_size + 1); F[nf].len = fread(F[nf].data, 1, st.st_size, f); fclose(f);
        strncpy(F[nf].name, de->d_name, 63);
        snprintf(F[nf].path, sizeof F[nf].path, "%s", full);
        iofunc_attr_init(&F[nf].attr, S_IFREG | 0666, NULL, NULL); F[nf].attr.nbytes = F[nf].len;
        nf++;
    }
    closedir(d);
    dpp = dispatch_create(); if (!dpp) { perror("dispatch_create"); return 1; }
    memset(&attr, 0, sizeof attr); attr.nparts_max = 1; attr.msg_max_size = 4096;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cf, _RESMGR_IO_NFUNCS, &iof);
    cf.open = open_; iof.read = read_; iof.write = write_; iof.close_ocb = close_; iof.devctl = devctl_;
    iofunc_attr_init(&dirattr, S_IFDIR | 0777, NULL, NULL);
    if (resmgr_attach(dpp, &attr, path, _FTYPE_ANY, _RESMGR_FLAG_DIR, &cf, &iof, &dirattr) == -1) { perror("resmgr_attach"); return 1; }
    fprintf(g_log, "EEP ready %s backing=%s files=%d\n", path, bd, nf); fflush(g_log);
    ctp = dispatch_context_alloc(dpp);
    for (;;) { if (!(ctp = dispatch_block(ctp))) { perror("dispatch_block"); return 1; } dispatch_handler(ctp); }
}
