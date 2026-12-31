"""`cic usb`: sticks whose script the car runs.  `install` and `uninstall`: the app platform without a cable (car/installer/payload/stick.sh).
`prepare`, `zip`, `import`: the USB dump stick, the FALLBACK dump path (the main one is `cic car dump` over ssh).  car/usb/dump.sh is the readable
source; the car's USB update mechanism runs an ENCODED script called copie_scr.sh from the stick, so `prepare` encodes dump.sh
(car/usb/encode.py, the CIC's own XOR scheme) onto the stick.  The script only reads the car and writes to the stick, but the car's mechanism
stores the decoded script in /mnt/HBpersistence (flash fs0p5) and runs it from there (car/usb/README.md): `prepare` and `zip` say so and need
--accept-fs0p5-write.  `import` reads the finished dump back into a profile (cic/firmware.py) and needs no acknowledgement.
The files of a stick are deterministic: `prepare` and `zip` write byte-identical content (the release zip is `zip`'s output)."""
import hashlib
import io
import os
import shutil
import stat
import sys
import tarfile
import tempfile
import zipfile

import paths

from . import console, firmware

sys.path.insert(0, paths.CAR_USB)
import encode as encoder                     # noqa: E402  (car/usb/encode.py)

README = """CIC dump stick (cic usb prepare)
================================

This stick is the FALLBACK way to dump the car.  Use `cic car dump` over ssh when you can.

What this stick does in the car: the head unit runs copie_scr.sh from it.  That script (car/usb/dump.sh, readable source in the
repository) only reads the car and writes to THIS stick: it copies the flash partitions (cp from /dev/fs0pN to a file), /mnt/EFS_RO and
a few HDD directories under CICDUMP/.  It never writes flash itself and never remounts anything.

WARNING: the car's own USB update mechanism (not the script) decodes copie_scr.sh, STORES it as /mnt/HBpersistence/copie_scr.sh on its
flash (partition fs0p5, which also holds the FSC certificates) and runs it from there.  That small flash write happens on
every stick run and the file stays on the car.  This was seen on the author's car (2026-12-15); what else the car does with the stored
copy is untested.  Power loss during that write is the risk: keep the power stable.

The stick carries a copy of the owner's data afterwards (HDD settings and the flash images, which hold coding and per-driver settings);
contacts, media and navigation history are left out.  Treat the stick as private.

In the car
  1. The stick must be FAT32 with room for about 400 MB (the dump is ~230 MB of needed files plus the rest of EFS_RO).
  2. Stable power: engine running, or a charger on the battery.  Insert the stick into the head unit's USB port.
  3. Wait until CICDUMP/_DONE.txt on the stick ends with the line "CICDUMP complete" (a few minutes), then remove the stick.
     CICDUMP/_LOG.txt lists every step.  If CICDUMP already exists on the stick the script does nothing: move it away first.
  4. On the computer:  cic usb import <this stick> --name <a name>     then     cic run --profile <name>

SHA256SUMS lists the files that cic usb prepare wrote.
"""


WARNING = ('WARNING: the car\'s own USB update mechanism stores the decoded stick script as /mnt/HBpersistence/copie_scr.sh\n'
           'on its flash (fs0p5, which also holds the FSC certificates) and runs it from there: a small flash write on every\n'
           'stick run, and the file stays (seen on the author\'s car).  With Ethernet at the OBD port (F-series) use `cic car` instead.  Stable power is required.')


def require_ack(accept: bool):
    """print the fs0p5 warning; refuse unless the user passed --accept-fs0p5-write"""
    console.warn(WARNING)
    if not accept:
        raise SystemExit('refusing: pass --accept-fs0p5-write to confirm you understand the flash write above')


def stick_files() -> dict[str, bytes]:
    """name -> bytes of every file on a prepared stick (deterministic)"""
    with open(os.path.join(paths.CAR_USB, 'dump.sh'), 'rb') as f:
        plain = f.read()
    files = {'copie_scr.sh': encoder.transform(plain), 'README.txt': README.encode()}
    files['SHA256SUMS'] = ''.join('%s  %s\n' % (hashlib.sha256(b).hexdigest(), n) for n, b in sorted(files.items())).encode()
    return files


def looks_removable(d: str) -> tuple[bool, str]:
    """(ok, why not): a mounted volume other than the system one, never / or the home directory or the repository"""
    real = os.path.realpath(d)
    home = os.path.realpath(os.path.expanduser('~'))
    if not os.path.isdir(real):
        return False, '%s is not a directory' % d
    if real in ('/', home) or real == paths.ROOT or paths.ROOT.startswith(real + os.sep) or home.startswith(real + os.sep):
        return False, '%s is the root, your home directory or the repository' % real
    if os.stat(real).st_dev == os.stat('/').st_dev:
        return False, '%s is on the system volume, not a separate (removable) one' % real
    return True, ''


