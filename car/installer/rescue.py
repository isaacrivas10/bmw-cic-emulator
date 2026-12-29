#!/usr/bin/env python3
"""Get the platform plugin out of a CIC whose HMI dies or restarts because of it.  Runs on your computer, over telnet (CLAUDE.md P2, G2b rollback c).

  rescue.py --check [--restarts N]   READ-ONLY: waits for telnet, logs in, reports whether the plugin directory is there and the unit's running
                                     time, then stays logged in and says when the unit goes away; N restarts later it ends (default 0:
                                     it ends after the first login).  Measures how long after a restart the login works.
  rescue.py                          PERSISTENT+ (the G2 removal, user present): asks once, then waits for telnet, logs in and removes
                                     Plugins/APP, as often as it takes.  Start it first, then let the unit restart.

Target: CIC_TARGET (car/tools/cictarget.py), the car by default.  The removal is one shell function, sent whole before it is called: it
goes on without us when the connection drops, and EFS_RO is read-only again at its end.  It touches the 3 files install.sh put there and
their directory, refuses when anything else is in it, and then sets the platform's kill switch on the HDD.  The unit is not restarted.
The removal's commands do not go through connect.py's guard, which refuses every `mount -uw`; they are fixed text, below."""
import argparse
import os
import re
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools'))
import connect

TARGET = '/mnt/EFS_RO/Hmi/data/ro/Plugins/APP'
FILES = ('CicApps.manifest', 'CicApps.xml', 'CicApps.so')          # the manifest first: without it the plugin is not found
# short lines: the terminal takes at most 255 characters a line.  R_""X: the echo of the line itself is not taken for the answer
REMOVE = ['rescue() {',
          "trap '' HUP INT TERM PIPE",
          'T=' + TARGET,
          '[ -d $T ] || { echo R_""NONE; return; }',
          'for e in $T/* $T/.*; do case "${e##*/}" in',
          "%s|.|..|'*'|'.*') ;;" % '|'.join(FILES),
          '*) echo R_""OTHER; return;; esac; done',
          '/bin/mount -uw /mnt/EFS_RO || { echo R_""LOCKED; return; }',
          *('/usr/bin/rm -f $T/' + f for f in FILES),
          '/usr/bin/rm -r $T',
          '/bin/sync; /bin/mount -ur /mnt/EFS_RO; RO=$?',
          'if [ -d $T ]; then echo R_""LEFT; elif [ $RO = 0 ]; then echo R_""REMOVED; else echo R_""OPEN; fi',
          '/usr/bin/touch /mnt/hbuser/cicapps/DISABLE',
          '}']
STATE, ALIVE = '/mnt/EFS_RO/bin/ls ' + os.path.dirname(TARGET), '/bin/echo R_""ALIVE'  # --check: these two pass connect.py's guard
SHELL = r'[#>] ?$'                                                  # the prompt: "target:...>" on the car, "#" in the emulator
T0 = time.time()


def say(*x):
    print('%7.1f s ' % (time.time() - T0), *x, flush=True)


def running_time(host: str, port: int) -> str:
    """the unit's own running time, from the stamps of its message trace (receive only)"""
    try:
        with connect.lan.connect(host, port, 1) as k:
            k.settimeout(2)
            buf = b''
            while len(buf) < 4096:
                buf += k.recv(1024) or b'\n' * 4096
                m = re.search(rb'HMI (\d+:\d\d:\d\d\.\d+)\]', buf)
                if m:
                    return m.group(1).decode()
    except OSError:
        pass
    return 'unknown'


def login(host: str, port: int, user: str, password: str):
    """waits until telnet lets us in; -> the session"""
    while True:
        if not connect.lan.answers(host, port, 1):
            time.sleep(0.2)
            continue
        s = connect.Telnet(host, port, 2)
        for wait, answer in ((r'login:\s*', user), (r'(?i)password:\s*', password), (SHELL, None)):
            if not s.expect(wait, 5)[1]:
                break
            if answer is None:
                return s
            s.send(answer + '\r')
        s.close()


def ask(s, line: str, secs: float) -> str | None:
    """R_<word> printed by the unit, None when the session is gone or nothing came"""
    s.send(line + '\r')
    m = s.expect(r'R_([A-Z]+)', secs)[1]
    return m and m.group(1)


def check(cfg: dict, restarts: int) -> int:
    for line in (STATE + '; ' + ALIVE, ALIVE):
        ok, why = connect.guard(line)
        if not ok:
            raise SystemExit(why)
    lost = None
    for n in range(restarts + 1):
        s = login(*cfg['to'])
        now = time.time()
        s.send(STATE + '; ' + ALIVE + '\r')
        text, alive = s.expect('R_ALIVE', 5)
        names = text.replace(STATE, '').split()
        say('logged in%s; plugin directory: %s; the unit has been running for %s' % (
            ', %.1f s after the unit went away' % (now - lost) if lost else '', 'there' if 'APP' in names else 'not there' if alive else 'no answer',
            running_time(cfg['to'][0], cfg['trace'])))
        if n < restarts:
            while ask(s, ALIVE, 3):
                time.sleep(0.5)
            lost = time.time()
            say('the unit went away, %.1f s after the login' % (lost - now))
        s.close()
    return 0


def remove(cfg: dict) -> int:
    while True:
        say('waiting for telnet')
        s = login(*cfg['to'])
        t = time.time()
        say('logged in')
        for line in REMOVE:
            s.send(line + '\r')
        r = ask(s, 'rescue', 15)
        say('%s (%.1f s after the login)' % (r or 'no answer', time.time() - t))
        if r in ('REMOVED', 'NONE', 'OTHER', 'OPEN'):
            s.close()
            print({'REMOVED': 'The plugin is removed and EFS_RO is read-only again.  Restart the unit: the HMI then starts without it.',
                   'OPEN': 'The plugin is removed, but EFS_RO is still writable: run  /bin/mount -ur /mnt/EFS_RO  on the unit before it restarts.',
                   'NONE': 'There is no plugin directory: nothing to remove.',
                   'OTHER': 'REFUSED: %s holds a file that install.sh did not put there.  Nothing was changed.' % TARGET}[r])
            return 0 if r in ('REMOVED', 'NONE') else 1
        s.close()                                          # went away in between, or not removed: again


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--check', action='store_true')
    p.add_argument('--restarts', type=int, default=0)
    p.add_argument('-y', action='store_true', help='emulated unit only: do not ask')
    a = p.parse_args()
    c = connect.config()
    if not c.get('CIC_USER') or not c.get('CIC_PASS'):
        raise SystemExit('no login configured (car/tools/cic.env)')
    cfg = {'to': (c['CIC_HOST'], int(c['CIC_TELNET_PORT']), c['CIC_USER'], c['CIC_PASS']), 'trace': int(c['CIC_TRACE_PORT'])}
    print(connect.cictarget.describe(c), flush=True)
    if a.check:
        return check(cfg, a.restarts)
    emu = connect.cictarget.is_emu()
    if not (a.y and emu):
        print('This writes to the flash: it removes %s, nothing else.\nYou are at the car and want this now: type REMOVE to start, anything else ends.' % TARGET)
        if input().strip() != 'REMOVE':
            print('Nothing was done.')
            return 1
    return remove(cfg)


if __name__ == '__main__':
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        print('\nstopped')
        sys.exit(130)
