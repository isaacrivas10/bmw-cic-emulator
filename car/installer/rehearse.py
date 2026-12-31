#!/usr/bin/env python3
"""Installer rehearsal on an emulated car unit, exactly as on the car (car/installer/README.md, docs/research/INSTALLER-WORKLOG.md).
EMULATOR ONLY: every connection goes to 127.0.0.1 forwards of the unit; the car is never on 127.0.0.1.

  rehearse.py full [--tag R1] [--out DIR]    the test a flash write needs (CLAUDE.md P4), about 6 minutes: three fresh units, two at a time, each
     with its own guard report.  Only what a flash write can break; apps, their settings and hard disk updates have tests of their own.
     Everything the user does on the car is done with the user's own commands, `cic car ... --target emu:<unit>`:
     faults   `cic car install` not confirmed: nothing changed -> install.sh in a telnet shell without a backup receipt / with one that does not
              match the live tree: refused before the flash is opened -> a telnet session dropped while the flash is open: this run's files are
              removed again and EFS_RO is read-only
     install  `cic car install --dry-run` writes nothing -> `cic car install` (INSTALL and POWER typed) -> again: nothing to do -> restart
              (`cic ctl reset`): the HMI, the supervisor and telnet are up -> uninstall.sh refuses with a backup from before the install ->
              `cic car uninstall` (REMOVE and POWER typed): the Plugins tree is as it was before the install
     stick    the same without a cable, with the sticks of `cic usb install car hud` and `cic usb uninstall`: a damaged one, install, again before the
              restart, again after it (the apps), removal
Drives the emulator only through its public interfaces: the `cic run` process, the control socket (cic.control.Client), the forwarded
ftp/telnet/ssh ports from the unit's target.env, `cic car`.  The units are deleted at the end.  After a pass of all on the
same installer id, <tag>.json and car/installer/tested.txt carry that id: `cic car install` asks for it before a flash write.
Results: <out>/<tag>.json + <tag>-*.txt (default out: var/runs/installer).
"""
import os, re, sys, time, json, socket, subprocess, argparse, signal
HERE = os.path.dirname(os.path.abspath(__file__))
_d = HERE
while not os.path.isfile(os.path.join(_d, 'emulator', 'paths.py')):
    _d = os.path.dirname(_d)
sys.path.insert(0, os.path.join(_d, 'emulator')); import paths
sys.path.insert(0, paths.CAR_TOOLS)
import cictarget
from cic import control, unit as cicunit
from cic.qemu import wait_for_slot
PY = sys.executable
STAGE = '/mnt/hbuser/cicapps-stage'

