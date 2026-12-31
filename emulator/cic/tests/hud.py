"""The head-up display app (car/apps/hud, docs/hud.md).  Every command the emulated gateway receives for the display is decoded into what
the display would show, and compared with the pictures of the same code built for your computer (tests/test_hud.py).  Android Auto's directions
(put into its shared memory; no phone) and the example app are sources the hud app knows nothing about: they appear by themselves, the
first in the order gets the display, order and on/off are set on the dashboard and kept.  BMW's own guidance wins, a killed and a
switched-off app leave the connection up and the display empty, the rear-view camera gets the screen, and only "Disconnect" on the
dashboard restarts the CIC.
The gateway is a stand-in with the areas of an F13 (hud) or an E60 (hud-e60; fake-mtp.c hud_kind): what the real display does with the
commands is not tested."""
import json
import os
import re
import struct
import sys
import time

import paths

from . import camera
from .harness import Test

B = '/mnt/hbuser/cicapps'


KINDS = {2: (0x011, (2, 3, 4), (5, 6)), 1: (0x102, (2, 3), (4, 5))}          # address, text areas, arrow areas (docs/hud.md, "Kinds of display")


class Display:
    """the areas of the display KIND as docs/hud.md describes them; .bad: commands outside the rules"""
    def __init__(self, kind: int):
        self.dev, self.texts, self.arrows = KINDS[kind]
        self.shown, self.text, self.poly, self.bad, self.n = {}, {}, {k: [] for k in self.arrows}, [], 0
        self.colour, self.colours = None, set()

    def take(self, b: bytes):
        self.n += 1
        ln, typ, sub, dev, fb, inst, fkt, op, fl, a = struct.unpack('>HBBHBBHBBH', b[:14])
        d = b[14:]
        if (ln, typ, sub, dev, fb, inst, op, fl) != (len(b), 2, 1, self.dev, 0x82, 0, 6, 1) or a not in (1, *self.texts, *self.arrows):
            self.bad.append(b.hex())
        elif fkt == 0x204:
            self.shown[a] = d == b'\1'
        elif fkt == 0x210 and a in self.texts and d[0] == 0 and d[-2:] == b'\0\0':
            self.text[a] = d[1:-2].decode('utf-16-be')
        elif fkt == 0x20e and a in self.arrows and d == bytes([0, sum(self.arrows) - a]):
            self.shown[a], self.shown[d[1]] = False, True
        elif fkt == 0x21b and a in self.arrows and len(d) == 1 and d[0] < 16:
            self.colour = d[0]
            self.colours.add(d[0])
        elif fkt == 0x220 and a in self.arrows and not d:
            self.poly[a] = []
            if self.shown.get(1) and self.shown.get(a):
                self.bad.append('drawing emptied while on show')
        elif fkt == 0x21d and a in self.arrows and d[2] == 3 and len(d) == 4 + 4 * d[3]:
            v = struct.unpack('>%dH' % (2 * d[3]), d[4:])
            new = [list(v[i:i + 2]) for i in range(0, len(v), 2)]
            under = [k for k, old in enumerate(self.poly[a]) if self.shown.get(a) and all(min(p[j] for p in new) <= q[j] <= max(p[j] for p in new) for q in old for j in (0, 1))]
            if under:                                          # painted over on show (car/apps/hud/grow.h; upright bars only): what is seen is the new one
                self.poly[a][under[0]] = new
            else:
                self.poly[a].append(new)
        else:
            self.bad.append(b.hex())

    def picture(self):
        """what is on show, None: nothing"""
        if not self.shown.get(1):
            return None
        a = [k for k in self.arrows if self.shown.get(k)]
        return {'polys': list(self.poly[a[0]]) if len(a) == 1 else 'arrow areas on show: %s' % a, 'text': [self.text.get(k, '') if self.shown.get(k) else None for k in self.texts]}


def host():
    if os.path.join(paths.ROOT, 'tests') not in sys.path:
        sys.path.insert(0, os.path.join(paths.ROOT, 'tests'))
    import test_hud
    return test_hud


