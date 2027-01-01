"""Navigation (no map data): its start screen must draw cleanly and leave the renderer intact.  Opens it from the main menu (rotate to
row 3, press), samples frames while it opens, BACK, and repeats; the menu frame after every BACK must be identical (but for the clock)."""
import re
import shutil
import time

from ..screen import garbage, nonblack, pdiff, pdiff_hdr, sel_row
from .harness import Test

ROUNDS, WAIT = 4, 25            # rounds, s of frame sampling per round


def run(t: Test) -> int:
    with t.emu() as e:
        c = e.ctl
        p0 = e.shot('menu')
        r0 = sel_row(p0)
        t.C('HMI menu drawn', nonblack(p0) > 50000, 'row=%s' % r0)
        c.rot(3)
        pr = e.settle('navrow', p0)
        t.C('rotate to Navigation', sel_row(pr) == 3, 'row %s' % sel_row(pr))
        ref = None
        worst, where = 0, ''
        for k in range(ROUNDS):
            c.key('enter')
            t0 = time.time()
            while time.time() - t0 < WAIT:                         # every frame while Navigation opens and runs
                time.sleep(1)
                f = c.shot('nav%d_t' % k)
                if f:
                    g = garbage(f)
                    if g > worst:
                        worst, where = g, 'round %d t=%.0fs' % (k, time.time() - t0)
                        shutil.copy(f, f.replace('_t.ppm', '_worst.ppm'))
            pn = e.shot('nav%d' % k)
            dn = pdiff(pr, pn)
            t.C('round %d: Navigation screen open' % k, dn > 100000, 'diff vs menu %d px' % dn)
            c.key('BACK')
            pb = e.settle('back%d' % k, pn, quiet=6, cap=120)
            if ref is None:
                ref = pb
            else:
                db = pdiff_hdr(ref, pb)
                t.C('round %d: menu frame after BACK identical to round 0, status box aside' % k, db == 0, 'diff %d px, row %s' % (db, sel_row(pb)))
            t.C('round %d: menu after BACK clean' % k, garbage(pb) == 0 and sel_row(pb) == 3, 'garbage %d px, row %s' % (garbage(pb), sel_row(pb)))
        t.C('no garbage-colour frame while Navigation is open', worst == 0, 'max %d px %s' % (worst, where))
        log = c.sh('cat /dev/shmem/qsm501.log', 300)
        tops = [int(x) for x in re.findall(r'top=(\d+)', log)]
        t.C('driver: no "out of vram"', log.count('out of vram') == 0,
            'VRAM top %d of %d, %d allocs / %d frees' % (max(tops) if tops else -1, 0x2000000, log.count('alloc_surface:'), log.count('free_surface')))
        t.C('HmiMain still alive', e.alive())
    return t.finish()