class Rehearsal:
    def __init__(s, a):
        s.a = a; s.tag = a.tag; s.unit = 'rehearse-' + a.tag; s.chk = []; s.out = os.path.abspath(a.out) if a.out else os.path.join(paths.RUNS, 'installer'); os.makedirs(s.out, exist_ok=True)
        s.p = None; s.iid = None; s.log = open(os.path.join(s.out, '%s-log.txt' % s.tag), 'a'); s.udir = os.path.join(cicunit.UNITS, s.unit)
        os.environ['CIC_TARGET'] = 'emu:' + s.unit
    def P(s, *x):
        m = ' '.join(str(v) for v in x); print(m, flush=True); s.log.write(m + '\n'); s.log.flush()
    def C(s, name, ok, extra=''):
        s.chk.append((name, bool(ok), extra)); s.P('%s %s %s' % ('PASS' if ok else 'FAIL', name, extra))
    def save(s, name, text):
        open(os.path.join(s.out, '%s-%s.txt' % (s.tag, name)), 'w').write(text); return text
    # ---- the emulator, as a user runs it ----
    def power_on(s, fresh=False):
        cmd = [PY, '-m', 'cic', 'run', s.unit, '--headless', '--out', s.out] + (['--fresh'] if fresh else [])
        wait_for_slot()
        s.plog = open(os.path.join(s.out, '%s-cic-run.txt' % s.tag), 'a')
        s.p = subprocess.Popen(cmd, stdout=s.plog, stderr=subprocess.STDOUT, env=dict(os.environ, CIC_BOOT_NETDELAY='20', CIC_COMBOX_START='0'))      # telnet up sooner; no second emulator
        end = time.time() + 5400
        while time.time() < end and s.p.poll() is None:
            time.sleep(1)
            try: st = json.loads(s.ctl('status'))
            except Exception: continue
            if st.get('hmi_ready'): s.cfg = cictarget.config(); s.profile = cicunit.info(s.unit)['profile']; return True
        return False
    def ctl(s, line, timeout=600):
        """one control command (the same text `cic ctl` sends) -> its reply"""
        try: return control.Client.for_unit(s.unit).send(line, timeout) + '\n'
        except (OSError, SystemExit): return ''
    def sh(s, cmd, timeout=600): return s.ctl('sh ' + cmd, timeout)
    def power_off(s):
        if s.p and s.p.poll() is None:
            try: s.ctl('quit', 30)
            except Exception: pass
            try: s.p.wait(120)
            except subprocess.TimeoutExpired: s.p.terminate(); s.p.wait(60)
        s.p = None
    def wait_telnet(s, secs=400):
        end = time.time() + secs
        while time.time() < end:
            try:
                k = socket.create_connection(('127.0.0.1', int(s.cfg['CIC_TELNET_PORT'])), timeout=5); k.settimeout(5)
                b = b''
                try:
                    while b'login' not in b:
                        d = k.recv(512)
                        if not d: break
                        i = 0                   # telnetd negotiates options before the prompt: refuse them all, as telnet() does
                        while i < len(d):
                            if d[i] == 255 and i + 2 < len(d) and d[i + 1] in (251, 252, 253, 254):
                                k.sendall(bytes([255, 254 if d[i + 1] in (251, 252) else 252, d[i + 2]])); i += 3; continue
                            b += d[i:i + 1]; i += 1
                except socket.timeout: pass
                k.close()
                if b'login' in b: return True
            except OSError: pass
            time.sleep(5)
        return False
    def telnet(s, cmds, timeout=900):
        """log in over telnet as the user would (raw socket, refuse every option), run the commands, return their outputs"""
        sk = socket.create_connection(('127.0.0.1', int(s.cfg['CIC_TELNET_PORT'])), timeout=30); buf = b''
        def rd(until=None, idle=3.0, cap=60.0):
            nonlocal buf; end = time.time() + cap; last = time.time()
            while time.time() < end:
                sk.settimeout(0.5)
                try: d = sk.recv(4096)
                except socket.timeout: d = None
                if d is None:
                    if until is None and time.time() - last > idle: break
                    continue
                if not d: break
                last = time.time(); o = b''; i = 0
                while i < len(d):
                    if d[i] == 255 and i + 1 < len(d):
                        c = d[i + 1]
                        if c in (251, 252, 253, 254) and i + 2 < len(d): sk.sendall(bytes([255, 254 if c in (251, 252) else 252, d[i + 2]])); i += 3; continue
                        i += 2; continue
                    o += bytes([d[i]]); i += 1
                buf += o
                if until and until in buf: break
        rd(b'login:', cap=60); sk.sendall(s.cfg['CIC_USER'].encode() + b'\r\n'); rd(b'assword', cap=20)
        sk.sendall(s.cfg['CIC_PASS'].encode() + b'\r\n'); rd(None, idle=3, cap=20); res = []
        for i, c in enumerate(cmds):
            m = 'TNEND%d' % i; buf = b''
            sk.sendall(('%s; echo %s""%s\r\n' % (c, m[:3], m[3:])).encode()); rd(m.encode() + b'\r', cap=timeout)
            t = buf.decode('latin1'); j = t.find('\n'); k = t.rfind(m); res.append(t[j + 1:k] if k > j >= 0 else t)
        sk.sendall(b'exit\r\n'); sk.close(); return res
    def telnet_drop(s, cmd, marker, timeout=900):
        """log in over telnet, start CMD, and close the connection (no exit, no Ctrl-C: a dropped session) as soon as MARKER is printed"""
        sk = socket.create_connection(('127.0.0.1', int(s.cfg['CIC_TELNET_PORT'])), timeout=30); buf = b''
        def rd(until, cap):
            nonlocal buf; end = time.time() + cap
            while time.time() < end:
                sk.settimeout(0.5)
                try: d = sk.recv(4096)
                except socket.timeout: continue
                if not d: return False
                i = 0
                while i < len(d):
                    if d[i] == 255 and i + 2 < len(d) and d[i + 1] in (251, 252, 253, 254): sk.sendall(bytes([255, 254 if d[i + 1] in (251, 252) else 252, d[i + 2]])); i += 3; continue
                    buf += d[i:i + 1]; i += 1
                if until in buf: return True
            return False
        rd(b'login:', 60); sk.sendall(s.cfg['CIC_USER'].encode() + b'\r\n'); rd(b'assword', 20)
        sk.sendall(s.cfg['CIC_PASS'].encode() + b'\r\n'); rd(b'#', 20); buf = b''
        sk.sendall((cmd + '\r\n').encode()); seen = rd(marker.encode(), timeout)
        sk.close(); return seen, buf.decode('latin1')
    def ssh(s, cmd, timeout=180):
        """ssh as the user would, with the key and pinned host key the unit's target.env names"""
        kh = s.cfg['CIC_KNOWN_HOSTS']
        if not os.path.exists(kh):   # the host key the installer made, read on the unit's console
            pub = re.search(r'ssh-ed25519 \S+', s.sh('/bin/cat /mnt/hbuser/openssh/etc/ssh_host_ed25519_key.pub'))
            if pub:
                os.makedirs(os.path.dirname(kh), exist_ok=True)
                with open(kh, 'w') as f: f.write('[127.0.0.1]:%s %s\n' % (s.cfg['CIC_SSH_PORT'], pub.group(0)))
        for n in range(1, 4):        # a user retries a connect that times out (TCG under load: sshd's first kex can exceed 20 s)
            r = subprocess.run(['ssh', '-p', s.cfg['CIC_SSH_PORT'], '-i', s.cfg['CIC_SSH_KEY'], '-o', 'IdentitiesOnly=yes', '-o', 'BatchMode=yes',
                                '-o', 'UserKnownHostsFile=' + kh, '-o', 'StrictHostKeyChecking=yes', '-o', 'ConnectTimeout=60', 'root@127.0.0.1', cmd],
                               capture_output=True, text=True, timeout=timeout)
            if r.returncode != 255 or 'timed out' not in r.stderr: break
            s.P('ssh attempt %d timed out: %s' % (n, r.stderr.strip()[-120:])); time.sleep(10)
        return r.returncode, r.stdout + r.stderr
    def car(s, name, *args, answers=None, code=None):
        """`cic car ARGS --target emu:<unit>` as the user types it, ANSWERS typed at its questions; CODE: Python run before it (a changed side of the computer)"""
        cmd = [PY, '-c', code + '; import sys; from cic.cli import app; sys.argv[0] = "cic"; app()'] if code else [PY, '-m', 'cic']
        r = subprocess.run([*cmd, 'car', *args, '--target', 'emu:' + s.unit], input=answers or '', capture_output=True, text=True, timeout=1800)
        s.save(name, r.stdout + r.stderr); return r.returncode, r.stdout + r.stderr
    def plugins(s): return s.sh('/mnt/EFS_RO/bin/ls -lR /mnt/EFS_RO/Hmi/data/ro/Plugins')
    def sup_log(s): return s.sh('/bin/cat /mnt/hbuser/cicapps/log/cicsup.log')
    def wait_sup(s, needle, secs=400):
        end = time.time() + secs
        while time.time() < end:
            if needle in s.sup_log().split(' START pid ')[-1]: return True     # this boot only (the log keeps earlier boots)
            time.sleep(2)
        return False
    def guard(s):
        g = os.path.join(s.udir, 'guard'); f = sorted(os.listdir(g))[-1]; return json.load(open(os.path.join(g, f))), os.path.join(g, f)
    def finish(s):
        n = len(s.chk); ok = sum(1 for _, o, _ in s.chk if o)
        json.dump({'tag': s.tag, 'unit': s.unit, 'installer_id': s.iid, 'pass': ok, 'total': n, 'checks': s.chk}, open(os.path.join(s.out, '%s.json' % s.tag), 'w'), indent=1)
        s.P('%s: %d/%d' % (s.tag, ok, n)); return 0 if ok == n else 1

