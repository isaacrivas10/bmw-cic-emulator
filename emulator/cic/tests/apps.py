"""The app platform with every app installed (car/platform/README.md), without the phone (`cic run --enable-apps`): every app
declared -> the example's setting shown and changed before any Open (the supervisor stores it, nothing starts) -> app.sh uninstall
example (as `cic car uninstall example` runs it over ssh) -> app.sh install example -> the supervisor declares it and publishes its
settings -> the one shim entry is a list -> the example's page -> Open (the supervisor starts it, screen + keys to the app) -> its
setting changed on the page -> kill -9 -> the supervisor reports the death, the page shows it not running -> uninstall all
but aa -> one app left: the entry is aa's page.  HmiMain alive and no reset throughout.
`apps-start` (run_start) is its own test on its own unit: app.conf's start=boot with the user's switch for it (the BOOT file),
can_open_itself, and the example's screen against the rear-view camera (camera.py)."""
import re
import time

from . import camera
from .harness import APPS_ENTRY, Test
from ..screen import nonblack, pdiff

B = '/mnt/hbuser/cicapps'
SHIMLOG = '/dev/shmem/cicapps-shim.log'
SRC = '/mnt/hbuser/tmp/example-src'


def properties(t: Test, e, run_, probe):
    """app.conf of the example changed on the unit: start=boot, can_open_itself, an unknown key, a bad value"""
    c, conf = e.ctl, B + '/apps/example/app.conf'

    def slot():
        return next((l for l in probe().replace('\r', '').splitlines() if 'name="example"' in l), '')

    def num(sl, key):
        m = re.search(r' %s=(\d+)' % key, sl)
        return int(m.group(1)) if m else -1

    def sup(mk):
        return c.lines('app example:', mk, ('echo', 'kill'))

    def signal(sig):
        run_('kill -%s %d' % (sig, e.app_pid('example')))

    def app_page(name, title):
        """the app's page, confirmed by the shim's log.  The main menu keeps its last focus (Radio, after the RADIO key): to the top first"""
        menu()
        n = len(e.shim_lines())
        e.nav('rot-3 rot-3 rot-3')
        e.to_app(name, 'page-' + name)
        return any(l.startswith('SHIM Open %s ' % title) for l in e.shim_lines()[n:])

    def ask(until, secs=20):
        """the running example asks to come on screen (SIGUSR1: open_req++) -> the supervisor's answer, once it holds UNTIL (the whole
        reason: a console line can be read before it is complete)"""
        mk = c.console_mark()
        signal('USR1')
        return c.wait_line(until, secs, mk), mk

    def menu():
        c.key('MENU')
        c.wait_quiet(4)

    def new_supervisor():
        """a fresh start of the supervisor, as at boot; returns once its first scan is complete, with the console mark before it"""
        mk = c.console_mark()
        run_('kill $(/bin/cat /dev/shmem/cicsup.pid)')
        c.wait_line('EXIT (SIGTERM)', 40, mk)
        mk = c.console_mark()
        c.sh_nowait('ksh %s/boot.sh > /dev/null 2>&1 &' % B)
        c.wait_line('apps: scan complete', 90, mk)
        return mk

    def not_started(mk):                                          # the supervisor looks several times a second, and scans every 2 s
        run_('/mnt/EFS_RO/bin/sleep 5')
        return not c.lines('EXAMPLE UP', mk)

    # ---- start=boot: the app may start at boot; the user's switch (the BOOT file) decides ----
    menu()
    run_("echo 'colour=red' >> %s; echo 'priority=99' >> %s; echo 'start=boot' >> %s" % (conf, conf, conf))
    off = c.wait_line('start at boot: off', 30, 0)
    t.C('start=boot alone starts nothing, not at the next boot either', off and not_started(new_supervisor()), str(off))
    run_('/bin/mkdir /mnt/hbuser/tmp %s 2>/dev/null; /bin/cp %s %s/apps/example/example %s/; /usr/bin/touch %s/BOOT' % (SRC, conf, B, SRC, SRC))
    mk = c.console_mark()
    out = run_('ksh %s/bin/app.sh install example %s; echo RC=$?' % (B, SRC))
    t.C('an upload that holds a BOOT file is refused, nothing changed', 'RC=1' in out and 'only the user sets it' in out and num(slot(), 'state') == 0, out.strip()[-160:])
    run_('/usr/bin/rm %s/BOOT; /usr/bin/touch %s/apps/example/BOOT' % (SRC, B))
    on = c.wait_line('start at boot: on', 30, mk)
    t.C('switched on: nothing starts now', on and not_started(mk), str(on))
    out = run_('ksh %s/bin/app.sh install example %s; echo RC=$?; ksh %s/bin/app.sh list' % (B, SRC, B))
    t.C('an update of the app keeps the choice, and the app On', 'RC=0' in out and re.search(r'disk  example  \(BOOT\)', out), out.strip()[-120:])
    mk = new_supervisor()
    up = c.wait_line('EXAMPLE UP pid=', 90, mk)
    text = c.console_since(mk)
    a, b = text.find('apps: scan complete'), text.find('app example: start=boot: start in the background')
    t.C('switched on: a new supervisor starts the example in the background, after its first scan, without an Open; no other app is started',
        up and 0 <= a < b and not re.search(r'app (?!example)\w+: started pid', text), str(up))
    L = sup(mk)
    t.C('an unknown key and a bad value are logged; the default is used (priority 10)', any("unknown key 'colour' ignored" in l for l in L)
        and any("bad value 'priority=99': the default is used: 10" in l for l in L) and any('started pid' in l and 'priority 10)' in l for l in L), ' | '.join(L[:4]))
    c.rot(2)
    c.rot(-2)
    c.wait_quiet(4)
    sl = slot()
    t.C('in the background it has no screen and gets no keys', num(sl, 'state') == 1 and num(sl, 'focus') == 0 and num(sl, 'screen_owned') == 0
        and not c.lines('EXAMPLE key', mk) and not c.lines('EXAMPLE focus 1', mk) and not c.lines('EXAMPLE SCREEN', mk), sl)
    # ---- can_open_itself ----
    r, _ = ask('asked to open itself: refused: can_open_itself=no')
    t.C('can_open_itself=no (default): the request is refused and logged', r and num(slot(), 'focus') == 0, str(r))
    mk = c.console_mark()
    run_("echo 'can_open_itself=yes' >> %s" % conf)
    c.wait_line('app example: declared in slot', 30, mk)
    run_('/usr/bin/vctl 1 src 0 cap 1')
    r, _ = ask('asked to open itself: refused: the HMI uses the video capture')
    run_('/usr/bin/vctl 1 src 1 cap 0')
    t.C('can_open_itself=yes while the rear-view camera uses the capture: refused', r and num(slot(), 'focus') == 0, str(r))
    for name, keys in (('main menu', 'MENU w4'), ('radio', 'RADIO w8'), ('the page of another app', None)):
        there = True
        if keys:
            e.nav(keys)
        else:
            there = app_page('status', 'Status')
        c.wait_quiet(4)
        n = num(slot(), 'opens')
        r, mk = ask('opened itself')
        scr = c.wait_line('EXAMPLE SCREEN', 30, mk)
        e.shot('apps-self-' + name.split()[-1])
        c.key('right')
        k = c.wait_line('EXAMPLE key ', 20, mk)
        sl = slot()
        t.C('can_open_itself=yes from %s: page 210, focus, screen, keys and n_opens as after an Open' % name, there and r and scr and k and num(sl, 'focus') == 1
            and num(sl, 'screen_owned') == 1 and re.search(r' opens=%d/%d ' % (n + 1, n + 1), sl), '%s | %s | %s' % (r, k, sl[:120]))
        if name == 'main menu':                                    # HmiMain refuses our actionEvents here: BACK and Open by focusEvent
            mk = c.console_mark()
            c.key('BACK')
            gone = c.wait_line('EXAMPLE screen given back', 30, mk)
            c.wait_quiet(4)
            mk = c.console_mark()
            e.nav('rot-4 w1 enter')                                # the app's page: focus to "Open Example", press
            t.C('  BACK leaves to the app\'s page, Open there opens it again', gone and c.wait_line('EXAMPLE SCREEN', 30, mk), str(gone))
        mk = c.console_mark()
        c.key('MENU')
        t.C('  MENU gives the screen back', c.wait_line('EXAMPLE screen given back', 30, mk))
    # ---- another app on screen ----
    app_page('status', 'Status')
    mk = c.console_mark()
    e.nav('rot-4 w1 enter')
    busy = c.wait_line('STATUS focus 1', 40, mk)
    r, _ = ask('asked to open itself: refused: another app is on screen')
    t.C('while another app is on screen: refused', busy and r, '%s | %s' % (busy, r))
    menu()
    # ---- Off / On ----
    mk = c.console_mark()
    run_('/usr/bin/touch %s/apps/example/DISABLE' % B)
    off = c.wait_line('EXAMPLE EXIT clean', 30, mk)
    mk2 = c.console_mark()
    run_('/mnt/EFS_RO/bin/sleep 5')
    quiet = not c.lines('EXAMPLE UP', mk2) and not_started(new_supervisor())
    run_('/usr/bin/rm %s/apps/example/DISABLE' % B)
    t.C('Off wins over start at boot: stopped, not started by a new supervisor; On again: from the next boot', off and quiet and not_started(mk2))
    c.wait_line('EXAMPLE UP pid=', 60, new_supervisor())
    # ---- deaths: restarted after 2, 4, 8 s, then given up; an Open starts it and the count again ----
    mk0 = c.console_mark()
    for i in range(4):
        mk = c.console_mark()
        signal('STOP' if i == 1 else '9')                         # the second time: a hang
        if i < 3:
            c.wait_line('EXAMPLE UP pid=', 60, mk)
        else:
            c.wait_line('given up until the next boot', 60, mk)
    mk = c.console_mark()
    run_('/mnt/EFS_RO/bin/sleep 10')
    L = sup(mk0)
    t.C('start=boot: a death or a hang -> again in 2, 4, 8 s; the 4th time given up',
        [w for l in L for w in re.findall(r'again in (\d+) s', l)] == ['2', '4', '8'] and any('HUNG' in l for l in L)
        and any('given up until the next boot' in l for l in L) and not c.lines('EXAMPLE UP', mk), ' | '.join(l for l in L if 'start=boot' in l))
    app_page('example', 'Example')
    mk = c.console_mark()
    e.nav('rot-4 w1 enter')
    scr = c.wait_line('EXAMPLE SCREEN', 60, mk)
    menu()
    mk = c.console_mark()
    signal('9')
    t.C('an Open still starts it, and the count starts again', scr and c.wait_line('again in 2 s (failure 1)', 30, mk) and c.wait_line('EXAMPLE UP pid=', 30, mk), str(scr))
    # ---- a clean exit ----
    mk = c.console_mark()
    signal('TERM')
    run_('/mnt/EFS_RO/bin/sleep 5')
    t.C('a clean exit (0) is not restarted', any('exited clean' in l for l in sup(mk)) and not c.lines('EXAMPLE UP', mk), ' | '.join(sup(mk)))
    camera.check(t, e, run_, 'example', ('BACK', 'MENU'))
    # ---- removed and installed again: the choice is gone ----
    out = run_('ksh %s/bin/app.sh uninstall example; ksh %s/bin/app.sh install example %s; ksh %s/bin/app.sh list' % (B, B, SRC, B))
    t.C('uninstalled and installed again: start at boot is off', re.search(r'disk  example\r?\n', out + '\n'), out.strip()[-120:])


