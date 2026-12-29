#include "lmgr.h"
#include <string.h>
#include <stdio.h>

static int find(const CfLmgr *l, int sid)
{
    int i;
    for (i = 0; i < l->count; ++i) if (l->sid[i] == sid) return i;
    return -1;
}

/* Ask the server which VFB it hands out now; map it on first sight.
 * Returns its index or -1. lmgrGetVfb word 0 is the surface SID (CIC
 * lmgrGetVfb @0x1f2c); words 1/2 are metadata, never surfaces.
 * SID 0 = the server found no graphics memory for the view: showing such a
 * view crashes the layermanager, and HmiMain after it. */
static int current(CfLmgr *l)
{
    int v[3], i, w = 0, h = 0;
    if (l->ops->get_vfb(l->user, CF_GFX_CID, v) != 0 || v[0] < 0) return -1;
    if (v[0] == 0) { fprintf(stderr, "no graphics memory for the window\n"); return -1; }
    i = find(l, v[0]);
    if (i < 0) {
        if (l->count == CF_GFX_MAX_BUFFERS) return -1;
        if (l->ops->map(l->user, v[0], &w, &h) != 0) return -1;
        if (w != l->width || h != l->height) { l->ops->unmap(l->user, v[0]); return -1; }
        i = l->count++;
        l->sid[i] = v[0];
        l->full[i] = 0;
    }
    l->cur = v[0];
    return i;
}

int cf_lmgr_open(CfLmgr *l, const CfLmgrOps *o, void *u, int w, int h)
{
    memset(l, 0, sizeof *l);
    l->cur = -1;
    if (!o || !o->connect || !o->disconnect || !o->register_view ||
        !o->unregister_view || !o->get_vfb || !o->map || !o->unmap || !o->canvas ||
        !o->blit || !o->update || !o->show || w < 1 || h < 1 ||
        w > CF_GFX_MAX_WIDTH || h > CF_GFX_MAX_HEIGHT) return -1;
    l->ops = o; l->user = u; l->width = w; l->height = h;
    if (o->connect(u) != 0) return -1;
    l->connected = 1;
    if (o->register_view(u, CF_GFX_CID, w, h) != 0) goto fail;
    l->registered = 1;
    if (cf_lmgr_add_canvas(l) != 0) goto fail;
    if (current(l) < 0) goto fail;
    return 0;
fail:
    cf_lmgr_close(l);
    return -1;
}

int cf_lmgr_add_canvas(CfLmgr *l)
{
    int i = l->ncanvas;
    CfGfxSurface *c;
    if (!l->registered || i >= CF_LMGR_MAX_CANVAS) return -1;
    c = &l->canvas[i];
    if (l->ops->canvas(l->user, i, l->width, l->height, c) != 0 ||
        !cf_gfx_surface_valid(c) || c->width != l->width || c->height != l->height) {
        memset(c, 0, sizeof *c);
        return -1;
    }
    memset(c->pixels, 0, c->capacity);
    l->ncanvas = i + 1;
    return i;
}

unsigned char *cf_lmgr_canvas_at(CfLmgr *l, int idx, unsigned *stride)
{
    if (!l->registered || idx < 0 || idx >= l->ncanvas) return 0;
    if (stride) *stride = l->canvas[idx].stride;
    return l->canvas[idx].pixels;
}

unsigned char *cf_lmgr_canvas(CfLmgr *l, unsigned *stride)
{
    return cf_lmgr_canvas_at(l, 0, stride);
}

int cf_lmgr_commit(CfLmgr *l, int x, int y, int w, int h)
{
    return cf_lmgr_commit_from(l, 0, x, y, w, h);
}

int cf_lmgr_commit_from(CfLmgr *l, int c, int x, int y, int w, int h)
{
    int i;
    if (!l->registered || c < 0 || c >= l->ncanvas || x < 0 || y < 0 || w < 1 ||
        h < 1 || w > l->width - x || h > l->height - y) return -1;
    i = (l->cur >= 0) ? find(l, l->cur) : -1;
    if (i < 0 && (i = current(l)) < 0) return -1;
    if (!l->full[i]) { x = 0; y = 0; w = l->width; h = l->height; }
    if (l->ops->blit(l->user, c, l->sid[i], x, y, w, h) != 0) return -1;
    l->full[i] |= (w == l->width && h == l->height);
    if (l->ops->update(l->user, CF_GFX_CID) != 0) return -1;
    /* The server flips after an update: learn the next target now, so the
     * next commit does not pay a query. A failure here is not fatal yet. */
    if (current(l) < 0) l->cur = -1;
    if (!l->show_attempted) {
        l->show_attempted = 1;     /* a failed request may already have side effects */
        return l->ops->show(l->user, CF_GFX_CID);
    }
    return 0;
}

int cf_lmgr_reassert(CfLmgr *l)
{
    int rc;
    if (!l->registered || !l->show_attempted) return 0;
    rc = l->ops->show(l->user, CF_GFX_CID);
    l->reasserts++;
    if (rc != 0) { l->reassert_fails++; l->reassert_rc = rc; }
    return rc;
}

int cf_lmgr_present(CfLmgr *l, const unsigned char *p, size_t n)
{
    if (!l->registered || !p || n != (size_t)l->width * (unsigned)l->height * 4u) return -1;
    if (cf_gfx_blit(&l->canvas[0], 0, 0, l->width, l->height, p, n) != 0) return -1;
    return cf_lmgr_commit(l, 0, 0, l->width, l->height);
}

int cf_lmgr_present_rect(CfLmgr *l, const unsigned char *p, unsigned stride,
                         int x, int y, int w, int h)
{
    if (!l->registered || !p) return -1;
    if (cf_gfx_blit_rect(&l->canvas[0], x, y, w, h, p, stride) != 0) return -1;
    return cf_lmgr_commit(l, x, y, w, h);
}

int cf_lmgr_close(CfLmgr *l)
{
    int rc = 0;
    if (l->show_attempted) {
        rc = l->ops->show(l->user, 256);
        l->show_attempted = 0;
    }
    while (l->count) {
        --l->count;
        l->ops->unmap(l->user, l->sid[l->count]);
    }
    if (l->registered) {
        l->ops->unregister_view(l->user, CF_GFX_CID);
        l->registered = 0;
    }
    l->ncanvas = 0;                 /* the backend frees the surfaces */
    if (l->connected) {
        l->ops->disconnect(l->user);
        l->connected = 0;
    }
    return rc;
}
