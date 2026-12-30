/* mod.c -- devn-cicnet.so: an Ethernet interface in io-net whose "wire" is a node, /dev/cicnet (see cicnet.h).
 *
 * This code runs inside io-net, BMW's network process: a fault here ends the cable network too.  So it is small and
 * every path is bounded:
 *   - no thread of its own; it runs only when io-net calls it (a frame to send, a message from the driver process);
 *   - no memory of its own but the fixed ring; frames up use io-net's allocator, at most CICNET_UP_MAX at a time;
 *   - one mutex, held only for a copy of at most one frame; never held while io-net is called (io-net may call back)
 *     and never while the node's own lock is taken (cn_open);
 *   - nothing ever waits for the driver process: no driver, link down or ring full = the frame is dropped and counted;
 *   - every packet of io-net is given back in the call that brought it (tx_done), none is kept;
 *   - every length that comes from the driver process is checked before a byte is read.
 *
 *   mount -T io-net [-o mac=02xxxxxxxxxx] /path/devn-cicnet.so
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <pthread.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/neutrino.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <net/if.h>
#include <net/if_types.h>
#include <sys/io-net.h>
#include "ring.h"
#include "gather.h"

static int  cn_init(void *dll_hdl, dispatch_t *dpp, io_net_self_t *ion, char *options);
static int  cn_dll_shutdown(void *dll_hdl);
io_net_dll_entry_t io_net_dll_entry = { 2, cn_init, cn_dll_shutdown };

static int cn_rx_down(npkt_t *npkt, void *func_hdl);
static int cn_tx_done(npkt_t *npkt, void *done_hdl, void *func_hdl);
static int cn_shutdown1(int reg_hdl, void *func_hdl);
static int cn_shutdown2(int reg_hdl, void *func_hdl);
static int cn_advert(int reg_hdl, void *func_hdl);
static int cn_devctl(void *func_hdl, int dcmd, void *data, size_t size, union _io_net_dcmd_ret_cred *ret);
static int cn_flush(int reg_hdl, void *func_hdl);

static io_net_registrant_funcs_t cn_funcs = {
    _IO_NET_REG_NFUNCS, NULL, cn_rx_down, cn_tx_done, cn_shutdown1, cn_shutdown2, cn_advert, cn_devctl, cn_flush, NULL, NULL
};
static io_net_registrant_t cn_reg = { _REG_PRODUCER_UP, "devn-cicnet", "en", NULL, NULL, &cn_funcs, 0 };

struct cn_stats {
    unsigned down, down_drop_nolink, down_drop_full, down_bad, down_msg, down_chained;
    unsigned up, up_bad, up_nolink, up_drop_busy, up_drop_mem, up_untaken;
    unsigned opens, link_ups;
};

static struct {
    io_net_self_t  *ion;
    dispatch_t     *dpp;
    int             reg_hdl, node_id;
    uint16_t        cell, lan;
    uint8_t         mac[6];
    pthread_mutex_t mu;                 /* guards everything below */
    int             driver, link, stopping;
    unsigned        up_out;             /* frames handed up, not yet back */
    iofunc_notify_t notify[3];
    struct cn_stats st;
} cn = { .mac = { 0x02, 0x43, 0x49, 0x43, 0x00, 0x01 }, .mu = PTHREAD_MUTEX_INITIALIZER, .node_id = -1 };

static struct cn_ring         cn_ring;      /* guarded by cn.mu; zeroed memory, not part of the file */
static resmgr_connect_funcs_t cn_connect;
static resmgr_io_funcs_t      cn_io;
static iofunc_attr_t          cn_attr;

/* ---- towards io-net --------------------------------------------------------------------------------------------- */

