"""The HMI watchdog model (fake-mtp -W plays the car's MTP heartbeat watchdog and reset chain).
  kill     `slay HmiMain` (terminate): the dead HMI resets the unit at once; exactly one reset, the menu comes back, HmiMain runs again
  suspend  `slay -h HmiMain` (SIGSTOP): the hung HMI resets the unit 60-90 s later; same checks
  idle     no false trigger: menu, then idle plus an interaction every 60 s for 10 minutes; no reset, heartbeats answered, no failure
  crash    the shim's fault build CicAppsCrash.so (NULL write in create()) as the plugin: HmiMain dies while loading it, before it
           has registered with the heartbeat watchdog.  In this model that resets nothing: HmiMain stays dead, the unit stays up and
           its console shell answers (pinned so a change of the model is noticed; what the car does here is untested)
  late     CicAppsCrashHook.so (NULL write in the boot hook, after registration, right after the plugin starts): HmiMain dies at every
           boot after the HMI came up: a boot loop (the risk CLAUDE.md G2 names); per-boot reset, loop period, the console shell
           running the bring-up after every reset
crash and late run on an image built for them (emulator/image/mkimg-unit.sh --shim ..., made here when missing or older than the
shim build); neither is part of the default suite (`cic test watchdog --mode crash`)."""
import json
import os
import subprocess
import time

import paths

from ..screen import nonblack, sel_row
from .harness import Test

IDLE_SECS = 600


def run(t: Test) -> int:
    mode = t.mode or 'kill'
    if mode not in ('kill', 'suspend', 'idle', 'crash', 'late'):
        raise SystemExit('watchdog --mode: kill, suspend, idle, crash or late')
    if mode == 'crash':
        return run_crash(t)
    if mode == 'late':
        return run_loop(t, mode)
    with t.emu() as e:
        c = e.ctl
        p0 = e.shot('menu')
        t.C('HMI menu drawn', nonblack(p0) > 50000, 'nonblack %d' % nonblack(p0))
        mark = c.status()['ready_mark']
        if mode == 'idle':
            end = time.time() + IDLE_SECS
            n = 0
            while time.time() < end:
                time.sleep(60)
                n += 1
                for act in (('rot', 1), ('rot', -1)) if n % 2 else (('key', 'enter'), ('key', 'BACK')):
                    c.rot(act[1]) if act[0] == 'rot' else c.key(act[1])
                    time.sleep(4)
            text = c.console_since(mark)
            st = c.status()
            t.C('no reset in %d s of idling with %d interactions' % (IDLE_SECS, n), st['resets'] == 0)
            t.C('heartbeat watchdog exchanging requests and responses', text.count('Processed Heartbeat Response Message') > 0,
                '%d responses, %d restart lines' % (text.count('Processed Heartbeat Response Message'), text.count('Watchdog restart (or first start!)')))
            t.C('no watchdog failure', text.count('Watchdog failure ') == 0)
            return t.finish()
        cmd = '/bin/slay -h HmiMain' if mode == 'suspend' else '/bin/slay HmiMain'
        t_act = time.time()
        c.sh_nowait(cmd)
        end = time.time() + 400
        while time.time() < end and not c.status()['reboots']:
            time.sleep(0.5)
        st = c.status()
        t.C('%s: the unit resets exactly once' % cmd, st['resets'] == 1, 'resets %d, %.1f s after the action' % (st['resets'], (st['reboots'][0]['at_epoch'] - t_act) if st['reboots'] else -1))
        out = c.sh('/bin/echo WHILE_RESTARTING_""OK', 500)          # somebody reads the unit while it restarts: it must wait, not get between
        t.C('a command given while the unit restarts waits for it', 'WHILE_RESTARTING_OK' in out and c.status()['reboots'][0]['menu_back_epoch'], out[-80:])
        st = c.status()
        end = time.time() + 1000
        while time.time() < end and st['reboots'] and st['reboots'][0]['menu_back_epoch'] is None:
            time.sleep(1)
            st = c.status()
        back = st['reboots'][0]['menu_back_epoch'] if st['reboots'] else None
        t.C('after the reset the HMI menu is back', back is not None, 'menu back %.0f s after the reset' % (back - st['reboots'][0]['at_epoch']) if back else '')
        time.sleep(5)
        pa = e.shot('after')
        t.C('menu drawn after the reset', nonblack(pa) > 50000, 'nonblack %d' % nonblack(pa))
        r0 = sel_row(pa)
        c.rot(1)
        r1 = sel_row(e.settle('after-rot', pa))
        t.C('the knob works after the reset', r0 is not None and r1 == r0 + 1, 'row %s -> %s' % (r0, r1))
        t.C('HmiMain running again, still exactly one reset', e.alive() and c.status()['resets'] == 1)
    return t.finish()


LOOP_RESETS = 3
SHIMS = {'crash': 'CicAppsCrash.so', 'late': 'CicAppsCrashHook.so'}