def telegrams(sh) -> list[tuple[int, bytes]]:
    """[(ms, telegram)] to the display; read again when another program's console output fell into a line (its length word tells)"""
    for _ in range(6):
        text = sh('/mnt/EFS_RO/opt/bin/grep " hex=............82" /dev/shmem/mtp.log', 240)
        got = re.findall(r'^MTP in .*? hex=([0-9a-f]{12}82[0-9a-f]+).*? t=(\d+)$', text, re.M)
        tl = [(int(ms), bytes.fromhex(x)) for x, ms in got if len(x) % 2 == 0]
        if len(tl) == len(re.findall(r'MTP in ', text)) and all(struct.unpack('>H', b[:2])[0] == len(b) for _, b in tl):
            break
    # without the one the HMI itself sends at each start when the car is coded with a telephone: it subscribes (001) to the display's 0C01
    return [(ms, b) for ms, b in tl if b.hex() != '0011020001008200000100010101000c01']


def as_shown(p: dict, kind: int) -> dict:
    """the picture P of the code built for your computer, as the display KIND shows it: without a unit area the unit follows the number"""
    street, dist, unit = p['text']
    return {'polys': p['polys'], 'text': [street, dist, unit] if kind == 2 else [street, dist + (' ' if dist and unit else '') + unit]}


def run_e60(t: Test) -> int:
    return run(t, 1)