def run_start(t: Test) -> int:
    log = []
    with t.emu(enable_apps=True) as e:
        c = e.ctl

        def run_(cmd, secs=120):
            out = c.sh(cmd, secs)
            log.append('$ ' + cmd + '\n' + out)
            return out

        c.wait_line('apps: scan complete', 300, 0)
        properties(t, e, run_, lambda: run_(B + '/bin/cicprobe apps'))
        tt = run_('/usr/bin/pidin -p HmiMain')
        st = c.status()
        t.C('HmiMain alive throughout, no reset', 'HmiMain' in tt and st['resets'] == 0, 'resets %d' % st['resets'])
        t.save('apps-start.txt', '\n'.join(log) + '\n----\n' + '\n'.join(c.lines('CICSUP') + c.lines('EXAMPLE')))
    return t.finish()


def run(t: Test) -> int:
    log = []
    aa = not t.skip('aa', 'AA declared and untouched, the one-app entry (aa\'s page)')
    doom = not t.skip('doom', 'Doom declared, untouched and uninstalled')
    hud = not t.skip('hud', 'the head-up display app declared, untouched and uninstalled')
    car = not t.skip('car', 'the Car app declared, untouched and uninstalled')
    apps = ['aa'] * aa + ['car'] * car + ['doom'] * doom + ['example'] + ['hud'] * hud + ['status']
    kept = ', '.join(n for n in apps if n != 'example')
    with t.emu(enable_apps=True) as e:
        c = e.ctl

        def run_(cmd, secs=120):
            out = c.sh(cmd, secs)
            log.append('$ ' + cmd + '\n' + out)
            return out

        def shim():
            return [l.strip() for l in run_('/bin/cat ' + SHIMLOG).replace('\r', '\n').splitlines() if l.startswith('SHIM ')]

        def probe():
            return run_(B + '/bin/cicprobe apps')

        def renders(L):
            return [l for l in L if l.startswith('SHIM render')]

        def slot_of(p, name):
            m = re.search(r'^slot (\d+) name="%s"' % name, p.replace('\r', ''), re.M)
            return int(m.group(1)) if m else None

        def example_page(n0):
            """back to the example's page after MENU (the HMI may reopen the plugin's last page by itself)"""
            e.to_app('example')
            return shim()[n0:]

        c.wait_line('apps: scan complete', 300, 0)          # the supervisor's first scan: every app declared
        p = probe()
        t.C('platform up: supervisor running, %s declared' % ', '.join(apps), re.search(r'sup=[1-9]', p) and all('name="%s"' % n in p for n in apps),
            ' | '.join(l[:40] for l in p.splitlines()[:4]))
        # ---- the example's setting before any Open: shown, changed through the supervisor, nothing starts ----
        mk0 = c.console_mark()
        e.to_app('example', 'pre')
        L = shim()
        k = slot_of(p, 'example')
        t.C('before any Open: the example\'s page shows its setting from example.conf ("Greeting: Hello"), status not running',
            'SHIM Open Example %d' % k in L and 'SHIM Greeting: Hello 0' in L and 'SHIM Status: not running %d' % k in L
            and not any('Settings appear after Open' in l for l in L), ' | '.join(L[-6:]))
        n0 = len(L)
        mk = c.console_mark()
        e.nav('rot+2 w1 enter w6')                                # focus Open -> Status -> Greeting
        c.wait_line("app example: settings 'example --set greeting=1'", 60, mk)
        L = shim()[n0:]
        conf = run_('/bin/cat %s/apps/example/example.conf' % B)
        sup = c.lines('app example:', mk, ('echo', 'kill'))
        t.C('pressed before any Open: the page shows "Greeting: Hi", the supervisor stored it (example --set -> example.conf), the app never started',
            'SHIM setting 0 -> 1' in L and 'SHIM Greeting: Hi 0' in L and 'greeting = hi' in conf and any("'example --set greeting=1' -> 0" in l for l in sup)
            and not c.lines('EXAMPLE UP', mk0), ' | '.join(sup[-1:]) + ' | ' + conf.strip())
        c.key('MENU')
        e.settle('example-menu', None, quiet=3, cap=30)
        # ---- uninstall + install the example (PERSISTENT, /mnt/hbuser only) ----
        run_('/bin/mkdir /mnt/hbuser/tmp %s 2>/dev/null; /bin/cp %s/apps/example/app.conf %s/apps/example/example %s/' % (SRC, B, B, SRC))  # QNX mkdir -p fails on /mnt
        out = run_('ksh %s/bin/app.sh uninstall example; echo RC=$?' % B)
        p = probe()
        t.C('app.sh uninstall example: apps/example removed, its slot freed' + (', %s untouched' % kept if kept else ''),
            'RC=0' in out and 'name="example"' not in p and all('name="%s"' % n in p for n in apps if n != 'example'), ' | '.join(l for l in out.splitlines() if l.startswith(('RUN', '==', 'ABORT', 'slot'))))
        mk = c.console_mark()
        out = run_('ksh %s/bin/app.sh install example %s; echo RC=$?' % (B, SRC))
        c.wait_line("app example: settings '", 60, mk)
        p = probe()
        k = slot_of(p, 'example')
        t.C('app.sh install example: copied to apps/example (app.conf last), the supervisor declares it in a free slot within seconds',
            'RC=0' in out and 'declared example: slot' in out and k is not None and 'title="Example"' in p,
            ' | '.join(l for l in out.splitlines() if l.startswith(('RUN', 'declared', 'ABORT', 'NOTE'))))
        out = run_('/mnt/EFS_RO/bin/ls %s/apps/example' % B)
        t.C('apps/example holds exactly the files of files.txt (app.conf, example)', sorted(x for x in out.split() if x not in ('.', '..')) == ['app.conf', 'example'], ' '.join(out.split()))
        sl = next((l for l in p.splitlines() if 'name="example"' in l), '')
        t.C('installed: the supervisor published its settings at once (example --settings: 1 setting, Hello from the absent file), not started',
            ' state=0 ' in sl and 'settings=1 cur=0' in sl, sl[-60:])
        # ---- the entry is a list ----
        rows = e.app_rows()
        n0 = len(shim())
        e.to_app('example', 'list')                               # the list, then the example's row (the HMI may reopen the list by itself)
        L = shim()[n0:]
        titles = {'aa': 'Android Auto', 'car': 'Car', 'doom': 'Doom', 'example': 'Example', 'hud': 'Head-up display', 'status': 'Status'}
        t.C('%d apps: page 10 is the list (row 1 = the Open button, rows 2-%d the others, in slot order; status, settings, hint hidden)' % (len(rows), len(rows)),
            all('SHIM %s %d row %d' % (titles[n], r, slot_of(p, n)) in L for r, n in enumerate(rows)) and any(l.startswith('SHIM render page %d apps %d' % (len(rows), len(rows))) for l in L),
            ' | '.join(L))
        r = rows.index('example')
        page = e.shot('apps-2-example-page')
        t.C('its row -> page 30 = the example\'s page: "Open Example", Status: not running, its setting shown ("Greeting: Hello")',
            'SHIM row %d on the list page 1' % k in L and 'SHIM Open Example %d' % k in L and 'SHIM Status: not running %d' % k in L and 'SHIM Greeting: Hello 0' in L,
            ' | '.join(L))
        # ---- Open: the supervisor starts it, screen + keys go to the app ----
        mk = c.console_mark()
        e.nav('rot-4 w1 enter')                                   # focus to "Open" (the HMI keeps the page's last focused row), press
        up = bool(c.wait_line('EXAMPLE UP pid=', 60, mk))
        first = c.wait_line('EXAMPLE SCREEN', 30, mk)
        shot1 = e.settle('apps-2b-example-screen', page, quiet=3, cap=30)
        c.key('right')
        second = c.wait_line('| Hello! | Keys: 2 |', 30, mk) if first else None
        time.sleep(3)
        shot2 = e.shot('apps-2c-example-keys')
        ex = c.lines('EXAMPLE', mk)
        sup = c.lines('app example:', mk, ('echo', 'kill'))
        t.C('Open: supervisor starts the example (own process, its priority), the app gets the focus and the iDrive keys',
            up and any('started pid' in l for l in sup) and any('focus 1' in l for l in ex) and any(l.startswith('EXAMPLE key ') for l in ex),
            ' | '.join(sup[:1] + ex[:4]))
        t.C('Open: the example draws its own screen (not black, not the HMI page): Example / Hello! / Keys: 0 / Last key: none / MENU to exit',
            bool(first) and 'Hello! | Keys: 0 | Last key: none' in first and shot1 and nonblack(shot1) > 20000 and pdiff(page, shot1) > 50000,
            '%s | nonblack %s' % (first, nonblack(shot1) if shot1 else None))
        t.C('a key press redraws it: Keys: 2, Last key: up (the screen changed)',
            bool(second) and 'Last key:' in second and second.endswith('up') and shot1 and shot2 and pdiff(shot1, shot2) > 1000, str(second))
        p = probe()
        t.C('its slot: running, status from the app ("Hello, 2 keys"), one setting declared', re.search(r'slot %d name="example" title="Example" state=1 ' % k, p)
            and 'status="Hello, 2 keys"' in p and 'settings=1' in p, next((l for l in p.splitlines() if 'name="example"' in l), ''))
        # ---- MENU, back to the example's page: change its setting ----
        mk_m = c.console_mark()
        c.key('MENU')
        back = c.wait_line('EXAMPLE screen given back', 30, mk_m)
        time.sleep(5)
        n0 = len(shim())
        L = example_page(n0)
        t.C('MENU: the example gives its screen back to the HMI (cf_lmgr_close), the app keeps running', bool(back), str(back))
        t.C('the example\'s page while it runs: "Greeting: Hello", status from the app', 'SHIM Greeting: Hello 0' in L and 'SHIM Status: Hello, 2 keys %d' % k in L
            and any(l.startswith('SHIM render app page 1 alive 1') for l in L), ' | '.join(L))
        mk = c.console_mark()
        n0 = len(shim())
        for _ in range(4):                                        # focus walks Open -> Status -> setting 0
            e.nav('rot+1 w1 enter w3')
            if any(l.startswith('SHIM setting 0 ') for l in shim()[n0:]):
                break
        time.sleep(3)
        L = shim()[n0:]
        e.shot('apps-3-setting')
        ex = c.lines('EXAMPLE', mk)
        conf = run_('/bin/cat %s/apps/example/example.conf' % B)
        t.C('setting pressed: shim -> want, the app writes example.conf and publishes the value; the page shows "Greeting: Hi"',
            'SHIM setting 0 -> 1' in L and 'SHIM Greeting: Hi 0' in L and 'SET greeting = hi: example.conf written' in c.console_since(mk) and 'greeting = hi' in conf,
            ' | '.join(L[-4:] + ex[-1:]) + ' | ' + conf.strip())
        # ---- kill -9: the supervisor reports and restores ----
        c.key('MENU')
        time.sleep(4)
        mk = c.console_mark()
        run_('kill -9 %d; /mnt/EFS_RO/bin/sleep 3' % e.app_pid('example'))
        sup = c.lines('app example:', mk, ('echo', 'kill'))
        p = probe()
        t.C('kill -9 example: supervisor reports DIED (no restore hooks declared), slot shows died, HmiMain untouched',
            any('DIED status=0x' in l and '0/0 restore hooks ok' in l for l in sup) and re.search(r'slot %d name="example" title="Example" state=3 ' % k, p),
            ' | '.join(sup))
        n0 = len(shim())
        L = example_page(n0)
        t.C('the example\'s page after the death: setting with its last value, "Not running: Open starts it"',
            'SHIM Greeting: Hi 0' in L and 'SHIM Not running: Open starts it 1' in L and any(l.startswith('SHIM render app page 1 alive 0') for l in L), ' | '.join(L))
        if aa:
            # ---- uninstall example and doom: one app left, the entry is aa's page ----
            c.key('MENU')
            time.sleep(4)
            gone = [n for n in apps if n != 'aa']
            out = run_('; '.join('ksh %s/bin/app.sh uninstall %s; echo RC=$?' % (B, n) for n in gone), 360)
            p = probe()
            ls = run_('/mnt/EFS_RO/bin/ls %s/apps' % B)
            t.C('app.sh uninstall %s: removed, slots free, aa untouched' % ', '.join(gone), out.count('RC=0') == len(gone)
                and not any('name="%s"' % n in p for n in gone) and 'name="aa"' in p and [x for x in ls.split() if x not in ('.', '..')] == ['aa'], ' | '.join(l for l in out.splitlines() if l.startswith(('RUN', '==', 'ABORT'))))
            n0 = len(shim())
            e.nav('enter w20')
            L = shim()[n0:]
            if not (renders(L) and renders(L)[-1].startswith('SHIM render page') and 'alive' in renders(L)[-1]):
                e.nav('BACK w6')                                      # the HMI reopened the (removed) example's page: back to page 10
                L = shim()[n0:]
                if not any(re.match(r'SHIM render page \d+ alive', l) for l in L):
                    e.nav('MENU w4 ' + APPS_ENTRY)
                    L = shim()[n0:]
            e.shot('apps-4-single')
            t.C('one app again: the entry opens aa\'s page directly ("Open Android Auto")', 'SHIM Open Android Auto %d' % slot_of(p, 'aa') in L
                and any(re.match(r'SHIM render page \d+ alive 0', l) for l in L), ' | '.join(L))
        tt = run_('/usr/bin/pidin -p HmiMain')
        st = c.status()
        t.C('HmiMain alive throughout, no reset', 'HmiMain' in tt and st['resets'] == 0, 'resets %d' % st['resets'])
        t.save('apps.txt', '\n'.join(log) + '\n----\n' + '\n'.join(c.lines('CICSUP') + c.lines('EXAMPLE')))
    return t.finish()
