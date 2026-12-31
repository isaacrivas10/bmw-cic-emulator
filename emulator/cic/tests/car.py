"""The Car app (car/apps/car) against a stand-in for the car's diagnosis service (emulator/guest/fakes/moip): live values and how often they
come, one value with its graph, on the head-up display through the hud app, which knows nothing of it; ticking values, recording, faults;
nothing but read requests and the engine's lists; the rear-view camera; stopped while it reads.  The car's own service is not covered.
car-e60: the diesel of an E60 535d and that car's head-up display."""
import os
import re
import subprocess
import time

import paths

from .. import car
from . import camera, hud
from .harness import Test

B = '/mnt/hbuser/cicapps'
READS = {'1A', '22', '17', '18', '19'}


def stand_in(e, which: str = ''):
    """the car's diagnosis service, started on the unit"""
    fake = os.path.join(paths.GUEST_FAKES, 'moip')
    subprocess.run(['sh', os.path.join(fake, 'build.sh')], check=True, capture_output=True)
    e.ctl.wait_line('apps: scan complete', 300, 0)
    u, end, ok = car.Unit('emu:' + e.name), time.time() + 240, False
    while time.time() < end and not ok:                              # sshd comes up a while after the HMI
        ok = u.stage.ssh_run(u.tc, '/bin/echo up')[0] == 0 or time.sleep(5)
    with open(os.path.join(fake, 'build', 'fake-moip'), 'rb') as f:
        u.stage.ssh_exec(u.tc, '/bin/cat > /dev/shmem/fake-moip', f.read())
    e.ctl.sh_nowait('/mnt/EFS_RO/opt/bin/chmod 755 /dev/shmem/fake-moip; /dev/shmem/fake-moip %s > /dev/shmem/moip.log 2>&1 &' % which)


def value_rows(engine: str) -> list[str]:
    """the keys on the page Values for this engine, from top to bottom (pages.c, row_value)"""
    d = os.path.join(paths.CAR_APPS, 'car')
    with open(os.path.join(d, 'values.h')) as f:
        group = {k: int(g) for k, g in re.findall(r'^    \{ "(\w+)", .*?, (\d) \}', f.read(), re.M)}
    with open(os.path.join(d, 'engines_tab.h')) as f:
        s = f.read()
    rows = re.search(r'Read %s\[NV\] = \{(.*?)\n\};' % re.search(r'"%s", .*?(R\d+) ' % engine, s).group(1), s, re.S).group(1)
    return sorted((k for did, k in re.findall(r'\{ (\w+).*/\* (\w+) \*/', rows) if did != '0'), key=group.get)


def run_e60(t: Test) -> int:
    with t.emu(enable_apps=True) as e:
        c = e.ctl
        sh = lambda cmd, secs=120: c.sh(cmd, secs).replace('\r', '')
        c.inj('hudkind 1')
        stand_in(e, 'e60')

        def open_app(name):
            e.to_app(name, 'p-' + name)
            return e.press_open(name)

        def key(k, text, secs=30):
            mk = c.console_mark()
            c.rot(k) if isinstance(k, int) else c.key(k)
            return c.wait_line(text, secs, mk)

        def shown():
            d = hud.Display(1)
            for _, b in hud.telegrams(sh):
                d.take(b)
            return d

        t.C('Car opens and knows the diesel', open_app('car') and c.wait_line('CAR LIVE engine d60m57a0 (4C530050)', 90, 0))
        t.C("its values and scales instead of the N63's", c.wait_line('CAR ENGINE d60m57a0 on=3f', 20, 0))
        t.C('reads', c.wait_line('CAR LIVE state 5', 60, 0))
        time.sleep(6)
        st = re.search(r'status="([^"]*)"', e.slot('car')).group(1)
        rate = re.match(r'([\d.]+) times a second', st)
        t.C('at least three rounds a second', rate and float(rate.group(1)) >= 3, st)
        e.shot('car-live')
        t.C('boost on the head-up display', key('enter', 'detail 0') and key('enter', 'CAR CONF saved on=3f hud=1'))
        e.shot('car-boost')
        c.key('BACK')
        t.C('Values: only what this engine has', key('right', 'tab 1') and key('right', 'tab 2'))
        time.sleep(1)
        e.shot('car-values')
        rows, at, ok = value_rows('d60m57a0'), 0, True
        for k in ('soc', 'batcur', 'battemp', 'health'):
            ok, at = ok and key(rows.index(k) - at, 'sel %d' % rows.index(k)) and key('enter', 'CAR CONF saved'), rows.index(k)
        time.sleep(1)
        e.shot('car-values-battery')
        t.C('the four values of the battery sensor ticked', ok and 'on=780000000003f hud=1' in c.lines('CAR CONF saved', 0)[-1], c.lines('CAR CONF saved', 0)[-1])
        ok = key('left', 'tab 1') and key('left', 'tab 0') and key(8, 'sel 8')
        time.sleep(3)
        e.shot('car-battery')
        t.C('they are on the live page', ok and not c.lines('CAR LIVE the engine has no', 0), str(c.lines('CAR LIVE the engine has no', 0)))
        c.key('MENU')
        c.wait_quiet(4)
        t.C('the hud app shows it, without a change to that app', open_app('hud') and c.wait_line('HUD SHOWS car', 40, 0))
        c.key('MENU')
        seen, bad, end = set(), [], time.time() + 60
        while time.time() < end and len(seen) < 4:
            d = shown()
            p = d.picture()
            bad = d.bad
            if p and p['text'][0] == 'Boost' and re.match(r'-?\d\.\d\d bar$', p['text'][1]) and len(p['polys']) in (1, 2):
                seen.add(p['text'][1])
            time.sleep(1)
        t.C("on an E60's display: Boost, a bar, number and unit in one text, and it moves", len(seen) >= 4, '%s, last %s' % (sorted(seen), str(p)[-150:]))
        t.C('0.0 to 2.0 bar, as the engine says', seen and all(-0.01 <= float(x.split()[0]) <= 2.01 for x in seen), str(sorted(seen)))
        t.C("every command within the rules of that display", d.n and not bad, '%d commands %s' % (d.n, bad[:2]))
        ok = open_app('car') and key(-2, 'sel 6') and key('enter', 'detail %d' % 47) and key('enter', 'hud=800000000001')
        time.sleep(3)
        e.shot('car-charge')
        d = shown()
        t.C('the battery charge on the head-up display too, in the line above', ok and d.picture()['text'][0] == 'Battery charge 82' and not d.bad, str(d.picture())[-200:])
        t.C('the engine is kept for the next start', 'engine d60m57a0' in sh('/bin/cat %s/apps/car/car.conf' % B))
        req = re.findall(r'^MOIP REQ (\w\w) (\w\w)(?: (\w\w))?', sh('/bin/cat /dev/shmem/moip.log'), re.M)
        t.C('nothing but read requests', req and all(s in READS or (s, u, a) == ('2C', '12', '10') for u, s, a in req), '%d requests, services %s' % (len(req), sorted({r[1] for r in req})))
        t.C('HMI alive, no reset', e.alive() and c.status()['resets'] == 0)
        t.save('car.txt', '\n'.join(c.lines('CAR ')))
    return t.finish()


