"""car/installer/rescue.py: a plugin that takes the HMI down is removed over telnet (CLAUDE.md P2).  The plugin is put on the unit's flash
where install.sh puts it; the unit restarts; telnet comes up as late as on the car (NETDELAY after the HMI's launch, cic.sh).
  rescue-crash    HmiMain dies while loading the plugin (CicAppsCrash.so): no HMI and no restart
  rescue-freeze   the real shim; HmiMain is frozen (slay -h) and the unit restarts 60-90 s later
Not covered, because telnet comes too late for it (accepted, CLAUDE.md P2): a crash of the shim's boot hook, right after it is loaded.
After the removal and a restart: the HMI menu is up and stays, the plugin directory is gone, EFS_RO is read-only."""
import argparse
import os
import re
import subprocess
import sys
import time

import paths

from ..screen import nonblack
from .harness import Test

APP = '/mnt/EFS_RO/Hmi/data/ro/Plugins/APP'
RESCUE = os.path.join(paths.ROOT, 'car', 'installer', 'rescue.py')
STAYS_UP = 60                                    # s without a restart afterwards


def _until(cond, secs: float) -> bool:
    end = time.time() + secs
    while time.time() < end:
        if cond():
            return True
        time.sleep(0.5)
    return False


def _put(e, shim: str):
    """the plugin directory as install.sh leaves it, from the unit's own console"""
    os.environ['CIC_TARGET'] = 'emu:' + e.name
    sys.path[:0] = [os.path.dirname(RESCUE)]
    import stage
    c = stage.cictarget.config()
    f = stage.connect(argparse.Namespace(env=None, advertise=c.get('CIC_FTP_ADVERTISE'), host=c['CIC_HOST'], ftp_port=int(c['CIC_FTP_PORT'])))
    for name, src in (('CicApps.manifest', 'CicApps.manifest'), ('CicApps.xml', 'CicApps.xml'), ('CicApps.so', 'build/' + shim)):
        with open(os.path.join(paths.CAR_PLATFORM, src), 'rb') as h:
            f.storbinary('STOR /dev/shmem/' + name, h)
    f.quit()
    return e.ctl.sh('/bin/mount -uw /mnt/EFS_RO; /bin/mkdir %s; for f in manifest xml so; do /bin/cp /dev/shmem/CicApps.$f %s/; done; /bin/sync; '
                    '/bin/mount -ur /mnt/EFS_RO; /mnt/EFS_RO/bin/ls %s' % (APP, APP, APP))


def _case(t: Test, shim: str) -> int:
    freeze = shim == 'CicApps.so'
    with t.emu() as e:
        c = e.ctl
        c.wait_line('UNIT-INETD-UP', 180, 0)
        ls = _put(e, shim)
        t.C('%s is on the flash as a plugin' % shim, all('CicApps.' + x in ls for x in ('manifest', 'xml', 'so')), ls.strip().replace('\r\n', ' ')[-120:])
        c.sh_nowait('/bin/slay HmiMain')                              # a dead HMI restarts the unit; it comes back with the plugin
        t.C('the unit restarts', _until(lambda: c.status()['resets'] == 1, 240))
        if freeze:
            t.C('the HMI is up with the plugin', _until(lambda: c.status()['reboots'] and c.status()['reboots'][0]['menu_back_epoch'], 400))
            c.wait_line('UNIT-INETD-UP', 120, c.status()['ready_mark'])
            c.sh_nowait('/bin/slay -h HmiMain')
        t0, before, mk = time.time(), c.status()['resets'], c.console_mark()
        log = os.path.join(t.out, 'rescue.txt')
        with open(log, 'w') as h:
            try:
                rc = subprocess.run([sys.executable, '-u', RESCUE, '-y'], stdout=h, stderr=subprocess.STDOUT, timeout=600).returncode
            except subprocess.TimeoutExpired:
                rc = None
        text = open(log).read()
        took, loops = time.time() - t0, c.status()['resets'] - before
        t.C('rescue.py logs in over telnet and removes the plugin', rc == 0 and ' REMOVED (' in text,
            '%.0f s, %d more restart(s) meanwhile: %s' % (took, loops, ' | '.join(l.strip() for l in text.splitlines()[-4:])))
        c.wait_line('UNIT-TRIP EFSRO-RO', 10, mk)
        trips = re.findall(r'UNIT-TRIP EFSRO-(RW|RO) (\d+)', c.console_since(mk))
        t.C('EFS_RO was writable once and is read-only again', [x for x, _ in trips] == ['RW', 'RO'],
            '%d ms' % (int(trips[-1][1]) - int(trips[0][1])) if len(trips) > 1 else str(trips))
        mk2 = c.console_mark()
        if freeze:
            t.C('the frozen HMI restarts the unit', _until(lambda: c.status()['resets'] > before, 150))
            ok = _until(lambda: c.status()['reboots'][-1]['menu_back_epoch'], 400)
        else:
            ok = c.send('reset', 900).strip() == 'ok'
        t.C('after a restart the HMI menu is there', ok and nonblack(e.shot('after')) > 50000)
        c.wait_line('UNIT-INETD-UP', 180, mk2)                        # its lines would break into the output of the commands below
        n = c.status()['resets']
        t.save('console.txt', c.console_since(mk))
        t.C('it stays: no restart in %d s' % STAYS_UP, not _until(lambda: c.status()['resets'] > n, STAYS_UP) and e.alive())
        t.C('the plugin directory is gone', 'No such file' in c.sh('/mnt/EFS_RO/bin/ls %s 2>&1' % APP))
    return t.finish()


def run_crash(t: Test) -> int:
    return _case(t, 'CicAppsCrash.so')


def run_freeze(t: Test) -> int:
    return _case(t, 'CicApps.so')
