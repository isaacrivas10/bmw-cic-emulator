"""`cic run --enable-apps`: the app platform as the installer leaves it on a car, every app of car/apps, and sshd.

The image (cic-apps.ifs = the unit image + the platform shim underneath the unit's EFS_RO flash) brings the shim.  Everything that
lives on the car's HDD comes from a payload disk: one tar on the unit's second IDE disk (/dev/hd1), written here before the boot,
unpacked into /mnt/hbuser by /etc/cic.sh (CIC_APPS=1):
  cicapps/            log/, boot.sh, bin/cicsup, bin/cicprobe, bin/app.sh, etc/cicsup.conf (console=/dev/ser1), etc/version, apps/NAME/* (files.txt, IMAGE
                      column), entropy/pool.emu-N (fresh one-use pools every boot)
  cicapps-defaults/   apps/NAME/FILE for the keep= files of each app: copied only where the unit has none (the user's settings stay)
  openssh/            sshd, its config, the host key and authorized_keys (emulator keys in var/emu-keys + the user's ~/.ssh/id_ed25519.pub)
An app with an entry point of its own (install.sh) gets it run there after the unpacking, in its directory, as app.sh does on a car.
The program part is unpacked only when it changed (payload id, typed as CIC_APPS_ID); the pools every boot.  The id (without the
pools) is part of the snapshot key."""
import hashlib
import io
import os
import subprocess
import sys
import tarfile
import time

import paths

from .. import console
from . import aa

KEYS = os.path.join(paths.VAR, 'emu-keys')                  # emulator-only ssh keys, shared by every unit (snapshots stay shareable)
CLIENT_KEY = os.path.join(KEYS, 'client_ed25519')
HOST_KEY = os.path.join(KEYS, 'host_ed25519')
USER_PUB = os.path.expanduser('~/.ssh/id_ed25519.pub')
SSHD_BINS = ('sbin/sshd', 'libexec/sshd-session', 'libexec/sshd-auth', 'bin/entropy-pool')
POOLS, POOL_SIZE = 3, 65536


def apppkg():
    if paths.CAR_PLATFORM not in sys.path:
        sys.path.insert(0, paths.CAR_PLATFORM)
    import apppkg as m
    return m


def app_names() -> list[str]:
    """the apps of car/apps that built and have their inputs (apppkg.available)"""
    return apppkg().available()[0]


def version_text(by: str) -> str:
    """etc/version of an installed platform: car/platform/VERSION (the one source) + who installed it (the status app shows it)"""
    with open(os.path.join(paths.CAR_PLATFORM, 'VERSION')) as f:
        kv = [l.strip() for l in f if '=' in l and not l.startswith('#')]
    sha = os.path.join(paths.CAR_PLATFORM, 'build', 'CicApps.sha256')
    if os.path.isfile(sha):
        kv.append('shim_sha256=' + open(sha).read().split()[0])
    return '\n'.join(kv + ['installed_by=' + by]) + '\n'


def ensure_keys():
    os.makedirs(KEYS, exist_ok=True)
    for k, c in ((CLIENT_KEY, 'emu-client'), (HOST_KEY, 'emu-host')):
        if not os.path.exists(k):
            subprocess.run(['ssh-keygen', '-q', '-t', 'ed25519', '-N', '', '-C', c, '-f', k], check=True)