/* tell the layers above what this interface is; io-net also asks for it again through cn_funcs.dl_advert */
static int cn_advert(int reg_hdl, void *func_hdl)
{
    npkt_t *npkt;
    void *mem;
    net_buf_t *nb;
    net_iov_t *iov;
    io_net_msg_dl_advert_t *ad;

    npkt = cn.ion->alloc_up_npkt(sizeof *nb + sizeof *iov + sizeof *ad, &mem);
    if (!npkt) return 0;
    nb = mem;
    iov = (net_iov_t *)(nb + 1);
    ad = (io_net_msg_dl_advert_t *)(iov + 1);
    TAILQ_INSERT_HEAD(&npkt->buffers, nb, ptrs);
    nb->niov = 1;
    nb->net_iov = iov;
    iov->iov_base = ad;
    iov->iov_len = sizeof *ad;
    memset(ad, 0, sizeof *ad);
    ad->type = _IO_NET_MSG_DL_ADVERT;
    ad->iflags = IFF_SIMPLEX | IFF_BROADCAST | IFF_MULTICAST | IFF_RUNNING;
    ad->mtu_min = 0;
    ad->mtu_max = CICNET_MAX;
    ad->mtu_preferred = CICNET_MAX;
    snprintf(ad->up_type, sizeof ad->up_type, "en%d", cn.lan);
    strcpy(ad->dl.sdl_data, ad->up_type);
    ad->dl.sdl_len = sizeof(struct sockaddr_dl);
    ad->dl.sdl_family = AF_LINK;
    ad->dl.sdl_index = cn.lan;
    ad->dl.sdl_type = IFT_ETHER;
    ad->dl.sdl_nlen = strlen(ad->dl.sdl_data);
    ad->dl.sdl_alen = 6;
    memcpy(ad->dl.sdl_data + ad->dl.sdl_nlen, cn.mac, 6);
    npkt->flags |= _NPKT_MSG;
    npkt->iface = 0;
    npkt->framelen = sizeof *ad;
    npkt->tot_iov = 1;
    if (cn.ion->reg_tx_done(cn.reg_hdl, npkt, NULL) == -1) {
        cn.ion->free(npkt);
        return 0;
    }
    pthread_mutex_lock(&cn.mu);
    cn.up_out++;
    pthread_mutex_unlock(&cn.mu);
    if (cn.ion->tx_up(cn.reg_hdl, npkt, 0, 0, cn.cell, cn.lan, 0) == 0)
        cn.ion->tx_done(cn.reg_hdl, npkt);
    return 0;
}

/* io-net is done with a packet we sent up (frame or advertisement): one allocation, one free */
static int cn_tx_done(npkt_t *npkt, void *done_hdl, void *func_hdl)
{
    cn.ion->free(npkt);
    pthread_mutex_lock(&cn.mu);
    if (cn.up_out) cn.up_out--;
    pthread_mutex_unlock(&cn.mu);
    return 0;
}

/* a frame the CIC sends: copy it into the ring or drop it, and give the packet back at once */
static int cn_rx_down(npkt_t *npkt, void *func_hdl)
{
    uint8_t *room;
    int len;

    if (npkt->flags & _NPKT_MSG) {                      /* multicast lists and the like: nothing to do */
        pthread_mutex_lock(&cn.mu);
        cn.st.down_msg++;
        pthread_mutex_unlock(&cn.mu);
    } else {
        pthread_mutex_lock(&cn.mu);
        if (npkt->next) cn.st.down_chained++;           /* never seen; counted so a test would show it */
        if (!cn.driver || !cn.link || cn.stopping) {
            cn.st.down_drop_nolink++;
            npkt->flags |= _NPKT_NOT_TXED;
        } else if (!(room = cn_ring_reserve(&cn_ring))) {
            cn.st.down_drop_full++;
            npkt->flags |= _NPKT_NOT_TXED;
        } else if ((len = cn_gather(room, CICNET_MAX, npkt)) < 0) {
            cn.st.down_bad++;
            npkt->flags |= _NPKT_NOT_TXED;
        } else {
            cn_ring_commit(&cn_ring, len);
            cn.st.down++;
            iofunc_notify_trigger(cn.notify, cn_ring.count, IOFUNC_NOTIFY_INPUT);   /* an event to the driver, no wait */
        }
        pthread_mutex_unlock(&cn.mu);
    }
    cn.ion->tx_done(cn.reg_hdl, npkt);
    return TX_DOWN_OK;
}

static int cn_devctl(void *func_hdl, int dcmd, void *data, size_t size, union _io_net_dcmd_ret_cred *ret)
{
    return ENOTSUP;                                     /* no statistics or media settings for the layers above */
}