def loop_image(shim: str) -> str:
    """the apps image with a fault-injection shim; rebuilt when missing or older than the shim"""
    img = paths.image('cic-apps-%s.ifs' % shim[:-3].lower())
    so = os.path.join(paths.CAR_PLATFORM, 'build', shim)
    if not os.path.isfile(so):
        raise SystemExit('%s missing: sh car/platform/build.sh' % so)
    if not os.path.isfile(img) or os.path.getmtime(img) < os.path.getmtime(so):
        subprocess.run(['sh', os.path.join(paths.IMAGE_BUILDER, 'mkimg-unit.sh'), '--shim', shim], check=True)
    return img


def run_loop(t: Test, mode: str) -> int:
    """a shim that crashes HmiMain at every boot: the boot loop, its period, and the console shell between resets"""
    shim = SHIMS[mode]
    img = loop_image(shim)
    cap = 2400
    with t.emu(enable_apps=True, image=img, snapshot='off', wait_ready=False) as e:
        c = e.ctl
        t0 = time.time()
        menus = 0
        while time.time() - t0 < cap and c.status()['resets'] < LOOP_RESETS:
            time.sleep(5)
        st = c.status()
        rb = st['reboots']
        resets = [r['at_epoch'] for r in rb]
        periods = [round(b - a, 1) for a, b in zip(resets, resets[1:])]
        menus = sum(1 for r in rb if r['menu_back_epoch'])
        text = c.console_since(0)
        typed = text.count('ksh /etc/cic.sh')            # the bring-up is typed into the console shell at power-on and after each reset
        t.save('loop.json', json.dumps({'mode': mode, 'shim': shim, 'image': os.path.basename(img), 'resets': st['resets'],
                                        'first_reset_s': round(resets[0] - t0, 1) if resets else None, 'loop_period_s': periods,
                                        'console_bringups': typed, 'menus_between_resets': menus,
                                        'reboots': rb}, indent=1))
        t.C('%s (%s): HmiMain dies, the watchdog resets the unit' % (shim, mode), st['resets'] >= 1,
            'first reset %.0f s after start' % (resets[0] - t0) if resets else 'no reset in %d s' % cap)
        t.C('boot loop: %d resets in a row, the same crash at every boot' % LOOP_RESETS, st['resets'] >= LOOP_RESETS and all(r['launched'] for r in rb),
            'resets %d, loop period %s s' % (st['resets'], periods))
        t.C('the reset is the HMI-death path of the reset chain (CIC-IOC-RESET on the console each time)',
            text.count('CIC-IOC-RESET') >= min(st['resets'], LOOP_RESETS), '%d CIC-IOC-RESET lines' % text.count('CIC-IOC-RESET'))
        t.C('the console shell works inside the loop (the serial-login recovery path G2 relies on): after every reset the bring-up typed '
            'into it ran and launched the HMI', typed >= len(rb) + 1 and rb and all(r['launched'] for r in rb),
            '%d bring-ups typed, %d reboots launched' % (typed, sum(1 for r in rb if r['launched'])))
        t.C('late crash: the HMI menu comes back after a reset before the next crash (the crash follows registration)', menus >= 1,
            '%d of %d reboots reached the menu' % (menus, len(rb)))
    return t.finish()


CRASH_WATCH = 600


def run_crash(t: Test) -> int:
    """the shim crashes HmiMain in create(): HmiMain gone, no reset in the model, the console shell answers"""
    img = loop_image(SHIMS['crash'])
    with t.emu(enable_apps=True, image=img, snapshot='off', wait_ready=False) as e:
        c = e.ctl
        t0 = time.time()
        gone = None
        while time.time() - t0 < CRASH_WATCH:
            st = c.status()
            if st['boot']['launched'] and gone is None and time.time() - t0 > 120:
                p = c.sh('/usr/bin/pidin -p HmiMain', 60)
                if 'HmiMain' not in p.replace('-p HmiMain', ''):
                    gone = round(time.time() - t0, 1)
            if st['resets']:
                break
            time.sleep(10)
        st = c.status()
        log = c.sh('/usr/bin/sloginfo', 120)
        shell = c.sh('/bin/echo CRASH_SHELL_""OK', 60)
        t.save('crash.json', json.dumps({'image': os.path.basename(img), 'hmi_gone_s': gone, 'resets': st['resets'], 'watched_s': round(time.time() - t0),
                                         'launched': st['boot']['launched'], 'hmi_ready': st['hmi_ready']}, indent=1))
        t.C('the HMI was launched and HmiMain is gone after loading the crashing shim (CicAppsCrash.so)', st['boot']['launched'] and gone is not None,
            'gone at %s s' % gone)
        t.C('model: a crash before the HMI registers with the heartbeat watchdog resets nothing in %d s (the car: untested)' % CRASH_WATCH,
            st['resets'] == 0 and not st['hmi_ready'], 'resets %d' % st['resets'])
        t.C('the unit stays up: its console shell answers, the system log is readable (the recovery path)', 'CRASH_SHELL_OK' in shell and 'HmiMain' in log)
    return t.finish()
