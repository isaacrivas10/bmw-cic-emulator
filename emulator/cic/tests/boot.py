"""The definitive boot tests: one cold boot from scratch per configuration.  Each checks the boot itself and saves the snapshot every other
test of that configuration starts from.  Checks: HMI launched, menu drawn, snapshot saved, health at HMI-ready (console + guest timer),
input-ready (rotate +1 moves exactly one row), HMI watchdog armed (a heartbeat answered after HMI-ready, no failure, no reset), HmiMain alive.
boot-apps also: the platform came up as on a car (the shim's boot hook fired once, the supervisor runs and declared every app), the
settings of aa, example and status are published before any Open and nothing was started, sshd answers on the unit's forwarded port."""
import re
import time

from ..screen import nonblack, sel_row
from .harness import Test

# name -> options of the `cic run` it boots
VARIANTS = {
    'boot': {},
    'boot-installer': {'env': {'CIC_BOOT_NETDELAY': '20'}},      # the configuration of the installer and guard tests (telnet up sooner)
    'boot-apps': {'enable_apps': True},
}


def run(t: Test) -> int:
    with t.emu(snapshot='refresh', **VARIANTS[t.name]) as e:
        c = e.ctl
        st = c.status()
        t.C('cold boot: HMI launched', st['boot']['launched'], 'boot to launch %s s' % st['boot']['boot_s'])
        text = c.console_since(0)                               # the menu alone proves nothing: the image has the HMI's ro data underneath
        lost = [m for m in ('equalizing', 'EFS_RO', 'HBpersistence', 'logistics') if 'UNIT-FLASH-MOUNTED /mnt/%s' % m not in text]
        t.C('the four flash file systems are mounted from the unit\'s flash, EFS_RO read-only', not lost and re.search(r'UNIT-FLASH-EFSRO-RO\s', text), 'missing: %s' % lost)
        p0 = e.shot('menu')
        r0 = sel_row(p0)
        t.C('HMI menu drawn', nonblack(p0) > 50000, 'row %s, %s s to HMI-ready' % (r0, round(st['boot']['ready_s'] or 0)))
        snap = st['snapshot']
        t.C('snapshot saved', snap['saved'], str(snap['saved']))
        h = snap['health']
        t.C('health at HMI-ready: console answers, guest timer runs (sleep 1)', h.get('console_and_timer') and 0.8 < h.get('sleep1_host_s', 0) < 60, str(h))
        c.rot(1)
        r1 = sel_row(e.settle('rot', p0))
        t.C('input-ready: rotate +1 moves exactly one row', r0 is not None and r1 == r0 + 1, 'row %s -> %s' % (r0, r1))
        mark = st['ready_mark']
        armed = 'Watchdog restart (or first start!)' in c.console_since(0)
        n0 = c.console_since(mark).count('Processed Heartbeat Response Message')
        if armed:
            end = time.time() + 75
            while time.time() < end and c.console_since(mark).count('Processed Heartbeat Response Message') <= n0:
                time.sleep(1)
        text = c.console_since(mark)
        hb = text.count('Processed Heartbeat Response Message')
        t.C('HMI watchdog armed: heartbeat answered after HMI-ready, no failure, no reset',
            armed and hb > 0 and 'Watchdog failure ' not in text and 'CIC-IOC-RESET' not in text, 'armed %s, heartbeats answered %d' % (armed, hb))
        if t.name == 'boot-apps':
            platform(t, c, e)
        t.C('HmiMain still alive', e.alive())
    return t.finish()


