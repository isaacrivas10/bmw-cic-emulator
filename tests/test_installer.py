"""The installer without a unit: an app's package and its VERSION file, which installed app counts as another version, and app.sh itself (car/platform/app.sh
with the Mac's tools and a stand-in for cicprobe): python3 -m unittest tests.test_installer"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path[:0] = [os.path.join(ROOT, 'emulator'), os.path.join(ROOT, 'car', 'platform')]
import apppkg  # noqa: E402
from cic import car  # noqa: E402

PROBE = r'''#!/bin/sh
case "$1" in
size) [ -f "$2" ] && stat -f %z "$2" || echo -1;;
apps) echo "platform boot=1 launcher=1 sup=1 sup_beat=1"
      i=0; for d in @B@/apps/*; do [ -f $d/app.conf ] || continue
      s=0; [ -f $d/RUNS ] && [ ! -e $d/DISABLE ] && s=1
      echo "slot $i name=\"${d##*/}\" title=\"x\" state=$s pid=0"; i=$((i + 1)); done;;
esac
'''
MAC = {'/usr/bin/rm': '/bin/rm', '/bin/sync': '/usr/bin/true', '/mnt/EFS_RO/bin/': '/bin/', '/mnt/EFS_RO/opt/bin/chmod': '/bin/chmod', '/mnt/EFS_RO/opt/bin/': '/usr/bin/'}


class Package(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.d)
        a = os.path.join(self.d, 'x')
        os.mkdir(a)
        for n, t in (('app.conf', 'title=X\nkeep=x.conf\nkeep=../no\n'), ('prog', 'abc'), ('x.conf', 'default'), ('hu.key', 'secret'),
                     ('files.txt', ''.join('%s 644 %s %s %s\n' % ((n,) * 4) for n in ('app.conf', 'prog', 'x.conf', 'hu.key')))):
            with open(os.path.join(a, n), 'w') as f:
                f.write(t)
        p = mock.patch.object(apppkg.paths, 'CAR_APPS', self.d)
        p.start()
        self.addCleanup(p.stop)

    def test_version_file(self):
        dest, mode, text = apppkg.package('x', 'car')[-1]
        self.assertEqual((dest, mode), ('VERSION', 0o644))
        v = apppkg.read_version(text)
        self.assertEqual(sorted(v), ['app.conf', 'hu.key', 'prog'])                # not the settings file: it is the user's
        self.assertEqual(v['prog'], (3, 'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad'))
        self.assertEqual(v['hu.key'], (6, '-'))                                    # no checksum of a key anywhere
        self.assertIn(b'keep 7 - x.conf\n', text)
        self.assertEqual(text, apppkg.package('x', 'car')[-1][2])

    def test_version_is_never_shipped_by_files_txt(self):
        with open(os.path.join(self.d, 'x', 'files.txt'), 'a') as f:
            f.write('VERSION 644 prog prog prog\n')
        with self.assertRaises(SystemExit):
            apppkg.files('x', 'car')

    def test_what_counts_as_another_version(self):
        ours = {'app.conf': (5, 'a'), 'prog': (3, 'b')}
        size = {'app.conf': 5, 'prog': 3, 'x.conf': 99, 'BOOT': 0}
        self.assertEqual(car.differing(ours, dict(ours), size), [])
        self.assertEqual(car.differing(ours, {**ours, 'prog': (3, 'c')}, size), ['prog'])
        self.assertEqual(car.differing(ours, {**ours, 'old': (1, 'c')}, size), ['old'])       # no longer shipped
        self.assertEqual(car.differing(ours, dict(ours), {'app.conf': 5}), ['prog'])          # lost on the unit
        self.assertEqual(car.differing(ours, dict(ours), {**size, 'prog': 2}), ['prog'])
        self.assertEqual(len(car.differing(ours, None, size)), 1)                              # from before there were VERSION files

    def test_every_entry_point_is_shipped(self):
        with mock.patch.object(apppkg.paths, 'CAR_APPS', os.path.join(ROOT, 'car', 'apps')):
            for n in apppkg.all_apps():
                with open(os.path.join(ROOT, 'car', 'apps', n, 'files.txt')) as f:
                    self.assertEqual('install.sh' in [l.split()[0] for l in f if l.split()], os.path.isfile(os.path.join(ROOT, 'car', 'apps', n, 'install.sh')), n)


@unittest.skipUnless(sys.platform == 'darwin' and os.path.exists('/bin/ksh'), 'needs the Mac\'s ksh')
class AppSh(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.d)
        self.b = os.path.join(self.d, 'cicapps')
        for d in ('apps', 'bin', 'log'):
            os.makedirs(os.path.join(self.b, d))
        self.put(os.path.join(self.b, 'bin'), cicprobe=PROBE.replace('@B@', self.b))
        os.chmod(os.path.join(self.b, 'bin', 'cicprobe'), 0o755)
        with open(os.path.join(ROOT, 'car', 'platform', 'app.sh')) as f:
            t = f.read()
        for a, b in {**MAC, 'B=/mnt/hbuser/cicapps;': 'B=%s;' % self.b, 'LIMIT=300': 'LIMIT=2'}.items():
            self.assertIn(a, t)
            t = t.replace(a, b)
        self.put(os.path.join(self.b, 'bin'), **{'app.sh': t})
        self.src = os.path.join(self.d, 'up', 'x')
        self.app = os.path.join(self.b, 'apps', 'x')

    def put(self, d, **files):
        os.makedirs(d, exist_ok=True)
        for n, t in files.items():
            with open(os.path.join(d, n), 'w') as f:
                f.write(t)

    def upload(self, prog, entry=None):
        shutil.rmtree(self.src, ignore_errors=True)
        self.put(self.src, prog=prog, **{'app.conf': 'title=X\nkeep=x.conf\nkeep=x.csv\n', 'x.conf': 'default'})
        if entry is not None:
            self.put(self.src, **{'install.sh': entry})

    def run_(self, *a):
        r = subprocess.run(['/bin/ksh', os.path.join(self.b, 'bin', 'app.sh'), *a], capture_output=True, text=True, timeout=60)
        return r.returncode, r.stdout + r.stderr

    def tree(self):
        out = {}
        for r, _, fs in os.walk(self.app):
            for n in fs:
                with open(os.path.join(r, n)) as f:
                    out[os.path.relpath(os.path.join(r, n), self.app)] = f.read()
        return out

    def installed(self):
        """an installed app with settings, that runs and starts at boot"""
        self.upload('one', 'echo made > data; echo hello')
        rc, o = self.run_('install', 'x', self.src)
        self.assertEqual(rc, 0, o)
        self.assertIn('   hello', o)
        self.put(self.app, RUNS='', BOOT='', **{'x.conf': 'mine', 'x.csv': '1,2'})
        return self.tree()

    def clean(self):
        self.assertFalse(os.path.exists(os.path.join(self.b, 'swap')))

    def test_new_and_update(self):
        was = self.installed()
        self.assertEqual((was['data'], was['prog']), ('made\n', 'one'))
        self.upload('two')
        rc, o = self.run_('install', 'x', self.src)
        self.assertEqual(rc, 0, o)
        self.assertEqual(self.tree(), {'app.conf': was['app.conf'], 'prog': 'two', 'x.conf': 'mine', 'x.csv': '1,2', 'BOOT': ''})
        self.clean()

    def test_off_stays_off(self):
        self.installed()
        self.put(self.app, DISABLE='')
        self.upload('two')
        self.assertEqual(self.run_('install', 'x', self.src)[0], 0)
        self.assertEqual({'BOOT', 'DISABLE'} & set(self.tree()), {'BOOT', 'DISABLE'})

    def test_a_failed_entry_point_changes_nothing(self):
        was = self.installed()
        for entry, words in (('echo no; exit 3', 'failed (3)'), ('sleep 30 | cat; echo late', 'no end after 2 s'), ('touch BOOT', 'only the user'), ('echo >> app.conf', 'changed app.conf')):
            with self.subTest(entry=entry):
                self.upload('two', entry)
                rc, o = self.run_('install', 'x', self.src)
                self.assertEqual(rc, 1, o)
                self.assertIn(words, o)
                self.assertNotIn('kill switch', o)                  # it was not even stopped
                self.assertEqual(self.tree(), was)
                self.clean()

    def test_a_failed_new_app_leaves_nothing(self):
        self.upload('one', 'exit 1')
        rc, o = self.run_('install', 'x', self.src)
        self.assertEqual((rc, os.path.exists(self.app)), (1, False), o)
        self.clean()

    def test_an_incomplete_upload_is_refused(self):
        self.upload('one')
        self.put(self.src, VERSION='# x\nfile 4 - prog\nkeep 7 - x.conf\n')
        rc, o = self.run_('install', 'x', self.src)
        self.assertEqual((rc, os.path.exists(self.app)), (1, False), o)
        self.assertIn('not complete: prog', o)
        self.put(self.src, VERSION='# x\nfile 3 - prog\nkeep 7 - x.conf\n')
        self.assertEqual(self.run_('install', 'x', self.src)[0], 0)

    def test_the_app_does_not_stop(self):
        was = self.installed()
        p = os.path.join(self.b, 'bin', 'cicprobe')
        with open(p) as f:
            t = f.read()
        self.put(os.path.dirname(p), cicprobe=t.replace(' && [ ! -e $d/DISABLE ]', ''))
        with open(os.path.join(self.b, 'bin', 'app.sh')) as f:
            self.put(os.path.join(self.b, 'bin'), **{'app.sh': f.read().replace('-lt 15 ]', '-lt 1 ]')})
        self.upload('two')
        rc, o = self.run_('install', 'x', self.src)
        self.assertEqual(rc, 1, o)
        self.assertEqual(self.tree(), was)                          # On again: the kill switch was ours
        self.clean()

    def test_broken_off_anywhere(self):
        """power lost: the state of the disk at each step, then what boot.sh runs"""
        was = self.installed()
        swap = os.path.join(self.b, 'swap')
        for off in (False, True):                                    # the user's own Off survives
            old = {**was, **({'DISABLE': ''} if off else {})}
            for at in ('stopping', 'between the renames', 'before the old one is gone'):
                with self.subTest(at=at, off=off):
                    shutil.rmtree(swap, ignore_errors=True)
                    shutil.rmtree(self.app, ignore_errors=True)
                    self.put(self.app, **old, **({} if off else {'DISABLE': ''}))
                    self.put(os.path.join(swap, 'x.new'), prog='two')
                    if not off:
                        self.put(swap, **{'x.stop': ''})
                    want = old
                    if at != 'stopping':
                        os.rename(self.app, os.path.join(swap, 'x.old'))
                    if at == 'before the old one is gone':
                        os.rename(os.path.join(swap, 'x.new'), self.app)
                        want = {'prog': 'two'}
                    rc, o = self.run_('recover')
                    self.assertEqual((rc, self.tree()), (0, want), o)
        self.upload('three')                                         # what is left over goes with the next install
        self.assertEqual(self.run_('install', 'x', self.src)[0], 0)
        self.assertEqual(self.tree()['prog'], 'three')
        self.clean()

    def test_dry_run_and_uninstall(self):
        was = self.installed()
        self.upload('two', 'exit 0')
        rc, o = self.run_('install', 'x', self.src, '--dry-run')
        self.assertEqual((rc, self.tree()), (0, was), o)
        self.assertTrue(all(re.match(r'DRY-RUN|==', l) for l in o.splitlines()), o)
        rc, o = self.run_('uninstall', 'x')
        self.assertEqual((rc, os.path.exists(self.app)), (0, False), o)


if __name__ == '__main__':
    unittest.main()