def run(t: Test, kind: int = 2) -> int:
    h = host()
    expected = [as_shown(json.loads(l), kind) for n in range(11) for l in h.run('D /nonexistent /nonexistent /nonexistent', 'l', 'o 0', 'r %d' % (1500 * n), 'w')]
    with t.emu(enable_apps=True) as e:
        c = e.ctl
        c.inj('hudkind %d' % kind)
        sh = lambda cmd, secs=120: c.sh(cmd, secs).replace('\r', '')

        def display():
            d = Display(kind)
            for _, b in telegrams(sh):
                d.take(b)
            return d

        def pictures(tl):
            """what was on show at every moment without a command for 0.3 s"""
            d, out = Display(kind), []
            for i, (ms, b) in enumerate(tl):
                if i and ms - tl[i - 1][0] > 300 and d.picture():
                    out.append(d.picture())
                d.take(b)
            return out

        def link():
            """(pid, state) of hudlink, from its shared memory"""
            log = sh('/bin/cat %s/log/hudlink.log' % B)
            pid = re.findall(r'hudlink pid (\d+)', log)
            st = re.findall(r'state (\d)', log)
            return (int(pid[-1]) if pid else 0, int(st[-1]) if st else 0, log)

        def lives(pid):
            return pid and re.search(r'^ *%d +\d+ +\S*hudlink' % pid, sh('/usr/bin/pidin'), re.M)

        def wait(f, secs=60):
            end = time.time() + secs
            while time.time() < end:
                v = f()
                if v:
                    return v
                time.sleep(1)
            return f()

        c.wait_line('apps: scan complete', 300, 0)
        sl = e.slot('hud')
        t.C('declared, not started', ' pid=0 ' in sl, sl[:120])
        t.C('installing alone sends nothing to the display', not telegrams(sh))
        def dashboard(tag):
            """the app's page, Open -> its screen's line"""
            e.to_app('hud', tag)
            mk = c.console_mark()
            e.press_open('hud')
            return c.wait_line('HUD SCREEN', 40, mk)

        def keys():
            """key events the platform has given the app"""
            return int(re.search(r' keys=(\d+) ', e.slot('hud')).group(1))

        def press(key, text, secs=20):
            """a key (rot N or a name), then a line that holds TEXT.  Pressed again only if it never reached the app (lost in the emulator
            under load): a key that arrived and did nothing is a failure"""
            for _ in range(3):
                n, mk = keys(), c.console_mark()
                c.rot(key) if isinstance(key, int) else c.key(key)
                got = c.wait_line(text, secs, mk)
                if got or keys() != n:
                    return got
                t.result['keys_lost'] = t.result.get('keys_lost', 0) + 1
            return None

        def closed():
            """MENU: the app has given the screen back"""
            c.key('MENU')
            return wait(lambda: ' focus=0 ' in e.slot('hud') and ' screen_owned=0 ' in e.slot('hud'), 20)

        def shows(text, secs=25):
            """the display shows TEXT in its top line"""
            return wait(lambda: (lambda p: p and p['text'][0] == text)(display().picture()), secs)
        # ---- the page has no settings; Open: the dashboard, nothing to show: not connected ----
        line = dashboard('page')
        e.shot('dash-empty')
        t.C('no settings on its page', ' settings=none' in e.slot('hud'), e.slot('hud')[-160:])
        t.C('Open: the dashboard; without a source it does not connect', line and 'nothing to show | test:off | row 0' in line and not link()[0] and not telegrams(sh), str(line))
        closed()
        # ---- Android Auto runs (no phone) ----
        e.to_app('aa', 'aa')
        e.press_open('aa')
        c.key('MENU')
        c.wait_quiet(4)
        # ---- /cicaa_nav made but still empty, as for a moment in libcicaa: naad once died of it (SIGBUS) ----
        naad = e.app_pid('aa')
        sh('/usr/bin/touch /dev/shmem/cicaa_nav; /mnt/EFS_RO/bin/sleep 2')
        t.C("Android Auto survives its shared memory still being made", ' state=1 pid=%d ' % naad in e.slot('aa'), e.slot('aa')[:90])
        # ---- the phone's guidance, as libcicaa writes it, once: shown, then stale after 5 s ----
        def nav(ms):
            road = 'Boulevard Morazán'.encode()
            return struct.pack('<5I7i16s96s', 0x31564e41, 160, 2, ms, ms, 1, 8, 0, 0, 0, 350, 1, b'350', road)
        t.C('layout of /cicaa_nav', len(nav(1)) == 160, str(len(nav(1))))
        def octal(b, to):                                       # short lines: the console cuts long ones
            for i in range(0, len(b), 24):
                sh("print -n '%s' >> %s" % (''.join('\\0%03o' % x for x in b[i:i + 24]), to))
        octal(nav(0)[20:], '/dev/shmem/nav2')
        up_ms = int(re.search(r'^\d{4,}$', sh(B + '/bin/cicprobe ms'), re.M).group())
        octal(nav((up_ms + 4000) & 0xffffffff)[:20], '/dev/shmem/nav1')
        sh('/bin/cat /dev/shmem/nav1 /dev/shmem/nav2 > /dev/shmem/cicaa_nav')
        want = json.loads(h.run(h.ACTIVE, h.turn('Boulevard Morazán', 2, 4), h.dist(350, 350000, 1), 'a', 'p')[-1])
        want = as_shown(want, kind)
        ok = wait(lambda: want in pictures(telegrams(sh)), 40)     # not the first picture that comes: an earlier one can still be on its way
        t.C("the phone's guidance is on the display: arrow, street, distance", ok, '' if ok else 'wanted %s, got %s' % (want, pictures(telegrams(sh))[-2:]))
        gone = wait(lambda: display().picture() is None, 25)
        pid = link()[0]
        t.C('Android Auto silent for 5 s: taken away, the connection stays', gone and lives(pid), link()[2][-300:])
        conf = sh('/bin/cat %s/apps/hud/hud.conf' % B)
        t.C('Android Auto came into the list by itself', re.search(r'^on aa Android Auto\noff test Test picture$', conf, re.M), conf[-120:])
        # ---- the test picture, switched on on the dashboard ----
        dashboard('dash')
        on = press(1, 'row 1') and press('right', 'HUD SOURCES aa test (on)')
        line = c.wait_line('On the HUD now | aa:nothing,test:shown | row 1', 30, 0)
        e.shot('dash-test')
        t.C('dashboard: the test picture switched on, and shown', on and line, str(line))
        t.C('MENU gives the screen back', closed(), e.slot('hud')[-160:])
        t.C('the display goes on without the dashboard', shows('Test picture'))
        time.sleep(17)
        tl = telegrams(sh)
        first = next((i for i, (_, b) in enumerate(tl) if 'Test picture'.encode('utf-16-be') in b), len(tl))
        seen, wrong = set(), []
        for p in pictures(tl)[len(pictures(tl[:first])):]:
            k = [n for n, x in enumerate(expected) if x['polys'] == p['polys'] and x['text'] == p['text']]
            seen.update(k)
            wrong += [] if k else [p]
        d = display()
        t.C('test picture: the display shows exactly the pictures of your computer build', len(seen) >= 5 and not wrong, '%d right, %d wrong %s' % (len(seen), len(wrong), str(wrong[:1])[:200]))
        t.C('every command within the rules; never emptied on show', not d.bad, '%d commands %s' % (d.n, d.bad[:2]))
        gaps = [b[0] - a[0] for a, b in zip(tl, tl[1:])]
        t.C('at least 24 ms between commands', gaps and min(gaps) >= 24, 'min %d ms' % min(gaps or [0]))
        # ---- another app: known to nobody, a source as soon as it runs ----
        e.to_app('example', 'ex')
        e.press_open('example')
        c.key('MENU')
        c.wait_quiet(4)
        t.C('the example app came by itself, before the test picture, and has the display', c.wait_line('HUD SOURCES aa example test (apps changed)', 20, 0) and shows('Hello'), str(display().picture())[-90:])
        # ---- its place in the order, on the dashboard ----
        dashboard('order')
        ok = press(-9, 'row 0') and press(1, 'row 1') and press('enter', 'row 1 held') and press(1, 'aa:nothing,test:shown,example:waiting | row 2 held')
        e.shot('dash-move')
        ok = ok and press('enter', 'HUD SOURCES aa test example (moved)')
        t.C('moved down on the dashboard: the test picture has the display', ok and shows('Test picture'))
        ok = press(-1, 'row 1') and press('left', 'HUD SOURCES aa -test example (off)')
        t.C('test picture off: the example again', ok and shows('Hello'))
        closed()
        sh('kill -9 %d' % e.app_pid('example'))
        t.C('the example killed: its picture goes away', wait(lambda: display().picture() is None, 20))
        dashboard('back-on')
        press(-9, 'row 0')
        t.C('test picture on again', press(1, 'row 1') and press('right', 'HUD SOURCES aa test example (on)') and shows('Test picture'))
        closed()
        # ---- the page Speed and colours: at once on the display, saved when it is left ----
        dashboard('tune')
        ok = press(9, 'row 4') and press(-1, 'row 3') and press('enter', 'HUD TUNE speed 24 ms') and press('left', 'speed 40 ms') and press('left', 'speed 60 ms')
        n = len(telegrams(sh))
        time.sleep(12)
        tl = telegrams(sh)[n:]
        gaps = sorted(b[0] - a[0] for a, b in zip(tl, tl[1:]))
        t.C('speed 2x: the commands follow each other more slowly', ok and gaps and 60 <= gaps[len(gaps) // 2] < 100 and shows('Speed'), 'median %s ms of %d' % (gaps and gaps[len(gaps) // 2], len(gaps)))
        t.C('not saved yet', 'set speed 24' in sh('/bin/cat %s/apps/hud/hud.conf' % B))
        ok = press(2, 'row 2') and press('right', 'red 4')
        def chart():                                               # the colours are sent into the hidden area first: wait for the picture itself
            p = display().picture()
            return p and len(p['polys']) == 16 and p['text'][:2] == ['Red: colour', '4']
        chart_ok = wait(chart, 40)
        e.shot('dash-colours')
        d = display()
        t.C('the chart: sixteen shapes, each in its own colour', ok and chart_ok and d.colours >= set(range(16)), '%s %s' % (sorted(d.colours), str(d.picture())[-120:]))
        ok = press(9, 'row 4') and press('enter', 'HUD SOURCES aa test example (speed and colours)')
        conf = sh('/bin/cat %s/apps/hud/hud.conf' % B)
        t.C('left: saved', ok and 'set speed 60' in conf and 'set red 4' in conf and shows('Test picture'), conf[:160])
        ok = press(-9, 'row 0') and press(9, 'row 4') and press(-1, 'row 3') and press('enter', 'HUD TUNE speed 60 ms') and press('right', 'speed 40 ms') and press('right', 'speed 24 ms')
        c.key('BACK')
        t.C('BACK: to the list, saved', ok and c.wait_line('(speed and colours)', 20, 0) and wait(lambda: 'set speed 24' in sh('/bin/cat %s/apps/hud/hud.conf' % B), 15))
        t.C('all of it within the rules', not display().bad, str(display().bad[:2]))
        closed()
        # ---- BMW's guidance wins ----
        c.inj('hudguide 1')
        hid = wait(lambda: display().picture() is None, 20)
        n = len(telegrams(sh))
        time.sleep(6)
        t.C('BMW guides: hidden, then not a word', hid and len(telegrams(sh)) == n and link()[1] == 4, 'state %d' % link()[1])
        c.inj('hudguide 0')
        t.C('BMW done: drawn again', wait(lambda: display().picture(), 20))
        # ---- the app killed, then off ----
        app = e.app_pid('hud')
        sh('kill -9 %d' % app)
        t.C('app killed: display empty, connection stays, HMI alive', wait(lambda: display().picture() is None, 20) and lives(pid) and e.alive(), e.slot('hud')[:100])
        mk = c.console_mark()
        dashboard('again')
        t.C('the order was kept', c.wait_line('aa:nothing,test:shown,example:closed', 20, mk))
        t.C('opened again: drawn by the same hudlink', wait(lambda: display().picture(), 25) and link()[0] == pid)
        sh('/usr/bin/touch %s/apps/hud/DISABLE' % B)
        off = wait(lambda: display().picture() is None, 20)
        t.C('switched off in the status app (DISABLE): display empty, connection stays', off and lives(pid))
        sh('/usr/bin/rm %s/apps/hud/DISABLE; /usr/bin/touch %s/DISABLE' % (B, B))
        time.sleep(5)
        t.C('kill switch for everything: the connection stays', lives(pid) and e.alive() and not c.lines('CIC-IOC-RESET', 0))
        sh('/usr/bin/rm %s/DISABLE' % B)
        c.sh_nowait('ksh %s/boot.sh > /dev/null 2>&1 &' % B)
        c.wait_line('apps: scan complete', 90, c.console_mark())
        camera.check(t, e, sh, 'hud', ('BACK', 'MENU'))
        # ---- Disconnect: the one way out, the knob twice ----
        dashboard('disc')
        up = shows('Test picture', 40)
        ask = press(9, 'row 4') and press('enter', 'confirm?')
        e.shot('dash-confirm')
        press(-1, 'row 3')
        for _ in range(4):                                         # the question stays: it once vanished on every other press
            mk = c.console_mark()
            ask = ask and press(1, 'row 4') and press('enter', 'row 4 confirm?')
            time.sleep(3)
            ask = ask and c.lines('HUD SCREEN', mk) and c.lines('HUD SCREEN', mk)[-1].endswith('confirm?')
            press(-1, 'row 3')
        t.C('Disconnect asks first, five times; turning cancels', up and ask and not c.lines('CIC-IOC-RESET', 0) and lives(link()[0]), str(ask))
        t.save('hudlink.log', link()[2])
        t.save('hud.txt', '\n'.join(l for l in c.console_since(0).splitlines() if 'HUD ' in l))
        # ---- a display we do not know: not a word more, and leaving still works ----
        c.inj('hudkind 3')
        refused = wait(lambda: link()[1] == 5, 20)
        n = len(telegrams(sh))
        time.sleep(5)
        t.C('another kind of display: nothing more is sent to it', refused and len(telegrams(sh)) == n, 'state %d' % link()[1])
        ok = press(1, 'row 4') and press('enter', 'confirm?')
        t.C('pressed twice: the CIC restarts', ok and press('enter', 'CIC-IOC-RESET', 60))
        t.save('mtp-hud.txt', '\n'.join('%d %s' % (ms, b.hex()) for ms, b in tl))
    return t.finish()
