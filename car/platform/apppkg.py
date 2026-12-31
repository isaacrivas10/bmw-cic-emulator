#!/usr/bin/env python3
"""apppkg.py -- an app's files for one target, from car/apps/NAME/files.txt (stdlib only).

files.txt lines: DEST MODE IMAGE UNIT CAR -- the source of each file for the three targets: the emulator (`cic run --enable-apps`),
an emulated car unit (`cic car install NAME --target emu:UNIT`), the car (relative to the app's directory; '-' = not shipped to that
target; '@empty' = an empty file; '@AA_CERT/F' = file F of the AA repo's head-unit certificate directory, used by path only, never printed (CLAUDE.md
section 6 item 3);
'@DOOM_WAD' = the user's own Doom WAD, CIC_DOOM_WAD or third_party/BMWDoom_0.2/doom2.wad: unit and car ship the app without it when
it is missing; for the emulator (image) a missing WAD is a missing input of the app).

The one rule of `cic image build --enable-apps` / `cic run --enable-apps`: no app makes them fail.  An app whose build failed or
whose inputs are missing is left out with a warning (build(), why_left_out(), available()); only the REQUIRED apps and the platform
are errors.  A failed build is recorded in LEFT_OUT and counts until that app's build.sh succeeds again (it writes build/.ok, newer
than the record); missing inputs are not recorded, they are looked at each time.

  apppkg.py spec NAME image PREFIX EMPTY   "PREFIX/DEST=SRC,..." for an image spec (EMPTY = an existing empty file)
  apppkg.py list NAME image|unit|car       DEST MODE SRC per line
  apppkg.py build                          every app's build.sh, the failed ones recorded in LEFT_OUT (emulator/build.sh)
  apppkg.py names                          the apps the emulator image and payload contain
Every installed app carries a file VERSION (package()): what was shipped, so that the installer knows an installed app without reading it.
Used by car/installer/stage.py (`cic car install NAME`: a tar stream over ssh) and emulator/cic/features/apps.py (the --enable-apps payload)."""
import gzip
import hashlib
import io
import os
import re
import subprocess
import sys
import tarfile
import tempfile

_d = os.path.dirname(os.path.abspath(__file__))
while not os.path.isfile(os.path.join(_d, 'emulator', 'paths.py')):
    _d = os.path.dirname(_d)
sys.path.insert(0, os.path.join(_d, 'emulator'))
import paths  # noqa: E402

AA_CERT = os.path.join(paths.AA_SOURCES, 'certs')
DOOM_WAD = os.environ.get('CIC_DOOM_WAD') or os.path.join(paths.THIRD_PARTY, 'BMWDoom_0.2', 'doom2.wad')
NAME_RE = re.compile(r'^[a-z0-9_-]{1,15}$')
USER_FILES = ('BOOT', 'DISABLE')                                    # the user's switches on the CIC (status app): never shipped
VERSION = 'VERSION'                                                 # made here, never shipped by files.txt
SECRET = re.compile(r'\.(key|crt|pem)$', re.I)                      # certificates and keys: size only, no checksum anywhere
REQUIRED = ('status',)                                              # the platform's own app: without it there is no apps build
PREBUILT = os.path.join(paths.CAR, 'prebuilt.tar.gz')                # the tested compiled files, for a clone without the SDK
PREBUILT_APPS = ('status', 'car', 'hud')
LEFT_OUT = os.path.join(paths.IMAGES, 'apps-left-out.txt')          # NAME<tab>reason per app whose build failed


def app_dir(name: str) -> str:
    if not NAME_RE.match(name):
        raise SystemExit('app name %r: 1-15 characters a-z 0-9 _ -' % name)
    d = os.path.join(paths.CAR_APPS, name)
    if not os.path.isfile(os.path.join(d, 'files.txt')):
        raise SystemExit('no app %s (expected %s/files.txt)' % (name, d))
    return d


def files(name: str, target: str) -> list[tuple[str, int, str | None]]:
    """[(dest, mode, source path or None for an empty file)] of app NAME for target image|unit|car; every source must exist"""
    col = {'image': 2, 'unit': 3, 'car': 4}.get(target)
    if not col:
        raise SystemExit('target %r: image, unit or car' % target)
    d = app_dir(name)
    out = []
    with open(os.path.join(d, 'files.txt')) as f:
        lines = f.readlines()
    for ln in lines:
        w = ln.split('#', 1)[0].split()
        if not w:
            continue
        if len(w) != 5:
            raise SystemExit('%s/files.txt: bad line %r (DEST MODE IMAGE UNIT CAR)' % (d, ln.strip()))
        dest, mode, src = w[0], int(w[1], 8), w[col]
        if src == '-':
            continue
        if dest in USER_FILES:
            raise SystemExit('%s/files.txt: %s is the user\'s switch on the CIC: an app never ships it' % (d, dest))
        if dest == VERSION:
            raise SystemExit('%s/files.txt: %s is written by the installer' % (d, dest))
        if '/' in dest or dest.startswith('.'):
            raise SystemExit('%s/files.txt: DEST %r must be a plain file name' % (d, dest))
        if src == '@empty':
            out.append((dest, mode, None))
            continue
        if src == '@DOOM_WAD':
            if os.path.isfile(DOOM_WAD):
                out.append((dest, mode, DOOM_WAD))
            elif target == 'image':
                raise SystemExit('%s: no Doom WAD at %s' % (name, DOOM_WAD))
            continue                                    # unit, car: optional, the app reports "no WAD"
        if src.startswith('@AA_CERT/'):
            p = os.path.join(AA_CERT, src.split('/', 1)[1])
        else:
            p = os.path.join(d, src)
        if not os.path.isfile(p):
            raise SystemExit('%s: missing %s (build the app: sh %s/build.sh)' % (name, p if not src.startswith('@') else src, d))
        out.append((dest, mode, p))
    if not any(f[0] == 'app.conf' for f in out):
        raise SystemExit('%s/files.txt: no app.conf' % d)
    return out


