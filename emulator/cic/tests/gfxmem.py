"""No graphics memory left for an app's window.  The car's layermanager answers such an app with picture buffer 0 and crashes when that
window is shown, and HmiMain with it: a black screen, then a restart.  An app must leave its page instead (car/apps/doom/lmgr.c)."""
import re
import time

from ..screen import nonblack, sel_row
from .harness import Test

FREE_MIB = 100                                                    # of the car's 128: what a fresh unit must have left


def run(t: Test) -> int:
    with t.emu(enable_apps=True) as e:
        c = e.ctl

        def pids():
            return {n: re.findall(r'^ *(\d+) +1 ', c.sh('/usr/bin/pidin -p %s' % n, 60), re.M)[:1] for n in ('layermanager', 'HmiMain')}

        def hog(cmd, what):
            """a line of gfxhog's report, once it is there"""
            c.sh_nowait(cmd)
            for _ in range(60):
                time.sleep(1)
                m = re.search(what, c.sh('/bin/cat /dev/shmem/gfxhog.log', 30))
                if m:
                    return m
            return None

        before = pids()
        m = hog('/usr/bin/gfxhog 0 > /dev/shmem/gfxhog.log 2>&1 &', r'free before: ([\d.]+) MiB[^\n]*\n[^\n]*HOG holds')
        t.C('a fresh unit has the graphics memory of the car', m and float(m[1]) >= FREE_MIB, m[0] if m else 'gfxhog did not report')
        for name in ('status', 'example'):
            e.to_app(name, 'full-' + name)
            mk = c.console_mark()
            e.press_open(name, 20)
            said = c.wait_line('no graphics memory for the window', 20, mk)
            time.sleep(4)
            p = e.shot('full-' + name)
            t.C('memory full, %s opened: no window, the app says why and leaves; layermanager and HmiMain go on' % name,
                said and pids() == before and ' focus=0 ' in e.slot(name) and nonblack(p) > 50000 and not c.status()['resets'],
                '%s | %s | %s' % (said, pids(), e.slot(name)[:90]))
        e.main_menu()
        p0 = e.settle('full-menu', None)
        c.rot(1)
        p1 = e.settle('full-rot', p0)
        t.C('memory full: the HMI is usable', sel_row(p0) == 0 and sel_row(p1) == 1, 'row %s -> %s' % (sel_row(p0), sel_row(p1)))
        c.sh('/bin/slay -f gfxhog')
        time.sleep(3)
        e.to_app('example', 'free')
        t.C('memory free again: the app opens', e.press_open('example') and ' screen_owned=1 ' in e.slot('example'), e.slot('example')[:160])
        t.C('nothing restarted', pids() == before and not c.status()['resets'], '%s' % pids())
    return t.finish()
