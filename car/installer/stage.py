"""stage.py -- the computer's side of the app platform's installer, used by `cic car` (emulator/cic/car.py); no command of its own.
Builds the stage directory (the platform: shim plugin, supervisor, app.sh, sshd, the status app), backs up the unit's Plugins tree, uploads
over FTP exactly the car-verified way (car/tools/SSH-HANDOFF.md): active mode, MKD per level, STOR to final paths, SITE CHMOD, size check
by LIST; and installs or removes one app over one ssh connection.  Credentials come from the target's env file at run time (car/tools/cictarget.py) and are
never printed.  Every ssh command passes car/tools/connect.py's guard first.

The stage's VERSION (car/platform/VERSION + installer_id = sha256 of the stage's program files + the shim's sha256) is installed as
/mnt/hbuser/cicapps/etc/version; the rehearsal and the car print the same installer_id for the same build (P4: the rehearsed installer is
the one used).  Nothing here prints: the functions return what `cic car` shows, or report through a function passed in (step(bytes, name): progress;
say(text): output of the unit).  Keys are referred to by path, pools by count.  Local pool files and the private host key are
deleted after a verified upload (one-use: no second copy may exist).  stdlib only."""
import argparse, atexit, ftplib, hashlib, io, os, re, shutil, socket, struct, subprocess, sys, tempfile, time
HERE = os.path.dirname(os.path.abspath(__file__))
_d = HERE
while not os.path.isfile(os.path.join(_d, 'emulator', 'paths.py')):
    _d = os.path.dirname(_d)
sys.path.insert(0, os.path.join(_d, 'emulator')); import paths
sys.path.insert(0, paths.CAR_TOOLS); import cictarget
sys.path.insert(0, paths.CAR_PLATFORM); import apppkg
STAGE = '/mnt/hbuser/cicapps-stage'
SSHD = '/mnt/hbuser/openssh'
SSHD_BINS = ['sbin/sshd', 'libexec/sshd-session', 'libexec/sshd-auth', 'bin/entropy-pool']
SSHD_CONFIG, HOST_KEY, AUTHORIZED = 'etc/sshd_config', 'etc/ssh_host_ed25519_key', 'etc/authorized_keys'      # below SSHD
EXEC = {'bin/cicprobe', 'cicapps/bin/cicsup', 'plugin/CicApps.so'} | {'openssh/' + b for b in SSHD_BINS}
PLATFORM = paths.CAR_PLATFORM
APPS = '/mnt/hbuser/cicapps'; APP_STAGE = STAGE + '/apps'
PLUGINS = '/mnt/EFS_RO/Hmi/data/ro/Plugins'
PLUGIN_FILES = ('CicApps.manifest', 'CicApps.xml', 'CicApps.so')
RECEIPT = 'plugins-backup.txt'
POOL_SIZE = 65536
P1_REF = os.path.join(paths.LOCAL_PROFILE, 'HmiMain.elf')      # the analysed HmiMain of the profile (CIC_PROFILE, default f13-us)
NOT_PROGRAM = ('keys/', 'entropy/', 'p1/', 'openssh/')        # user-specific or one-use: not part of the installer id

# ---------------------------------------------------------------- FTP
class FTP(ftplib.FTP):
    advertise = None
    def makeport(self):
        sock = socket.create_server(('', 0), family=self.af, backlog=1)
        port = sock.getsockname()[1]; host = self.advertise or self.sock.getsockname()[0]
        self.sendport(host, port)
        if self.timeout is not None: sock.settimeout(self.timeout)
        return sock