def run(t: Test) -> int:
    with t.emu(enable_apps=True) as e:
        c = e.ctl
        sh = lambda cmd, secs=120: c.sh(cmd, secs).replace('\r', '')
        stand_in(e)

        def press(key, text, secs=30):
            """pressed again only if the key never reached the app"""
            for _ in range(3):
                n, mk = re.search(r' keys=(\d+) ', e.slot('car')).group(1), c.console_mark()
                c.rot(key) if isinstance(key, int) else c.key(key)
                got = c.wait_line(text, secs, mk)
                if got or re.search(r' keys=(\d+) ', e.slot('car')).group(1) != n:
                    return got
            return None

        def shot(name):
            time.sleep(1)
            e.shot(name)

        def open_app(name):
            e.to_app(name, 'p-' + name)
            return e.press_open(name)

        mk0 = c.console_mark()
        t.C('Car opens on its live page', open_app('car') and c.wait_line('CAR PAGE tab 0 sel 0', 60, mk0))
        t.C('units: none from the menu here, so hp and Nm and the rest as measured', c.wait_line('CAR UNITS at the start: temperature 0 distance 0 pressure 0 power 2 torque 1', 20, 0))
        t.C('reads the engine, in lists', c.wait_line('CAR LIVE state 5', 60, mk0) and c.wait_line('in lists', 20, mk0))
        time.sleep(6)
        st = re.search(r'status="([^"]*)"', e.slot('car')).group(1)
        rate = re.match(r'([\d.]+) times a second', st)
        t.C('at least three rounds a second', rate and float(rate.group(1)) >= 3, st)
        shot('car-live')
        t.C('one value', press('enter', 'detail 0'))
        time.sleep(35)
        shot('car-boost')
        t.C('on the head-up display: ticked, saved', press('enter', 'CAR CONF saved on=ff hud=1'))
        t.C('shown as: a graph, then a tile, then a dial again', press(1, 'sel 1 detail 0') and press('enter', 'CAR STYLE boost 2') and press('enter', 'CAR STYLE boost 0') and press('enter', 'CAR STYLE boost 1'))
        c.key('BACK')
        t.C('the value of the second tile too', press(1, 'sel 1 detail -1') and press('enter', 'detail 1') and press('enter', 'CAR CONF saved on=ff hud=3') and press('BACK', 'detail -1'))
        ok = press(3, 'sel 4 detail -1') and press('enter', 'detail 4') and press(2, 'sel 2 detail 4') and press('enter', 'CAR MAX RPM 6500 turn')
        c.rot(3)
        t.C('Max rpm: pressed, turned, pressed', ok and press('enter', 'CAR MAX RPM 6800 kept'))
        shot('car-maxrpm')
        press('BACK', 'detail -1')
        t.C('Values: the checklist', press('right', 'tab 1') and press('right', 'tab 2'))
        t.C('a value ticked', press(8, 'sel 8') and press('enter', 'CAR CONF saved'))
        rows, at, ok = value_rows('msd85l6'), 8, True
        for k in ('soc', 'batcur', 'battemp'):
            ok, at = ok and press(rows.index(k) - at, 'sel %d ' % rows.index(k)) and press('enter', 'CAR CONF saved'), rows.index(k)
        t.C('the three values of the battery sensor ticked', ok)
        shot('car-values')
        t.C('Record', press('right', 'tab 3') and press('enter', 'CAR REC started rec-01.csv'))
        time.sleep(5)
        shot('car-record')
        c.key('MENU')
        time.sleep(6)
        t.C('goes on recording off the screen', ' focus=0 ' in e.slot('car') and 'status="recording"' in e.slot('car'), e.slot('car')[-90:])
        # ---- the hud app finds it by itself ----
        t.C('the hud app shows it, without a change to that app', open_app('hud') and c.wait_line('HUD SHOWS car', 40, 0))
        time.sleep(6)
        shot('car-on-hud')
        c.key('MENU')
        c.wait_quiet(4)
        mk = c.console_mark()
        t.C('back on its page; stop recording', open_app('car') and press('enter', 'CAR REC stopped'))
        csv = sh('/bin/cat %s/apps/car/rec-01.csv' % B).splitlines()
        rows = [l for l in csv if re.match(r'^[\d.]+(,-?[\d.]*)+$', l)]
        t.C('the recording: a head and a row per round', any(l.startswith('seconds,Boost [bar],Oil [degC]') for l in csv) and len(rows) > 30 and len({len(l.split(',')) for l in rows}) == 1, '%d rows, last %s' % (len(rows), rows[-1:]))
        head = next((l.split(',') for l in csv if l.startswith('seconds,')), [])
        last = dict(zip(head, rows[-1].split(','))) if rows else {}
        t.C('the battery sensor in it: 72 of 90 Ah are 80 %, -9.6 A, 24 C', [float(last.get(k) or 'nan') for k in ('Battery charge [%]', 'Battery current [A]', 'Battery temp. [degC]')] == [80, -9.6, 24], str(rows[-1:]))
        # ---- faults ----
        mk = c.console_mark()
        t.C('Faults: the tables are unpacked, nothing read yet', press('left', 'tab 2') and press('left', 'tab 1') and c.wait_line('CAR ROW 0 Read fault memory', 120, mk0))
        mk = c.console_mark()
        got = press('enter', 'Petrol engine MSD 85 8 cylinder N63', 120)
        t.C('the scan names the engine', got and c.wait_line('CAR ROW 0 Read again', 60, mk) and any('3 faults' in l and '4 units' in l for l in c.lines('CAR ROW 1', mk)), str(got))
        press(2, 'sel 2')
        shot('car-faults')
        got = press('enter', '021201')
        t.C("the engine's page", got and 'nergy saving' in got, str(got))
        shot('car-engine')
        t.C('BACK: to the units', press('BACK', 'CAR ROW 0 Read again'))
        mk = c.console_mark()
        ask = press(20, 'CAR PAGE tab 1') and press('enter', 'CAR ROW 0 Cancel')
        t.C('clearing asks first, Cancel on top', ask and c.wait_line('Yes, clear the faults of', 20, mk) and c.wait_line('engine off', 20, mk), str(ask))
        shot('car-clear')
        t.C('confirmed with the engine running: refused', press(1, 'sel 1') and press('enter', 'the engine is running', 60))
        mk = c.console_mark()
        t.C('live again after the faults', press('left', 'tab 0') and any(re.search(r'status="[\d.]+ times a second"', e.slot('car')) or time.sleep(2) for _ in range(15)))
        req = re.findall(r'^MOIP REQ (\w\w) (\w\w)(?: (\w\w) (\w\w))?', sh('/bin/cat /dev/shmem/moip.log'), re.M)
        t.C("nothing but read requests and the engine's lists", req and all(s in READS or (s == '2C' and u == '12' and f == 'F3') for u, s, _, f in req), '%d requests, services %s' % (len(req), sorted({r[1] for r in req})))
        camera.check(t, e, sh, 'car', ('MENU',))
        t.C('opened again; the ticks were kept', open_app('car') and re.search(r'hud=3', c.lines('CAR UP', 0)[-1]))
        t.C('Max rpm was kept', 'maxrpm 6800' in sh('/bin/cat %s/apps/car/car.conf' % B))
        sh('/usr/bin/touch %s/apps/car/DISABLE' % B)
        t.C('switched off while it reads: stopped', any(' state=4 ' in e.slot('car') or time.sleep(2) for _ in range(10)), e.slot('car')[:90])
        t.C('HMI alive, no reset', e.alive() and c.status()['resets'] == 0)
        t.save('car.txt', '\n'.join(c.lines('CAR ')))
    return t.finish()