def write(out: str, files: dict[str, bytes], force_dir: bool):
    """FILES onto the stick OUT, read back; or into the zip OUT (fixed timestamps: the same files give the same bytes)"""
    if out.endswith('.zip'):
        os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
        with zipfile.ZipFile(out + '.tmp', 'w', zipfile.ZIP_DEFLATED) as z:
            for n, b in sorted(files.items()):
                zi = zipfile.ZipInfo(n, (1980, 1, 1, 0, 0, 0))
                zi.compress_type = zipfile.ZIP_DEFLATED
                zi.external_attr = (stat.S_IFREG | 0o644) << 16
                z.writestr(zi, b)
        return os.replace(out + '.tmp', out)
    ok, why = looks_removable(out)
    if not ok and not force_dir:
        raise SystemExit('%s\nrefusing to write there: pass --force-dir to use this directory anyway (a test directory, say)' % why)
    for n, b in files.items():
        p = os.path.join(out, n)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p + '.tmp', 'wb') as f:
            f.write(b)
        os.replace(p + '.tmp', p)
    for n, b in files.items():
        with open(os.path.join(out, n), 'rb') as f:
            if f.read() != b:
                raise SystemExit('%s on the stick differs from what was written (a failing stick?)' % n)


def prepare(stick: str, force_dir: bool = False, log=console.say) -> list[str]:
    """write copie_scr.sh, README.txt, SHA256SUMS onto the stick and verify them; returns the file names"""
    if os.path.exists(os.path.join(stick, 'CICDUMP')):
        raise SystemExit('%s already holds CICDUMP/: the car would skip the dump.  Import it (cic usb import) or move it away first' % stick)
    files = stick_files()
    write(stick, files, force_dir)
    log('prepared %s: %s' % (stick, ', '.join(files)))
    log(steps())
    return list(files)


def steps() -> str:
    return ('in the car: stable power (engine running or a charger), insert the stick into the head unit, wait until CICDUMP/_DONE.txt on the '
            'stick ends with "CICDUMP complete" (a few minutes), remove it.  Then: cic usb import <stick> --name <name>')


def zip_to(out: str, log=console.say) -> str:
    """the release stick zip"""
    write(out, stick_files(), False)
    log('wrote %s (%d bytes, sha256 %s)' % (out, os.path.getsize(out), hashlib.sha256(open(out, 'rb').read()).hexdigest()))
    return out


# ---- the app platform by stick (car/installer/payload/stick.sh) ----
INSTALL_README = """CIC apps: install stick
=======================

For a BMW with a CIC and without Ethernet at the OBD port (E-series).  It writes three small new files to the head unit's flash and the
rest to its hard disk.  Have the REMOVAL STICK ready before you start: it is the way back.

  1. Copy everything here to the top of an empty FAT32 stick.
  2. Stable power: engine running, or a charger on the battery.  Never switch off while the stick works.
  3. Wait until the CIC has fully started, plus one minute.  Put the stick into the USB port in the glovebox.
  4. Wait two minutes.  Take the stick out and read RESULT.TXT on a computer: it must say STEP 1 OF 2 DONE.
     If it says anything else, stop here and send RESULT.TXT and CICAPPS/LOG.TXT.
  5. Restart the CIC.  The menu must come up as always.  Wait two minutes, put the stick in again, wait two minutes.
     RESULT.TXT now says DONE.  The apps are in CD/Multimedia, Apps.

If the menu does not come up, or the CIC keeps restarting: put the removal stick in as soon as it has been running for a minute, and leave it in.
If it restarts before that, pull the stick and try again at the next start.
Remote apps must be coded in the CIC (REMOTE_HMI = aktiv); without it nothing is installed and RESULT.TXT says so.
"""
REMOVE_README = """CIC apps: removal stick
=======================

Removes what the install stick put on the car: the three files on the flash first, then the files on the hard disk.  It is also the rescue
when the menu does not come up after an install.

  1. Copy everything here to the top of an empty FAT32 stick.
  2. Stable power: engine running, or a charger on the battery.
  3. When the CIC has been running for a minute (also with a dark screen), put the stick into the USB port in the glovebox.  Wait two minutes.
  4. RESULT.TXT says REMOVED.  Restart the CIC.
"""


def _platform():
    """car/installer: stage.py, rescue.py"""
    sys.path[:0] = [paths.CAR_INSTALLER]
    import rescue
    import stage
    stage.apppkg.use_prebuilt()
    return stage, rescue


