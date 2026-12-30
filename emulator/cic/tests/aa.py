"""Native Android Auto, the platform's app `aa`: without the phone (aa-route, aa-conf, aa-ui) and with it (aa)."""
import os
import re
import time

from .. import console
from ..features import aa as aa_feature
from ..screen import pdiff, rdiff, sel_row
from .harness import Test

D = '/mnt/hbuser/cicapps/apps/aa'                                # the app's directory (platform: apps/<name>)
ROUTE = D + '/naaroute'

ROUTE_RE = re.compile(r'ROUTE (\w[\w-]*) VP1 (src=\S+ cap=\S+ mode=\S+ vp=\S+ dim=\S+ std=\S+ bri=\S+ con=\S+ sat=\S+ dirty=\S+)')

def cpu_s(txt: str, name: str):
    """total CPU seconds (utime + stime) of the process from `pidin -p NAME times`; None if not found.
    QNX 6.3 format: pid name sid start-date start-time utime stime cutime cstime"""
    tot = None
    for l in txt.splitlines():
        if name not in l:
            continue
        f = re.findall(r'(?<![:\d])(\d+\.\d+)', l)
        if len(f) >= 4:
            tot = (tot or 0) + float(f[-4]) + float(f[-3])
    return tot


def route_state(c, tag: str = 'status', binary: str = ROUTE):
    """`naaroute status` (read-only): the capture state of VP1 as a string, or None"""
    t = c.sh('%s status' % binary, 60)
    m = [x.group(2) for x in ROUTE_RE.finditer(t) if x.group(1) == tag]
    return m[-1] if m else None


def route_ours(mode: str = 'normal') -> str:
    """what `naaroute set` must have put on VP1 for a screen mode (default naa.conf: full route, WEAVE, B/C/S kept)"""
    return 'src=1 cap=1 mode=WEAVE vp=0,0,720,%d dim=720x576' % {'full': 270, 'native': 480}.get(mode, 360)


def conf_file(t: Test, lines: list[str]) -> str:
    path = os.path.join(t.out, 'aa-test.conf')
    t.save('aa-test.conf', '\n'.join(lines) + '\n')
    return path


# ---------------------------------------------------------------- aa-route
def run_route(t: Test) -> int:
    """the route module without the phone: guest commands only (naaroute / vctl), HmiMain is up"""
    if t.skip('aa', 'the whole aa-route group'):
        return t.finish()
    log = []

    def run(c, cmd):
        out = c.sh(cmd, 60)
        log.append('$ ' + cmd + '\n' + out)
        return out
    with t.emu(enable_apps=True) as e:
        c = e.ctl
        s0 = route_state(c)
        t.C('status: capture state readable (dev-videoctrl found, firmware check passed)', s0 and 'dirty=0x0' in s0, s0)
        out = run(c, ROUTE + ' check; echo RC=$?')
        t.C("check: the car's dev-videoctrl accepted by its code signature", 'RC=0' in out and 'firmware ok: car dev-videoctrl' in out, out.strip().splitlines()[0] if out.strip() else '')
        out = run(c, ROUTE + ' set; echo RC=$?')
        s2 = route_state(c)
        t.C('set: AA route on VP1 (Root order: source, input size, viewport, deinterlace, capture, update)', 'RC=0' in out and s2 and s2.startswith(route_ours('normal')), s2)
        out = run(c, ROUTE + ' restore; echo RC=$?')
        s3 = route_state(c)
        t.C('restore: capture state identical to before', 'RC=0' in out and s3 == s0, s3)
        out = run(c, ROUTE + ' restore; echo RC=$?')
        t.C('restore without a record does nothing', 'nothing recorded' in out and route_state(c) == s0)
        # the HMI (Root) builds its own connection on the capture while AA holds it: rear-view camera = VP1 input 0, PAL crop
        run(c, ROUTE + ' set')
        run(c, '/usr/bin/vctl 1 src 0 vp 0,0,720,576 cap 1')
        out = run(c, ROUTE + ' restore; echo RC=$?')
        s4 = route_state(c)
        t.C('HMI took the capture during AA: restore leaves the HMI connection, puts back only the deinterlace mode',
            'RC=0' in out and s4 and s4.startswith('src=0 cap=1 mode=BOB vp=0,0,720,576'), s4)
        out = run(c, ROUTE + ' set; echo RC=$?')
        t.C('set while the HMI uses the capture: refused, nothing changed', 'RC=5' in out and route_state(c) == s4 and 'restore: nothing recorded' in run(c, ROUTE + ' restore'))
        run(c, '/usr/bin/vctl 1 cap 0')                           # the HMI ends its connection
        s5 = route_state(c)
        t.C('afterwards the capture is as before', s5 == s0, s5)
        # another client changes one of our fields while AA holds the capture
        out = run(c, '%s set; /usr/bin/vctl 1 mode 2; %s restore; echo RC=$?' % (ROUTE, ROUTE))
        s6 = route_state(c)
        t.C('a field the HMI changed after set is left as is (deinterlace changed by another client)', 'RC=0' in out and 'mode=ODD' in (s6 or ''), s6)
        run(c, '/usr/bin/vctl 1 mode 0')
        out = run(c, 'echo route=di > %s/route.conf; %s set; echo RC=$?' % (D, ROUTE))
        s7 = route_state(c)
        run(c, '%s restore; rm %s/route.conf' % (ROUTE, D))
        s8 = route_state(c)
        t.C('route=di (deinterlace only, for a DSP connection the HMI made itself): only the mode changes, restored after',
            'RC=0' in out and s7 == s0.replace('mode=BOB', 'mode=WEAVE') and s8 == s0, '%s / %s' % (s7, s8))
        tt = run(c, '/usr/bin/pidin -p naaroute; /usr/bin/pidin -p HmiMain')
        t.C('HmiMain alive, no naaroute left running', 'HmiMain' in tt and 'naaroute ' not in tt.replace('-p naaroute', ''))
        t.save('aa-route.txt', '\n'.join(log))
    return t.finish()