class Payload:
    """the payload tar of one run; .id names its program part, .path is the disk QEMU gets"""
    def __init__(self, path: str, aa_lines: list[str] | None = None, engine: bool = False):
        self.path, self.files, self.dirs = path, [], ['cicapps', 'cicapps/log']    # cicapps/log: the supervisor's and boot.sh's logs
        self.ssh = os.path.isfile(os.path.join(paths.SSHD_BUNDLE, 'sbin', 'sshd'))
        pkg = apppkg()
        plat, pb = paths.CAR_PLATFORM, os.path.join(paths.CAR_PLATFORM, 'build')
        for f in ('cicsup', 'cicprobe'):
            if not os.path.isfile(os.path.join(pb, f)):
                raise SystemExit('%s missing: build the platform with `cic image build --enable-apps` (or sh car/platform/build.sh)' % os.path.join(pb, f))
        conf = open(os.path.join(plat, 'cicsup.conf')).read()
        if not self.ssh:
            conf = conf.replace('ssh=on', 'ssh=off')
            console.warn('[apps] no sshd bundle at %s (sh car/installer/build-sshd.sh): ssh=off' % paths.SSHD_BUNDLE)
        self._data('cicapps/etc/cicsup.conf', (conf + 'console=/dev/ser1\n').encode(), 0o644)
        self._data('cicapps/etc/version', version_text('emulator').encode(), 0o644)
        self._file('cicapps/boot.sh', os.path.join(plat, 'boot.sh'), 0o644)
        self._file('cicapps/bin/app.sh', os.path.join(plat, 'app.sh'), 0o644)
        self._file('cicapps/bin/cicsup', os.path.join(pb, 'cicsup'), 0o755)
        self._file('cicapps/bin/cicprobe', os.path.join(pb, 'cicprobe'), 0o755)
        self.apps, left = pkg.available()
        self.left_out = sorted(left)
        for name, why in sorted(left.items()):
            console.warn('[apps] ' + pkg.warning(name, why))
        if aa_lines is not None and 'aa' not in self.apps:
            console.warn('[apps] warning: --aa-conf ignored: the AA app is left out')
            aa_lines = None
        for name in self.apps:
            built = pkg.package(name, 'image')
            keep = pkg.keep_files(next(data for dest, _, data in built if dest == 'app.conf'))
            for dest, mode, data in built:
                self._data('%s/apps/%s/%s' % ('cicapps-defaults' if dest in keep else 'cicapps', name, dest), data, mode)
        if aa_lines is not None:                              # --aa-conf: naa.conf = the default + these lines (this boot)
            self._data('cicapps/apps/aa/naa.conf', aa.conf_text(aa_lines).encode(), 0o644)
        if engine:                                             # --shadow: the way of the diagnosis service to the Mac (features/engine.py)
            relay = os.path.join(paths.GUEST_FAKES, 'moip', 'build', 'moip-relay')
            if not os.path.isfile(relay):
                raise SystemExit('%s missing: sh emulator/guest/fakes/moip/build.sh' % relay)
            self._file('emu/moip-relay', relay, 0o755)
        if self.ssh:
            ensure_keys()
            for b in SSHD_BINS:
                self._file('openssh/' + b, os.path.join(paths.SSHD_BUNDLE, b), 0o755)
            self._file('openssh/etc/sshd_config', os.path.join(paths.SSHD_BUNDLE, 'etc', 'sshd_config'), 0o600)
            self._file('openssh/etc/ssh_host_ed25519_key', HOST_KEY, 0o600)
            self._file('openssh/etc/ssh_host_ed25519_key.pub', HOST_KEY + '.pub', 0o644)
            keys = open(CLIENT_KEY + '.pub').read().strip() + '\n'
            if os.path.isfile(USER_PUB):
                keys += open(USER_PUB).read().strip() + '\n'
            self._data('openssh/etc/authorized_keys', keys.encode(), 0o600)
            self.dirs.append('openssh/empty')                     # sshd's privilege separation directory (root, 755, empty)
        h = hashlib.sha256(b'payload layout 2 ' + ' '.join(self.dirs + ['-'] + self.left_out).encode())
        for name, mode, data in self.files:
            h.update(b'%s %o %d\0' % (name.encode(), mode, len(data)))
            h.update(data)
        self.id = h.hexdigest()[:16]
        self._write()

    def _file(self, name, src, mode):
        with open(src, 'rb') as f:
            self.files.append((name, mode, f.read()))

    def _data(self, name, data, mode):
        self.files.append((name, mode, data))

    def _write(self):
        pools = [('cicapps/entropy/pool.emu-%d' % i, 0o600, os.urandom(POOL_SIZE)) for i in range(POOLS)]
        buf, now = io.BytesIO(), int(time.time())
        with tarfile.open(fileobj=buf, mode='w', format=tarfile.USTAR_FORMAT) as t:
            dirs = set()
            for d in self.dirs:
                dirs.add(d)
                ti = tarfile.TarInfo(d)
                ti.type, ti.mode, ti.uid, ti.gid, ti.uname, ti.gname, ti.mtime = tarfile.DIRTYPE, 0o755, 0, 0, 'root', 'root', now
                t.addfile(ti)
            for name, mode, data in pools + self.files:
                parts = name.split('/')
                for i in range(1, len(parts)):
                    d = '/'.join(parts[:i])
                    if d not in dirs:
                        dirs.add(d)
                        ti = tarfile.TarInfo(d)
                        ti.type, ti.mode, ti.uid, ti.gid, ti.uname, ti.gname, ti.mtime = tarfile.DIRTYPE, 0o755, 0, 0, 'root', 'root', now
                        t.addfile(ti)
                ti = tarfile.TarInfo(name)
                ti.size, ti.mode, ti.uid, ti.gid, ti.uname, ti.gname, ti.mtime = len(data), mode, 0, 0, 'root', 'root', now
                t.addfile(ti, io.BytesIO(data))
        b = buf.getvalue()
        b += b'\0' * ((-len(b)) % 512 + 512 * 20)
        with open(self.path + '.tmp', 'wb') as f:
            os.chmod(self.path + '.tmp', 0o600)
            f.write(b)
        os.replace(self.path + '.tmp', self.path)

    def qemu_args(self) -> list[str]:
        return ['-drive', 'if=ide,index=1,format=raw,file=%s' % self.path]

    def guest_exports(self) -> str:
        return 'export CIC_APPS="1" CIC_APPS_ID="%s" CIC_APPS_OUT="%s"' % (self.id, ' '.join(self.left_out))

    def known_hosts(self, path: str, port: int):
        """the unit's known_hosts for the car tools (CIC_TARGET=emu): the emulator host key on the forwarded ssh port"""
        if not self.ssh:
            return
        os.makedirs(os.path.dirname(path), exist_ok=True)
        pub = ' '.join(open(HOST_KEY + '.pub').read().split()[:2])
        with open(path, 'w') as f:
            f.write('[127.0.0.1]:%d %s\n' % (port, pub))