def _tar(d: str) -> bytes:
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode='w', format=tarfile.USTAR_FORMAT) as t:
        for r, ds, fs in os.walk(d):
            ds.sort()
            for n in sorted(ds) + sorted(fs):
                p = os.path.join(r, n)
                ti = tarfile.TarInfo(os.path.relpath(p, d))
                ti.mode, ti.uname, ti.gname, ti.mtime = os.stat(p).st_mode & 0o777, 'root', 'root', 315619200      # 1980: the car's clock is never earlier
                if os.path.isdir(p):
                    ti.type, ti.mode = tarfile.DIRTYPE, 0o755
                    t.addfile(ti)
                else:
                    ti.size = os.path.getsize(p)
                    with open(p, 'rb') as f:
                        t.addfile(ti, f)
    return buf.getvalue()


def _package(st, d: str, script: bytes, readme: str) -> dict[str, bytes]:
    tar = _tar(d)
    with open(os.path.join(d, 'bin', 'cicprobe'), 'rb') as f:
        probe = f.read()
    files = {'copie_scr.sh': encoder.transform(script), 'README.txt': readme.encode(), 'CICAPPS/stage.tar': tar, 'CICAPPS/cicprobe': probe,
             'CICAPPS/stage.sum': ('%s %d\n' % (st.hmimap.fnv64(tar), len(tar))).encode()}
    files['SHA256SUMS'] = ''.join('%s  %s\n' % (hashlib.sha256(b).hexdigest(), n) for n, b in sorted(files.items())).encode()
    return files


def install_files(apps: list[str], column: str = 'car') -> tuple[str, dict[str, bytes]]:
    """(installer id, the files of an install stick): the stage `cic car install` uploads, without sshd; APPS in more/"""
    st, _ = _platform()
    for n in apps:
        if n not in st.apppkg.all_apps() or n == 'status':
            raise SystemExit('no app %r for a stick; there are: %s' % (n, ', '.join(x for x in st.apppkg.all_apps() if x != 'status')))
        why = st.apppkg.why_left_out(n, column)
        if why:
            raise SystemExit('%s cannot be installed: %s' % (n, why))
        if any(st.apppkg.SECRET.search(dest) for dest, _, _ in st.apppkg.files(n, column)):
            raise SystemExit('%s holds a private key: not by stick' % n)
    with tempfile.TemporaryDirectory(prefix='cic-stick-') as work:
        d = os.path.join(work, 'stage')
        iid = st.build(d, column)
        st.complete(d, iid, column, '# written by stick.sh\n')
        for n in apps:
            st.put_app(d, n, column, 'more')
        with open(os.path.join(paths.CAR_USB, 'install.sh'), 'rb') as f:
            return iid, _package(st, d, f.read(), INSTALL_README)


def uninstall_files() -> dict[str, bytes]:
    st, rescue = _platform()
    with open(os.path.join(paths.CAR_USB, 'uninstall.sh')) as f:
        script = f.read().replace('\n@REMOVE@\n', '\n%s\n' % '\n'.join(rescue.REMOVE))
    with tempfile.TemporaryDirectory(prefix='cic-stick-') as d:
        os.makedirs(os.path.join(d, 'bin'))
        for n in ('uninstall.sh', 'lib.sh', 'stick.sh'):
            shutil.copyfile(os.path.join(paths.CAR_INSTALLER, 'payload', n), os.path.join(d, n))
        shutil.copyfile(os.path.join(paths.CAR_PLATFORM, 'build', 'cicprobe'), os.path.join(d, 'bin', 'cicprobe'))
        os.chmod(os.path.join(d, 'bin', 'cicprobe'), 0o755)
        return _package(st, d, script.encode(), REMOVE_README)


def write_install(out: str, apps: list[str], force_dir: bool = False, log=console.say):
    from . import car
    iid, files = install_files(apps)
    ok, why = car._p4(iid, True)
    if not ok:
        raise SystemExit('refusing: ' + why)
    log(why)
    write(out, files, force_dir)
    log('wrote %s: the platform, then %s.  README.txt on it says what to do in the car.\nMake the removal stick as well, before the car is touched:  cic usb uninstall' % (
        out, ', '.join(apps) or 'no other app'))


def write_uninstall(out: str, force_dir: bool = False, log=console.say):
    write(out, uninstall_files(), force_dir)
    log('wrote %s: removes the platform; README.txt on it says how' % out)


def import_stick(stick: str, name: str, template: str = firmware.TEMPLATE, force: bool = False, log=console.say) -> str:
    dump = firmware.find_dump(stick)
    done = os.path.join(dump, '_DONE.txt')
    if not os.path.exists(done) or 'CICDUMP complete' not in open(done, errors='replace').read():
        log('warning: %s does not say "CICDUMP complete": the run may have been stopped early; checking what is there' % done)
    return firmware.import_dump(dump, name, template, force, log)