def _prebuilt_files() -> dict[str, bytes]:
    """{path below car/: content} of the compiled files that ship with the project: the platform with what its audits read, and PREBUILT_APPS"""
    b = os.path.join(paths.CAR_PLATFORM, 'build')
    names = [os.path.join(b, n) for n in sorted(os.listdir(b)) if n in ('cicsup', 'cicprobe', 'hmi_map.h') or n.startswith('CicApps.') and not n.endswith('.undef.txt')]
    for a in PREBUILT_APPS:
        names += [src for _, _, src in files(a, 'car') if src and os.path.basename(os.path.dirname(src)) == 'build']
    out = {}
    for p in names:
        with open(p, 'rb') as f:
            out[os.path.relpath(p, paths.CAR)] = f.read()
    # not the fault texts of CIC-KOMPLETT, which are not for passing on: the smaller table of the app's public sources
    with tempfile.TemporaryDirectory() as t:
        c = os.path.join(t, 'catalog.tar.gz')
        subprocess.run([sys.executable, '-I', os.path.join(paths.CAR_APPS, 'car', 'catalog.py'), os.path.join(paths.THIRD_PARTY, 'cic-bmw-diagnostics', 'catalog'), c], check=True)
        with open(c, 'rb') as f:
            out['apps/car/build/catalog.tar.gz'] = f.read()
    return out


def pack_prebuilt() -> str:
    """PREBUILT from the builds here (the installer's rehearsal does it after a pass): the same files give the same bytes"""
    if not os.path.isfile(os.path.join(paths.THIRD_PARTY, 'cic-bmw-diagnostics', 'catalog', 'ecus.tsv')):
        return 'car/prebuilt.tar.gz not renewed: third_party/cic-bmw-diagnostics is not here'
    with open(PREBUILT + '.tmp', 'wb') as z, gzip.GzipFile('', 'wb', 9, z, 0) as g, tarfile.open(fileobj=g, mode='w', format=tarfile.USTAR_FORMAT) as t:
        for n, b in sorted(_prebuilt_files().items()):
            i = tarfile.TarInfo(n)
            i.size, i.mode = len(b), 0o644
            t.addfile(i, io.BytesIO(b))
    os.replace(PREBUILT + '.tmp', PREBUILT)
    return 'car/prebuilt.tar.gz: %d B' % os.path.getsize(PREBUILT)


def use_prebuilt():
    """in a clone without the SDK: the shipped compiled files into every build directory that does not exist; an own build is never touched"""
    if not os.path.isfile(PREBUILT):
        return
    with tarfile.open(PREBUILT) as t:
        items = [(i.name, t.extractfile(i).read()) for i in t if i.isfile()]
    new = {os.path.dirname(n) for n, _ in items if not os.path.isdir(os.path.join(paths.CAR, os.path.dirname(n)))}
    for n, b in items:
        if os.path.dirname(n) in new:
            p = os.path.join(paths.CAR, n)
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, 'wb') as f:
                f.write(b)


def all_apps() -> list[str]:
    return sorted(n for n in os.listdir(paths.CAR_APPS) if os.path.isfile(os.path.join(paths.CAR_APPS, n, 'files.txt')))


def _missing(name: str, target: str = 'image') -> str | None:
    """why the app's files for the target are not all there (None: they are)"""
    try:
        files(name, target)
    except (SystemExit, Exception) as e:
        if name in REQUIRED:
            raise
        return ' '.join(str(e).split())
    return None


def _failed_builds() -> dict[str, str]:
    """{app: reason} of LEFT_OUT, without the apps whose build.sh has succeeded since"""
    if not os.path.isfile(LEFT_OUT):
        return {}
    with open(LEFT_OUT) as f:
        out = dict(l.rstrip('\n').split('\t', 1) for l in f if '\t' in l)
    since = os.stat(LEFT_OUT).st_mtime_ns
    for n in list(out):
        ok = os.path.join(paths.CAR_APPS, n, 'build', '.ok')
        if os.path.isfile(ok) and os.stat(ok).st_mtime_ns > since:
            del out[n]
    return out


