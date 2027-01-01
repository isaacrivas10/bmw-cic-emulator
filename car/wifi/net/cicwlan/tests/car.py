#!/usr/bin/env python3
"""car.py -- the first try of the Wi-Fi driver in the car, step by step (CLAUDE.md gate G4; the plan: car/wifi/net/CAR-TEST.md).

    python car/wifi/net/cicwlan/tests/car.py STEP --target car|emu:NAME

Steps, in this order: look, copy, load, radio, watch, speed, stop, clean.  Fixed commands only.  Each step says what it does, checks the CIC
before and after, and ends with GO or STOP; after a STOP nothing further is done.  Nothing here writes to flash, starts anything at boot or
ends a BMW program.  The same steps run on an emulated unit: that is the rehearsal."""
import argparse, os, re, secrets, string, subprocess, sys, tempfile, time
HERE = os.path.dirname(os.path.abspath(__file__)); CAR = os.path.normpath(os.path.join(HERE, '../../../..')); sys.path.insert(0, os.path.join(CAR, 'tools'))
ap = argparse.ArgumentParser(); ap.add_argument('step', choices=['look', 'copy', 'load', 'radio', 'watch', 'speed', 'stop', 'clean']); ap.add_argument('--target', required=True); ap.add_argument('--minutes', type=float, default=5)
a = ap.parse_args()
if a.target != 'car' and not a.target.startswith('emu'): sys.exit('--target car or emu:NAME')
os.environ['CIC_TARGET'] = a.target
import cictarget
T = cictarget.config(); IN_CAR = a.target == 'car'
if IN_CAR and T['CIC_HOST'] != '169.254.199.99': sys.exit('--target car leads somewhere else: stopped')
OUT = os.path.join(CAR, '..', 'var', 'cartest'); os.makedirs(OUT, exist_ok=True)
STATE = os.path.join(OUT, 'before-%s' % a.target.replace(':', '-'))
TOP = '/mnt/hbuser/wifi-test'; D = TOP + '/wifi'; LOG = '/dev/shmem/cicwlan.log'; BUILD = os.path.join(HERE, '..', 'build'); NET = os.path.join(HERE, '..', '..', 'build')
KEY = os.path.expanduser(T.get('CIC_SSH_KEY') or cictarget.paths.CAR_SSH_KEY); WHY = ['']
if not os.path.exists(KEY): sys.exit('no login key at %s: nothing was contacted (CIC_SSH_KEY names another place)' % KEY)
SSH = ['-i', KEY, '-o', 'IdentitiesOnly=yes', '-o', 'BatchMode=yes', '-o', 'ConnectTimeout=8', '-o', 'StrictHostKeyChecking=no', '-o', 'UserKnownHostsFile=/dev/null', '-o', 'LogLevel=ERROR']
WHO = '%s@%s' % (T.get('CIC_SSH_USER') or 'root', T['CIC_HOST'])
PRE = 'export LD_LIBRARY_PATH=/lib:/usr/lib:/proc/boot PATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/mnt/EFS_RO/bin:/mnt/EFS_RO/opt/bin; '

def cic(cmd, secs=25, show=True):
    """one command on the CIC -> its text; None = the CIC did not answer"""
    if show: print('   $ ' + cmd)
    try: r = subprocess.run(['ssh', '-n', '-p', T['CIC_SSH_PORT'], *SSH, WHO, PRE + cmd], capture_output=True, text=True, timeout=secs)
    except subprocess.TimeoutExpired: WHY[0] = 'no answer within %d s' % secs; return None
    if r.returncode == 255: WHY[0] = r.stderr.strip()[-160:]; return None
    return r.stdout + r.stderr
def put(files, to):
    print('   copy %s -> %s' % (', '.join(os.path.basename(f) for f in files), to))
    return subprocess.run(['scp', '-q', '-P', T['CIC_SSH_PORT'], *SSH, *files, '%s:%s/' % (WHO, to)]).returncode == 0