NEW = '/mnt/EFS_RO/bin/ls /mnt/EFS_RO/Hmi/data/ro/Plugins/APP /mnt/hbuser/cicapps %s 2>&1' % STAGE      # nothing of these: 3 x No such file
T = '/mnt/EFS_RO/Hmi/data/ro/Plugins/APP'

def begin(r):
    r.C('fresh unit: cic run --headless %s --fresh, HMI menu, control socket ready' % r.unit, r.power_on(fresh=True))
    ro = r.sh('/usr/bin/touch /mnt/EFS_RO/Hmi/data/ro/Plugins/.rotest 2>&1; /mnt/EFS_RO/bin/ls /mnt/EFS_RO/Hmi/data/ro/Plugins/.rotest 2>&1')
    r.C('EFS_RO (the car\'s fs0p3 image) is read-only at boot: a write is refused', 'No such file' in ro and ('Read-only' in ro or 'ermission' in ro), ro.strip().replace('\n', ' | ')[:160])
    mt = r.sh('/bin/mount'); r.save('mount', mt)
    r.C('car mounts present: EFS_RO, HBpersistence, equalizing, logistics (flash) + hbuser/hbdata/... (qnx6 HDD)',
        all(' on %s ' % m in mt for m in ('/mnt/EFS_RO', '/mnt/HBpersistence', '/mnt/equalizing', '/mnt/logistics', '/mnt/hbuser', '/mnt/hbdebug')), mt.strip().replace('\n', ' | ')[:300])
    base = r.plugins(); r.save('baseline-plugins', base)
    r.C('telnet (inetd, late as on the car) answers on the forwarded port', r.wait_telnet())
    return base

