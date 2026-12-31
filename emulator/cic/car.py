"""`cic car`: everything this project does to a real head unit, for the user at the car (docs/car-setup.md; CLAUDE.md is binding).

One path for the car and for an emulated unit (--target emu:NAME; car/tools/cictarget.py): the rehearsal runs the very commands the user runs.
The work is done by the existing pieces: car/installer/stage.py (stage, backup, uploads, apps over ssh), its payload scripts on the unit,
car/installer/rescue.py, car/tools/connect.py (transports and the guard), firmware.py (what a profile needs).  What is shown: console.py.

Looking comes first and only reads (FTP).  Nothing is written before the snapshot is on your computer and read back.  Two scripts open the flash
window, install.sh and uninstall.sh; they are the only commands sent past the guard (which refuses them from any tool), as fixed text,
in a telnet session whose questions the user answers at the terminal.  The CIC is never restarted from here."""
import contextlib
import glob
import hashlib
import io
import json
import os
import re
import select
import shutil
import struct
import subprocess
import sys
import tempfile
import time

import paths

from . import console, firmware
from .console import good, head, say, table, warn

POOLS, POOLS_EMU, POOLS_LOW = 200, 20, 10      # one-use entropy pools brought; the stock below which more are brought (one per start of the CIC)
CODING = '/dev/eeprom/Coding/Cod_Master/HMI'   # REMOTE_HMI = byte 19, bits 3-5 (car/platform/cicprobe.c)
COD_MASTER = '/dev/eeprom/Coding/Cod_Master'   # the unit's live coding store; the six Cod_Master files HmiMain reads
CODEWRITE = os.path.join(paths.CAR, 'coding', 'codewrite')     # writes coding, on an emulated unit and on the car (car/coding)
SMALL = 1 << 20                                # a bigger settings file (a recording) is not copied to your computer; app.sh keeps it on the unit
LATER = ('the running HMI is a version this installer knows', 'EFS_RO is read-only and has room; 4 MB are free on the hard disk',
         'the backup on your computer equals the live Plugins tree, again right before the flash window')
UNCHANGED = 'Nothing was changed.'


def _sha(b: bytes) -> str:
    return hashlib.sha256(b).hexdigest()


def _read(path: str) -> bytes:
    with open(path, 'rb') as f:
        return f.read()


def _kv(text: bytes | None) -> dict:
    return dict(l.split('=', 1) for l in (text or b'').decode('utf-8', 'replace').splitlines() if '=' in l and not l.startswith('#'))


def _rel(path: str) -> str:
    return os.path.relpath(path, paths.ROOT)


def _stage():
    if paths.CAR_INSTALLER not in sys.path:
        sys.path.insert(0, paths.CAR_INSTALLER)
    import stage
    return stage


def _unit_text(text: str):
    """output of a program on the unit, line by line as it is"""
    for l in console.plain(text).splitlines():
        say(l)


@contextlib.contextmanager
def timed(step: str):
    """the seconds of one step, without the user's thinking time, for the table at the end (report())"""
    t, w = time.monotonic(), console.waited
    try:
        yield
    finally:
        _times.append((step, time.monotonic() - t - (console.waited - w)))


_times: list[tuple[str, float]] = []


# ---------------------------------------------------------------- the unit
class Unit:
    """the car or an emulated unit; a session is opened when it is needed"""
    def __init__(self, target: str | None):
        self.c = firmware.connect_module(target)           # connect.py for this target (it reads the target when it is loaded)
        self.tc = self.c.config()
        self.emu = self.c.cictarget.is_emu()
        self.name = 'the emulated unit %s' % self.tc['CIC_TARGET'].partition(':')[2] if self.emu else 'THE CAR'
        self.stage = _stage()
        self.column = self.stage.app_target(self.tc)
        self.pools = POOLS_EMU if self.emu else POOLS
        say(self.c.cictarget.describe(self.tc))

    def ftp(self):
        return self.stage.ftp(self.tc)

    def key(self) -> str:
        return os.path.expanduser(self.tc.get('CIC_SSH_KEY') or self.c.DEFAULT_SSH_KEY)

    def user_only(self, yes: bool = False):
        """a change of the car needs the user at the terminal; only an emulated unit takes prepared answers"""
        if yes and not self.emu:
            raise SystemExit('--yes is for emulated units only')
        if not self.emu and not sys.stdin.isatty():
            raise SystemExit('This changes the car: run it yourself in a terminal.  Nothing was done.')

    def confirm(self, what: str = ''):
        self.user_only()
        if what:
            say('\n' + what)
        if not self.emu and console.ask('Type yes to continue: ') != 'yes':
            raise SystemExit('Not confirmed.  ' + UNCHANGED)

    def answers(self, port_key: str, secs: float = 20) -> bytes:
        """the first bytes a service sends (a port check alone succeeds on an emulated unit's forwards)"""
        try:
            with self.c.lan.connect(self.tc['CIC_HOST'], self.tc[port_key], 5) as s:
                return s.recv(256) if select.select([s], [], [], secs)[0] else b''
        except OSError:
            return b''

    def ssh_state(self) -> str:
        """ok; refused: sshd answers but does not take our key; none: no sshd.  The connection stays open for the commands that follow"""
        return self.stage.ssh_open(self.tc)

    def telnet(self):
        """one login, no retries: this unit's telnet does not take repeated ones well"""
        import rescue
        s = self.c.Telnet(self.tc['CIC_HOST'], int(self.tc['CIC_TELNET_PORT']))
        for wait, answer in ((r'login:\s*', self.tc['CIC_USER']), (r'(?i)password:\s*', self.tc['CIC_PASS']), (rescue.SHELL, None)):
            if not s.expect(wait, 30)[1]:
                s.close()
                raise SystemExit('telnet: no login on %s:%s.  Telnet comes up some time after the HMI menu; try again later.' % (self.tc['CIC_HOST'], self.tc['CIC_TELNET_PORT']))
            if answer is not None:
                s.send(answer + '\r')
        return s

    def ready_for_apps(self) -> tuple[bool, str, int]:
        """(ok, what is wrong or the layout version, app slots): the platform runs, and ssh works"""
        st = self.ssh_state()
        if st == 'refused':
            return False, 'sshd on the unit does not accept your key %s' % self.key(), 0
        if st == 'none':
            return False, ('no sshd answers.  Not restarted since the install?  Restart the CIC yourself and wait a minute after the menu is up; '
                           'else Apps -> Status on the CIC says why sshd is not running'), 0
        header = self.stage.ssh_exec(self.tc, '/bin/cat /dev/shmem/cicapps').stdout[:32]
        if len(header) < 32:
            return False, 'the platform has not started yet: restart the CIC yourself first', 0
        magic, version, _, slots, _, _, _, sup = struct.unpack('<8I', header)     # CicAppsShm, car/platform/cicapps.h
        if magic != 0x53504143:
            return False, 'the platform\'s shared memory is not readable', 0
        if version != layout_version():
            return False, ('the installed platform has shared-memory layout %d, the apps here are built for layout %d: they would not work with it.  '
                           'Uninstall the platform and install it again (two flash writes), or use the apps that belong to it' % (version, layout_version())), 0
        if not sup:
            return False, 'the platform\'s supervisor is not running (kill switch?): see Apps -> Status on the CIC', 0
        return True, 'the platform runs; shared-memory layout %d on both sides' % version, slots


def layout_version() -> int:
    with open(os.path.join(paths.CAR_PLATFORM, 'cicapps.h')) as f:
        return int(re.search(r'^#define CICAPPS_VERSION (\d+)', f.read(), re.M).group(1))