# ---------------------------------------------------------------- the rear-view camera (part of aa-conf)
CAM = (900, 0, 380, 480)                                          # where the played camera picture is: nowhere AA or the give-back would put it
CLEAR = '/usr/bin/sloginfo -c > /dev/null'                       # the system log: every client's layermanager calls
CAM_ON = '/usr/bin/vctl 1 src 0 vp 0,0,720,576 cap 1; %s; /usr/bin/vctl show %d,%d,%d,%d' % ((CLEAR,) + CAM)
CAM_OFF = '/usr/bin/vctl 1 cap 0'
CAM_STATE = 'src=0 cap=1 mode=BOB vp=0,0,720,576'


def _camera(t: Test, e, run):
    """AA is on screen.  vctl does what Root and HmiMain do for the camera: VP1 input 0, capture on, displayable 28 placed
    and shown.  AA draws its picture without the capture (hdview.h), so it must leave capture and displayables
    alone throughout.  The same holds with the phone's picture on screen (run_aa)."""
    c = e.ctl

    def ovl():
        m = re.search(r'OVL ctrl=0x[0-9a-f]+ stat=0x[0-9a-f]+ dst=(\d+),(\d+) size=(\d+),(\d+)', run('/usr/bin/vctl ovl'))
        return tuple(int(x) for x in m.groups()) if m else None

    def callers(calls: str = '') -> set:
        """the programs that called the layermanager (CALLS: only these functions, lmgr...)"""
        return set(re.findall(r'(\w+): lmgr' + calls, run('/usr/bin/sloginfo')))

    def untouched():
        who, st, o = callers(), route_state(c) or '', ovl()
        return not {'naad', 'cicsup'} & who and st.startswith(CAM_STATE) and o == CAM, '%s | %s | layermanager calls by %s' % (o, st, sorted(who))

    run(CAM_ON)
    time.sleep(5)
    ok, what = untouched()
    t.C('camera while AA is on screen: naad touches neither the capture nor the displayables', ok and ' focus=1 ' in e.slot('aa'), what)
    # the HMI opens its camera page: AA loses the focus, and asks for the screen again once the camera is off (can_open_itself)
    mk = c.console_mark()
    c.key('MENU')
    lost = c.wait_line('focus lost', 30, mk)
    seen = c.wait_line('camera: it took the screen from AA', 30, mk)
    # AA may close its own window (it had a picture), but show, place or size nothing.  (The place is the HMI's here: it shows its own
    # page, vctl's camera is under it)
    who, st = callers('(?:Show|Set|Resize)'), route_state(c) or ''
    t.C('focus lost with the camera up: naad sees why, shows and moves nothing', lost and seen and not {'naad', 'cicsup'} & who and st.startswith(CAM_STATE),
        '%s | %s | shown, placed or sized by %s' % (seen, st, sorted(who)))
    mk = c.console_mark()
    run(CAM_OFF)
    asked = c.wait_line('camera: off again -> AA asks to come back (1)', 30, mk)
    back = c.wait_line('focus gained', 60, mk)
    t.C('camera off: AA comes back on screen by itself', asked and back and ' focus=1 ' in e.slot('aa'), '%s | %s' % (asked, back))
    # naad stopped first (signal 23 = SIGSTOP), so that it dies still on screen, with the camera already up
    pid = e.app_pid('aa')
    mk = c.console_mark()
    run('kill -23 %d; %s; kill -9 %d' % (pid, CAM_ON, pid))
    died = c.wait_line('app aa: DIED', 60, mk)
    time.sleep(2)
    ok, what = untouched()
    t.C('naad killed with the camera up: both restore hooks ran, neither they nor the supervisor covered or moved the camera',
        died and '2/2 restore hooks ok' in died and ok, '%s | %s' % (what, died))
    run(CAM_OFF)


