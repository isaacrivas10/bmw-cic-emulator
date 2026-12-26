"""The platform's status app (car/apps/status), without the phone (`cic run --enable-apps`: aa, car, doom, example, hud, status).
Its page before any Open (the supervisor publishes its rows: every other app's on/off, uninstall, the kill switch) -> Example Off
pressed before any Open (the supervisor stores it: apps/example/DISABLE, the example becomes "not available") -> Open: its screen with
the versions, supervisor, sshd, kill switch, apps, log, the uninstall commands -> MENU, back to its page -> Example On (the running app
stores it) -> uninstall the example from the page (choose it, confirm: app.sh removes apps/example, the slot is freed, the rows follow)
-> the master kill switch ON: the supervisor stops every app and sshd and exits; the page says so -> DISABLE removed over the shell:
nothing starts by itself -> reset (the next boot): the platform is back, the example stays removed -> the status screen against the rear-view
camera (camera.py).  HmiMain alive throughout."""
import os
import re

import paths

from .. import console
from ..screen import nonblack, pdiff
from . import camera
from .harness import Test

B = '/mnt/hbuser/cicapps'
SHIMLOG = '/dev/shmem/cicapps-shim.log'


def run(t: Test) -> int:
    log = []
    aa = not t.skip('aa', 'AA in the status app\'s rows, screen and uninstall choice')
    doom = not t.skip('doom', 'Doom in the status app\'s rows, screen and uninstall choice')
    hud = not t.skip('hud', 'the head-up display app in the status app\'s rows, screen and uninstall choice')
    car = not t.skip('car', 'the Car app in the status app\'s rows, screen and uninstall choice')
    others = ['aa'] * aa + ['car'] * car + ['doom'] * doom + ['example'] + ['hud'] * hud  # the apps the status app lists, in row (slot) order
    titles = {'aa': 'Android Auto', 'car': 'Car', 'doom': 'Doom', 'example': 'Example', 'hud': 'Head-up display'}
    n_apps, ex_row = len(others), others.index('example')  # rows: the apps, then uninstall, confirm, kill switch
    kept = [n for n in others if n != 'example']  # what is left beside status after the example's uninstall
    with t.emu(enable_apps=True) as e:
        c = e.ctl

        def sh(cmd, secs=120):
            out = c.sh(cmd, secs)
            log.append('$ ' + cmd + '\n' + out)
            return out

        def shim():
            return e.shim_lines()

        def probe():
            return sh(B + '/bin/cicprobe apps').replace('\r', '')

        def sline(p, name):
            return next((l for l in p.splitlines() if 'name="%s"' % name in l), '')

        def press(i, n0, until):
            """focus row i of the app page (Open -> Status -> settings rows) and press it ONCE (a cycling row pressed twice changes
            twice; the shim's log can lag the HMI, so it is read again after the screen settled, never pressed again)"""
            e.nav('rot-3 rot-3 rot-3 ' + 'rot+1 ' * (2 + i) + 'w1 enter w4')   # small steps: a long rotation was not applied reliably
            L = shim()[n0:]
            if not any(l.startswith(until) for l in L):
                c.wait_quiet(4)
                L = shim()[n0:]
            return L

        def to_status(tag):
            """the status app's page, confirmed by the shim's log (a row press of the list can land on a neighbour under load)"""
            n0 = len(shim())
            for _ in range(2):
                e.to_app('status', tag)
                L = shim()[n0:]
                if any(l.startswith('SHIM Open Status ') for l in L):
                    return L
                c.key('MENU')
                c.wait_quiet(4)
            return shim()[n0:]

        c.wait_line('apps: scan complete', 300, 0)
        p = probe()
        st = sline(p, 'status')
        t.C('the status app is listed: declared by the supervisor ("Status"), its %d rows published before any Open (%d apps, uninstall, '
            'confirm, kill switch), not started' % (n_apps + 3, n_apps),
            'title="Status" state=0 ' in st and 'settings=%d cur=%s ' % (n_apps + 3, ','.join('0' * (n_apps + 3))) in st, st[-90:])
        # ---- its page before any Open ----
        to_status('status')
        k = int(re.match(r'slot (\d+)', st).group(1))
        L = shim()
        rows = ['SHIM %s: On %d' % (titles[n], i) for i, n in enumerate(others)] + [
            'SHIM Uninstall app: - %d' % n_apps, 'SHIM Remove chosen app?: No %d' % (n_apps + 1), 'SHIM Kill switch (all): Off %d' % (n_apps + 2)]
        page = e.shot('status-0-page')
        t.C('its page: "Open Status", the other apps On, "Uninstall app: -", "Remove chosen app?: No", "Kill switch (all): Off"',
            'SHIM Open Status %d' % k in L and all(r in L for r in rows), ' | '.join(L[-9:]))
        # ---- per-app Off before any Open: the supervisor runs status --set, the example's kill switch ----
        n0, mk = len(L), c.console_mark()
        L = press(ex_row, n0, 'SHIM setting %d ' % ex_row)
        c.wait_line("app status: settings 'status --set example=1'", 60, mk)
        c.wait_line('app example: declared in slot', 30, mk)
        p = probe()
        dz = sh('/mnt/EFS_RO/bin/ls %s/apps/example/DISABLE 2>&1' % B)
        t.C('Example Off pressed before any Open: the page shows Off, the supervisor stored it (apps/example/DISABLE), the example is '
            '"not available" (state 4), the status app did not start', 'SHIM setting %d -> 1' % ex_row in L and 'SHIM Example: Off %d' % ex_row in L
            and 'No such file' not in dz and ' state=4 ' in sline(p, 'example') and ' state=0 ' in sline(p, 'status') and not c.lines('STATUS UP', mk),
            ' | '.join(c.lines('STATUS SET', mk)[-1:] + [sline(p, 'example')[:70]]))
        # ---- Open: the status screen ----
        with open(os.path.join(paths.CAR_PLATFORM, 'VERSION')) as f:
            ver = tuple(re.findall(r'^(?:platform|installer)=(\S+)', f.read(), re.M))
        mk = c.console_mark()
        e.nav('rot-3 rot-3 rot-3 w1 enter')
        up = c.wait_line('STATUS UP pid=', 60, mk)
        end = c.wait_line('STATUS SCREEN END', 60, mk)
        scr = [l[9:] for l in c.lines('STATUS |', mk)]                 # 'STATUS | ' + the line
        txt = '\n'.join(scr)
        t.save('status-screen.txt', txt)
        shot = e.settle('status-1-screen', page, quiet=3, cap=30)
        want = ['Versions: this app %s/%s; installed: platform %s, installer %s' % (ver * 2), 'Supervisor: running, pid', 'sshd: ',
                'Kill switch (all): off', 'OFF', 'cic car uninstall --dry-run', 'type REMOVE, POWER', 'Supervisor log']
        t.C('Open: the status app starts and draws its screen (versions, supervisor, sshd, kill switch, apps, log, uninstall commands)',
            up and end and all(w in txt for w in want) and all(re.search(r'\b%s\b' % n, txt) for n in others + ['status']),
            ' / '.join(w for w in want if w not in txt) or '%d lines' % len(scr))
        # the log lines are cut to 76 characters by the app; the console is shared, so another writer's text can land inside them
        own = [l for i, l in enumerate(scr) if not (any(x.startswith('Supervisor log') for x in scr[:i]) and l.startswith('  ')
               and not any(x.startswith('Remove the platform') for x in scr[:i]))]
        t.C('every screen line of its own text fits the display (<= 79 characters at 1280 px)', own and max(len(l) for l in own) <= 79,
            '%d lines, longest %d' % (len(own), max((len(l) for l in own), default=0)))
        t.C('the screen is the app\'s, not the HMI page (its own displayable)', pdiff(page, shot) > 50000 and nonblack(shot) > 20000,
            'diff %d px, nonblack %d' % (pdiff(page, shot), nonblack(shot)))
        p = probe()
        stl = sline(p, 'status')
        t.C('its slot: running, focus 1, screen_owned 1, status line "up ..., ssh on, %d apps"' % n_apps, re.search(r' state=1 [^\n]*focus=1 [^\n]*screen_owned=1 status="up \S+, ssh on, %d apps?"' % n_apps, stl),
            stl[:200])
        # ---- MENU: the HMI is back, the app keeps running; its page: Example On (the running app stores it) ----
        mk = c.console_mark()
        c.key('MENU')
        back = c.wait_line('STATUS screen given back', 30, mk)
        n0 = len(shim())
        to_status('status')
        L = shim()[n0:]
        t.C('MENU: the screen is given back (show 256), the app keeps running; its page: "Example: Off", status from the app',
            back and 'SHIM Example: Off %d' % ex_row in L and any(l.startswith('SHIM Status: up ') for l in L), ' | '.join(L[-9:]))
        n0, mk = len(shim()), c.console_mark()
        L = press(ex_row, n0, 'SHIM setting %d ' % ex_row)
        c.wait_line('STATUS SET example on', 30, mk)
        c.wait_line('app example: declared in slot', 30, mk)
        p = probe()
        dz = sh('/mnt/EFS_RO/bin/ls %s/apps/example/DISABLE 2>&1' % B)
        t.C('Example On pressed while the app runs: the app removed apps/example/DISABLE, the example is startable again (state 0)',
            'SHIM setting %d -> 0' % ex_row in L and 'SHIM Example: On %d' % ex_row in L and 'No such file' in dz and ' state=0 ' in sline(p, 'example'),
            ' | '.join(c.lines('STATUS SET', mk)[-1:] + [sline(p, 'example')[:70]]))
        # ---- uninstall the example: choose it, confirm ----
        n0, mk = len(shim()), c.console_mark()
        got = []
        for name in others[:ex_row + 1]:  # - -> each app in turn -> example: one press each, the app confirms each
            press(n_apps, len(shim()), 'SHIM setting %d ' % n_apps)
            got.append(bool(c.wait_line('STATUS SET uninstall choice: %s' % name, 30, mk)))
        chosen = all(got) and 'SHIM Uninstall app: example %d' % n_apps in shim()[n0:]
        confirm = 'SHIM setting %d ' % (n_apps + 1)
        for _ in range(3):      # a detent lost under load lands the confirm press on the choice row above (it cycles): choose again
            for _ in range(n_apps + 1):
                if next((l for l in reversed(shim()) if l.startswith('SHIM Uninstall app: ')), '') == 'SHIM Uninstall app: example %d' % n_apps:
                    break
                press(n_apps, len(shim()), 'SHIM setting %d ' % n_apps)
            L = press(n_apps + 1, len(shim()), confirm)
            if confirm + '-> 1' in L:
                break
            console.warn('confirm row not pressed: %s' % ' | '.join(l for l in L if l.startswith('SHIM setting')))
        started = c.wait_line('STATUS uninstall example: ', 30, mk)
        removed = c.wait_line('app example: removed from slot', 90, mk)
        p = probe()
        ls = sh('/mnt/EFS_RO/bin/ls %s/apps' % B)
        applog = sh('/bin/cat %s/log/app.log' % B)
        t.C('uninstall from the page: "Uninstall app: example", "Remove chosen app?: Yes" -> app.sh uninstall example (its kill switch, '
            'rm apps/example), the slot is freed, the other apps untouched', chosen and 'SHIM setting %d -> 1' % (n_apps + 1) in L and started and removed
            and 'name="example"' not in p and all('name="%s"' % n in p for n in kept) and sorted(x for x in ls.split() if x not in ('.', '..')) == kept + ['status']
            and '== done: example removed (no flash write)' in applog, ' | '.join(c.lines('STATUS', mk)[-3:]))
        n0 = len(shim())
        c.key('MENU')
        c.wait_quiet(3)
        to_status('status')
        L = shim()[n0:]
        e.shot('status-2-after-uninstall')
        t.C('the page follows: the other apps On, "Uninstall app: -", no example row; the status app is never offered for removal',
            all('SHIM %s: On %d' % (titles[n], i) in L for i, n in enumerate(kept)) and 'SHIM Uninstall app: - %d' % len(kept) in L
            and 'SHIM Kill switch (all): Off %d' % (len(kept) + 2) in L
            and not any('Example' in l for l in L) and not any(re.match(r'SHIM Status: (On|Off) \d', l) for l in L),
            ' | '.join(L[-8:]))
        # ---- the master kill switch ----
        n0, mk = len(shim()), c.console_mark()
        kill_row = len(kept) + 2
        L = press(kill_row, n0, 'SHIM setting %d ' % kill_row)
        ex = c.wait_line('EXIT (kill switch)', 30, mk)
        c.wait_line('STATUS EXIT clean', 10, mk)
        ps = sh('/usr/bin/pidin | /mnt/EFS_RO/opt/bin/grep -c -E "cicsup|sshd|entropy-pool|apps/status"').strip().splitlines()
        kz = sh('/mnt/EFS_RO/bin/ls %s/DISABLE 2>&1' % B)
        t.C('kill switch ON from the page: DISABLE created, the supervisor stops every app (the status app too) and sshd within ~1 s and exits',
            'SHIM setting %d -> 1' % kill_row in L and 'No such file' not in kz and ex and c.lines('STATUS EXIT clean', mk) and ps and ps[-1].strip() == '0',
            ' | '.join(c.lines('STATUS SET kill', mk)[-1:] + c.lines('STOP all', mk)[-1:]) + ' | processes %s' % (ps[-1:] if ps else '?'))
        n0 = len(shim())
        c.key('MENU')
        c.wait_quiet(3)
        to_status('status')
        L = shim()[n0:]
        e.shot('status-3-killed')
        t.C('the page then: "Status: supervisor not running", the kill switch row shows ON (rows can not be changed without a supervisor)',
            'SHIM Status: supervisor not running %d' % k in L and 'SHIM Kill switch (all): ON: stops all %d' % kill_row in L, ' | '.join(L[-8:]))
        # ---- clear: over the shell (telnet/FTP on a car); it takes effect at the next boot ----
        mk = c.console_mark()
        sh('/usr/bin/rm %s/DISABLE' % B)
        again = c.wait_line(' START pid', 15, mk)
        t.C('DISABLE removed over the shell: nothing starts by itself (the boot hook runs once per HmiMain process)', not again and 'cicsup' not in sh('/usr/bin/pidin'),
            'a START line appeared' if again else 'no START line in 15 s')
        mk = c.console_mark()
        r = c.send('reset', 900).strip()
        start = c.wait_line(' START pid', 300, mk)
        decl = c.wait_line('apps: scan complete', 120, mk)
        p = probe()
        t.C('the next boot (reset): the shim starts the supervisor again, the status app is declared, the example stays removed',
            r == 'ok' and start and decl and 'name="status"' in p and 'name="example"' not in p and re.search(r'sup=[1-9]', p),
            ' | '.join(l[:60] for l in p.splitlines()[:5]))
        camera.check(t, e, sh, 'status', ('MENU',))
        st = c.status()
        t.C('HmiMain alive; one reset (the test\'s own)', e.alive() and st['resets'] == 1, 'resets %d' % st['resets'])
        t.save('status.txt', '\n'.join(log) + '\n----\n' + '\n'.join(c.lines('CICSUP') + c.lines('STATUS')))
    return t.finish()