# ---------------------------------------------------------------- the snapshot
class Snapshot:
    """what is on the unit, read over FTP: the whole Plugins tree and what is ours on the hard disk.  An app is known by its VERSION file (what
    was shipped: apppkg.package); read of it are that, its app.conf and its settings, never its programs or data.  ONLY: the apps a command is
    about; of the others only the names and switches are looked at.  KEEP: on your computer under private/backups
    (an emulated unit: var/runs/installer/backups); else (a dry run) in a temporary directory that is deleted at the end."""
    def __init__(self, u: Unit, keep: bool, only: list[str] | None = None):
        head('Reading %s (nothing is written)' % u.name)
        st, self.keep = u.stage, keep
        if keep:
            base = os.path.join(paths.RUNS, 'installer', 'backups') if u.emu else os.path.join(paths.PRIVATE, 'backups')
            d = os.path.join(base, 'cic-' + time.strftime('%Y%m%d-%H%M%S') + ('-' + u.tc['CIC_TARGET'].partition(':')[2] if u.emu else ''))
            while os.path.exists(d):                       # two in one second
                d += '+'
            os.makedirs(d, mode=0o700)
        else:
            d = tempfile.mkdtemp(prefix='cic-look-')
        self.dir = d
        try:
            with timed('reading the unit'):
                with u.ftp() as f:
                    self.receipt, n, size = st.backup(f, d)
                    self.coding = st.get(f, CODING)
                    self._hdd(st, f, only)
                tree = [l.split(' ', 2)[2] for l in self.receipt.splitlines() if not l.startswith('#')]
                self.plugin = {r[4:]: _read(os.path.join(d, 'Plugins', r)) for r in tree if r.startswith('APP/')}
                with open(os.path.join(d, 'unit.json'), 'w') as h:
                    json.dump(self.rec, h, indent=1)
            # read back: the record, and every copied file as it came
            bad = [r for r in self.copies if _sha(_read(os.path.join(d, 'hdd', r))) != self.files[r]['sha256']]
            if bad or json.loads(_read(os.path.join(d, 'unit.json'))) != self.rec:
                raise SystemExit('The snapshot cannot be read back (%s).  %s' % (', '.join(bad) or 'unit.json', UNCHANGED))
        except BaseException:
            self.close()
            raise
        where = _rel(d) if keep else 'read only, not kept'
        read = [r for r in self.files.values() if 'sha256' in r]
        rows = [['Plugins', n, '%d B, sizes equal to the unit\'s listing, read back' % size],
                ['our files', len(self.files), 'names and sizes; %d of them read (%d B), with checksums' % (len(read), sum(r['size'] for r in read))],
                ['copies', len(self.copies), 'versions and settings' + (': ' + ', '.join(self.copies) if self.copies else '')]]
        if self.big:
            rows.append(['not copied', len(self.big), 'over 1 MB: %s (an update keeps them on the unit)' % ', '.join(self.big)])
        table('Snapshot on your computer: %s' % where, ['what', 'files', 'content'], rows)

    def _hdd(self, st, f, only: list[str] | None):
        self.files, self.copies, self.big, self.shipped = {}, [], [], {}

        def listed(rel: str) -> list[str]:
            """the files of one directory into self.files; returns its directories"""
            dirs = []
            for kind, size, name in st.ls(f, st.APPS + ('/' + rel if rel else '')):
                r = (rel + '/' if rel else '') + name
                if kind not in 'd-' or '/' in name:
                    raise SystemExit('%s/%s is neither a file nor a directory: stopped.  %s' % (st.APPS, r[:80], UNCHANGED))
                if kind == 'd':
                    dirs.append(name)
                else:
                    self.files[r] = {'size': size}
            return dirs

        def read(rel: str, copy: bool = True) -> bytes | None:
            if rel not in self.files or st.apppkg.SECRET.search(rel):
                return None
            data, size = st.get(f, st.APPS + '/' + rel), self.files[rel]['size']
            if data is None or len(data) != size:
                raise SystemExit('Snapshot failed: %s/%s could not be read completely.  %s' % (st.APPS, rel, UNCHANGED))
            self.files[rel]['sha256'] = _sha(data)
            if copy:
                p = os.path.join(self.dir, 'hdd', rel)
                os.makedirs(os.path.dirname(p), exist_ok=True)
                with open(p, 'wb') as h:
                    h.write(data)
                self.copies.append(rel)
            return data

        top = listed('')
        for d in ('bin', 'etc'):
            if d in top:
                listed(d)
        self.apps = []
        for n in sorted(listed('apps')) if 'apps' in top else []:
            listed('apps/' + n)
            if 'apps/%s/app.conf' % n in self.files:
                self.apps.append(n)
        self.version = _kv(read('etc/version'))
        read('bin/app.sh', copy=False)
        if only is None:                                   # about the platform: its own files, and what sshd needs
            read('etc/cicsup.conf')
            for r in ('boot.sh', 'bin/cicsup', 'bin/cicprobe'):
                read(r, copy=False)
        for n in self.apps if only is None else [n for n in self.apps if n in only]:
            v = read('apps/%s/%s' % (n, st.apppkg.VERSION))
            self.shipped[n] = None if v is None else st.apppkg.read_version(v)
            for k in st.apppkg.keep_files(read('apps/%s/app.conf' % n)):
                r = 'apps/%s/%s' % (n, k)
                if self.files.get(r, {'size': 0})['size'] > SMALL:
                    self.big.append(r)
                else:
                    read(r)
        self.rec = {'platform': self.version, 'files': self.files, 'kill_switch': 'DISABLE' in self.files,
                    'apps': {n: {'off': 'apps/%s/DISABLE' % n in self.files, 'start_at_boot': 'apps/%s/BOOT' % n in self.files} for n in self.apps}}
        if only is None:
            self.pools = count_pools(st, f)
            self.sshd = dict(st.ls_tree(f, st.SSHD))
            keys = st.get(f, st.SSHD + '/' + st.AUTHORIZED) if st.AUTHORIZED in self.sshd else None
            self.authorized = {l.split()[1] for l in (keys or b'').decode('latin1').splitlines() if len(l.split()) > 1}
            self.rec.update(pools=self.pools, sshd=self.sshd)

    def close(self):
        if not self.keep:
            shutil.rmtree(self.dir, ignore_errors=True)


def count_pools(st, f) -> int:
    return sum(n.startswith('pool.') and not n.endswith('.tmp') for _, _, n in st.ls(f, st.APPS + '/entropy'))


@contextlib.contextmanager
def report(command: str):
    """everything shown goes to report.txt next to the snapshot too (r['snap'] = the Snapshot, once there is one)"""
    r, console.record = {'snap': None}, []
    _times.clear()
    try:
        yield r
    except SystemExit as e:
        if isinstance(e.code, str):
            console.record.append(e.code + '\n')
        raise
    finally:
        if _times:
            table('Time', ['step', 'seconds'], [[step, '%5.1f' % t] for step, t in _times])
        text, console.record, s = ''.join(console.record), None, r['snap']
        if s and s.keep:
            entry = re.findall(r'^---- append to CIC-CHANGES\.md.*?\n(.*?^- Verified:[^\n]*)', text, re.M | re.S)      # an update: two
            p = os.path.join(s.dir, 'report.txt')
            with open(p, 'w') as f:
                f.write('%s  %s\n\n%s' % (time.strftime('%Y-%m-%d %H:%M'), command, text))
                if entry:
                    f.write('\n==== entry for CIC-CHANGES.md ====\n%s\n' % '\n\n'.join(entry).replace('<YYYY-MM-DD HH:MM>', time.strftime('%Y-%m-%d %H:%M')))
            say('Report: %s%s' % (_rel(p), '  (its last part is the entry for CIC-CHANGES.md: copy it there)' if entry else ''))
        if s:
            s.close()