# ---------------------------------------------------------------- aa-conf
def run_conf(t: Test) -> int:
    """the settings file (car/apps/aa/naa.conf) end to end, without the phone (libcicaa starts, logs, and waits for a USB phone).
    Run 1: naa.conf staged by `cic run --aa-conf` (driver right, logging on, audio usb, a capture crop, an invalid deinterlace, an unknown key,
    a keymap with one bad pair), Open from the HMI: the values, the files made from them, the video chip's program started.  Run 2: naa.conf
    changed in the guest (invalid driver -> left, logging off), the daemon stopped, Open again: the new values take effect.  Then the
    rear-view camera, played by vctl."""
    if t.skip('aa', 'the whole aa-conf group'):
        return t.finish()
    extra = ['driver = right', 'logging = on', 'audio = usb', 'route_viewport = 0,0,720,480', 'deinterlace = sideways', 'colour = red', 'keymap = 12:62, 15:9999']
    log = []

    with t.emu(enable_apps=True, aa_conf=conf_file(t, extra)) as e:
        c = e.ctl

        def run(cmd, secs=60):
            out = c.sh(cmd, secs)
            log.append('$ ' + cmd + '\n' + out)
            return out

        def opened(mk):
            """Open pressed: naad is up, the video chip runs its program, and the first try for a phone is over -> naad's lines"""
            e.press_open('aa')
            for what in (' UP pid=', 'video: cicaalive pid=', 'session start'):
                c.wait_line(what, 120, mk)
            L = c.lines('NAAD', mk)
            log.append('\n'.join(L))
            return L, [l for l in L if ' CONF ' in l], next((l for l in L if 'CONF screen=' in l), '')

        def files():
            return run('/bin/ls %s %s/logs' % (D, D)).split()
        for _ in range(3):                                        # again when another program's console output got mixed in
            out = run('/bin/cat %s/naa.conf' % D)
            if out.rstrip().endswith(extra[-1]):
                break
        t.C('cic staged naa.conf = the image default (commented) + the host lines at the end',
            '# naa.conf -- settings of native Android Auto' in out and out.rstrip().splitlines()[-1].strip() == extra[-1] and extra[0] in out,
            '%d lines, last: %s' % (len(out.splitlines()), out.rstrip().splitlines()[-1] if out.strip() else ''))
        s0 = route_state(c)
        # ---- run 1: Open ----
        e.to_app('aa', 'aaconf')
        L, conf, summ = opened(c.console_mark())
        t.C('Open: naad started and read naa.conf (the whole screen, driver right, logging on, deinterlace default weave, the keymap)',
            all(' %s ' % w in summ for w in ('CONF screen=1280x480', 'driver=right', 'logging=on', 'deinterlace=weave', 'viewport=fixed', 'keymap=2:4,8:23,9:19,10:20,11:21,12:62')), summ)
        t.C('invalid value / unknown key / bad keymap pair: one log line each, default used, nothing stops',
            any("deinterlace = 'sideways' is not valid" in l and 'default weave' in l for l in conf) and any("unknown key 'colour'" in l for l in conf)
            and any("keymap pair '15:9999'" in l for l in conf) and any('session start' in l for l in L),
            ' | '.join(l.split(' CONF ', 1)[1] for l in conf if 'line' in l))
        have, out = files(), run('/bin/cat %s/route.conf %s/gps.txt %s/driver.txt %s/video.txt %s/maxfps.txt' % ((D,) * 5)).replace('\r', '')
        t.C('files made from naa.conf: driver.txt right, route.conf (crop 0,0,720,480, weave), video.txt (a 1280x480 picture), 30 pictures a second, '
            'hd.on, logs.on, phonestatus.on, gps.txt off, no aaaudio.on',
            all(w in out.split('\n') for w in ('viewport=0,0,720,480', 'deinterlace=weave', 'route=full', 'off', 'right', '0 240 180 topleft', '30'))
            and {'hd.on', 'logs.on', 'phonestatus.on'} <= set(have) and 'aaaudio.on' not in have, ' '.join(out.split()))
        t.C('audio = usb: accepted, logged as not available in native AA yet, Bluetooth used',
            any('USB audio is not available in native AA yet' in l for l in conf) and 'audio=bt(usb requested)' in summ)
        s1 = route_state(c)
        t.C('the video chip runs the changed program and the decoder is started; the video capture is not used',
            any('video: cicaalive pid=' in l for l in L) and not any('video: cannot' in l or 'decoder missing' in l for l in L) and s1 == s0, '%s | %s' % (s1, ' | '.join(l for l in L if 'video' in l)))
        out = run('/bin/cat %s/logs/cicaa.log; echo ===; /bin/cat %s/logs/naad.log' % (D, D), 120)
        t.C('logging = on: logs/cicaa.log (libcicaa) and logs/naad.log (naad, incl. the CONF lines) written', '=== libcicaa' in out and 'CONF screen=1280x480' in out, '%d bytes' % len(out))
        mk = c.console_mark()
        c.key('right')
        c.wait_line('KEY 12 -> android 62 up', 30, mk)
        kl = [l for l in c.lines('NAAD', mk) if ' KEY ' in l]
        t.C('keymap from naa.conf: pad right (CIC 12) -> android 62', any('KEY 12 -> android 62 down' in l for l in kl), ' | '.join(kl))
        out = run(ROUTE + ' set; echo RC=$?')
        s2 = route_state(c)
        run(ROUTE + ' restore')
        t.C('the route module takes the crop from the generated route.conf (0,0,720,480, WEAVE)', 'RC=0' in out and s2 and s2.startswith(route_ours('native')), s2)
        # ---- run 2: naa.conf edited on the unit, daemon stopped, Open again ----
        mk = c.console_mark()
        c.key('MENU')
        c.wait_line('focus lost', 30, mk)
        pid = e.app_pid('aa')
        run("echo 'driver = middle' > %s/naa.conf; echo 'logging = off' >> %s/naa.conf; kill %d" % (D, D, pid))
        c.wait_line('app aa: exited clean', 60, mk)
        run('/bin/rm -f %s/logs/cicaa.log %s/logs/naad.log' % (D, D))
        e.to_app('aa', 'aaconf2')
        L, conf, summ = opened(c.console_mark())
        t.C('changed naa.conf takes effect at the next start: invalid driver -> default left (logged), logging off, the keymap the default again',
            e.app_pid('aa') != pid and any("driver = 'middle' is not valid" in l and 'default left' in l for l in conf)
            and all(' %s ' % w in summ for w in ('driver=left', 'logging=off', 'viewport=auto', 'keymap=2:4,8:23,9:19,10:20,11:21,12:22')), summ)
        have, out = files(), run('/bin/cat %s/route.conf' % D)
        t.C('its files follow: no driver.txt, the default crop; logging off: no logs.on, no new cicaa.log / naad.log',
            not {'driver.txt', 'logs.on', 'cicaa.log', 'naad.log'} & set(have) and 'viewport=0,0,720,270' in out, ' '.join(have))
        _camera(t, e, run)
        t.C('HmiMain alive throughout (no reset)', e.alive() and c.status()['resets'] == 0)
        t.save('aa-conf.txt', '\n'.join(log))
    return t.finish()