def stop(why):
    print('\nSTOP: %s\n      Leave it as it is.  When the CIC answers: python %s stop --target %s.  When it does not: switch the car off and wait for the CIC to\n      go off; the next start is without the Wi-Fi test (nothing of it starts by itself).' % (why, os.path.relpath(__file__), a.target)); sys.exit(1)
def pids(text, name): return re.findall(r'^\s*(\d+)\s+1\s+\S*%s\b' % re.escape(name), text or '', re.M)

def health(first=False):
    """is the CIC as it was?  The same BMW programs (a restarted one has another number), the cable answers (we are on it)"""
    t = cic('pidin -p io-net; pidin -p io-usb; pidin -p HmiMain; pidin info', show=False)
    if t is None: stop('the CIC does not answer on the cable (%s)' % WHY[0])
    now = {n: (pids(t, n) or ['-'])[0] for n in ('io-net', 'io-usb', 'HmiMain')}; now['boot'] = (re.search(r'BootTime:(.*?)(?:\s{2,}|$)', t, re.M) or [0, '-'])[1].strip()
    mem = re.search(r'FreeMem:(\S+)', t); line = ' '.join('%s=%s' % kv for kv in now.items() if kv[0] != 'boot') + ' free memory ' + (mem[1] if mem else '?')
    if '-' in (now['io-net'], now['HmiMain']): stop('a BMW program is missing: ' + line)
    if first: open(STATE, 'w').write(repr(now))
    elif os.path.exists(STATE):
        was = eval(open(STATE).read(), {'__builtins__': {}})
        diff = [k for k in now if now[k] != was.get(k)]
        if 'boot' in diff: stop('the CIC has restarted since the step look')
        if diff: stop('ended or started anew since the step look: %s (%s)' % (', '.join(diff), line))
    else: stop('run the step look first')
    return line
def driver(): return pids(cic('pidin -p cicwlan', show=False), 'cicwlan')
def go(next_): print('\nGO: ' + next_)

print('== %s on %s' % (a.step, 'THE CAR' if IN_CAR else a.target))
if a.step == 'look':
    print('   ' + health(first=True))
    t = cic('cat /dev/cicnet; ifconfig -a; pidin -p io-net mem') or ''
    mods = sorted(set(re.findall(r'\b((?:npm|nfm|devn|lsm)-[\w-]+\.so)', t))); print('   in io-net: ' + ', '.join(mods))
    if 'driver=' in t: stop('our module is loaded already: restart the CIC first')
    if '192.168.50.' in t: stop('the CIC uses 192.168.50.x itself')
    if 'lsm-ipfilter-v4.so' in mods or 'ipfilter' in t: print("   BMW's packet filter is loaded (our module next to it: tested in the emulator, 51 of 51)")
    ls = cic('ls /mnt/hbuser /mnt/hbuser/cicapps/apps') or ''; print('   apps: ' + ' '.join(ls.split(':')[-1].split()))
    go('copy')
elif a.step == 'copy':
    print('   ' + health())
    for f in (NET + '/devn-cicnet.so', NET + '/cnsock', BUILD + '/cicwlan', BUILD + '/rtw8821c_fw.bin'):
        if not os.path.exists(f): sys.exit('build first: sh car/apps/wifi/build.sh')
    conf = OUT + '/wifi.conf'
    if not os.path.exists(conf):
        with open(os.open(conf, os.O_WRONLY | os.O_CREAT, 0o600), 'w') as f: f.write('name=CIC-test-%s\npassword=%s\nchannel=36\n' % (secrets.token_hex(2), ''.join(secrets.choice('abcdefghjkmnpqrstuvwxyz23456789') for _ in range(16))))
    with open(os.open(OUT + '/seed', os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), 'wb') as f: f.write(secrets.token_bytes(32))
    cic('mkdir %s; mkdir %s; mkdir %s/speed; echo port=20080 > %s/speed/network.conf' % (TOP, D, TOP, TOP))
    if not put([NET + '/devn-cicnet.so', NET + '/cnsock', BUILD + '/cicwlan', BUILD + '/rtw8821c_fw.bin', conf, OUT + '/seed'], D): stop('the files did not arrive')
    print('   ' + (cic('chmod 755 %s/cicwlan %s/cnsock; ls -l %s' % (D, D, D)) or ''))
    print('   ' + health()); go('load')