# ---------------------------------------------------------------- install.sh / uninstall.sh on the unit
def run_script(u: Unit, script: str, yes: bool, args: str = '', agreed: bool = False) -> bool:
    with timed(script):
        return _run_script(u, script, yes, args, agreed)


def _run_script(u: Unit, script: str, yes: bool, args: str, agreed: bool) -> bool:
    """`ksh STAGE/install.sh` or uninstall.sh over telnet, its output shown line by line; its questions go to the user.  Fixed text, not
    through the guard: the guard refuses these two from tools, this is the user's own run of them.
    AGREED: the user has answered its questions here already (an update asks once for both scripts)."""
    assert script in ('install.sh', 'uninstall.sh')
    u.user_only(yes)
    s = u.telnet()
    head('%s on %s' % (script, u.name))
    rest, last = '', time.time()
    s.send('ksh %s/%s%s; echo CICCAR_""END_$?\r' % (u.stage.STAGE, script, args + (' -y' if yes or agreed else '')))
    try:
        while True:
            if s._pump(1.0):
                last = time.time()
            *lines, rest = (rest + s.buf).split('\n')
            s.buf = ''
            for l in lines:
                l = console.plain(l)
                end = re.search(r'CICCAR_END_(\d+)', l)
                if end:
                    return end.group(1) == '0'
                if 'CICCAR_' in l:                              # the echo of the command itself
                    continue
                say(l)
                if re.search(r'Type \w+ to continue, anything else aborts:', l):
                    try:
                        a = console.ask('> ')
                    except EOFError:
                        a = ''
                    s.send((a if a.isalnum() else 'no') + '\r')
                    last = time.time()
            if time.time() - last > 900:
                raise u.c.SessionError('no output for 15 minutes')
    except (u.c.SessionError, KeyboardInterrupt) as e:
        raise SystemExit('The session ended before %s did (%s).  If it was inside the flash window it undoes its files and makes EFS_RO read-only by itself.  '
                         'Do not restart the CIC yet: run the same `cic car` command with --dry-run, it shows what is there now.  The log is in %s on the unit.'
                         % (script, str(e) or 'stopped', u.stage.STAGE))
    finally:
        s.close()


# ---------------------------------------------------------------- install
def _checks(rows: list[tuple[bool | None, str]]) -> bool:
    """shows the checks; None = cannot be told, for information"""
    table('Checks', ['', 'check'], [['ok' if ok else 'NO' if ok is False else '?', text] for ok, text in rows], {'ok': 'green', 'NO': 'bold red', '?': 'yellow'})
    return all(ok is not False for ok, _ in rows)


def _refused() -> int:
    console.error('Not possible yet: see NO in the checks.  ' + UNCHANGED)
    return 1


def _dry(u: Unit) -> int:
    good('\nDry run: nothing was written to %s.' % u.name)
    return 0


def remote_hmi(coding: bytes | None) -> tuple[bool | None, str]:
    if not coding or len(coding) < 20:
        return None, 'REMOTE_HMI coding: not readable from here, install.sh checks it on the unit'
    v = (coding[19] & 0x38) >> 3
    return v != 0, 'REMOTE_HMI coding = %d: the HMI %s' % (v, 'loads plugins' if v else 'refuses plugins; activate it with your coding tool first')


def read_coding(u: 'Unit') -> dict:
    """{block: bytes} of the unit's live Cod_Master files, read over FTP (class READ-ONLY: an FTP GET of /dev/eeprom files, the
    same mechanism remote_hmi() uses).  A block whose file cannot be read is left out.  The one place coding is read from a unit,
    so the `cic car coding read` command and its test drive the identical path."""
    from . import coding
    files: dict[str, bytes] = {}
    with u.ftp() as f:
        for b in coding.BLOCKS:
            d = u.stage.get(f, COD_MASTER + '/' + b)
            if d is not None:
                files[b] = d
    return files


def coding_read(target: str, save: str | None = None, vs: str | None = None, block: str | None = None, filters: list[str] | None = None) -> int:
    """`cic car coding read`: the live coding over FTP, by feature name.  Only reads"""
    from . import coding
    filters = [s.lower() for s in (filters or [])]
    if block and block not in coding.BLOCKS:
        raise SystemExit('unknown block %r; one of: %s' % (block, ', '.join(coding.BLOCKS)))
    u = coding_unit(target)
    files = read_coding(u)
    if not files:
        raise SystemExit('read no coding from %s (is /dev/eeprom serving %s?)' % (u.name, COD_MASTER))
    for b in coding.BLOCKS:
        if b not in files:
            warn('could not read %s/%s' % (COD_MASTER, b))
    if save:
        os.makedirs(save, exist_ok=True)
        for b, d in files.items():
            with open(os.path.join(save, b), 'wb') as o:
                o.write(d)
        good('saved %d Cod_Master files read from %s to %s' % (len(files), u.name, save))
    rows = coding.decode(files)
    if block:
        rows = [r for r in rows if r['block'] == block]
    if filters:
        rows = [r for r in rows if any(s in r['name'].lower() for s in filters)]
    if vs:
        d = coding.diff(rows, coding.decode(coding.read_dir(vs)))
        table('%s vs %s: %d feature(s) differ' % (u.name, vs, len(d)), ['feature', 'block', u.name, vs],
              [[r['name'], r['block'], coding.show_alias({'alias': r['a_alias'], 'value': r['a_value']}),
                coding.show_alias({'alias': r['b_alias'], 'value': r['b_value']})] for r in d])
    else:
        table('Coding read from %s (%d feature%s)' % (u.name, len(rows), '' if len(rows) == 1 else 's'),
              ['block', 'feature', 'setting'], [[r['block'], r['name'], coding.show_alias(r)] for r in rows])
    return 0


def write_coding(u: 'Unit', old: dict, new: dict):
    """change the unit's coding from OLD to NEW ({block: bytes}) with car/coding/codewrite, the same program for an emulated unit and the car:
    uploaded to RAM, run over telnet, removed.  It changes only the bytes that differ, only if they still are what OLD says, and reads
    everything back from the EEPROM.  Not over FTP: the car's EEPROM server does not survive a file sent in pieces (CODING-WRITE-PATH.md 2.2)"""
    for b in new:
        if len(new[b]) != len(old[b]):
            raise SystemExit('refusing to change the length of %s (%d bytes, not %d): coding files are fixed length' % (b, len(old[b]), len(new[b])))
    todo = ['%s:%x:%x:%x' % (b, i, x, y) for b in new for i, (x, y) in enumerate(zip(old[b], new[b])) if x != y]
    if not os.path.isfile(CODEWRITE):
        raise SystemExit('%s is missing: it is part of the repository (git checkout car/coding/codewrite).  %s' % (_rel(CODEWRITE), UNCHANGED))
    prog, args = '/dev/shmem/codewrite', '/dev/shmem/codewrite.txt'      # RAM; /tmp is a link to it, which FTP does not list
    with u.ftp() as f:
        u.stage.put_files(f, [(prog, _read(CODEWRITE), 0o755), (args, ' '.join(todo).encode(), 0o600)])       # a file: a telnet line is too short for many
    s = u.telnet()
    try:
        s.send('%s $(/bin/cat %s); /bin/rm %s %s; echo CICCAR_""END\r' % (prog, args, prog, args))
        text, done = s.expect('CICCAR_END', 60)
        s.send('exit\r')
    finally:
        s.close()
    said = re.search(r'CODEWRITE [^\r\n]*', console.plain(text))
    said = said.group() if said else ''
    if said == 'CODEWRITE ok %d' % len(todo):
        return
    if u.emu and 'cannot read' in said:                              # its fake EEPROM does not know "Invalidate Cache"
        raise SystemExit('The coding was NOT changed: this unit was started from an image that cannot save coding yet.  Quit it, rebuild its image '
                         '(cic image build --profile PROFILE, with --enable-apps if you run it with that) and start it again.')
    raise SystemExit('The coding was NOT changed.  The unit said: %s' % said if 'refused' in said else
                     'Writing the coding did not finish: some of the %d bytes may have changed.  Look with `cic car coding read` before you restart '
                     'the unit.  The unit said: %s' % (len(todo), said or ('nothing' if done else 'no answer')))