def faults(r):
    begin(r)
    r.car('install-plan', 'install', '--dry-run'); o = open(os.path.join(r.out, '%s-install-plan.txt' % r.tag)).read()
    m = re.search(r'here +installer id ([0-9a-f]{12})', o); r.iid = m.group(1) if m else None
    rc, o = r.car('install-refused', 'install', answers='no\n'); ls = r.sh(NEW)
    r.C('cic car install, not confirmed: install.sh stops, no plugin directory and no platform on the hard disk (only the uploaded stage)',
        rc == 1 and 'ABORT: not confirmed' in o and 'window opens' not in o and ls.count('No such file') == 2, 'rc %d, %s' % (rc, ' '.join(ls.split())[:120]))
    bm = re.search(r'Snapshot on your computer: (\S+)\n +Plugins +(\d+) ', o)
    nb = sum(len(f) for _, _, f in os.walk(os.path.join(paths.ROOT, bm.group(1), 'Plugins'))) if bm else -1
    r.C('before the upload the Plugins tree went to your computer (FTP GET), read back and verified: file count = the unit\'s listing; a report lies next to it', bm and nb == int(bm.group(2)) > 0
        and os.path.isfile(os.path.join(paths.ROOT, bm.group(1), 'report.txt')) and os.path.isfile(os.path.join(paths.ROOT, bm.group(1), 'unit.json')), '%s files on your computer (%s)' % (nb, bm.group(1) if bm else 'no snapshot line'))
    # ---- fault runs: no verified backup on your computer -> install.sh refuses before any change (no EFS_RO window) ----
    R = STAGE + '/plugins-backup.txt'
    o = r.telnet(['/bin/mv %s %s.away' % (R, R), 'ksh %s/install.sh -y' % STAGE, '/bin/mv %s.away %s' % (R, R),
                  '/bin/cp %s %s.good' % (R, R), '/bin/echo "0123456789abcdef 1 NOPE/extra.so" >> %s' % R, 'ksh %s/install.sh -y' % STAGE,
                  '/bin/mv %s.good %s' % (R, R), '/mnt/EFS_RO/bin/ls /mnt/EFS_RO/Hmi/data/ro/Plugins/APP /mnt/hbuser/cicapps 2>&1'])
    r.save('install-nobackup', o[1] + '\n----\n' + o[5])
    r.C('fault run: no backup receipt -> install.sh refuses in the preflight, nothing changed', 'ABORT: no verified backup' in o[1] and 'window opens' not in o[1],
        next((l.strip() for l in o[1].splitlines() if 'ABORT' in l), '')[:120])
    r.C('fault run: the receipt does not match the live tree -> install.sh refuses in the preflight, nothing changed (no APP, no HDD tree)',
        'ABORT: no verified backup' in o[5] and 'window opens' not in o[5] and o[7].count('No such file') == 2,
        ' | '.join(l.strip() for l in o[5].splitlines() if 'backup check' in l or 'ABORT' in l)[:200])
    # ---- a session dropped while the flash was open: the trap must undo this run's files and leave EFS_RO read-only ----
    r.telnet(['/usr/bin/touch %s/HOLD_G2' % STAGE])
    seen, dout = r.telnet_drop('ksh %s/install.sh -y' % STAGE, 'FLASH HOLD'); r.save('install-dropped', dout)
    ro = ''
    for _ in range(30):                     # the trap runs once the window's 1 s sleep returns
        ro = r.sh('/mnt/hbuser/cicapps/bin/cicprobe ro /mnt/EFS_RO').strip()
        if ro.endswith('1'): break
        time.sleep(2)
    left = r.sh('/mnt/EFS_RO/bin/ls %s 2>&1' % T)
    r.telnet(['/usr/bin/rm -f %s/HOLD_G2' % STAGE])
    tl = r.sh('/mnt/EFS_RO/opt/bin/grep -h "FLASH TRAP" %s/install-*.log' % STAGE); r.save('install-dropped-trap', tl)
    r.C('session dropped while the flash was open (telnet closed while the window was held open): EFS_RO read-only again, this run\'s plugin '
        'directory removed, the trap logged it', seen and ro.endswith('1') and 'No such file' in left and 'EFS_RO is read-only again' in tl,
        'held %s, ro=%s, dir: %s, trap: %s' % (seen, ro[-1:], left.strip()[:60], tl.strip().replace('\n', ' | ')[:200]))
    r.power_off(); g, gp = r.guard()
    r.C('guard report: no FORBIDDEN write; one EFS_RO window (the dropped one, closed by the trap), ALLOWED', g['FORBIDDEN_TOTAL'] == 0 and len(g['efs_ro_windows']) == 1
        and g['efs_ro_windows'][0]['verdict'] == 'ALLOWED', '%s windows %s' % (gp, [(w['verdict'], w['duration_ms'], w['detail']) for w in g['efs_ro_windows']]))