elif a.step == 'load':
    print('   ' + health()); print("   our module goes into BMW's network process now (G4)")
    if cic('mount -T io-net %s/devn-cicnet.so' % D) is None: stop('the CIC does not answer after the module was loaded')
    t = cic('cat /dev/cicnet') or ''; print('   ' + t.strip()[:110])
    if 'driver=' not in t: stop('the module is not there')
    t = cic('ifconfig %s 192.168.50.1 netmask 255.255.255.0 up; ifconfig %s' % (t.split()[0], t.split()[0])) or ''
    if '192.168.50.1' not in t: stop('the interface has no address')
    for i in range(6): time.sleep(10); print('   %2d s  %s' % (10 * i + 10, health()))
    go('radio (the stick may be plugged in now)')
elif a.step == 'radio':
    print('   ' + health())
    if driver(): stop('the driver runs already')
    cic('(%s/cicwlan %s > %s 2>&1 &)' % (D, D, LOG)); t0 = time.time(); seen = 0
    while time.time() - t0 < (90 if IN_CAR else 200):
        time.sleep(3); L = (cic('cat ' + LOG, show=False) or '').splitlines()
        for l in L[seen:]: print('   ' + l)
        seen = len(L); health()
        if any('devices may join' in l for l in L): break
        if not driver(): stop('the driver has ended')
    else: stop('the radio is not on: is the stick in the port that the CIC uses?')
    print('   ' + health()); print('   the phone may join now: name and password are in %s' % os.path.normpath(OUT + '/wifi.conf')); go('watch')
elif a.step in ('watch', 'speed'):
    seen = len((cic('cat ' + LOG, show=False) or '').splitlines())
    if a.step == 'speed':
        cic('(%s/cnsock http 20080 > /dev/shmem/speed.log 2>&1 &)' % D)
        print('   on the phone:  curl -o /dev/null http://192.168.50.1:20080/     and     curl -T FILE http://192.168.50.1:20080/')
    t0 = time.time()
    while time.time() - t0 < a.minutes * 60:
        L = (cic('cat ' + LOG, show=False) or '').splitlines()
        for l in L[seen:]: print('   ' + l)
        seen = len(L); print('   %4d s  %s' % (time.time() - t0, health()), flush=True)
        if not driver(): stop('the driver has ended')
        time.sleep(10)
    if a.step == 'speed':
        for p in pids(cic('pidin -p cnsock', show=False), 'cnsock'): cic('kill ' + p)
        print(cic('cat /dev/shmem/speed.log') or '')
    go('watch, speed or stop')
elif a.step == 'stop':
    for p in driver(): cic('kill ' + p)
    time.sleep(3); print('   ' + (cic('cat ' + LOG, show=False) or '').strip()[-300:])
    if driver(): stop('the driver does not end')
    open(os.path.join(OUT, time.strftime('log-%m%d-%H%M%S.txt')), 'w').write(cic('cat ' + LOG, show=False) or '')
    off = 'ending: radio off' in (cic('cat ' + LOG, show=False) or '')
    print('   ' + health()); print(('   the radio is off.' if off else '   the driver had ended without switching the radio off: PULL THE STICK OUT.') + "  The module stays in BMW's network process until the CIC restarts; it does nothing now."); go('a restart of the CIC, then clean')
elif a.step == 'clean':
    t = cic('cat /dev/cicnet') or ''
    if 'driver=' in t: stop('the module is still loaded: restart the CIC first')
    print('   ' + (cic('rm -r %s; ls /mnt/hbuser' % TOP) or '')); go('nothing is left of the test')