# ---------------------------------------------------------------- aa-ui
LABELS = ('Logging', 'Autoconnect', 'Wireless', 'Driver side', 'Stay on in calls', 'Voice via Bluetooth', 'Wheel voice button')
ROWS = 3 + len(LABELS)                                            # the page: Open, Status, the settings, the hint


def run_ui(t: Test) -> int:
    """the settings on the HMI's Android Auto page, without the phone.  Before the first Open: the settings published by the supervisor
    (naad --settings) from naa.conf, changeable: Driver side pressed -> the supervisor stores it (naad --set), nothing starts.  Open ->
    naad declares its settings in shared memory and uses the stored value.  Logging and Wheel voice button changed with iDrive keys on the
    page -> naad rewrites naa.conf (only those values; comments and the other lines kept), applies them and the page shows the new values.
    naad killed -> page keeps the values; Open -> the new naad reads the file and the page shows the stored values.  HmiMain alive, no reset."""
    if t.skip('aa', 'the whole aa-ui group'):
        return t.finish()
    log = []
    with t.emu(enable_apps=True) as e:
        c = e.ctl

        def run(cmd, secs=120):
            out = c.sh(cmd, secs)
            log.append('$ ' + cmd + '\n' + out)
            return out

        def page(tag, alive):
            """the AA page opened -> the shim's lines of its last drawing"""
            n0 = len(e.shim_lines())
            e.to_app('aa', tag)
            return last(e.wait_shim('SHIM render app page %d alive %d' % (len(LABELS), alive), n0))

        def last(new):
            at = [i for i, l in enumerate(new) if l.startswith('SHIM Open Android Auto')]
            return new[at[-1]:] if at else new

        def shows(new, alive, *values):
            """the page has all settings, in order, with these values"""
            want = ['SHIM %s: %s %d' % (label, v, i) for i, (label, v) in enumerate(zip(LABELS, values))]
            return all(l in new for l in want) and any(re.match(r'SHIM render .*%d alive %d$' % (len(LABELS), alive), l) for l in new)

        def pressed(i, value):
            """setting i pressed once -> the page as drawn after it"""
            n0 = len(e.shim_lines())
            e.press_setting(i, ROWS)
            new = e.wait_shim('SHIM render after press', n0)
            return 'SHIM %s: %s %d' % (LABELS[i], value, i) in new, new

        def open_aa():
            mk = c.console_mark()
            e.press_open('aa')
            for what in (' UP pid=', 'video: cicaalive pid=', 'session ended'):      # nobody answers: the page says so then
                c.wait_line(what, 120, mk)
            c.key('MENU')
            c.wait_line('focus lost', 30, mk)
            for _ in range(60):
                if 'status="waiting for phone"' in e.slot('aa'):
                    break
                time.sleep(1)
            L = c.lines('NAAD', mk)
            log.append('\n'.join(L))
            return L, next((l for l in L if 'CONF screen=' in l), '')

        hint = 'SHIM Not running: Open starts it %d' % len(LABELS)
        mk0 = c.console_mark()
        new = page('aaui-0', 0)
        t.C('before the first Open: the seven settings from naa.conf are on the page, "Not running: Open starts it"',
            shows(new, 0, 'Off', 'Off', 'On', 'Left', 'On', 'Off', 'On') and hint in new, ' | '.join(new))
        # ---- a change before any Open: the supervisor stores it through naad --set; nothing starts ----
        mk = c.console_mark()
        ok, new = pressed(3, 'Right')
        stored = c.wait_line("app aa: settings 'naad --set driver=1' -> 0", 60, mk)
        conf = run('/bin/cat %s/naa.conf' % D).replace('\r', '')
        t.C('Driver side pressed before any Open: page shows Right at once; the supervisor ran naad --set (naa.conf driver = right)',
            ok and stored and '\ndriver = right' in conf, '%s | %s' % (stored, ' | '.join(new)))
        ps = run('/usr/bin/pidin -p naad')
        t.C('nothing started for it: no naad process, no session, no route activity since boot',
            not any(' UP pid=' in l or 'session start' in l or 'route set' in l for l in c.lines('NAAD', mk0)) and 'naad ' not in ps.replace('-p naad', ''),
            ps.strip()[-80:])
        # ---- Open: naad starts, declares, publishes from naa.conf (with the stored choice) ----
        L, summ = open_aa()
        t.C('Open: naad uses the value stored before the Open (CONF driver=right)', ' driver=right ' in summ, summ)
        new = page('aaui-1', 1)
        t.C('Open: naad declared its settings in shared memory; the page shows them from naa.conf, and "Status: waiting for phone"',
            any('SETTINGS declared %d' % len(LABELS) in l for l in L) and shows(new, 1, 'Off', 'Off', 'On', 'Right', 'On', 'Off', 'On') and hint not in new
            and 'SHIM Status: waiting for phone 0' in new, ' | '.join(new))
        # ---- change Logging and Wheel voice button with the iDrive on the page ----
        mk = c.console_mark()
        ok1, new1 = pressed(0, 'On')
        w1 = c.wait_line('SET logging = on: naa.conf written (now)', 30, mk)
        ok2, new2 = pressed(6, 'Off')
        w2 = c.wait_line('SET voice_button = off: naa.conf written (now)', 30, mk)
        t.C('page: Logging Off -> On, Wheel voice button On -> Off (shown at once after each press)', ok1 and ok2, ' | '.join(new1[-10:] + new2[-10:]))
        applied = c.wait_line(' calls=on voice_bt=off voice_button=off', 30, mk)
        t.C('naad: naa.conf written for both, applied now (no session runs)', w1 and w2 and applied and ' logging=on ' in applied, '%s | %s | %s' % (w1, w2, applied))
        with open(aa_feature.DEFAULT) as f:
            dl = f.read().strip('\n').split('\n')
        for _ in range(3):                                        # the cat shares the serial console with other programs' lines: once more if one
            cl = run('/bin/cat %s/naa.conf' % D).replace('\r', '').strip('\n').split('\n')      # got mixed in
            if len(cl) == len(dl):
                break
            c.wait_quiet(4)
        diff = [(x, y) for x, y in zip(dl, cl) if x != y]
        t.C('naa.conf on the unit: logging = on, voice_button = off, driver = right; every other line (comments included) byte-identical',
            len(cl) == len(dl) and sorted(diff) == sorted([('logging = off', 'logging = on'), ('driver = left', 'driver = right'), ('voice_button = on', 'voice_button = off')]),
            '%d/%d lines, diff %s' % (len(cl), len(dl), diff))
        out = run('/bin/ls %s %s/logs' % (D, D))
        t.C('derived files: logs.on + logs/naad.log written at once, no naa.conf.tmp left', 'logs.on' in out and 'naad.log' in out and 'naa.conf.tmp' not in out, ' '.join(out.split()))
        # ---- the page after leaving and coming back: naad's published state ----
        new = page('aaui-3', 1)
        now = ('On', 'Off', 'On', 'Right', 'On', 'Off', 'Off')
        t.C('page re-entered: shows naad\'s published values, no "next connection" star', shows(new, 1, *now) and not any(' *' in l for l in new), ' | '.join(new))
        # ---- naad killed; Open: the new naad reads the stored values ----
        c.key('MENU')
        c.wait_quiet(3)
        s_before = route_state(c)
        mk = c.console_mark()
        run('kill -9 %d' % e.app_pid('aa'))
        c.wait_line('app aa: DIED', 60, mk)
        sup = c.lines('app aa:', mk, ('echo', 'kill'))
        log.append('\n'.join(sup))
        t.C("supervisor: naad DIED -> the app's restore hooks ran ('naaroute restore', 'naad --restore'), screen given back, capture state unchanged",
            any('DIED status=0x' in l and '2/2 restore hooks ok' in l for l in sup) and any("hook 'naaroute restore' -> 0" in l for l in sup)
            and any("hook 'naad --restore' -> 0" in l for l in sup) and route_state(c) == s_before, ' | '.join(sup))
        new = page('aaui-4', 0)
        t.C('naad dead: the page keeps the last values (changeable through the supervisor) with "Not running: Open starts it"', shows(new, 0, *now) and hint in new, ' | '.join(new))
        L, summ = open_aa()
        new = page('aaui-5', 1)
        t.C('Open after the death: new naad reads naa.conf and the page shows it live again',
            all(' %s ' % w in summ + ' ' for w in ('driver=right', 'logging=on', 'voice_button=off')) and shows(new, 1, *now), summ + ' | ' + ' | '.join(new))
        t.C('HmiMain alive throughout, no watchdog reset', e.alive() and c.status()['resets'] == 0, str(c.status()['reboots']))
        t.save('aa-ui.txt', '\n'.join(log))
    return t.finish()