def coding_unit(target: str) -> 'Unit':
    """the unit named, never another one: no default, and an emulated unit is on this computer (an exported CIC_HOST would win over its file)"""
    if target != 'car' and not re.fullmatch(r'emu:[\w.-]+', target or ''):
        raise SystemExit('--target %r: name the unit, car or emu:NAME.  Nothing was reached.' % target)
    u = Unit(target)
    if u.emu != (target != 'car') or (u.emu and u.tc['CIC_HOST'] != '127.0.0.1'):
        raise SystemExit('--target %s leads to %s: is CIC_HOST set in this shell?  Nothing was reached.' % (target, u.tc['CIC_HOST']))
    return u


def backup_coding(u: 'Unit', files: dict) -> str:
    """the coding as it was read, on your computer, read back; where"""
    d = os.path.join(paths.RUNS if u.emu else paths.PRIVATE, 'coding-backups', time.strftime('%Y%m%d-%H%M%S'))
    os.makedirs(d, mode=0o700)
    for b, data in files.items():
        with open(os.path.join(d, b), 'wb') as o:
            o.write(data)
    if {b: _read(os.path.join(d, b)) for b in files} != files:
        raise SystemExit('The backup in %s is not readable.  %s' % (_rel(d), UNCHANGED))
    return d


def log_coding(names: list[str], backup: str, path: str = os.path.join(paths.ROOT, 'CIC-CHANGES.md')):
    """the entry of a change of the car (CLAUDE.md 9).  Names only: the car's coding itself stays in the backup, which is not published"""
    with open(path, 'a') as f:
        f.write('\n## %s - coding changed: %s\n- Target:      /dev/eeprom/Coding/Cod_Master (EEPROM)\n- Class:       PERSISTENT+ (gate G3)\n'
                '- Action:      cic car coding --target car (car/coding/codewrite)\n- Backup:      on your computer: %s (all six files, read back)\n'
                '- Rollback:    set the old values again: cic car coding read --target car --vs %s shows them\n'
                '- Verified:    read back from the EEPROM after the write; after the restart: \n'
                % (time.strftime('%Y-%m-%d %H:%M'), ', '.join(names), _rel(backup), _rel(backup)))
    say('Noted in %s' % _rel(path))


def _coding_of(u: 'Unit') -> dict:
    files = read_coding(u)
    if not files:
        raise SystemExit('read no coding from %s (is /dev/eeprom serving %s?)' % (u.name, COD_MASTER))
    return files


def coding_apply(u: 'Unit', files: dict, model: list[dict], changes: dict) -> dict:
    """write CHANGES ({feature: value or alias}) to the unit, whose coding is FILES, save them and show what changed; the coding it has then"""
    from . import coding
    before = coding.decode(files, model)
    new = coding.encode(files, model, changes)                       # validates every name and value; raises a clear message otherwise
    changed = {b: new[b] for b in new if new[b] != files[b]}
    bn, tn = {r['name']: r for r in before}, {r['name']: r for r in coding.decode(new, model)}
    table('%s: coding to set' % u.name, ['feature', 'block', 'from', 'to'],
          [[name, bn[name]['block'], coding.show_alias(bn[name]), coding.show_alias(tn[name])] for name in changes])
    if not changed:
        good('\n%s already holds these values: nothing to write.' % u.name)
        return files
    u.confirm('This changes the coding of %s (%s).' % (u.name, ', '.join(sorted(changed))))
    backup = backup_coding(u, files)
    say('Backup of the coding as it was: %s' % _rel(backup))
    write_coding(u, files, new)
    files = _coding_of(u)
    d = coding.diff(before, coding.decode(files, model))
    table('%s: coding after the write (%d feature%s changed)' % (u.name, len(d), '' if len(d) == 1 else 's'), ['feature', 'block', 'before', 'after'],
          [[r['name'], r['block'], coding.show_alias({'alias': r['a_alias'], 'value': r['a_value']}),
            coding.show_alias({'alias': r['b_alias'], 'value': r['b_value']})] for r in d])
    if not u.emu:
        log_coding([r['name'] for r in d], backup)
    good('\nCoding of %s changed and read back.  The HMI reads its coding only when it starts: restart the unit to see the change.' % u.name)
    return files


def coding_set(target: str, assignments: list[str], yes: bool = False) -> int:
    """`cic car coding set`: FEATURE=VALUE ..."""
    from . import coding
    u = coding_unit(target)
    u.user_only(yes)
    changes: dict[str, str] = {}
    for a in assignments:
        if a.count('=') != 1 or not a.split('=', 1)[0].strip():
            raise SystemExit('expected FEATURE=VALUE (a value or an alias), got %r' % a)
        k, v = a.split('=', 1)
        changes[k.strip()] = v.strip()
    if not changes:
        raise SystemExit('nothing to set: give at least one FEATURE=VALUE')
    coding_apply(u, _coding_of(u), coding.load_model(), changes)
    return 0


def coding_session(target: str) -> int:
    """`cic car coding`: browse the coding and, where it can be written, change it.  The unit is read once, and again after a save"""
    from . import coding, coding_ui
    if not coding_ui.usable():
        raise SystemExit('The interactive session needs a terminal.  In a script: `cic car coding read` and `cic car coding set`.')
    u, model = coding_unit(target), coding.load_model()
    files = _coding_of(u)
    say('%d coding features read from %s' % (len(coding.decode(files, model)), u.name))
    while changes := coding_ui.run(files, model):
        files = coding_apply(u, files, model, changes)
        say()
    return 0


def rehearsed(iid: str) -> str | None:
    """where a pass of this installer id is recorded (P4): the results shipped with the project (car/installer/tested.txt, one line per
    version: ID DATE CHECKS), else the newest rehearsal on this computer that passed every check (car/installer/rehearse.py)"""
    shipped = os.path.join(paths.CAR_INSTALLER, 'tested.txt')
    if os.path.isfile(shipped) and any(l.split()[:1] == [iid] for l in _read(shipped).decode().splitlines() if not l.startswith('#')):
        return shipped
    found = []
    for p in glob.glob(os.path.join(paths.RUNS, 'suite', '*', 'installer', '*.json')) + glob.glob(os.path.join(paths.RUNS, 'installer', '*.json')):
        try:
            r = json.loads(_read(p))
            if r.get('installer_id') == iid and r['pass'] == r['total'] > 0:
                found.append((os.path.getmtime(p), p))
        except (OSError, ValueError, KeyError, AttributeError):
            continue
    return max(found)[1] if found else None


def _p4(iid: str, needed: bool) -> tuple[bool | None, str]:
    p = rehearsed(iid)
    return (True, 'installer id %s passed its emulator test (%s)' % (iid, _rel(p))) if p else \
        (False if needed else None, 'installer id %s has no passed emulator test, which a flash write needs: run  cic test installer' % iid)


def _differences(stage_dir: str, snap: Snapshot, status: list[str]) -> tuple[list[str], list[str]]:
    """(plugin files, hard disk files) of the stage that the unit does not have exactly so; STATUS: those of the status app"""
    plug = os.path.join(stage_dir, 'plugin')
    names = set(os.listdir(plug))
    want = {'bin/cicsup': 'cicapps/bin/cicsup', 'bin/app.sh': 'cicapps/bin/app.sh', 'bin/cicprobe': 'bin/cicprobe', 'boot.sh': 'cicapps/boot.sh', 'etc/version': 'VERSION'}
    return ([n for n in sorted(names | set(snap.plugin)) if n not in names or snap.plugin.get(n) != _read(os.path.join(plug, n))],
            [r for r, s in want.items() if snap.files.get(r, {}).get('sha256') != _sha(_read(os.path.join(stage_dir, s)))] + ['apps/status/' + n for n in status])