def connect(a, attempts=6):
    """an FTP session; a: host, ftp_port, advertise (the address sent in PORT; None: your computer's own)"""
    tc, why = cictarget.config(), ''
    for i in range(attempts):
        if i: time.sleep(4)
        try:
            f = FTP(encoding='latin-1'); f.advertise = a.advertise; f.connect(a.host, a.ftp_port, timeout=30); f.login(tc['CIC_USER'], tc['CIC_PASS'])
            f.set_pasv(False); f.voidcmd('TYPE I'); return f          # ACTIVE: the unit's PASV address is unroutable
        except (OSError, EOFError, ftplib.Error) as e:
            why = e.strerror if isinstance(e, OSError) and e.strerror else type(e).__name__
    raise SystemExit('no FTP connection to %s:%s (%s).  Is the cable in and the ignition on?%s' % (a.host, a.ftp_port, why, '' if sys.platform != 'darwin' else
                     '  "No route to host" while other programs reach the unit: macOS keeps this terminal off the local network (System Settings, Privacy & Security, Local Network)'))

def ftp(tc):
    if not tc.get('CIC_USER') or not tc.get('CIC_PASS'): raise SystemExit('no login configured (copy car/tools/cic.env.example to car/tools/cic.env and fill it in)')
    return connect(argparse.Namespace(host=tc['CIC_HOST'], ftp_port=int(tc['CIC_FTP_PORT']), advertise=tc.get('CIC_FTP_ADVERTISE')))

# "-rw-r--r--  1 root  8577 Dec 17 00:02 name": this ftpd prints no group column (car/tools/SSH-HANDOFF.md 3); one is accepted
LIST_RX = re.compile(r'(\S)\S*\s+\d+\s+\S+\s+(?:\S+\s+)?(\d+)\s+[A-Z][a-z]{2}\s+\d+\s+[\d:]+\s(.+)$')

def ls(f, path):
    """[(type letter, size, name)] of a directory; a line that cannot be read is ('?', 0, line); [] when it does not exist"""
    out = []
    try: f.retrlines('LIST %s' % path, out.append)
    except ftplib.error_perm as e:
        if 'no such file' in str(e).lower(): return []
        raise
    res = []
    for l in out:
        m = LIST_RX.match(l)
        if m and m.group(3) not in ('.', '..'): res.append((m.group(1), int(m.group(2)), m.group(3)))
        elif not m and l.strip() and not l.startswith('total '): res.append(('?', 0, l))
    return res

def ls_tree(f, path, rel='', odd=None, skip=()):
    """[(relpath, size)] of every regular file under PATH; a link or an unreadable entry stops with an error, or is added to ODD when given;
    SKIP: relative paths left out"""
    res = []
    for kind, size, name in ls(f, path + ('/' + rel if rel else '')):
        r = (rel + '/' if rel else '') + name
        if r in skip: continue
        if '/' not in name and kind == 'd' and name != '..': res += ls_tree(f, path, r, odd, skip)
        elif '/' not in name and kind == '-': res.append((r, size))
        elif odd is not None: odd.append(r)
        else: raise SystemExit('%s/%s is neither a file nor a directory: stopped, nothing was changed' % (path, r[:80]))
    return res

def get(f, path):
    """the bytes of a file, None when it does not exist or FTP cannot read it"""
    b = io.BytesIO()
    try: f.retrbinary('RETR %s' % path, b.write)
    except ftplib.error_perm: return None
    return b.getvalue()

def mkd_tree(f, remote_dirs):
    for d in remote_dirs:
        try: f.mkd(d)
        except ftplib.error_perm as e:
            if 'exist' not in str(e).lower(): raise

def put_files(f, files, step=lambda n, name=None: None):
    """[(remote path, bytes, mode)] uploaded, modes set, sizes checked"""
    for path, data, mode in files:
        f.storbinary('STOR %s' % path, io.BytesIO(data)); f.sendcmd('SITE CHMOD %o %s' % (mode, path)); step(len(data), path)
    bad = []
    for d in sorted({os.path.dirname(p) for p, _, _ in files}):
        got = {n: s for _, s, n in ls(f, d)}
        bad += ['%s: %s B on the unit, %d on your computer' % (p, got.get(os.path.basename(p)), len(b)) for p, b, _ in files
                if os.path.dirname(p) == d and got.get(os.path.basename(p)) != len(b)]
    if bad: raise SystemExit('upload FAILED (sizes differ):\n  ' + '\n  '.join(bad))