static int cn_flush(int reg_hdl, void *func_hdl) { return 0; }

/* ---- the node: the driver process's side ------------------------------------------------------------------------ */

static void cn_link_down_locked(void)
{
    cn.link = 0;
    cn_ring_reset(&cn_ring);
}

static int cn_open(resmgr_context_t *ctp, io_open_t *msg, RESMGR_HANDLE_T *attr, void *extra)
{
    int wr = (msg->connect.ioflag & _IO_FLAG_WR) != 0, r = EOK;

    pthread_mutex_lock(&cn.mu);
    if (cn.stopping) r = ENXIO;
    else if (wr && cn.driver) r = EBUSY;                /* one driver process at a time */
    else if (wr) {                                      /* the place is taken before the open, given back if it fails */
        cn.driver = 1;
        cn_link_down_locked();
    }
    pthread_mutex_unlock(&cn.mu);
    if (r != EOK) return r;

    /* Without cn.mu: this call takes the node's own lock (iofunc_attr_lock), and read, write and the others arrive here
     * already holding that one and then take cn.mu.  The other way round the two wait for each other for ever, and
     * io-net with them (seen in the emulator, 2026-12-29: `cat /dev/cicnet` during traffic). */
    r = iofunc_open_default(ctp, msg, attr, extra);
    if (wr) {
        pthread_mutex_lock(&cn.mu);
        if (r == EOK) cn.st.opens++;
        else cn.driver = 0;
        pthread_mutex_unlock(&cn.mu);
    }
    return r;
}

static int cn_close(resmgr_context_t *ctp, void *reserved, RESMGR_OCB_T *ocb)
{
    if (ocb->ioflag & _IO_FLAG_WR) {                    /* also when the driver process dies: io-net closes for it */
        pthread_mutex_lock(&cn.mu);
        iofunc_notify_remove(ctp, cn.notify);
        cn.driver = 0;
        cn_link_down_locked();
        pthread_mutex_unlock(&cn.mu);
    }
    return iofunc_close_ocb_default(ctp, reserved, ocb);
}

static int cn_read_stats(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    char line[512];
    struct cn_stats s;
    int n, driver, link;
    unsigned up_out, queued;

    if (ocb->offset) {                                  /* the line was read: end of file */
        _IO_SET_READ_NBYTES(ctp, 0);
        return EOK;
    }
    pthread_mutex_lock(&cn.mu);
    s = cn.st; driver = cn.driver; link = cn.link; up_out = cn.up_out; queued = cn_ring.count;
    pthread_mutex_unlock(&cn.mu);
    n = snprintf(line, sizeof line,
        "en%d mac=%02x%02x%02x%02x%02x%02x driver=%d link=%d queued=%u up_out=%u opens=%u link_ups=%u"
        " down=%u down_drop_nolink=%u down_drop_full=%u down_bad=%u down_msg=%u down_chained=%u"
        " up=%u up_bad=%u up_nolink=%u up_drop_busy=%u up_drop_mem=%u up_untaken=%u\n",
        cn.lan, cn.mac[0], cn.mac[1], cn.mac[2], cn.mac[3], cn.mac[4], cn.mac[5], driver, link, queued, up_out,
        s.opens, s.link_ups, s.down, s.down_drop_nolink, s.down_drop_full, s.down_bad, s.down_msg, s.down_chained,
        s.up, s.up_bad, s.up_nolink, s.up_drop_busy, s.up_drop_mem, s.up_untaken);
    if (n < 0) return EIO;
    if (n >= (int)sizeof line) n = sizeof line - 1;
    if ((unsigned)n > (unsigned)msg->i.nbytes) n = msg->i.nbytes;
    ocb->offset = n ? n : 1;
    MsgReply(ctp->rcvid, n, line, n);
    return _RESMGR_NOREPLY;
}

