"""Firmware import tests.
  usb              offline: the encoder reproduces the stick script the car ran, `cic usb prepare` / `zip` / `import`, the dump script's
                   read-only shape, the manifest against the derivation map, and an import whose inputs and image equal the reference profile's
  firmware-import  `cic car dump` of an emulated unit (--enable-apps), over ssh and over FTP: the guard, the device names of the emulator, the files;
                   then `cic firmware import DIR`, offline
  import-boot      a profile imported from a (stick-shaped) dump boots to HMI-ready, then restores from its snapshot
The stick dump is simulated from private/dumps (symlinks, read-only); the emulator has no fs0p2, so a dump pulled from it is checked file by file
against the unit's flash instead."""
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

import paths

from .. import firmware, usb
from ..screen import nonblack, sel_row
from .harness import Test

HIST = os.path.join(paths.CAR_USB, 'history')
D = paths.DUMPS


def fixture_stick(root: str, drop: str | None = None) -> str:
    """a stick directory shaped like a finished dump (CICDUMP/{flash,EFS_RO,hbuser,hbdata,hbdebug,_DONE.txt}) made of symlinks into private/dumps"""
    c = os.path.join(root, 'CICDUMP')
    os.makedirs(os.path.join(c, 'flash'))
    for n in firmware.Needs(paths.profile_dir(firmware.TEMPLATE)).flash:
        if n != drop:
            os.symlink(os.path.join(D, 'flash-20261215', n), os.path.join(c, 'flash', n))
    os.symlink(os.path.join(D, 'hdd-20261217', 'EFS_RO'), os.path.join(c, 'EFS_RO'))
    for d in ('hbuser', 'hbdata', 'hbdebug'):
        os.symlink(os.path.join(D, 'hdd-20261217', d), os.path.join(c, d))
    os.symlink(os.path.join(D, 'hdd-20261217', 'hbpersistence-hmi-rw', 'rw'), os.path.join(c, firmware.HMI_RW))
    with open(os.path.join(c, '_DONE.txt'), 'w') as f:
        f.write('CICDUMP complete\n')
    return root


EMU_DEVS = {n: d for n, d in firmware.FLASH_DEVICES['emu'].items()}


def emu_variant(plain: bytes, stick: str) -> bytes:
    """dump.sh for a run inside the emulator: the shipped script has fixed paths (/fs/usb0, /dev/fs0pN); the test variant swaps in a
    stick directory and the emulator's device names (absent partitions map to a path that does not exist)"""
    src = plain.decode()
    a, b = 'USB=/fs/usb0\n', '  dev="/dev/fs0p$n"\n'
    assert src.count(a) == 1 and src.count(b) == 1, 'dump.sh changed shape: update emu_variant'
    case = '  case $n in %s *) dev=/nonexistent/fs0p$n ;; esac\n' % ' '.join('%d) dev=%s ;;' % (n, d) for n, d in sorted(EMU_DEVS.items()))
    return src.replace(a, 'USB=%s\n' % stick).replace(b, case).encode()


def spec_files(profile: str) -> dict:
    """{image path: content hash} of the last stock image built for a profile, from its spec"""
    s = json.load(open(os.path.join(paths.SPECS, 'unit-%s.json' % profile)))
    src = lambda x: re.sub(r'\$\{(\w+)\}', lambda m: getattr(paths, m.group(1)), x)
    # (carfs paths follow the profile the image was built for, not the one this process runs with)
    own = lambda x: x.replace('${CARFS}', os.path.join(paths.profile_data(profile), 'carfs'))
    return {f['path']: sha(os.path.join(paths.ROOT, src(own(f['src'])))) for f in s['files'] if f.get('src')}


def sha(p: str) -> str:
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def tree_equal(a: str, b: str, rels: list[str]) -> list[str]:
    return [r for r in rels if not (os.path.isfile(os.path.join(a, r)) and os.path.isfile(os.path.join(b, r)) and
                                    open(os.path.join(a, r), 'rb').read() == open(os.path.join(b, r), 'rb').read())]


def cli(*args: str, env: dict | None = None) -> subprocess.CompletedProcess:
    return subprocess.run([sys.executable, '-m', 'cic', *args], capture_output=True, text=True, env=dict(os.environ, **(env or {})))