# ---------------------------------------------------------------- the backup of the Plugins tree
def fnv64(data):
    h = 0xcbf29ce484222325
    for c in data: h = ((h ^ c) * 0x100000001b3) & 0xffffffffffffffff
    return '%016x' % h

def backup(f, d):
    """the whole Plugins tree into D/Plugins (FTP GET; the unit is only read), verified; returns (the receipt text for the stage, files, bytes)"""
    files = ls_tree(f, PLUGINS)
    if not files: raise SystemExit('backup: no file listed in %s: stopped, nothing was changed' % PLUGINS)
    for rel, sz in files:
        p = os.path.join(d, 'Plugins', rel); os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, 'wb') as fh: f.retrbinary('RETR %s/%s' % (PLUGINS, rel), fh.write)
    rows, bad, sums, total = [], [], [], 0
    for rel, sz in files:          # read back from your computer's disk: the copy is readable and complete
        with open(os.path.join(d, 'Plugins', rel), 'rb') as fh: data = fh.read()
        total += len(data)
        if len(data) != sz: bad.append('%s: %d B on your computer, %d B listed on the unit' % (rel, len(data), sz))
        rows.append('%s %d %s' % (fnv64(data), len(data), rel)); sums.append('%s  Plugins/%s\n' % (hashlib.sha256(data).hexdigest(), rel))
    if bad: raise SystemExit('backup FAILED, nothing was changed on the unit:\n  ' + '\n  '.join(bad))
    where = os.path.relpath(d, paths.ROOT)
    receipt = ('# %s -- `cic car`: your computer\'s copy of %s (FNV-1a 64, size, path), read back from your computer\'s disk\n'
               '# mac %s  %s  %d files %d B\n# count %d\n' % (RECEIPT, PLUGINS, where, time.strftime('%Y-%m-%d %H:%M:%S'), len(rows), total, len(rows))
               + '\n'.join(rows) + '\n')
    with open(os.path.join(d, RECEIPT), 'w') as fh: fh.write(receipt)
    with open(os.path.join(d, 'SHA256SUMS'), 'w') as fh: fh.write(''.join(sums))
    return receipt, len(rows), total

# ---------------------------------------------------------------- the stage directory
def installer_id(d):
    """sha256 (12 hex) of the stage's program files: payload scripts, plugin, binaries, cicapps/, apps/ (not keys, pools, P1, sshd)"""
    h = hashlib.sha256()
    for r, _, fs in sorted(os.walk(d)):
        for fn in sorted(fs):
            rel = os.path.relpath(os.path.join(r, fn), d)
            if rel in ('MANIFEST', 'VERSION', RECEIPT) or rel.startswith(NOT_PROGRAM): continue
            with open(os.path.join(r, fn), 'rb') as fh: h.update(rel.encode() + b'\0'); h.update(fh.read())
    return h.hexdigest()[:12]