static int cn_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    const uint8_t *f;
    unsigned len;
    int r;

    if ((r = iofunc_read_verify(ctp, msg, ocb, NULL)) != EOK) return r;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    if (!(ocb->ioflag & _IO_FLAG_WR)) return cn_read_stats(ctp, msg, ocb);

    pthread_mutex_lock(&cn.mu);
    f = cn_ring_peek(&cn_ring, &len);
    if (!f) r = EAGAIN;                                 /* never keeps the caller waiting: see ionotify() */
    else if ((unsigned)msg->i.nbytes < len) r = EMSGSIZE;   /* the frame stays; read with CICNET_MAX bytes of room */
    else {
        MsgReply(ctp->rcvid, len, f, len);              /* a copy into the driver's buffer; cannot block */
        cn_ring_pop(&cn_ring);
        r = _RESMGR_NOREPLY;
    }
    pthread_mutex_unlock(&cn.mu);
    return r;
}

static int cn_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb)
{
    npkt_t *npkt;
    void *mem;
    net_buf_t *nb = NULL;
    net_iov_t *iov = NULL;
    uint8_t *data = NULL;
    unsigned n = msg->i.nbytes;
    int r;

    if ((r = iofunc_write_verify(ctp, msg, ocb, NULL)) != EOK) return r;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;

    pthread_mutex_lock(&cn.mu);
    r = EOK;
    if (!cn_len_ok(n)) { cn.st.up_bad++; r = EMSGSIZE; }
    else if (!cn.link || cn.stopping) { cn.st.up_nolink++; r = ENETDOWN; }
    else if (cn.up_out >= CICNET_UP_MAX) { cn.st.up_drop_busy++; r = -1; }
    else cn.up_out++;
    pthread_mutex_unlock(&cn.mu);
    if (r > 0) return r;
    if (r == EOK) {
        /* one allocation, as large as this frame (the stack keeps it until an app has read the data): io-net's packet,
           our buffer header, 2 bytes so the IP header lands on a 4-byte boundary, the frame */
        npkt = cn.ion->alloc_up_npkt(sizeof *nb + sizeof *iov + 2 + ((n + 3) & ~3u), &mem);
        if (npkt) {
            nb = mem;
            iov = (net_iov_t *)(nb + 1);
            data = (uint8_t *)(iov + 1) + 2;
            if (resmgr_msgread(ctp, data, n, sizeof msg->i) != (int)n || cn.ion->reg_tx_done(cn.reg_hdl, npkt, NULL) == -1) {
                cn.ion->free(npkt);
                npkt = NULL;
            }
        }
        if (!npkt) {
            pthread_mutex_lock(&cn.mu);
            cn.up_out--;
            cn.st.up_drop_mem++;
            pthread_mutex_unlock(&cn.mu);
        } else {
            TAILQ_INSERT_HEAD(&npkt->buffers, nb, ptrs);
            nb->niov = 1;
            nb->net_iov = iov;
            iov->iov_base = data;
            iov->iov_len = n;
            iov->iov_phys = 0;
            npkt->next = NULL;
            npkt->flags |= _NPKT_UP;
            if (data[0] & 1) npkt->flags |= (data[0] & data[1] & data[2] & data[3] & data[4] & data[5]) == 0xff ? _NPKT_BCAST : _NPKT_MCAST;
            npkt->framelen = n;
            npkt->tot_iov = 1;
            npkt->ref_cnt = 1;
            npkt->iface = 0;
            pthread_mutex_lock(&cn.mu);
            cn.st.up++;
            pthread_mutex_unlock(&cn.mu);
            if (cn.ion->tx_up(cn.reg_hdl, npkt, 0, 0, cn.cell, cn.lan, 0) == 0) {    /* nobody above took it */
                pthread_mutex_lock(&cn.mu);
                cn.st.up_untaken++;
                pthread_mutex_unlock(&cn.mu);
                cn.ion->tx_done(cn.reg_hdl, npkt);
            }
        }
    }
    _IO_SET_WRITE_NBYTES(ctp, n);                       /* a dropped frame is not the driver's error */
    return EOK;
}

static int cn_notify(resmgr_context_t *ctp, io_notify_t *msg, RESMGR_OCB_T *ocb)
{
    int r, trig = _NOTIFY_COND_OUTPUT;                  /* writing never has to wait */

    if (!(ocb->ioflag & _IO_FLAG_WR)) return EBADF;
    pthread_mutex_lock(&cn.mu);
    if (cn_ring.count) trig |= _NOTIFY_COND_INPUT;
    r = iofunc_notify(ctp, msg, cn.notify, trig, NULL, NULL);
    pthread_mutex_unlock(&cn.mu);
    return r;
}