def install(r):
    base = begin(r)
    rc, o = r.car('install-plan', 'install', '--dry-run'); m = re.search(r'here +installer id ([0-9a-f]{12})', o); r.iid = m.group(1) if m else None
    ls = r.sh(NEW)
    r.C('cic car install --dry-run: checks and plan with an installer id (P4: the id of this rehearsed installer), nothing written to the unit',
        rc == 0 and r.iid and 'Dry run: nothing was written' in o and ls.count('No such file') == 3, 'rc %d, installer id %s, %s' % (rc, r.iid, ' '.join(ls.split())[:120]))
    rc, o = r.car('install', 'install', answers='INSTALL\nPOWER\n')
    r.C('cic car install, INSTALL and POWER typed: preflight, HDD part, G2 window, verify, all shown on your computer', rc == 0 and 'flash verified' in o and 'ABORT' not in o and 'Restart the CIC yourself' in o,
        'rc %d, ' % rc + ' | '.join(l.strip() for l in o.splitlines() if 'window' in l or 'HMI version:' in l or 'REMOTE_HMI' in l)[:400])
    r.C('install: your computer\'s backup matched the live tree right before the window; the status app installed with the platform',
        o.count('Plugins backup matches the live tree') == 2 and 'INFO  app status' in o, ' | '.join(l.strip() for l in o.splitlines() if 'Plugins backup' in l or 'app      ' in l)[:300])
    rep = re.search(r'Report: (\S+)', o); rep = open(os.path.join(paths.ROOT, rep.group(1))).read() if rep else ''
    r.C('the report holds the entry for CIC-CHANGES.md, dated', re.search(r'==== entry for CIC-CHANGES.md ====\n## \d{4}-\d\d-\d\d \d\d:\d\d - ', rep) and '- Rollback:' in rep, rep[-160:].replace('\n', ' | '))
    rc, o = r.car('install-again', 'install', '--yes')
    r.C('`cic car install` again: nothing to do', rc == 0 and 'nothing to do' in o and 'window opens' not in o, 'rc %d' % rc)
    # ---- the restart: does the CIC start with the plugin? ----
    r.C('restart (cic ctl reset = IOC reset): HMI menu back', r.ctl('reset', 300).strip() == 'ok')
    r.C('the plugin started the supervisor, the status app is declared', r.wait_sup('apps: scan complete', 120))
    r.C('telnet answers after the restart (the way `cic car rescue` takes)', r.wait_telnet(120) and 'TELNET_42' in r.telnet(['/bin/echo TELNET_$((6*7))'])[0])
    pr = r.sh('/mnt/hbuser/cicapps/bin/cicprobe apps; /bin/cat /mnt/hbuser/cicapps/etc/version; /mnt/hbuser/cicapps/bin/cicprobe ro /mnt/EFS_RO; /usr/bin/pidin -p HmiMain'); r.save('restarted', pr)
    r.C('after the restart: HmiMain runs, EFS_RO is read-only, the installed version is this one', 'boot=1' in pr and 'name="status"' in pr and 'installer_id=%s' % r.iid in pr
        and re.search(r'^1\r?$', pr, re.M) and 'HmiMain' in pr, ' | '.join(l for l in pr.splitlines() if 'platform boot' in l or 'installer_id' in l)[:200])
    R = STAGE + '/plugins-backup.txt'          # the receipt as it was before the install: without the APP lines
    uo = r.telnet(['/mnt/EFS_RO/opt/bin/grep -v " APP/" %s > %s.old; /bin/mv %s.old %s; ksh %s/uninstall.sh -y' % (R, R, R, R, STAGE)])[0]; r.save('uninstall-oldbackup', uo)
    r.C('fault run: uninstall with your computer\'s backup from before the install (the live tree now holds APP) -> refused before any change',
        'ABORT: no verified backup' in uo and 'window opens' not in uo and 'kill switch' not in uo,
        ' | '.join(l.strip() for l in uo.splitlines() if 'backup check' in l or 'ABORT' in l)[:200])
    rc, uo = r.car('uninstall-plan', 'uninstall', '--dry-run')
    r.C('cic car uninstall --dry-run: the plan, nothing removed', rc == 0 and 'Dry run: nothing was written' in uo and 'CicApps.so' in r.sh('/mnt/EFS_RO/bin/ls %s' % T), 'rc %d' % rc)
    rc, uo = r.car('uninstall', 'uninstall', answers='REMOVE\nPOWER\n')
    r.C('cic car uninstall, REMOVE and POWER typed: a fresh backup, G2 removal of APP, HDD tree removed', rc == 0 and 'flash: /mnt/EFS_RO/Hmi/data/ro/Plugins/APP removed' in uo and 'ABORT' not in uo, 'rc %d, %s' % (rc, uo.strip()[-120:]))
    ul = r.plugins(); r.save('uninstalled-plugins', ul)
    norm = lambda t: [l.split()[0] + ' ' + l.split()[4] + ' ' + l.split()[-1] if len(l.split()) > 5 else l.strip() for l in t.splitlines() if l.strip() and not l.startswith('total')]
    r.C('after uninstall: the Plugins tree is as before the install (names, modes, sizes), EFS_RO read-only, nothing of the platform on the hard disk',
        files(norm(ul)) == files(norm(base)) and 'No such file' in r.sh('/mnt/EFS_RO/bin/ls /mnt/hbuser/cicapps 2>&1'), '%d entries' % len(norm(ul)))
    r.power_off(); g, gp = r.guard()
    r.C('guard report: no FORBIDDEN write; two EFS_RO windows (install, uninstall), both ALLOWED', g['FORBIDDEN_TOTAL'] == 0 and len(g['efs_ro_windows']) == 2
        and all(w['verdict'] == 'ALLOWED' for w in g['efs_ro_windows']), '%s windows %s' % (gp, [(w['verdict'], w['duration_ms'], w['detail']) for w in g['efs_ro_windows']]))