def _show_first(st, d: str, keys: list[str], pools: int):
    """what a first install writes, and where"""
    size = lambda rel: '%d B' % os.path.getsize(os.path.join(d, rel))
    table('Written to the flash (one short moment): one new directory, no existing file is touched', ['size', 'file'],
          [[size('plugin/' + n), '%s/APP/%s' % (st.PLUGINS, n)] for n in st.PLUGIN_FILES])
    rows = [[size(rel), '%s/%s' % (st.APPS, to)] for rel, to in (
        ('cicapps/boot.sh', 'boot.sh'), ('cicapps/bin/cicsup', 'bin/cicsup'), ('cicapps/bin/app.sh', 'bin/app.sh'), ('bin/cicprobe', 'bin/cicprobe'),
        ('cicapps/etc/cicsup.conf', 'etc/cicsup.conf'), ('VERSION', 'etc/version'), *(('apps/status/' + n,) * 2 for n in sorted(os.listdir(os.path.join(d, 'apps', 'status')))))]
    rows.append(['%d B' % (pools * st.POOL_SIZE), '%s/entropy/ (%d one-use pools for sshd)' % (st.APPS, pools)])
    for k in keys:
        p = os.path.join(paths.SSHD_BUNDLE, k)
        rows.append(['%d B' % os.path.getsize(p) if os.path.isfile(p) else 'new', '%s/%s' % (st.SSHD, k)])
    table('Written to the hard disk (uploaded to %s first; install.sh copies it from there)' % st.STAGE, ['size', 'file'], rows)
    say('\nAt every start of the CIC afterwards: the platform starts with the HMI, and with it sshd.  No app starts by itself.')


def install(apps: list[str], dry: bool, profile: str | None, target: str | None, yes: bool) -> int:
    if profile:
        if not dry or target:
            raise SystemExit('--profile works offline: use it with --dry-run and without --target')
        return _offline(profile, apps)
    u = Unit(target)
    for n in apps:
        _known(u.stage.apppkg, n)
    if not dry:
        u.user_only(yes)
    with report('cic car install ' + ' '.join(apps)) as r:
        snap = r['snap'] = Snapshot(u, keep=not dry, only=apps or None)
        if apps:
            return _install_apps(u, snap, apps, dry)
        with tempfile.TemporaryDirectory(prefix='cic-stage-') as work:
            return _install_platform(u, snap, work, dry, yes)


def _install_platform(u: Unit, snap: Snapshot, work: str, dry: bool, yes: bool) -> int:
    st = u.stage
    missing = [x for x in st.SSHD_BINS + [st.SSHD_CONFIG] if x not in snap.sshd]
    need_host, need_auth = st.HOST_KEY not in snap.sshd, st.AUTHORIZED not in snap.sshd
    pools = u.pools if snap.pools < POOLS_LOW else 0
    d = os.path.join(work, 'stage')
    with timed('building and checking the package'):
        iid = st.build(d, u.column)
        plug, hdd = _differences(d, snap, _changed(u, snap, 'status'))
    first, v = not snap.plugin, snap.version
    table('Platform', ['', 'version'], [
        ['here', 'installer id %s' % iid],
        ['on the unit', ('none' + (' (an unfinished install or an uninstall left files in %s)' % st.APPS if snap.files else '')) if first
         else 'platform %s, installer id %s, apps: %s' % (v.get('platform', '?'), v.get('installer_id', '?'), ', '.join(snap.apps) or 'none')]])
    if not first:
        if not plug and not hdd:
            good('\nThe platform is installed and is this version: nothing to do.')
            return _choose_apps(u, snap, dry, yes)
        if plug:
            table('Replaced on the flash (two short moments: our old directory is removed, the new one is written; no other file is touched)', ['size', 'file'],
                  [['%d B' % os.path.getsize(os.path.join(d, 'plugin', n)), '%s/APP/%s' % (st.PLUGINS, n)] for n in st.PLUGIN_FILES])
        table('Replaced on the hard disk (%s; settings stay)' % ('with the plugin' if plug else 'the plugin on the flash is this version: no flash write'), ['now', 'file'],
              [['differs' if r in snap.files else 'missing', '%s/%s' % (st.APPS, r)] for r in hdd])
    else:
        _show_first(st, d, missing + [st.HOST_KEY] * need_host + [st.AUTHORIZED] * need_auth, pools)
    rows = [(True, 'the Plugins tree and our files are read and verified on your computer'), (True, 'the audits of the shim and the binaries pass'),
            (bool(u.answers('CIC_TELNET_PORT')), 'telnet answers (install.sh runs in a telnet session)')]
    flash = first or bool(plug)
    kept, old = _apps_along(u, snap) if flash else ([], [])
    if kept:
        table('Apps brought to this version with it (settings and switches stay)', ['app'], [[n] for n in kept])
    rows += [(None, 'app %s stays as it is: %s.  It may not start with the new version' % (n, why)) for n, why in old]
    foreign = sorted(set(snap.plugin) - set(st.PLUGIN_FILES))
    if plug and not first:
        rows.append((not foreign, 'the plugin directory holds %s' % ('files that are not ours: ' + ', '.join(foreign) if foreign else 'only our files')))
    if flash:
        rows += [_p4(iid, not u.emu), remote_hmi(snap.coding)]
    if missing:
        rows.append(_sshd_built(missing))
    if not need_auth:
        rows.append(_key_known(u, snap))
    ok = _checks(rows)
    table('Checked by install.sh on the unit, before it asks you anything', ['check'], [[t] for t in LATER])
    if not ok:
        return _refused()
    if dry:
        return _dry(u)
    if flash and not first:
        _agree(u, yes, 'This updates the platform: it removes our old plugin directory from the flash and writes the new one, then updates the hard disk.  '
               'Your apps, their settings and their switches stay.  You are at the car and want this now.')
    else:
        u.confirm('This uploads to %s (hard disk only) and starts install.sh there, which asks you again%s.' % (st.STAGE, ' before the flash' if flash else ''))
    if need_auth:
        make_key(u.key())
    host = os.path.join(work, 'host')
    os.makedirs(host, mode=0o700)
    # install.sh updates every app it finds in the stage (app.sh: its settings stay)
    st.complete(d, iid, u.column, snap.receipt, sshd=missing, host_key=st.new_host_key(host) if need_host else None, pubkey=u.key() + '.pub' if need_auth else None,
                pools=pools, apps=kept)
    total = sum(os.path.getsize(os.path.join(r, n)) for r, _, fs in os.walk(d) for n in fs)
    with timed('upload'), u.ftp() as f, console.progress('upload', total) as step:
        n = st.upload(f, d, step)
    say('Uploaded %d files, %d B to %s: all sizes verified' % (n, total, st.STAGE))
    agreed = flash and not first
    if agreed:
        if not run_script(u, 'uninstall.sh', yes, ' --keep-hdd', agreed):
            console.error('The old plugin was not removed: see the last lines.  Do not restart the CIC before `cic car install --dry-run` shows what is there.')
            return 1
        with u.ftp() as f:                                 # your computer's copy of what is there now: the same verified files without our own
            st.put_files(f, [('%s/%s' % (st.STAGE, st.RECEIPT), ''.join(l for l in snap.receipt.splitlines(True) if l.startswith('#') or not l.split(' ', 2)[2].startswith('APP/')).encode(), 0o644)])
    if flash and not (agreed and 'DISABLE' in snap.files):
        # uninstall.sh stopped the platform with the kill switch (also one of an update that stopped half way): off again before install.sh,
        # whose sync puts it on the disk.  Deleted after it, a restart within seconds brought it back (emulator, 2026-12-23)
        with u.ftp() as f:
            if any(n == 'DISABLE' for _, _, n in st.ls(f, st.APPS)):
                f.delete(st.APPS + '/DISABLE')
    done = run_script(u, 'install.sh', yes, agreed=agreed)
    if kept:
        _tidy(u, kept)
    if not done:
        console.error('install.sh did not finish: see its last lines.  Do not restart the CIC before `cic car install --dry-run` shows what is there.'
                      + ('  The old plugin is removed already: run `cic car install` again to finish the update.' if agreed else ''))
        return 1
    with u.ftp() as f:
        got = dict(st.ls_tree(f, st.PLUGINS + '/APP'))
    if got != {n: os.path.getsize(os.path.join(d, 'plugin', n)) for n in st.PLUGIN_FILES}:
        console.error('The plugin directory is not as expected (%s): run  cic car uninstall  before you restart the CIC.' % got)
        return 1
    if agreed:
        good('\nUpdated.  Restart the CIC yourself, once.  Your apps and their settings are as before.')
        if 'DISABLE' in snap.files:
            warn('The kill switch for everything was on before and still is: nothing of the platform starts until you switch it off.')
        return 0
    if not flash:
        good('\nUpdated on the hard disk; the flash was not written.  ' + ('Restart the CIC yourself, once.' if 'bin/cicsup' in hdd else 'No restart is needed.'))
        return 0
    good('\nInstalled.  Restart the CIC yourself.  Then CD/Multimedia -> Apps shows the platform\'s state, and `cic car install` offers the other apps.')
    return 0