# ---------------------------------------------------------------- usb (offline)
def run_usb(t: Test) -> int:
    tmp = tempfile.mkdtemp(prefix='cic-usb-test-')
    name = 't-usb'
    try:
        # the encoder: the stick script the car ran on 2026-12-15 is rebuilt byte for byte from its readable source
        tmpl = open(os.path.join(HIST, 'aadump.tmpl.sh')).read().replace('@LABEL@', 'copie_scr').encode()
        as_run = open(os.path.join(HIST, 'copie_scr.as-run'), 'rb').read()
        t.C('encoder: history/aadump.tmpl.sh encodes to the copie_scr.sh the car ran (byte-identical)', usb.encoder.transform(tmpl) == as_run, '%d bytes' % len(as_run))
        t.C('encoder: encoding twice gives the source back', usb.encoder.transform(usb.encoder.transform(tmpl)) == tmpl)
        # prepare
        stick = os.path.join(tmp, 'stick'); os.makedirs(stick)
        r = cli('usb', 'prepare', stick, '--force-dir')
        t.C('prepare prints the fs0p5 warning and refuses without --accept-fs0p5-write, writing nothing',
            r.returncode != 0 and 'HBpersistence' in r.stdout and '--accept-fs0p5-write' in (r.stderr + r.stdout) and not os.listdir(stick))
        r = cli('usb', 'prepare', stick, '--accept-fs0p5-write')
        t.C('prepare refuses a directory on the system volume without --force-dir', r.returncode != 0 and 'force-dir' in (r.stderr + r.stdout) and not os.listdir(stick))
        r = cli('usb', 'prepare', stick, '--force-dir', '--accept-fs0p5-write')
        t.C('prepare --force-dir writes copie_scr.sh, README.txt, SHA256SUMS and says what to do in the car',
            r.returncode == 0 and sorted(os.listdir(stick)) == ['README.txt', 'SHA256SUMS', 'copie_scr.sh'] and 'CICDUMP complete' in r.stdout, r.stdout[:80])
        plain = open(os.path.join(paths.CAR_USB, 'dump.sh'), 'rb').read()
        enc = open(os.path.join(stick, 'copie_scr.sh'), 'rb').read()
        t.C('the stick\'s copie_scr.sh decodes to car/usb/dump.sh and differs from it (it is encoded)', usb.encoder.transform(enc) == plain and enc != plain)
        sums = dict(reversed(l.split('  ', 1)) for l in open(os.path.join(stick, 'SHA256SUMS')).read().splitlines())
        t.C('SHA256SUMS matches the files', all(sha(os.path.join(stick, n)) == h for n, h in sums.items()) and set(sums) == {'copie_scr.sh', 'README.txt'})
        os.makedirs(os.path.join(stick, 'CICDUMP'))
        r = cli('usb', 'prepare', stick, '--force-dir', '--accept-fs0p5-write')
        t.C('prepare refuses a stick that already holds CICDUMP (the car would skip the dump)', r.returncode != 0 and 'CICDUMP' in (r.stderr + r.stdout))
        # zip
        z1, z2 = os.path.join(tmp, 'a.zip'), os.path.join(tmp, 'b.zip')
        r = cli('usb', 'zip', z1)
        t.C('zip refuses without --accept-fs0p5-write', r.returncode != 0 and not os.path.exists(z1))
        cli('usb', 'zip', z1, '--accept-fs0p5-write'); cli('usb', 'zip', z2, '--accept-fs0p5-write')
        t.C('zip is deterministic', os.path.exists(z1) and sha(z1) == sha(z2), sha(z1)[:12])
        with zipfile.ZipFile(z1) as z:
            same = all(z.read(n) == open(os.path.join(stick, n), 'rb').read() for n in z.namelist())
            t.C('zip holds exactly the files prepare writes, same bytes', same and sorted(z.namelist()) == ['README.txt', 'SHA256SUMS', 'copie_scr.sh'])
        # the dump script is read-only toward the car
        src = '\n'.join(l.split('#', 1)[0] for l in plain.decode().splitlines())
        src_nodd = src.replace('dd if="$dev" of="$out" bs=65536', 'READONLY_DD')     # the one dd: device -> file on the stick
        bad = [p for p in (r'>\s*"?/dev/(?!null)', r'of=', r'\bdd\b', r'\bmount\s+-', r'\bslay\b', r'\bkill\b', r'\brm\b', r'flashit', r'flashctl', r'/mnt/HBpersistence', r'/mnt/equalizing',
                           r'\bshutdown\b', r'\breboot\b', r'\bmv\b', r'chmod') if re.search(p, src_nodd.replace('/dev/fs0p', 'DEV'))]
        redirs = [x for x in re.findall(r'>>?\s*(\S+)', src.replace('->', ' ')) if not x.startswith(('"$D', '"$USB', '"$LOG', '&', '/dev/null'))]
        bad += redirs
        cps = re.findall(r'^\s*cp(?: -R)? (\S+)(?: (\S+))?', src, re.M)
        t.C('dump.sh: no write to a device, no mount/rm/mv/kill/dd, no boot persistence, no HBpersistence/equalizing path', not bad, str(bad))
        t.C('dump.sh: every cp/dd reads a device or a /mnt directory and writes below $D (the stick)',
            all(a.startswith(('"$dev"', '/mnt/', '"$e"', '/usr/Hmi/data/rw/')) and (not b or b.startswith(('"$D', '"$out"'))) for a, b in cps)
            and re.search(r'^\s*out="\$D/flash/', src, re.M) and src.count(' dd ') == 1, '%d cp lines' % len(cps))
        t.C('dump.sh: the first thing done after the lock is the flash images (the part the emulator cannot do without)',
            src.index('cp "$dev"') < src.index('cp -R /mnt/EFS_RO') < src.index('grab /mnt/$d'))
        t.C('dump.sh: round-2b safeguards: stick write test before anything, a flash image reported only when non-empty (with its size), '
            'a read-only dd retry when cp gives no data',
            src.index('_WRITETEST') < src.index('mkdir "$D"') and 'test -s "$out"' in src and 'OK  $info' in src and 'READONLY_DD' in src_nodd)
        t.C('dump.sh: fixed locations only, nothing from the environment (USB=/fs/usb0, /dev/fs0pN; no eval, no ${VAR:-default})',
            'USB=/fs/usb0' in src and 'dev="/dev/fs0p$n"' in src and 'eval' not in src and ':-' not in src)
        skips = re.search(r'^SKIP="([^"]*)"', src, re.M | re.S).group(1).split()
        t.C('dump.sh: its skip list equals the profile\'s (needs.txt), which leaves out cicapps*, sshd and the personal-data directories',
            sorted(skips) == sorted(firmware.Needs(paths.profile_dir(firmware.TEMPLATE)).skip)
            and all(x in skips for x in ('hbuser/cicapps', 'hbuser/cicapps-stage', 'hbuser/cicapps-backup', 'hbuser/openssh', 'hbuser/SQL', 'hbuser/navigation')),
            '%d paths' % len(skips))
        # the manifest and the derivation map agree
        tdir = paths.profile_dir(firmware.TEMPLATE)
        needs, rows = firmware.Needs(tdir), firmware.read_map(tdir)
        efs = {p for _, k, p, _ in rows if k == 'efs'}
        t.C('needs.txt lists exactly the EFS_RO files carfs.map reads (%d)' % len(efs), efs == set(needs.efs), str(sorted(efs ^ set(needs.efs))[:3]))
        t.C('needs.txt lists the hbdata file carfs.map reads and fs0p2.img (boot/img sources)',
            {p for _, k, p, _ in rows if k == 'hbdata'} == set(needs.hbdata) and 'fs0p2.img' in needs.flash and any(k in ('boot', 'img') for _, k, _, _ in rows))
        t.C('needs: %d MB (flash %d MB, EFS_RO files %d MB, seed %d MB)' % (needs.total_bytes() >> 20, sum(needs.flash.values()) >> 20, sum(needs.efs.values()) >> 20, sum(needs.seed.values()) >> 20), True)
        # import: an incomplete stick is refused and leaves nothing behind
        shutil.rmtree(os.path.join(paths.LOCAL, name), ignore_errors=True)
        short = fixture_stick(os.path.join(tmp, 'short'), drop='fs0p2.img')
        r = cli('usb', 'import', short, '--name', name)
        t.C('import of a stick without fs0p2.img is refused, naming it, creating nothing',
            r.returncode != 0 and 'fs0p2.img' in (r.stderr + r.stdout) and not os.path.exists(os.path.join(paths.LOCAL, name)) and not os.path.exists(os.path.join(paths.LOCAL, name + '.importing')))
        full = fixture_stick(os.path.join(tmp, 'full'))
        r = cli('usb', 'import', full, '--name', name)
        t.save('import.log', r.stdout + r.stderr)
        local = os.path.join(paths.LOCAL, name)
        ref = paths.profile_data(firmware.TEMPLATE)
        t.C('import of a complete stick makes firmware/local/%s' % name, r.returncode == 0 and os.path.isfile(os.path.join(local, 'profile.json')), r.stdout.strip().splitlines()[-1][:90] if r.stdout else r.stderr[-200:])
        outs = [o for o, k, *_ in firmware.read_map(tdir) if o.split('/')[0] in ('carfs', 'installer-carfs', 'aa-carfs') or o == 'HmiMain.elf']
        diff = tree_equal(local, ref, outs)
        t.C('every derived input (%d files of carfs, installer-carfs, aa-carfs, HmiMain.elf) is byte-identical to the reference profile\'s' % len(outs), not diff, str(diff[:3]))
        hd = os.path.join(D, 'hdd-20261217')
        miss = []
        for top, base in (('root', 'root'), ('usr', 'usr'), ('EFS_RO', 'EFS_RO')):
            miss += [os.path.join(top, r_) for r_ in tree_equal(os.path.join(local, top), os.path.join(hd, base), [os.path.relpath(os.path.join(dp, f), os.path.join(local, top)) for dp, _, fs in os.walk(os.path.join(local, top)) for f in fs])]
        t.C('the root, usr and EFS_RO trees equal the same files of the reference dump', not miss, str(miss[:3]))
        prof = json.load(open(os.path.join(local, 'profile.json')))
        flash_same = all(sha(os.path.join(local, 'flash', n)) == sha(os.path.join(D, 'flash-20261215', n)) for n in firmware.Needs(tdir).flash)
        t.C('flash images copied byte for byte; profile.json points at the profile\'s own files (nothing under private/)',
            flash_same and not re.search(r'"private/', json.dumps(prof)) and prof['image'] == name + '.ifs' and prof.get('hmi_rw') == 'firmware/local/%s/hmi-rw' % name)
        seed_ref = sorted(os.path.relpath(os.path.join(dp, f), os.path.join(local, 'seed')) for dp, _, fs in os.walk(os.path.join(local, 'seed')) for f in fs)
        t.C('seed directories hold %d files and none of the profile\'s skip entries' % len(seed_ref),
            seed_ref and not [x for x in seed_ref if any(x == s or x.startswith(s + '/') for s in needs.skip)])
        t.C('cic firmware list shows it ready', re.search(r'%s\s+imported\s+ready' % name, cli('firmware', 'list').stdout) is not None)
        r = cli('image', 'build', '--profile', name)
        img, ref_img = paths.image(name + '.ifs'), paths.image(prof['image'].replace(name, 'cic'))
        # the default profile ships example data: its HMI rw store (hmi-rw) has made-up values where the dump has the owner's; every other
        # file of the two images must be the same
        a, b = spec_files(name), spec_files(firmware.TEMPLATE)
        other = sorted(k for k in set(a) | set(b) if a.get(k) != b.get(k))
        rw = [k for k in other if k.startswith('etc/hmirw/')]
        t.C('the unit image built from the imported profile holds the same %d files as the reference profile\'s (%s), but for the HMI rw store\'s example values' % (len(b), os.path.basename(ref_img)),
            r.returncode == 0 and os.path.exists(img) and os.path.exists(ref_img) and len(b) > 100 and other == rw, '%d differ, in the rw store: %d; others: %s' % (len(other), len(rw), [k for k in other if k not in rw][:3]))
        sp = os.path.join(paths.SPECS, 'unit-%s.json' % name)
        srcs = [f.get('src', '') for f in json.load(open(sp))['files']] if os.path.exists(sp) else ['?']
        priv = [x for x in srcs if paths.PRIVATE in os.path.abspath(os.path.join(paths.ROOT, x)) or 'private/' in x]
        t.C('the image of the imported profile reads no file under private/ (every car file from firmware/local/%s)' % name, srcs != ['?'] and not priv, str(priv[:2]))
        r = cli('usb', 'import', full, '--name', name)
        t.C('import into an existing name is refused without --force', r.returncode != 0 and '--force' in (r.stderr + r.stdout))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
        if not t.keep:
            shutil.rmtree(os.path.join(paths.LOCAL, name), ignore_errors=True)
            for p in (paths.image(name + '.ifs'),):
                if os.path.exists(p):
                    os.remove(p)
    return t.finish()