def platform(t: Test, c, e):
    """the shim's boot hook (posted when the framework started the plugin) -> launcher -> boot.sh -> cicsup, once; every app declared,
    settings published without starting anything; sshd"""
    import subprocess
    from ..features import apps as apps_feature
    aa, doom = not t.skip('aa', 'AA declared in its slot, its settings, its part of the settings counts'), not t.skip('doom', 'Doom declared, its part of the settings counts')
    others = [n for n in apps_feature.app_names() if n != 'status']
    for n in ['aa'] * aa + ['example', 'status']:                     # the supervisor's settings runs at its first scan (console lines)
        c.wait_line("app %s: settings '" % n, 180, 0)
    c.wait_line('apps: scan complete', 300, 0)                       # every app declared (one line after the first scan)
    probe = c.sh('/mnt/hbuser/cicapps/bin/cicprobe apps', 30)
    t.C('platform: boot hook fired once (boot=1), supervisor up' + ', aa declared in its slot with its title' * aa,
        'platform boot=1 ' in probe and re.search(r'sup=[1-9]', probe) and (not aa or 'name="aa" title="Android Auto"' in probe), ' | '.join(probe.split('\n')[:2]))
    t.C('every app of car/apps declared: %s' % ', '.join(apps_feature.app_names()), all('name="%s"' % n in probe for n in apps_feature.app_names()), ' '.join(apps_feature.app_names()))
    line = {n: next((l for l in probe.splitlines() if 'name="%s"' % n in l), '') for n in ('aa', 'example', 'doom', 'status')}
    rows = len(others) + 3                                            # status: every other app on/off, uninstall, confirm, kill switch
    t.C('settings before any Open: %sexample (1) and status (%d: %d apps, uninstall, confirm, kill switch) published by the supervisor, '
        'apps idle (state=0)' % ('aa (7), ' * aa, rows, len(others)),
        (not aa or (' state=0 ' in line['aa'] and 'settings=7 ' in line['aa'])) and ' state=0 ' in line['example'] and 'settings=1' in line['example']
        and ' state=0 ' in line['status'] and 'settings=%d' % rows in line['status'],
        ' | '.join(line[n][-60:] for n in ['aa'] * aa + ['example', 'status']))
    ps = c.sh('/usr/bin/pidin -p naad; /usr/bin/pidin -p example; /usr/bin/pidin -p doom; /usr/bin/pidin -p status', 60)
    t.C('nothing started by it: no naad, example, doom or status process', not re.search(r'\b(naad|example|doom|status)\b', re.sub(r'-p \w+', '', ps)), ps.strip()[-120:])
    logs = c.sh('/bin/cat /mnt/hbuser/cicapps/log/boot.log; echo ===; /bin/cat /mnt/hbuser/cicapps/log/cicsup.log; echo ===; /bin/cat /dev/shmem/cicapps-shim.log', 60)
    parts = (logs.replace('\r', '') + '\n===\n===').split('===')
    boot, sup, shim = parts[0], parts[1], parts[2]
    t.C('once per boot: one boot.sh run, one supervisor START, one shim launcher spawn',
        boot.count('boot.sh pid') == 1 and sup.count(' START pid') == 1 and shim.count('SHIM boot hook: launcher pid') == 1,
        'boot.sh %d, START %d, hook %d' % (boot.count('boot.sh pid'), sup.count(' START pid'), shim.count('SHIM boot hook: launcher pid')))
    cfg = c.status()
    port = cfg['ports']['ssh']
    up = c.wait_line('sshd: started', 400, 0)                     # the supervisor's line (console=/dev/ser1)
    up = up and c.wait_line('UNIT-NET-EN0-UP', 400, 0)             # en0 (the forwarded port's way in) is late, as on the car
    ok, out = False, ''
    # 'sshd: started' is logged at the spawn, before sshd has bound port 22; until then QEMU's port forward accepts the connection
    # and the guest resets it (kex_exchange_identification: Connection reset by peer, at once).  TCG under load: a first key
    # exchange can also time out.  Each retry waits for a quiet guest first.
    for i in range(5 if up else 0):
        if i:
            c.wait_quiet(3)
        r = subprocess.run(['ssh', '-p', str(port), '-i', apps_feature.CLIENT_KEY, '-o', 'IdentitiesOnly=yes', '-o', 'BatchMode=yes',
                            '-o', 'StrictHostKeyChecking=no', '-o', 'UserKnownHostsFile=/dev/null', '-o', 'ConnectTimeout=60', 'root@127.0.0.1',
                            '/bin/echo SSH_$((6*7))'], capture_output=True, text=True, timeout=180)
        out = (r.stdout + r.stderr).strip()
        ok = 'SSH_42' in r.stdout
        if ok:
            break
    t.C('sshd with the emulator key answers on the forwarded ssh port', ok, out[-120:])
    t.save('platform-boot.txt', probe + '\n----\n' + logs)