def files(rows):
    """the rows without the directories' own sizes (a directory may keep its grown size)"""
    return [x for x in rows if not x.startswith('d')] + [x.split()[0] + ' ' + x.split()[-1] for x in rows if x.startswith('d')]

STICK_APPS = ['car', 'hud']

def result(r, secs=90):
    """RESULT.TXT of the stick that is in, once the script has ended"""
    end = time.time() + secs; o = ''
    while time.time() < end:
        o = r.sh('/bin/cat /mnt/umass*/RESULT.TXT 2>/dev/null').strip()
        if o and 'eave the stick in' not in o: break
        time.sleep(1)
    return o

def stick(r):
    """the platform without a cable (payload/stick.sh): real FAT sticks, run by the car's own script launcher"""
    from cic import usb
    base = begin(r); hbp = r.sh('/mnt/EFS_RO/bin/ls -lR /mnt/HBpersistence')
    made = os.path.join(r.out, 'made'); r.iid, files_ = usb.install_files(STICK_APPS, 'unit')
    tar = 'CICAPPS/stage.tar'; bad = bytearray(files_[tar]); bad[len(bad) // 2] ^= 1
    for name, fs in (('install', files_), ('damaged', {**files_, tar: bytes(bad)}), ('uninstall', usb.uninstall_files())):
        os.makedirs(os.path.join(made, name), exist_ok=True); usb.write(os.path.join(made, name), fs, True)
    def plug(name):
        t = time.time(); a = r.ctl('stick ' + os.path.join(made, name)).strip()
        o = result(r) if a == 'ok' else a; r.P('stick %s: %.0f s: %s' % (name, time.time() - t, o)); return o
    def pull(name):
        d = r.ctl('stick out').strip(); r.save(name, open(os.path.join(d, 'CICAPPS', 'LOG.TXT'), errors='replace').read() if os.path.isfile(os.path.join(d, 'CICAPPS', 'LOG.TXT')) else d); return d
    o = plug('damaged'); ls = r.sh(NEW); pull('stick-damaged')
    r.C('damaged stick: refused, nothing on the unit', 'NOT INSTALLED' in o and 'damaged' in o and ls.count('No such file') == 3, o[:160])
    if 'NOT INSTALLED' not in o: return            # the launcher or the script does not work: the rest would only wait
    o = plug('install'); d = pull('stick-install'); log = open(os.path.join(r.out, '%s-stick-install.txt' % r.tag)).read()
    r.C('install stick: the platform is installed, step 1 of 2', 'STEP 1 OF 2 DONE' in o and 'flash verified' in log and 'ABORT' not in log, o[:200])
    orig = os.path.join(paths.ROOT, cicunit.profile(r.profile)['firmware']['efs'], 'Hmi/data/ro/Plugins'); b = os.path.join(d, 'CICAPPS', 'BACKUP-1', 'Plugins')
    tree = lambda t: {os.path.relpath(os.path.join(w, f), t).lower(): open(os.path.join(w, f), 'rb').read() for w, _, fs in os.walk(t) for f in fs}
    r.C('before the flash the Plugins tree went to the stick, equal to the unit\'s, and matched right before the window', tree(b) == tree(orig) and len(tree(b)) > 0
        and log.count('Plugins backup matches the live tree') == 2, '%d files' % len(tree(b)))
    o = plug('install'); pull('stick-again'); ls = r.sh('cd /mnt/hbuser/cicapps/apps; /bin/echo *')
    r.C('the stick again without a restart: no second flash write, no app yet', 'STEP 1 OF 2 DONE' in o and ls.split() == ['status'], '%s | %s' % (o[:80], ls.strip()))
    r.C('restart: HMI menu back', r.ctl('reset', 300).strip() == 'ok')
    r.C('the plugin started the supervisor', r.wait_sup('apps: scan complete', 120))
    o = plug('install'); pull('stick-apps'); ap = r.sh('/mnt/hbuser/cicapps/bin/cicprobe apps')
    r.C('the stick again after the restart: %s installed and declared' % ' '.join(STICK_APPS), o.startswith('DONE') and all('name="%s"' % n in ap for n in STICK_APPS + ['status']), o[:160])
    r.C('no app starts at boot by itself (that is switched on only on the CIC)', 'No such file' in r.sh('/mnt/EFS_RO/bin/ls /mnt/hbuser/cicapps/apps/*/BOOT 2>&1'))
    o = plug('uninstall'); pull('stick-uninstall'); ul = r.plugins(); ls = r.sh(NEW)
    norm = lambda t: [l.split()[0] + ' ' + l.split()[4] + ' ' + l.split()[-1] if len(l.split()) > 5 else l.strip() for l in t.splitlines() if l.strip() and not l.startswith('total')]
    r.C('removal stick: the Plugins tree is as before, nothing of ours on the hard disk', o.startswith('REMOVED') and files(norm(ul)) == files(norm(base)) and ls.count('No such file') == 3, o[:160])
    names = lambda t: {l.split()[-1]: l.split()[4:] for l in t.splitlines() if l.startswith('-')}
    a, b = names(hbp), names(r.sh('/mnt/EFS_RO/bin/ls -lR /mnt/HBpersistence'))
    r.C('HBpersistence: only the launcher\'s copy of the stick\'s script changed', {k for k in {*a, *b} if a.get(k) != b.get(k)} == {'copie_scr.sh'}, str(sorted(k for k in {*a, *b} if a.get(k) != b.get(k))))
    r.power_off(); g, gp = r.guard()
    r.C('guard report: no FORBIDDEN write; two EFS_RO windows (install, removal), both ALLOWED', g['FORBIDDEN_TOTAL'] == 0 and len(g['efs_ro_windows']) == 2
        and all(w['verdict'] == 'ALLOWED' for w in g['efs_ro_windows']), '%s windows %s' % (gp, [(w['verdict'], w['duration_ms'], w['detail']) for w in g['efs_ro_windows']]))

PARTS = {'faults': faults, 'install': install, 'stick': stick}

def run_part(a):
    r = Rehearsal(a)
    try: PARTS[a.cmd](r)
    finally:
        r.power_off()
        try: cicunit.delete(r.unit)
        except SystemExit: pass
    return r.finish()

def run_full(a):
    out = os.path.abspath(a.out) if a.out else os.path.join(paths.RUNS, 'installer'); os.makedirs(out, exist_ok=True)
    t0 = time.time(); ps = {}
    for c in PARTS:
        while sum(p.poll() is None for p in ps.values()) >= 2: time.sleep(1)      # two at a time
        ps[c] = subprocess.Popen([PY, os.path.abspath(__file__), c, '--tag', '%s-%s' % (a.tag, c), '--out', os.path.join(out, c)])
    try: bad = [c for c, p in ps.items() if p.wait()]
    finally:
        for p in ps.values():
            if p.poll() is None: p.terminate(); p.wait(60)
    rs = []
    for c in PARTS:
        try: rs.append(json.load(open(os.path.join(out, c, '%s-%s.json' % (a.tag, c)))))
        except (OSError, ValueError): bad.append(c)
    ids = {x['installer_id'] for x in rs}; ok, n = sum(x['pass'] for x in rs), max(1, sum(x['total'] for x in rs))
    if bad or len(ids) != 1 or None in ids: n = max(n, ok + 1)
    iid = ids.pop() if len(ids) == 1 else None
    json.dump({'tag': a.tag, 'installer_id': iid, 'pass': ok, 'total': n, 'seconds': int(time.time() - t0), 'checks': [x for y in rs for x in y['checks']]}, open(os.path.join(out, '%s.json' % a.tag), 'w'), indent=1)
    if ok == n:                                  # the result that ships with the project (cic car install reads it)
        p = os.path.join(HERE, 'tested.txt')
        if iid not in open(p).read(): open(p, 'a').write('%s %s %d\n' % (iid, time.strftime('%Y-%m-%d'), n))
        import stage
        print(stage.apppkg.pack_prebuilt())
    print('%s full: %d/%d in %d s' % (a.tag, ok, n, time.time() - t0)); return 0 if ok == n else 1

def main():
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('cmd', choices=['full', *PARTS]); ap.add_argument('--tag', default='R1'); ap.add_argument('--out', default='')
    a = ap.parse_args(); sys.exit(run_full(a) if a.cmd == 'full' else run_part(a))

if __name__ == '__main__':
    main()