# ---------------------------------------------------------------- phone tests
RAIL = (0, 0, 92, 480)                                             # the phone's own column of icons, on the driver's side (left)


def _phone_lost(aa) -> bool:
    try:
        with open(aa['relay_log']) as f:
            log = f.read()
    except OSError:
        return False
    return 'phone->guest 0 B' in log or 'phone connect failed' in log


def run_aa(t: Test) -> int:
    """native AA with the phone (USB debugging on, `adb forward tcp:5277 tcp:5277`, Android Auto's head unit server started, unlocked):
    Open -> the phone's picture in the CIC window, 1:1; knob, press, pad and BACK reach the phone; MENU -> HMI menu, the phone gets nothing
    more; Open -> the same session's picture again; naad killed -> HMI usable; Open -> a new session; the rear-view camera covers the live
    picture and gives it back; HmiMain alive throughout.  The capture (VP1) stays as it was: AA draws its picture itself."""
    if t.skip('aa', 'the whole aa group'):
        return t.finish()
    from ..config import cfg
    if not aa_feature.wait_phone(cfg.aa.phone_port):
        console.bad('PHONE-BUSY')
        return 3
    log = []
    with t.emu(enable_apps=True, aa_conf=conf_file(t, ['logging = on']), phone=True) as e:
        c = e.ctl
        aa = c.status()['aa']

        def run(cmd, secs=120):
            out = c.sh(cmd, secs)
            log.append('$ ' + cmd + '\n' + out)
            return out

        def match(p):
            return aa_feature.picture_match(p, aa['overlay'])

        def wait_pic(name, cap, want=True):
            """until the window shows the phone's picture (WANT False: no longer shows it) -> (seconds, screenshot), (None, last one)"""
            t0, p = time.time(), None
            while time.time() - t0 < cap and not _phone_lost(aa):
                p = e.shot(name)
                if (match(p) > 0.6) == want:
                    return round(time.time() - t0, 1), p
                time.sleep(1)
            if _phone_lost(aa):
                console.bad('PHONE-NOT-ANSWERING: on the phone: reconnect USB, Android Auto settings -> menu -> Stop/Start head unit server; '
                            'on this computer: adb forward tcp:5277 tcp:5277')
            return None, p

        def changed(name, ref, act, box, least, cap=20):
            """ACT, then until at least LEAST pixels in BOX differ from REF -> (screenshot, pixels)"""
            act()
            end = time.time() + cap
            while True:
                time.sleep(1)
                p = e.shot(name)
                n = rdiff(ref, p, box)
                if n >= least or time.time() > end:
                    return p, n

        def keys(mk):
            return [l for l in c.lines('NAAD', mk, ('echo', 'kill')) if ' KEY ' in l]

        def times():
            return run('/usr/bin/pidin -p naad times; /usr/bin/pidin -p HmiMain times', 60)

        def open_aa(name, cap):
            e.to_app('aa', name)
            ok = e.press_open('aa')
            secs, p = wait_pic(name, cap)
            return ok, secs, p

        e.main_menu()
        pm0 = e.settle('menu', None)
        row0 = sel_row(pm0)
        s0 = route_state(c)
        mk = c.console_mark()
        ok, secs, p0 = open_aa('aa-first', 90)
        t.result['first_picture_s'] = secs
        t.C("Open: AA on screen, session, the phone's picture in the window", ok and secs is not None and c.lines('session state 3', mk),
            'after %s s, match %.2f' % (secs, match(p0) if p0 else 0))
        if secs is None:
            return t.finish()
        t.C('the capture is as it was before Open', s0 and route_state(c) == s0, s0)
        n0, c0 = aa_feature.frames_decoded(aa['overlay']), times()
        time.sleep(30)
        n1, c1 = aa_feature.frames_decoded(aa['overlay']), times()
        cpu = {n: round((cpu_s(c1, n) or 0) - (cpu_s(c0, n) or 0), 2) for n in ('naad', 'HmiMain')}
        t.result['cpu_30s'], t.result['frames_30s'] = cpu, n1 - n0
        console.say('INFO 30 s of streaming: %d pictures decoded, guest CPU %s' % (n1 - n0, cpu))

        # ---- iDrive -> phone.  Counter-clockwise first: the selection starts on the last icon of the rail ----
        mk = c.console_mark()
        pa = e.shot('aa-pre')
        pl, dl = changed('aa-rotl', pa, lambda: c.rot(-1), RAIL, 300)
        pr, dr = changed('aa-rotr', pl, lambda: c.rot(1), RAIL, 300)
        kl = keys(mk)
        t.C('knob: the selection on the phone moves both ways', dl >= 300 and dr >= 300 and any('rotary -1' in l for l in kl) and any('rotary +1' in l for l in kl),
            'rail: ccw %d px, cw %d px' % (dl, dr))
        pp, dp = changed('aa-press', pr, lambda: c.key('enter'), (92, 0, 1280, 480), 20000)
        t.C('press reaches the phone: its picture changes', dp >= 20000 and any('android 23 down' in l for l in keys(mk)), '%d px' % dp)
        for k in ('right', 'down', 'BACK'):
            c.key(k)
            time.sleep(1)
        end = time.time() + 20
        while time.time() < end and not any('android 4 up' in l for l in keys(mk)):
            time.sleep(1)
        kl = keys(mk)
        t.C('pad and BACK reach the phone, pressed and released', all(any('android %d %s' % (k, d) in l for l in kl) for k in (22, 20, 4) for d in ('down', 'up')),
            ' | '.join(kl[-6:]))
        t.C('short BACK stays in AA', wait_pic('aa-afterback', 20)[0] is not None and ' focus=1 ' in e.slot('aa'), e.slot('aa')[:120])

        # ---- MENU: the HMI has screen and keys ----
        mk = c.console_mark()
        c.key('MENU')
        lost = c.wait_line('focus lost', 30, mk)
        pmn = e.settle('aa-menu', None, quiet=4, cap=60)
        d = rdiff(pm0, pmn, (0, 60, 840, 480), 0)
        t.C("MENU: the HMI's main menu as before Open, the capture too", lost and d < 200 and sel_row(pmn) == row0 and route_state(c) == s0, '%d px, row %s' % (d, sel_row(pmn)))
        mk = c.console_mark()
        c.rot(1)
        r1 = sel_row(e.settle('aa-menu-rot', pmn))
        t.C('at the menu: the knob moves the menu, the phone gets nothing', r1 == (row0 or 0) + 1 and not keys(mk), 'row %s -> %s, keys to the phone: %d' % (row0, r1, len(keys(mk))))
        pid = e.app_pid('aa')
        ok, secs, _ = open_aa('aa-reopen', 60)
        t.C('Open again: the same program and session, its picture is back', ok and secs is not None and e.app_pid('aa') == pid and not c.lines('session start', mk), 'after %s s' % secs)

        # ---- another app in between, and no graphics memory for the window (the layermanager crashed on it: black screen, restart) ----
        c.key('MENU')
        lm = run('/usr/bin/pidin -p layermanager').split()[-6:-5]
        e.to_app('status', 'aa-status')
        other = e.press_open('status')
        ok, secs, _ = open_aa('aa-after-app', 60)
        t.C('another app opened in between, then AA again: its picture is back', other and ok and secs is not None, 'after %s s' % secs)
        c.key('MENU')
        c.sh_nowait('/usr/bin/gfxhog 0 > /dev/shmem/gfxhog.log 2>&1 &')
        for _ in range(60):
            time.sleep(1)
            if 'HOG holds' in run('/bin/cat /dev/shmem/gfxhog.log'):
                break
        e.to_app('aa', 'aa-full')
        mk = c.console_mark()
        e.press_open('aa', 20)
        said = c.wait_line('video: no window -> leave', 60, mk)
        time.sleep(4)
        t.C('graphics memory full: AA says why and leaves, nothing crashes', said and ' focus=0 ' in e.slot('aa') and 'status="no picture: no window"' in e.slot('aa')
            and e.app_pid('aa') == pid and e.alive() and run('/usr/bin/pidin -p layermanager').split()[-6:-5] == lm and not c.status()['resets'], '%s | %s' % (said, e.slot('aa')[:150]))
        run('/bin/slay -f gfxhog')
        time.sleep(3)
        ok, secs, _ = open_aa('aa-memory-back', 60)
        t.C('memory free again: the picture is back', ok and secs is not None, 'after %s s' % secs)

        # ---- naad killed while shown ----
        mk = c.console_mark()
        run('kill -9 %d' % pid)
        died = c.wait_line('app aa: DIED', 60, mk)
        gone, _ = wait_pic('aa-killed', 30, want=False)
        t.C('naad killed: both restore hooks ran, the picture is gone, the capture as before', died and '2/2 restore hooks ok' in died and gone is not None and route_state(c) == s0,
            '%s | gone after %s s' % (died, gone))
        e.main_menu()
        pm2 = e.settle('aa-killmenu', None)
        c.rot(1)
        pm3 = e.settle('aa-killrot', pm2)
        t.C('HMI usable after the kill: MENU + knob', sel_row(pm2) == row0 and sel_row(pm3) == (row0 or 0) + 1, 'row %s -> %s' % (sel_row(pm2), sel_row(pm3)))
        ok, secs, pn = open_aa('aa-new', 120)
        t.C('Open after the kill: a new program, a new session, the picture is back', ok and secs is not None and e.app_pid('aa') != pid, 'after %s s' % secs)

        # ---- the rear-view camera over the live picture ----
        if secs is not None:
            run(CAM_ON)
            hid, pc = wait_pic('aa-camera', 30, want=False)
            t.C('camera over the live picture: the camera has the screen', hid is not None and pdiff(pn, pc) > 50000, 'after %s s, %d px' % (hid, pdiff(pn, pc)))
            run(CAM_OFF)
            again, _ = wait_pic('aa-cameraoff', 30)
            t.C("camera off: the phone's picture is back by itself", again is not None, 'after %s s' % again)
            _camera(t, e, run)
        t.C('HmiMain alive throughout, no watchdog reset', e.alive() and c.status()['resets'] == 0, str(c.status()['reboots']))
        t.save('aa-console.txt', '\n'.join(c.lines('NAAD') + c.lines('CICSUP') + c.lines('ROUTE')))
        t.save('aa-commands.txt', '\n'.join(log))
        t.save('aa-cicaa.txt', run('/bin/cat %s/logs/cicaa.log' % D))
    return t.finish()