def _apps_along(u: Unit, snap: Snapshot) -> tuple[list[str], list[tuple[str, str]]]:
    """(installed apps that come with a new platform, [(installed app that stays as it is, why)]); the status app is part of the platform"""
    pkg, kept, old = u.stage.apppkg, [], []
    for n in snap.apps:
        if n in pkg.REQUIRED:
            continue
        why = 'it is not one of this project' if n not in pkg.all_apps() else pkg.why_left_out(n, u.column)
        if why:
            old.append((n, why))
        elif _app_state(u, snap, n)[0] == 'update':
            kept.append(n)
    return kept, old


def _agree(u: Unit, yes: bool, what: str):
    """the two questions of a flash write, asked once for the whole update"""
    u.user_only(yes)
    say('\n' + what)
    for word, text in (('UPDATE', ''), ('POWER', 'Stable power: engine running or a charger on the battery, until this is done.')):
        if text:
            say(text)
        if not yes and console.ask('Type %s to continue, anything else stops: ' % word) != word:
            raise SystemExit('Not confirmed.  ' + UNCHANGED)


def _tidy(u: Unit, kept: list[str]):
    """after install.sh: the uploaded copies of the apps go (Android Auto's hold a key), and everything is on the disk before the restart"""
    st = u.stage
    with u.ftp() as f:
        for app in kept:
            base = '%s/apps/%s' % (st.STAGE, app)
            for rel, _ in st.ls_tree(f, base):
                f.delete('%s/%s' % (base, rel))
            for sub in sorted({os.path.dirname(d) for d, _, _ in st.apppkg.files(app, u.column) if '/' in d}, reverse=True):
                f.rmd('%s/%s' % (base, sub))
            f.rmd(base)
    s = u.telnet()
    try:
        s.send('/bin/sync; echo CICCAR_""END\r')
        s.expect('CICCAR_END', 60)
    finally:
        s.close()


def _sshd_built(files: list[str]) -> tuple[bool, str]:
    lack = [x for x in files if not os.path.isfile(os.path.join(paths.SSHD_BUNDLE, x))]
    return not lack, 'sshd is not built here: run  sh car/installer/build-sshd.sh' if lack else 'sshd is built'


def _key_known(u: Unit, snap: Snapshot) -> tuple[bool | None, str]:
    try:
        mine = u.stage.public_key(u.key() + '.pub').split()[1]
    except (OSError, SystemExit):
        return None, 'no public key at %s.pub: cannot tell whether the unit accepts your key' % u.key()
    if mine in snap.authorized:
        return True, 'the unit already accepts your ssh key'
    return None, 'the unit\'s authorized_keys (kept as it is) does not hold your key %s.pub: ssh will not work' % u.key()


def make_key(key: str):
    if not os.path.exists(key):
        os.makedirs(os.path.dirname(key), exist_ok=True)
        subprocess.run(['ssh-keygen', '-q', '-t', 'ed25519', '-N', '', '-C', 'cic', '-f', key], check=True)
        say('New ssh key for the unit: %s' % key)
    if not os.path.exists(key + '.pub'):
        raise SystemExit('%s.pub is missing (ssh-keygen -y -f KEY > KEY.pub makes it)' % key)


# ---- apps
def _known(pkg, name: str):
    if name not in pkg.all_apps():
        raise SystemExit('No app %r here; there are: %s' % (name, ', '.join(pkg.all_apps())))


def differing(ours: dict, theirs: dict | None, sizes: dict[str, int]) -> list[str]:
    """the files that make the installed app another version.  OURS, THEIRS: of the VERSION files (apppkg.read_version; None: installed before
    there were any); SIZES: of the files on the unit"""
    if theirs is None:
        return ['no VERSION file: an earlier installer put it there']
    return [n for n in sorted(set(ours) | set(theirs)) if ours.get(n) != theirs.get(n) or sizes.get(n) != ours[n][0]]


def _changed(u: Unit, snap: Snapshot, name: str) -> list[str]:
    pkg, base = u.stage.apppkg, 'apps/%s/' % name
    if name not in snap.apps:
        return [dest for dest, _, _ in pkg.files(name, u.column)]
    if snap.shipped[name] is None and name in pkg.REQUIRED:
        return [pkg.VERSION]
    ours = pkg.read_version(pkg.package(name, u.column)[-1][2])
    return differing(ours, snap.shipped[name], {r[len(base):]: x['size'] for r, x in snap.files.items() if r.startswith(base)})


def _app_state(u: Unit, snap: Snapshot, name: str) -> tuple[str, str]:
    """(same | update | new | left-out, words)"""
    why = u.stage.apppkg.why_left_out(name, u.column)
    if why:
        return 'left-out', 'cannot be installed: ' + why
    if name not in snap.apps:
        return 'new', 'not installed'
    diff = _changed(u, snap, name)
    return ('update', 'installed, another version (%s)' % ', '.join(diff)) if diff else ('same', 'installed, this version')


def _app_conf(files) -> bytes:
    return next(_read(src) for dest, _, src in files if dest == 'app.conf')


def _choose_apps(u: Unit, snap: Snapshot, dry: bool, yes: bool) -> int:
    table('Apps', ['app', 'state'], [[n, _app_state(u, snap, n)[1]] for n in u.stage.apppkg.all_apps()])
    if dry or yes or not sys.stdin.isatty():
        say('Install or update one:  cic car install NAME')
        return 0
    names = console.ask('Which ones to install or update (names, Enter = none)? ').replace(',', ' ').split()
    return _install_apps(u, snap, names, False) if names else 0