def p1_windows(elf):
    """P1: "VADDR LEN FNV" of three 1 MiB windows of an HmiMain's text segment (start, middle, end); the unit hashes the same windows of the
    RUNNING HmiMain via /proc/PID/as (read-only)"""
    with open(elf, 'rb') as fh: data = fh.read()
    phoff, = struct.unpack_from('<I', data, 28); es, n = struct.unpack_from('<HH', data, 42)
    text = [struct.unpack_from('<8I', data, phoff + i * es) for i in range(n)]
    text = [p for p in text if p[0] == 1 and p[6] & 1][0]          # PT_LOAD, executable
    off, va, fsz = text[1], text[2], text[4]; W = 1 << 20
    return ['0x%x %d %s' % (va + o, W, fnv64(data[off + o: off + o + W])) for o in (0, (fsz // 2) & ~0xfff, fsz - W)]

def public_key(path):
    with open(path) as fh: k = fh.read().strip()
    if '\n' in k or not k.startswith('ssh-ed25519 ') or 'PRIVATE' in k: raise SystemExit('%s: expected one ssh-ed25519 public key line (this sshd knows no other type)' % path)
    return k + '\n'

def new_host_key(d):
    """a fresh ed25519 host key pair in directory D -> path of the private key"""
    p = os.path.join(d, 'ssh_host_ed25519_key')
    subprocess.run(['ssh-keygen', '-q', '-t', 'ed25519', '-N', '', '-C', 'cic-host', '-f', p], check=True)
    return p

def put_app(d, name, tgt):
    """app NAME as it is installed, into D/apps/NAME"""
    a = os.path.join(d, 'apps', name); os.makedirs(a)
    for dest, mode, data in apppkg.package(name, tgt):
        with open(os.path.join(a, dest), 'wb') as fh: fh.write(data)
        os.chmod(os.path.join(a, dest), mode)

def build(d, tgt):
    """the program part of the stage directory D (new) for files.txt column TGT (unit|car), audited: the platform and the status app.
    Returns the installer id.  complete() adds the rest before the upload"""
    os.makedirs(d); os.chmod(d, 0o700)
    P, B = os.path.join(HERE, 'payload'), os.path.join(PLATFORM, 'build')
    def put(src, rel, mode=0o644):
        dst = os.path.join(d, rel); os.makedirs(os.path.dirname(dst), exist_ok=True); shutil.copyfile(src, dst); os.chmod(dst, mode)
    for x in ('CicApps.so', 'CicApps.sha256', 'cicsup', 'cicprobe'):
        if not os.path.isfile(os.path.join(B, x)): raise SystemExit('car/platform/build/%s is missing: build the platform first (sh car/platform/build.sh)' % x)
    for s in ('install.sh', 'uninstall.sh', 'verify.sh', 'lib.sh'): put(os.path.join(P, s), s)
    put(os.path.join(B, 'cicprobe'), 'bin/cicprobe', 0o755)
    for s in ('CicApps.manifest', 'CicApps.xml'): put(os.path.join(PLATFORM, s), 'plugin/' + s)
    for cmd in ([sys.executable, '-I', os.path.join(PLATFORM, 'audit_helpers.py'), *(os.path.join(B, x) for x in ('CicApps.so', 'cicsup', 'cicprobe'))],
                [sys.executable, '-I', os.path.join(PLATFORM, 'audit_shim.py')]):      # the shim that ships must be the audited one (its recorded sha256)
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode: raise SystemExit('audit failed, nothing staged (%s):\n%s' % (os.path.basename(cmd[2]), '\n'.join(l for l in r.stdout.splitlines() if l.startswith(('FAIL', 'AUDIT')))))
    put(os.path.join(B, 'CicApps.so'), 'plugin/CicApps.so', 0o755)
    put(os.path.join(PLATFORM, 'boot.sh'), 'cicapps/boot.sh'); put(os.path.join(PLATFORM, 'cicsup.conf'), 'cicapps/etc/cicsup.conf')
    put(os.path.join(B, 'cicsup'), 'cicapps/bin/cicsup', 0o755); put(os.path.join(PLATFORM, 'app.sh'), 'cicapps/bin/app.sh')
    put_app(d, 'status', tgt)                                              # the first install's only app (G2)
    os.makedirs(os.path.join(d, 'p1'))
    with open(os.path.join(d, 'p1', 'HmiMain.text'), 'w') as fh: fh.write('\n'.join(p1_windows(P1_REF)) + '\n')
    iid = installer_id(d)
    with open(os.path.join(PLATFORM, 'VERSION')) as fh: ver = [l.strip() for l in fh if '=' in l and not l.startswith('#')]
    with open(os.path.join(B, 'CicApps.sha256')) as fh: ver += ['installer_id=' + iid, 'shim_sha256=' + fh.read().split()[0], 'installed_by=install.sh', 'apps=status']
    with open(os.path.join(d, 'VERSION'), 'w') as fh: fh.write('\n'.join(ver) + '\n')
    return iid

def complete(d, iid, tgt, receipt, sshd=(), host_key=None, pubkey=None, pools=0, apps=()):
    """what is not program goes into the stage directory build() made, whose program files must still be the audited ones (IID).  RECEIPT: of the
    Plugins backup; SSHD: the files of /mnt/hbuser/openssh to bring (from paths.SSHD_BUNDLE); HOST_KEY, PUBKEY: key files to bring; POOLS: one-use
    entropy pools; APPS: installed apps to bring to this version (not in MANIFEST: they are deleted from the stage afterwards)"""
    if installer_id(d) != iid: raise SystemExit('the files in %s changed after they were checked: nothing was changed on the unit, start again' % d)
    def put(src, rel, mode):
        dst = os.path.join(d, rel); os.makedirs(os.path.dirname(dst), exist_ok=True); shutil.copyfile(src, dst); os.chmod(dst, mode)
    for x in sshd: put(os.path.join(paths.SSHD_BUNDLE, x), 'openssh/' + x, 0o600 if x == SSHD_CONFIG else 0o755)
    if pubkey:
        public_key(pubkey); put(pubkey, 'keys/authorized_keys', 0o600)
    if host_key:
        put(host_key, 'keys/ssh_host_ed25519_key', 0o600); put(host_key + '.pub', 'keys/ssh_host_ed25519_key.pub', 0o644)
    if pools:
        os.makedirs(os.path.join(d, 'entropy')); t = int(time.time())
        for i in range(pools):
            p = os.path.join(d, 'entropy', 'pool.%d-%04d' % (t, i))
            with open(p, 'wb') as fh: fh.write(os.urandom(POOL_SIZE))
            os.chmod(p, 0o600)
    with open(os.path.join(d, RECEIPT), 'w') as fh: fh.write(receipt)
    rows = []
    for r, _, fs in os.walk(d):
        for fn in fs:
            rel = os.path.relpath(os.path.join(r, fn), d)
            if rel not in ('MANIFEST', RECEIPT) and not rel.startswith('entropy/'): rows.append('%d %s' % (os.path.getsize(os.path.join(r, fn)), rel))
    with open(os.path.join(d, 'MANIFEST'), 'w') as fh:
        fh.write('# SIZE RELPATH (entropy pools are checked on upload, not listed; plugins-backup.txt is checked by its own content)\n' + '\n'.join(sorted(rows, key=lambda x: x.split()[1])) + '\n')
    for n in apps: put_app(d, n, tgt)

def upload(f, d, step=lambda n, name=None: None):
    """the stage directory D to the unit, sizes verified; the one-use pools and the private host key are then deleted on your computer.
    Returns the number of files"""
    files = sorted((os.path.relpath(os.path.join(r, fn), d) for r, _, fs in os.walk(d) for fn in fs), key=lambda x: (x.startswith('entropy/'), x))
    dirs = {'/'.join(x.split('/')[:i]) for x in files for i in range(1, x.count('/') + 1)}
    mkd_tree(f, [STAGE] + [STAGE + '/' + x for x in sorted(dirs, key=lambda x: (x.count('/'), x))])
    def mode(rel):
        if rel.startswith('apps/'): return os.stat(os.path.join(d, rel)).st_mode & 0o777
        if rel in EXEC: return 0o755
        return 0o600 if rel.startswith('entropy/') or rel in ('keys/ssh_host_ed25519_key', 'keys/authorized_keys', 'openssh/' + SSHD_CONFIG) else 0o644
    todo = []
    for rel in files:
        with open(os.path.join(d, rel), 'rb') as fh: todo.append(('%s/%s' % (STAGE, rel), fh.read(), mode(rel)))
    put_files(f, todo, step)
    for rel in files:
        if rel.startswith('entropy/') or rel == 'keys/ssh_host_ed25519_key': os.remove(os.path.join(d, rel))
    return len(files)

def upload_uninstaller(f, receipt):
    """what uninstall.sh needs, and the receipt of the backup just taken"""
    mkd_tree(f, [STAGE, STAGE + '/bin']); todo = [(STAGE + '/' + RECEIPT, receipt.encode(), 0o644)]
    for rel, src, mode in [(s, os.path.join(HERE, 'payload', s), 0o644) for s in ('uninstall.sh', 'lib.sh')] + [('bin/cicprobe', os.path.join(PLATFORM, 'build', 'cicprobe'), 0o755)]:
        with open(src, 'rb') as fh: todo.append((STAGE + '/' + rel, fh.read(), mode))
    put_files(f, todo)

def refill(f, pools, step=lambda n, name=None: None):
    """new one-use entropy pools straight into the platform's stock (*.tmp + rename: the supervisor never sees half a pool)"""
    t = int(time.time()); dst = APPS + '/entropy'
    for i in range(pools):
        name = '%s/pool.%d-%04d' % (dst, t, i)
        f.storbinary('STOR %s.tmp' % name, io.BytesIO(os.urandom(POOL_SIZE)))
        f.sendcmd('SITE CHMOD 600 %s.tmp' % name); f.rename(name + '.tmp', name); step(POOL_SIZE, name)

# ---------------------------------------------------------------- apps over ssh (PERSISTENT: /mnt/hbuser only)
_open = {}                            # (host, port) -> control socket: one connection for every command, a login takes the unit seconds

def _ssh_argv(tc, *opts):
    import connect
    key = tc.get('CIC_SSH_KEY') or connect.DEFAULT_SSH_KEY; kh = tc.get('CIC_KNOWN_HOSTS')
    pin = ['-o', 'UserKnownHostsFile=' + kh, '-o', 'StrictHostKeyChecking=yes'] if kh and os.path.isfile(kh) else connect.SSH_OPTS
    return ['ssh', *opts, '-p', str(tc['CIC_SSH_PORT']), '-i', os.path.expanduser(key), '-o', 'IdentitiesOnly=yes', '-o', 'BatchMode=yes',
            '-o', 'ConnectTimeout=60', *pin, '%s@%s' % (tc.get('CIC_SSH_USER') or 'root', tc['CIC_HOST'])]

def ssh_open(tc):
    """the connection for all commands, kept until this program ends.  ok; refused: sshd answers but does not take our key; none: no sshd"""
    at = (tc['CIC_HOST'], str(tc['CIC_SSH_PORT'])); sock = _open.get(at)
    if sock and not subprocess.run(_ssh_argv(tc, '-S', sock, '-O', 'check'), capture_output=True).returncode: return 'ok'
    if not sock:
        sock = _open[at] = os.path.join(tempfile.mkdtemp(prefix='cic-ssh-'), 's'); atexit.register(ssh_close, tc)
    for _ in range(3):                # a slow first key exchange can time out
        with tempfile.TemporaryFile() as e:          # a file: ssh stays in the background and would hold a pipe open
            rc = subprocess.run(_ssh_argv(tc, '-M', '-S', sock, '-f', '-N', '-o', 'ServerAliveInterval=20', '-o', 'ServerAliveCountMax=6'),
                                stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=e).returncode
            e.seek(0); why = e.read().decode('utf-8', 'replace')
        if not rc: return 'ok'
        if 'timed out' not in why or 'connect to host' in why: break
    if 'Host key verification failed' in why: raise SystemExit('ssh: the unit shows another host key than the one in %s' % tc.get('CIC_KNOWN_HOSTS'))
    return 'refused' if 'ermission denied' in why or 'authentication failures' in why else 'none'

def ssh_close(tc):
    sock = _open.pop((tc['CIC_HOST'], str(tc['CIC_SSH_PORT'])), None)
    if sock:
        subprocess.run(_ssh_argv(tc, '-S', sock, '-O', 'exit'), capture_output=True); shutil.rmtree(os.path.dirname(sock), ignore_errors=True)

def ssh_start(tc, cmd, **kw):
    """the one way a command goes out: Popen of one remote command after connect.guard() allowed it (allow_write: /mnt/hbuser writes are
    PERSISTENT, CLAUDE.md 2)"""
    import connect
    ok, why = connect.guard(cmd, allow_write=True)
    if not ok: raise SystemExit('guard refused the remote command:\n%s' % why)
    ssh_open(tc)                      # without a connection ssh itself says what is wrong
    return subprocess.Popen([*_ssh_argv(tc, '-S', _open[(tc['CIC_HOST'], str(tc['CIC_SSH_PORT']))]), cmd], **kw)

def ssh_exec(tc, cmd, data=None, timeout=900):
    """one remote command -> its CompletedProcess"""
    P = subprocess.PIPE
    with ssh_start(tc, cmd, stdin=subprocess.DEVNULL if data is None else P, stdout=P, stderr=P) as p:
        try: out, err = p.communicate(data, timeout=timeout)
        except BaseException: p.kill(); raise
    return subprocess.CompletedProcess(p.args, p.returncode, out, err)

def ssh_run(tc, cmd, data=None, timeout=900):
    """ssh_exec -> (exit code, its output as text)"""
    r = ssh_exec(tc, cmd, data, timeout)
    return r.returncode, (r.stdout + r.stderr).decode('latin1')

def app_target(tc):
    """files.txt column: the car, or an emulated unit (UNIT column: emulator stand-ins where the car's own parts cannot run there)"""
    return 'unit' if tc.get('CIC_TARGET', 'car').startswith('emu') else 'car'

def send_app(name, tc, data, step=lambda n, name=None: None):
    """DATA (apppkg.tar_stream) unpacked into the stage on the unit, in one command; STEP gets the bytes sent.  Returns why it failed, '' when it is there"""
    up = APP_STAGE + '/' + name       # one level at a time: mkdir -p fails on /mnt.  rm must not read the tar on stdin
    cmd = ('[ -d {0} ] || /bin/mkdir {0}; [ -d {1} ] || /bin/mkdir {1}; [ -d {2} ] && /usr/bin/rm -r {2} </dev/null; '
           'cd {1} && /mnt/EFS_RO/opt/bin/tar -xf -').format(STAGE, APP_STAGE, up)
    with tempfile.TemporaryFile() as out:
        with ssh_start(tc, cmd, stdin=subprocess.PIPE, stdout=out, stderr=out) as p:
            try:
                for i in range(0, len(data), 1 << 15):
                    p.stdin.write(data[i:i + (1 << 15)]); p.stdin.flush(); step(len(data[i:i + (1 << 15)]))
                p.stdin.close()
            except BrokenPipeError: pass                     # the exit status and the output say why
            except BaseException: p.kill(); raise
        out.seek(0); words = out.read().decode('latin1').strip()
    return '' if not p.returncode else 'the upload failed (%d): %s' % (p.returncode, words)

def drop_upload(name, tc):
    """also after a failed upload: install.sh installs every app it finds in the stage"""
    ssh_run(tc, '/usr/bin/rm -r %s/%s </dev/null; /bin/echo upload removed' % (APP_STAGE, name))

def app_sh(tc, args, say):
    """app.sh on the unit; SAY gets its output line by line.  Returns whether it did what it was asked"""
    bad = False
    with ssh_start(tc, 'ksh %s/bin/app.sh %s' % (APPS, args), stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as p:
        for l in p.stdout:
            l = l.decode('latin1').rstrip('\r\n'); bad = bad or 'ABORT' in l; say(l)
    return not p.returncode and not bad

def install_app(name, tc, say): return app_sh(tc, 'install %s %s/%s' % (name, APP_STAGE, name), say)
def uninstall_app(name, tc, say): return app_sh(tc, 'uninstall ' + name, say)