static int cn_node_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb)
{
    int r, have;
    void *data = _DEVCTL_DATA(msg->i);

    if ((r = iofunc_devctl_default(ctp, msg, ocb)) != _RESMGR_DEFAULT) return r;
    have = ctp->info.msglen - ctp->offset - (int)sizeof msg->i;      /* bytes of data really in the buffer */
    switch (msg->i.dcmd) {
    case CICNET_SET_LINK:
        if (!(ocb->ioflag & _IO_FLAG_WR)) return EBADF;
        if (msg->i.nbytes < (int)sizeof(int) || have < (int)sizeof(int)) return EINVAL;
        pthread_mutex_lock(&cn.mu);
        if (*(int *)data) {
            if (!cn.link) cn.st.link_ups++;
            cn.link = 1;
        } else cn_link_down_locked();
        pthread_mutex_unlock(&cn.mu);
        memset(&msg->o, 0, sizeof msg->o);
        return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o);
    case CICNET_GET_MAC:
        if (msg->i.nbytes < (int)sizeof(struct cicnet_mac)) return EINVAL;
        if (ctp->msg_max_size < sizeof msg->o + sizeof(struct cicnet_mac)) return ENOMEM;
        memset(&msg->o, 0, sizeof msg->o);
        msg->o.nbytes = sizeof(struct cicnet_mac);
        data = _DEVCTL_DATA(msg->o);
        memset(data, 0, sizeof(struct cicnet_mac));
        memcpy(data, cn.mac, 6);
        return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o + sizeof(struct cicnet_mac));
    }
    return ENOTTY;
}

/* ---- load and unload -------------------------------------------------------------------------------------------- */

static int cn_init(void *dll_hdl, dispatch_t *dpp, io_net_self_t *ion, char *options)
{
    resmgr_attr_t ra;

    if (cn.ion) return EBUSY;                           /* one interface */
    if (!ion || ion->nfuncs < 12) return ENOSYS;        /* needs up to reg_tx_done */
    if (cn_parse_mac(options, cn.mac) < 0) return EINVAL;
    cn.ion = ion;
    cn.dpp = dpp;
    cn_ring_reset(&cn_ring);
    IOFUNC_NOTIFY_INIT(cn.notify);
    if (ion->reg(dll_hdl, &cn_reg, &cn.reg_hdl, &cn.cell, &cn.lan) < 0) {
        cn.ion = NULL;
        return errno ? errno : EIO;
    }
    cn_advert(cn.reg_hdl, NULL);

    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cn_connect, _RESMGR_IO_NFUNCS, &cn_io);
    cn_connect.open = cn_open;
    cn_io.read = cn_read;
    cn_io.write = cn_write;
    cn_io.notify = cn_notify;
    cn_io.devctl = cn_node_devctl;
    cn_io.close_ocb = cn_close;
    iofunc_attr_init(&cn_attr, S_IFCHR | 0600, NULL, NULL);
    memset(&ra, 0, sizeof ra);
    cn.node_id = resmgr_attach(dpp, &ra, CICNET_NODE, _FTYPE_ANY, 0, &cn_connect, &cn_io, &cn_attr);
    return EOK;                                         /* without the node (-1) the interface is there and drops all */
}

/* unload (umount /dev/io-net/enN): first no more frames in either direction ... */
static int cn_shutdown1(int reg_hdl, void *func_hdl)
{
    pthread_mutex_lock(&cn.mu);
    cn.stopping = 1;
    cn_link_down_locked();
    pthread_mutex_unlock(&cn.mu);
    return EOK;
}

/* ... then the node goes: after this no call from a driver process reaches this code */
static int cn_shutdown2(int reg_hdl, void *func_hdl)
{
    if (cn.node_id != -1) {
        resmgr_detach(cn.dpp, cn.node_id, 0);
        cn.node_id = -1;
    }
    return EOK;
}

static int cn_dll_shutdown(void *dll_hdl) { return EOK; }