def _install_apps(u: Unit, snap: Snapshot, names: list[str], dry: bool) -> int:
    pkg, st = u.stage.apppkg, u.stage
    for n in names:
        _known(pkg, n)
    states = {n: _app_state(u, snap, n) for n in names}
    table('Apps', ['app', 'state'], [[n, words] for n, (_, words) in states.items()])
    if not snap.plugin:
        console.error('The platform is not installed yet: `cic car install` without a name first, then your restart of the CIC, then the apps.  ' + UNCHANGED)
        return 1
    if any(s == 'left-out' for s, _ in states.values()):
        console.error(UNCHANGED)
        return 1
    todo = [n for n, (s, _) in states.items() if s != 'same']
    if not todo:
        good('\nNothing to do.')
        return 0
    with timed('connecting over ssh'):
        ok, words, slots = u.ready_for_apps()
    total = len(set(snap.apps) | set(todo))
    tool = snap.files.get('bin/app.sh', {}).get('sha256') == _sha(_read(os.path.join(paths.CAR_PLATFORM, 'app.sh')))
    rows = [(ok, words), (tool, 'the unit installs apps the way this version does' if tool else
             'the platform on the unit (%s) installs apps another way: run  cic car install  without a name first, then this again' % snap.version.get('platform', '?'))] + ([(total <= slots, '%d apps with these, the platform has room for %d' % (total, slots))] if ok else [])
    for n in todo:
        table('%s, written to %s/apps/%s (hard disk, no flash write)' % (n, st.APPS, n), ['size', 'file'],
              [['%d B' % (os.path.getsize(src) if src else 0), dest] for dest, _, src in pkg.files(n, u.column)])
    if not _checks(rows):
        return _refused()
    if dry:
        return _dry(u)
    u.confirm()
    for n in todo:
        with timed('%s: building the package' % n):
            data = pkg.tar_stream(n, u.column)
        try:
            with timed('%s: upload' % n), console.progress('upload %s' % n, len(data)) as step:
                why = st.send_app(n, u.tc, data, step)
            if why:
                console.error('%s: %s.  %s' % (n, why, 'Nothing was installed.'))
                return 1
            say('\n%s uploaded to %s: %d B' % (n, st.APP_STAGE, len(data)))
            head('app.sh install %s on %s' % (n, u.name))
            with timed('%s: app.sh' % n):
                done = st.install_app(n, u.tc, _unit_text)
        finally:
            st.drop_upload(n, u.tc)
        if not done:
            console.error('%s was not installed: see above.' % n)
            return 1
        good('%s is installed.  Open it on the CIC: CD/Multimedia -> Apps.' % n)
        if _kv(_app_conf(pkg.files(n, u.column))).get('start', '').strip() == 'boot':
            say('It can start with the CIC.  Only you switch that on, in the status app on the CIC (Apps -> Status).')
    return 0


# ---- offline, against a profile's files
def _offline(name: str, apps: list[str]) -> int:
    d = paths.profile_dir(name)
    if not os.path.isfile(os.path.join(d, 'profile.json')):
        raise SystemExit('No profile %s (cic firmware list)' % name)
    st = _stage()
    for n in apps:
        _known(st.apppkg, n)
    prof = json.loads(_read(os.path.join(d, 'profile.json')))
    say('Offline: the files of profile %s.  No unit is contacted.' % name)
    with tempfile.TemporaryDirectory(prefix='cic-stage-') as work:
        s = os.path.join(work, 'stage')
        iid = st.build(s, 'car')
        table('Platform', ['', 'version'], [['here', 'installer id %s' % iid]])
        _show_first(st, s, st.SSHD_BINS + [st.SSHD_CONFIG, st.HOST_KEY, st.AUTHORIZED], POOLS)
    tree = os.path.join(paths.ROOT, prof['firmware']['efs'], 'Hmi/data/ro/Plugins')
    dirs = sorted(os.listdir(tree)) if os.path.isdir(tree) else []
    elf, own = os.path.join(paths.profile_data(name), 'HmiMain.elf'), os.path.join(d, 'coding', 'HMI')
    hmi = st.hmimap.known(elf) if os.path.isfile(elf) else None
    rows = [(bool(dirs) and 'APP' not in dirs, 'the Plugins tree of the profile: %s' % (', '.join(dirs) or 'not there')),
            (bool(hmi), 'its HMI is a version this installer knows%s (the same check install.sh makes on the unit)' % (': ' + hmi if hmi else '')),
            remote_hmi(_read(own)) if os.path.isfile(own) else (None, 'REMOTE_HMI coding: the profile holds no coding read from a car, so it says nothing about yours'),
            (True, 'the audits of the shim and the binaries pass'), _p4(iid, True), _sshd_built(st.SSHD_BINS + [st.SSHD_CONFIG])]
    for n in apps:
        why = st.apppkg.why_left_out(n, 'car')
        rows.append((not why, 'app %s: %s (over ssh, once the platform runs)' % (n, why or '%d files' % len(st.apppkg.files(n, 'car')))))
    ok = _checks(rows)
    table('Needs the unit (`cic car install --dry-run` without --profile, then install.sh itself)', ['check'],
          [[t] for t in ('what of ours is on it, its sshd and ssh keys', 'the backup of its own Plugins tree', 'telnet and FTP answer') + LATER])
    return 0 if ok else _refused()


# ---------------------------------------------------------------- uninstall
def uninstall(app: str | None, dry: bool, target: str | None, yes: bool) -> int:
    u = Unit(target)
    if not dry:
        u.user_only(yes)
    with report('cic car uninstall ' + (app or '')) as r:
        snap = r['snap'] = Snapshot(u, keep=not dry, only=[app] if app else None)
        return _uninstall_app(u, snap, app, dry) if app else _uninstall_platform(u, snap, dry, yes)


def _uninstall_app(u: Unit, snap: Snapshot, app: str, dry: bool) -> int:
    if app not in snap.apps:
        good('\n%s is not installed (installed: %s): nothing to do.' % (app, ', '.join(snap.apps) or 'none'))
        return 0
    table('Removed from the hard disk (no flash write)', ['what', 'where'], [['%s with its settings%s' % (app, ' (no copy of ' + ', '.join(snap.big) + ')' if snap.big else ''), '%s/apps/%s' % (u.stage.APPS, app)]])
    state = u.ssh_state()
    if not _checks([(state == 'ok', {'ok': 'ssh works', 'none': 'no sshd answers: remove the app on the CIC instead, Apps -> Status',
                                     'refused': 'sshd does not accept your key: remove the app on the CIC instead, Apps -> Status'}[state])]):
        return _refused()
    if dry:
        return _dry(u)
    u.confirm()
    head('app.sh uninstall %s on %s' % (app, u.name))
    with timed('app.sh'):
        done = u.stage.uninstall_app(app, u.tc, _unit_text)
    if not done:
        console.error('%s was not removed: see above.' % app)
        return 1
    good('%s is removed.' % app)
    return 0


def _uninstall_platform(u: Unit, snap: Snapshot, dry: bool, yes: bool) -> int:
    st = u.stage
    if not snap.plugin and not snap.files:
        good('\nThe platform is not installed: nothing to do.')
        return 0
    rows = [['flash (one short moment)', '%s/APP/%s' % (st.PLUGINS, n)] for n in sorted(snap.plugin)]
    if snap.files:
        rows.append(['hard disk', '%s with the apps %s and their settings (the snapshot has a copy of the settings%s)' % (
            st.APPS, ', '.join(snap.apps) or '(none)', ', but not of ' + ', '.join(snap.big) if snap.big else '')])
    table('Removed', ['from', 'what'], rows)
    say('\nStays: %s (sshd; nothing starts it any more) and %s' % (st.SSHD, st.STAGE))
    foreign = sorted(set(snap.plugin) - set(st.PLUGIN_FILES))
    if not _checks([(not foreign, 'the plugin directory holds %s' % ('files that are not ours: ' + ', '.join(foreign) if foreign else 'only our files')),
                    (bool(u.answers('CIC_TELNET_PORT')), 'telnet answers (uninstall.sh runs in a telnet session)')]):
        return _refused()
    if dry:
        return _dry(u)
    u.confirm('This starts uninstall.sh on the unit, which asks you again before the flash.')
    with u.ftp() as f:
        st.upload_uninstaller(f, snap.receipt)
    if not run_script(u, 'uninstall.sh', yes):
        console.error('uninstall.sh did not finish: see its last lines.')
        return 1
    good('\nRemoved.  Restart the CIC yourself; the HMI then starts as before the install.')
    return 0