# ---------------------------------------------------------------- cic car dump, then the offline import (emulator)
def run_ssh(t: Test) -> int:
    """dump an emulated unit through connect.py's guard: read-only, with the emulator's device names; make a profile from the dump"""
    tmp = tempfile.mkdtemp(prefix='cic-fwimp-')
    try:
        with t.emu(enable_apps=True) as e:
            unit = e.name
            e.ctl.wait_line('sshd: started', 400, 0)                      # the supervisor's line
            dump = os.path.join(tmp, 'dump')
            r = cli('car', 'dump', dump, '--target', 'emu:' + unit)
            t.save('pull.log', r.stdout + r.stderr)
            t.C('cic car dump over ssh: the only thing missing is fs0p2 (the emulator boots its own image)',
                r.returncode == 1 and 'over ssh' in r.stdout and re.findall(r'missing (\S+)', r.stdout) == ['flash/fs0p2.img'] and r.stdout.count('has no partition') == 1, (r.stdout + r.stderr).strip()[-200:])
            import glob
            udir = sorted(glob.glob(os.path.join(paths.EPHEMERAL, glob.escape(unit) + '-*-*')), key=os.path.getmtime)[-1]
            nv = {w: os.path.join(udir, 'nv-%s.bin' % w) for w in ('efs', 'sys')}
            # the emulated flash: window 'efs' = fs0p3, window 'sys' = fs0p1 + fs0p5 + fs0p6 back to back (profile.json)
            prof = units_profile()
            ok, detail = True, []
            for w, wd in prof['flash']['windows'].items():
                off = 0
                for img, _ in wd['parts']:
                    p = os.path.join(dump, 'flash', img)
                    n = os.path.getsize(os.path.join(paths.ROOT, prof['flash']['dir'], img))
                    with open(nv[w], 'rb') as f:
                        f.seek(off)
                        want = f.read(n)
                    got = open(p, 'rb').read() if os.path.exists(p) else b''
                    same = got == want
                    ok &= same
                    detail.append('%s %s' % (img, 'same' if same else 'DIFFERENT (%d of %d bytes)' % (sum(a == b for a, b in zip(got, want)), n)))
                    off += n
            t.C('pulled fs0p1, 3, 5, 6 equal the unit\'s flash (cat /dev/fsAp0..2, /dev/fs9p0)', ok, '; '.join(detail))
            needs = firmware.Needs(paths.profile_dir(firmware.TEMPLATE))
            bad = tree_equal(os.path.join(dump, 'EFS_RO'), os.path.join(D, 'hdd-20261217', 'EFS_RO'), sorted(needs.efs))
            t.C('EFS_RO: the %d needed files equal the reference dump' % len(needs.efs), not bad, str(bad[:3]))
            seeds = {}
            for d in needs.seed:
                got = sorted(os.listdir(os.path.join(dump, d))) if os.path.isdir(os.path.join(dump, d)) else []
                skip = {s.split('/', 1)[1] for s in needs.skip if s.startswith(d + '/')}
                seeds[d] = (got, [n for n in os.listdir(os.path.join(D, 'hdd-20261217', d)) if n not in skip])
            t.C('seed directories pulled with the skip entries left out',
                all(g and not (set(g) & {s.split('/', 1)[1] for s in needs.skip if s.startswith(d + '/')}) for d, (g, _) in seeds.items()),
                ', '.join('%s %d entries' % (d, len(g)) for d, (g, _) in seeds.items()))
            vf = 'hmi/res/ResDB.vehicle-argb8888-f13'
            t.C('a seeded HDD file (hbdata/%s) came back byte-identical' % vf,
                os.path.isfile(os.path.join(dump, 'hbdata', vf)) and sha(os.path.join(dump, 'hbdata', vf)) == sha(os.path.join(D, 'hdd-20261217', 'hbdata', vf)))
            # the guard stays on: a write toward the flash is refused with nothing sent
            sys.path.insert(0, paths.CAR_TOOLS)
            c = firmware.connect_module('emu:' + unit)
            t.C('the guard refuses writes toward the flash devices of both naming schemes, and allows the read',
                not c.guard('cp /mnt/hbuser/x /dev/fs0p3')[0] and not c.guard('cat /dev/zero > /dev/fs9p0')[0] and not c.guard('echo x > /dev/fsAp1')[0] and c.guard('cat /dev/fs9p0')[0])
            # the stick script itself, run in the unit (setup writes are on the EMULATED unit's HDD only, not through the guarded import):
            # a variant made here: a directory instead of the stick, the emulator's device names (the shipped script has fixed paths)
            key, user = c.ssh_key_path(None), c.ssh_user()

            def ssh(line, data=None):
                p = subprocess.run(c.ssh_argv(user, c.HOST, c.PORT_SSH, key, line), input=data, capture_output=True, timeout=1800)
                return p.returncode, p.stdout

            S = '/mnt/hbuser/tmp/stick'
            ssh('/bin/mkdir /mnt/hbuser/tmp; /bin/mkdir %s; /bin/cat > /mnt/hbuser/tmp/dump.sh' % S, emu_variant(open(os.path.join(paths.CAR_USB, 'dump.sh'), 'rb').read(), S))
            rc, out = ssh('/bin/ksh /mnt/hbuser/tmp/dump.sh; /bin/echo rc=$?')
            rc2, done = ssh('/bin/cat %s/CICDUMP/_DONE.txt' % S)
            lines = done.decode().split()
            t.C('dump.sh runs in the unit (ksh): flash images reported OK with their size, EFS_RO and the seed directories done, "CICDUMP complete"',
                b'rc=0' in out and lines[-2:] == ['CICDUMP', 'complete'] and 'EFS_RO' in lines and 'hbuser' in lines
                and all(re.search(r'flash fs0p%d\.img OK .* %d ' % (n, os.path.getsize(os.path.join(dump, 'flash', 'fs0p%d.img' % n))), done.decode())
                        for n in EMU_DEVS if os.path.exists(os.path.join(dump, 'flash', 'fs0p%d.img' % n))) and 'FAILED' not in done.decode(),
                ' '.join(lines)[:100])
            same = []
            for n in (1, 3, 5, 6):
                rc3, img = ssh('/bin/cat %s/CICDUMP/flash/fs0p%d.img' % (S, n))
                same.append(os.path.exists(os.path.join(dump, 'flash', 'fs0p%d.img' % n)) and img == open(os.path.join(dump, 'flash', 'fs0p%d.img' % n), 'rb').read())
            t.C('the flash images dump.sh wrote on the stick directory equal the ones the ssh import pulled (fs0p1, 3, 5, 6)', all(same), str(same))
            rc4, ls = ssh('/bin/ls %s/CICDUMP/flash %s/CICDUMP/EFS_RO/Hmi/data/ro' % (S, S))
            t.C('dump.sh wrote no file the guard classes as flash or persistence: only below the stick directory (a listing of the stick)', b'fs0p3.img' in ls and b'ResDB.bitmap' in ls)
            # without a key the unit accepts: FTP, which has no flash partition; the files are the same as over ssh
            fdump = os.path.join(tmp, 'fdump')
            r = cli('car', 'dump', fdump, '--target', 'emu:' + unit, env={'CIC_SSH_KEY': os.path.join(tmp, 'no-key')})
            t.save('dump-ftp.log', r.stdout + r.stderr)
            bad = tree_equal(fdump, dump, ['EFS_RO/' + p for p in sorted(needs.efs)] + ['hbdata/' + vf])
            t.C('cic car dump over FTP: everything but the five flash images, which it names; the files equal the ssh dump\'s', r.returncode == 1 and 'over FTP' in r.stdout
                and set(re.findall(r'missing (\S+)', r.stdout)) == {'flash/' + n for n in needs.flash} and not bad, str(bad[:3]) + (r.stdout + r.stderr).strip()[-160:])
        # ---- offline from here ----
        local = os.path.join(paths.LOCAL, 't-ssh')
        shutil.rmtree(local, ignore_errors=True)
        r = cli('firmware', 'import', dump, '--name', 't-ssh')
        t.C('cic firmware import of the emulator\'s dump is refused (fs0p2 missing), leaving no profile', r.returncode != 0 and 'fs0p2.img' in (r.stdout + r.stderr) and not os.path.exists(local))
        os.symlink(os.path.join(D, 'flash-20261215', 'fs0p2.img'), os.path.join(dump, 'flash', 'fs0p2.img'))
        r = cli('firmware', 'import', dump, '--name', 't-ssh')
        t.C('with the reference fs0p2 added, the same dump makes a ready profile', r.returncode == 0 and not firmware.local_missing('t-ssh'), (r.stdout + r.stderr).strip()[-160:])
        if not t.keep:
            shutil.rmtree(local, ignore_errors=True)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    return t.finish()