def why_left_out(name: str, target: str = 'image') -> str | None:
    """why this app is left out for target image|unit|car (None: it is shipped); a REQUIRED app with a missing file is an error"""
    app_dir(name)                                                   # an unknown name is an error, not a left-out app
    return (None if name in REQUIRED else _failed_builds().get(name)) or _missing(name, target)


def available() -> tuple[list[str], dict[str, str]]:
    """(apps of the emulator image and payload, {app left out: reason})"""
    names, left = [], {}
    for n in all_apps():
        why = why_left_out(n)
        if why:
            left[n] = why
        else:
            names.append(n)
    return names, left


def warning(name: str, why: str) -> str:
    return 'warning: app %s left out: %s' % (name, why)


def build():
    """build every app; a failed build or a missing file leaves the app out (REQUIRED: an error)"""
    logs = os.path.join(paths.IMAGE_WORK, 'apps')
    os.makedirs(logs, exist_ok=True)
    failed = {}
    for n in all_apps():
        script, log = os.path.join(paths.CAR_APPS, n, 'build.sh'), os.path.join(logs, n + '.log')
        why = None
        if os.path.isfile(script):
            print('== build car/apps/%s' % n, flush=True)
            with open(log, 'wb') as f:
                rc = subprocess.run(['sh', script], stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.STDOUT,
                                    env=dict(os.environ, GIT_TERMINAL_PROMPT='0')).returncode
            if rc:
                with open(log, errors='replace') as f:
                    last = ([l.strip() for l in f if l.strip()] or ['exit status %d' % rc])[-1]
                why = 'build failed: %s (log %s)' % (last[:200], os.path.relpath(log, paths.ROOT))
                if n in REQUIRED:
                    raise SystemExit('app %s: %s' % (n, why))
                failed[n] = why
        why = why or _missing(n)
        if why:
            print(warning(n, why), flush=True)
    os.makedirs(paths.IMAGES, exist_ok=True)
    with open(LEFT_OUT, 'w') as f:
        f.writelines('%s\t%s\n' % kv for kv in failed.items())


def keep_files(conf: bytes) -> list[str]:
    """the settings files an app.conf names (keep=)"""
    return [l[5:].strip() for l in conf.decode('utf-8', 'replace').splitlines() if l.startswith('keep=') and '/' not in l and '..' not in l]


def package(name: str, target: str) -> list[tuple[str, int, bytes]]:
    """[(dest, mode, content)] of what is installed: the app's files and VERSION, one line per file: "file SIZE SHA256 NAME" (SHA256 is - for a
    certificate or key), "keep SIZE - NAME" for the first content of a settings file, which is the user's afterwards"""
    out = []
    for dest, mode, src in files(name, target):
        data = b''
        if src:
            with open(src, 'rb') as f:
                data = f.read()
        out.append((dest, mode, data))
    keep = keep_files(next(data for dest, _, data in out if dest == 'app.conf'))
    rows = ['keep %d - %s' % (len(data), dest) if dest in keep else
            'file %d %s %s' % (len(data), '-' if SECRET.search(dest) else hashlib.sha256(data).hexdigest(), dest) for dest, _, data in sorted(out)]
    text = '# the files of %s as shipped (car/platform/README.md "VERSION")\n%s\n' % (name, '\n'.join(rows))
    return out + [(VERSION, 0o644, text.encode())]


def read_version(text: bytes) -> dict[str, tuple[int, str]]:
    """{file: (size, sha256 or -)} of a VERSION file, without the settings files"""
    rows = [l.split(' ', 3) for l in text.decode('utf-8', 'replace').splitlines()]
    return {w[3]: (int(w[1]), w[2]) for w in rows if len(w) == 4 and w[0] == 'file' and w[1].isdigit()}


def tar_stream(name: str, target: str) -> bytes:
    """the app's package as an uncompressed tar of NAME/DEST entries (numeric owner root, the files' modes from files.txt)"""
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode='w', format=tarfile.USTAR_FORMAT) as t:
        di = tarfile.TarInfo(name)
        di.type, di.mode, di.uid, di.gid, di.uname, di.gname = tarfile.DIRTYPE, 0o755, 0, 0, 'root', 'root'
        t.addfile(di)
        for dest, mode, data in package(name, target):
            ti = tarfile.TarInfo('%s/%s' % (name, dest))
            ti.size, ti.mode, ti.uid, ti.gid, ti.uname, ti.gname = len(data), mode, 0, 0, 'root', 'root'
            t.addfile(ti, io.BytesIO(data))
    return buf.getvalue()


def main():
    a = sys.argv[1:]
    if len(a) == 5 and a[0] == 'spec':
        _, name, target, prefix, empty = a
        print(','.join('%s/%s=%s' % (prefix, dest, src or empty) for dest, _, src in files(name, target)))
    elif len(a) == 3 and a[0] == 'list':
        for dest, mode, src in files(a[1], a[2]):
            print('%s %o %s' % (dest, mode, src or '(empty)'))
    elif a == ['build']:
        build()
    elif a == ['names']:
        print(' '.join(available()[0]))
    else:
        raise SystemExit(__doc__)


if __name__ == '__main__':
    main()