# ---------------------------------------------------------------- ssh without the platform
def ssh(target: str | None) -> int:
    """sshd on the hard disk, started for this session as car/tools/SSH-HANDOFF.md documents; no flash, no boot hook"""
    u = Unit(target)
    st = u.stage
    with u.ftp() as f:
        have = dict(st.ls_tree(f, st.SSHD))
        platform = bool(st.ls(f, st.PLUGINS + '/APP') and st.ls(f, st.APPS + '/bin'))
        pools = count_pools(st, f)
        sup = _kv(st.get(f, '/dev/shmem/cicsup.state'))
    state = u.ssh_state()
    if state == 'refused':
        console.error('sshd runs, but it does not accept your key %s.  Its list of keys is kept as it is.  %s' % (u.key(), UNCHANGED))
        return 1
    if state == 'ok' or (platform and sup.get('ssh') == 'on'):
        if state == 'ok':
            good('sshd already runs and accepts your key.')
        else:
            warn('The platform starts sshd by itself; now it says: %s' % sup.get('sshd', '?'))
        if platform:
            say('%d one-use entropy pools left (one per start of the CIC)' % pools)
            if pools < POOLS_LOW:
                u.confirm('That is low: this uploads %d new ones (hard disk).' % u.pools)
                with u.ftp() as f, console.progress('upload', u.pools * st.POOL_SIZE) as step:
                    st.refill(f, u.pools, step)
                good('%d pools uploaded.%s' % (u.pools, '' if state == 'ok' else '  The platform takes them within 10 minutes, or at the next start of the CIC.'))
        return 0 if state == 'ok' else 1
    missing = [x for x in st.SSHD_BINS + [st.SSHD_CONFIG] if x not in have]
    built, words = _sshd_built(missing)
    if not built:
        raise SystemExit('%s.  %s' % (words, UNCHANGED))
    once = st.SSHD + '/entropy-pool-once.bin'
    table('Written to %s (hard disk, no flash write); what is there already is kept' % st.SSHD, ['file'],
          [[x] for x in missing + [k for k in (st.HOST_KEY, st.AUTHORIZED) if k not in have] + ['entropy-pool-once.bin (one-use, fresh)']])
    u.confirm('Then sshd is started, for this session of the CIC.')
    make_key(u.key())
    todo = [('%s/%s' % (st.SSHD, x), _read(os.path.join(paths.SSHD_BUNDLE, x)), 0o600 if x == st.SSHD_CONFIG else 0o755) for x in missing]
    if st.AUTHORIZED not in have:
        todo.append((st.SSHD + '/' + st.AUTHORIZED, st.public_key(u.key() + '.pub').encode(), 0o600))
    if st.HOST_KEY not in have:
        with tempfile.TemporaryDirectory(prefix='cic-host-') as t:
            hk = st.new_host_key(t)
            todo += [(st.SSHD + '/' + st.HOST_KEY, _read(hk), 0o600), (st.SSHD + '/' + st.HOST_KEY + '.pub', _read(hk + '.pub'), 0o644)]
    todo.append((once, os.urandom(1 << 20), 0o600))
    with u.ftp() as f, console.progress('upload', sum(len(b) for _, b, _ in todo)) as step:
        st.mkd_tree(f, [st.SSHD] + ['%s/%s' % (st.SSHD, x) for x in ('sbin', 'libexec', 'bin', 'etc', 'empty')])
        f.sendcmd('SITE CHMOD 755 %s/empty' % st.SSHD)               # sshd's privilege separation directory
        st.put_files(f, todo, step)
    say('Uploaded %d files: all sizes verified' % len(todo))
    s = u.telnet()
    try:
        def run(cmd: str, secs: float) -> str:
            ok, why = u.c.guard(cmd, allow_write=True)
            if not ok:
                raise SystemExit(why)
            s.send('%s echo CICCAR_""END\r' % (cmd if cmd.endswith('&') else cmd + ';'))
            return s.expect(r'CICCAR_END', secs)[0]
        # entropy first: the unit has no random device, sshd takes its entropy from this helper.  sshd checks its configuration when it starts
        run('%s/bin/entropy-pool %s > /tmp/egd.log &' % (st.SSHD, once), 20)
        for _ in range(10):
            if 'EGD ready' in run('/bin/cat /tmp/egd.log', 20):
                break
            time.sleep(1)
        else:
            raise SystemExit('The entropy helper did not start (/tmp/egd.log on the unit): sshd was not started.')
        text = run('%s/sbin/sshd -f %s/%s' % (st.SSHD, st.SSHD, st.SSHD_CONFIG), 60)
        s.send('exit\r')
    finally:
        s.close()
    if u.ssh_state() != 'ok':
        console.error('sshd was started but does not let us in.  It said: %s' % ' '.join(console.plain(text).split())[-300:])
        return 1
    good('sshd runs:  ssh -i %s -p %s root@%s' % (u.key(), u.tc['CIC_SSH_PORT'], u.tc['CIC_HOST']))
    say('It is gone after a restart of the CIC (run `cic car ssh` again); with the platform installed it starts by itself.')
    return 0


# ---------------------------------------------------------------- dump, rescue
def dump(directory: str | None, target: str | None) -> int:
    """the files and flash partitions a profile is made from; the unit is only read"""
    u = Unit(target)
    d = os.path.abspath(directory or os.path.join(paths.RUNS if u.emu else paths.PRIVATE, 'car-dumps', time.strftime('%Y%m%d-%H%M%S')))
    if os.path.isdir(d) and os.listdir(d):
        raise SystemExit('%s is not empty: name a new directory' % d)
    os.makedirs(d, mode=0o700, exist_ok=True)
    needs, state = firmware.Needs(paths.profile_dir(firmware.TEMPLATE)), u.ssh_state()
    head('Reading %s over %s (nothing is written on it)' % (u.name, 'ssh' if state == 'ok' else 'FTP: %s' % ('no sshd answers' if state == 'none' else 'sshd does not accept your key')))
    with console.progress('read', needs.total_bytes()) as step:
        if state == 'ok':
            problems = firmware.pull_ssh(d, u.c, say, step)
        else:
            with u.ftp() as f:
                problems = firmware.pull_ftp(d, f, u.stage, say, step)
    lacking, found = firmware.check_dump(d, needs)
    named = {p.split(': ')[0] for p in problems}
    if problems or lacking:
        table('Left out', ['what'], [[x] for x in problems + [l for l in lacking if l.removeprefix('missing ') not in named]])
    say('\n%s: %.0f MB of what a profile needs' % (d, found / 1e6))
    if state != 'ok':
        warn('FTP cannot read the flash partitions.  `cic car ssh` brings sshd up without a flash write; then run `cic car dump` again.')
    if lacking:
        console.error('No profile can be made from this dump: it is not complete.')
        return 1
    good('Next:  cic firmware import %s --name %s' % (d, 'mycar'))
    return 0


def rescue(check: bool, target: str | None) -> int:
    u = Unit(target)
    if not check:
        u.user_only()
    # --restarts 1: P2 wants the time from a restart to the login
    p = subprocess.Popen([sys.executable, '-u', os.path.join(paths.CAR_INSTALLER, 'rescue.py')] + (['--check', '--restarts', '1'] if check else []),
                         stdout=subprocess.PIPE, text=True, errors='replace', env=dict(os.environ, CIC_TARGET=u.tc['CIC_TARGET']))
    for l in p.stdout:                                     # it asks for REMOVE itself, on this terminal
        say(l.rstrip('\n'))
    return p.wait()