def units_profile() -> dict:
    from .. import unit as units
    return units.profile(firmware.TEMPLATE)


# ---------------------------------------------------------------- an imported profile boots
def run_boot(t: Test) -> int:
    name = 't-boot'
    tmp = tempfile.mkdtemp(prefix='cic-impboot-')
    try:
        def same(f):                                              # an import of another day, before what is taken from a dump changed, is made again
            a, b = os.path.join(paths.LOCAL, name, f), os.path.join(paths.PROFILES, firmware.TEMPLATE, f)
            return os.path.isfile(a) and open(a).read() == open(b).read()
        if firmware.local_missing(name) or not os.path.isfile(paths.image(name + '.ifs')) or not all(map(same, ('carfs.map', 'needs.txt', 'coding.args'))):
            r = cli('usb', 'import', fixture_stick(os.path.join(tmp, 'stick')), '--name', name, '--force')
            t.C('imported a stick-shaped dump as profile %s' % name, r.returncode == 0, (r.stdout + r.stderr).strip().splitlines()[-1][:100])
            r = cli('image', 'build', '--profile', name)
            t.C('unit image built from the imported profile', r.returncode == 0, (r.stdout + r.stderr).strip().splitlines()[-1][:100])
        t.C('cic firmware list: %s is ready' % name, re.search(r'%s\s+imported\s+ready' % name, cli('firmware', 'list').stdout) is not None)
        with t.emu('cold', profile=name, snapshot='refresh') as e:
            st = e.ctl.status()
            p = e.shot('menu')
            t.C('cold boot of the imported profile: HMI launched and menu drawn', st['boot']['launched'] and nonblack(p) > 50000,
                '%s s to HMI-ready, row %s' % (round(st['boot']['ready_s'] or 0), sel_row(p)))
            factory = 'factory' in (st['snapshot'].get('why') or '')       # a profile's first boot formats the HDD and saves no snapshot
            t.C('first boot of a profile: factory boot (HDD formatted) or, when its factory image exists, a snapshot is saved', factory or st['snapshot']['saved'], str(st['snapshot'].get('why')))
            e.ctl.rot(1)
            r1 = sel_row(e.settle('rot', p))
            t.C('input-ready: rotate +1 moves one row', sel_row(p) is not None and r1 == sel_row(p) + 1)
            t.C('HmiMain alive', e.alive())
        with t.emu('cold2', profile=name, snapshot='refresh') as e:
            st = e.ctl.status()
            t.C('boot from the profile\'s factory image saves the snapshot', st['snapshot']['saved'] and st['boot']['launched'], '%s s to HMI-ready' % round(st['boot']['ready_s'] or 0))
        with t.emu('restore', profile=name, snapshot='auto') as e:
            st = e.ctl.status()
            log = open(e.log_path, errors='replace').read()
            t.C('second boot restores from the snapshot', '[snapshot] restore' in log, '%s s to HMI-ready' % round(st['boot']['ready_s'] or 0))
            p = e.shot('menu2')
            t.C('menu drawn after the restore', nonblack(p) > 50000)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    return t.finish()
