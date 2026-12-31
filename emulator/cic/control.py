"""The control socket: how anything outside `cic run` drives a running unit (windowed or headless).

Server (inside `cic run`): a unix socket, one command per line, reply lines ended by a line '.'.  Commands:
  key NAME..            tap keys (enter, BACK, MENU, OPTION, RADIO, CD, NAV, TEL, up/right/down/left, quit = BACK held long, vol+, vol-, mute)
  hold NAME SECS        hold a key               rot N             knob detents (+ clockwise, - counter-clockwise)
  button NAME [SECS]    a button that reaches the HMI over MOST: voice, phone (steering wheel), fav1..fav8 (favourites; 3 s stores)
  shot [NAME]           screenshot, replies the .png path (the .ppm lies beside it)
  wait-quiet [SECS]     until the screen stops changing, replies the .png path
  sh CMD                guest shell command on the serial console, replies its output;  sh-nowait CMD  types it without waiting
  logs console|mtp|aa|apps [N]  last N lines            console-size / console-from OFFSET     the console history by byte offset
  wait-line SECS FROM PATTERN    wait for a console line containing PATTERN (searching from byte offset FROM)
  inj LINE              one fake-mtp inject line (raw MOST telegram, or 'rot 1', 'click')
  reset                 IOC reset (reboot; disks keep their state), returns when the HMI menu is back
  shadow live|dump|stats|status      shadow-mode feeder (runs started with --shadow)
  aa disconnect         drop the phone connection as a USB unplug would (runs started with --enable-apps)
  phone [ring NUMBER | hangup | play [FILE] | pause]    the simulated phone behind the Combox: somebody calls it, the caller hangs up, its music (FILE: a music
                        file, needs ffmpeg); replies what it has seen so far
  stick DIR | stick out    a USB stick with a copy of the folder into the socket (the one before out of it); out: pulls it, replies the folder with the
                        files as the unit left them
  status                JSON: readiness, unit, ports, boot timings, snapshot, resets, AA and shadow facts
  quit                  end the emulator
Client: `Client` below, and the `cic ctl` command."""
import glob
import json
import os
import re
import socket
import threading
import time

import paths

from . import screen
from .config import cfg
from .keys import Keys, SerialSink


def most(fblock: int, inst: int, fkt: int, data: list[int]) -> str:
    """the fake-mtp inject line of one status telegram, as the car's gateway delivers it to the HMI"""
    b = [0, 12 + len(data), 2, 0, 1, 0, fblock, inst, fkt >> 8, fkt & 255, 0x0C, 0] + data
    return 'hex ' + ' '.join('%02X' % x for x in b)


# (fblock, instance, function) of the steering wheel's one-byte buttons: 01 pressed, 00 released
WHEEL = {'voice': (0x15, 0x02, 0x512), 'phone': (0x15, 0x02, 0x400)}


class Server:
    def __init__(self, session, path: str):
        self.s = session
        self.path = path
        self.lock = threading.Lock()                    # one guest console command at a time
        self.ready = threading.Event()
        self.keys = Keys(SerialSink(lambda b: session.guest.write_key_bytes(b) if session.guest.ks else None))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        try:
            os.unlink(path)
        except OSError:
            pass
        self.srv = socket.socket(socket.AF_UNIX)
        self.srv.bind(path)
        self.srv.listen(4)
        threading.Thread(target=self._accept, daemon=True).start()

    def _accept(self):
        while True:
            try:
                c, _ = self.srv.accept()
            except OSError:
                return
            threading.Thread(target=self._client, args=(c,), daemon=True).start()

    def _client(self, c):
        f = c.makefile('rw')
        try:
            for line in f:
                try:
                    r = self.run(line.strip())
                except Exception as e:
                    r = 'ERR %s' % e
                f.write(r.rstrip('\n') + '\n.\n')
                f.flush()
        except OSError:
            pass
        c.close()

    def is_ready(self) -> bool:
        """the menu is up and takes keys: not while the unit comes back from a reset"""
        return self.ready.is_set() and not self.s.guest.bringups

    def run(self, line: str) -> str:
        w = line.split(None, 1)
        cmd = w[0] if w else ''
        arg = w[1] if len(w) > 1 else ''
        g = self.s.guest
        if cmd in ('sh', 'sh-nowait', 'inj', 'button') or cmd == 'logs' and arg.split()[:1] != ['console']:       # typed on the guest's console
            end = time.time() + 400
            while g.bringups:
                if time.time() > end:
                    return 'ERR the unit is restarting; try again'
                time.sleep(0.5)
        if cmd in ('key', 'hold', 'rot', 'wait-quiet') and not self.is_ready():
            return 'ERR HMI not input-ready yet (menu not drawn); try again'
        if cmd == 'key':
            for k in arg.split():
                self.keys.tap(k)
                time.sleep(cfg.keys.tap_gap)
            return 'ok'
        if cmd == 'hold':
            k, t = arg.split()
            self.keys.hold(k, float(t))
            return 'ok'
        if cmd == 'rot':
            n = int(arg)
            for _ in range(abs(n)):
                self.keys.detent(n)
                time.sleep(cfg.keys.rotate_gap)
            return 'ok'
        if cmd == 'shot':
            p = g.shot(arg or 'shot')
            return p[:-4] + '.png' if p else 'ERR screendump failed'
        if cmd == 'wait-quiet':
            # no reference picture: the screen may have finished changing before this command came, then no change would ever follow
            p = screen.settle(g.shot, 'ctl-quiet', None, quiet=float(arg or 4), cap=120)
            return p[:-4] + '.png' if p else 'ERR'
        if cmd == 'sh':
            with self.lock:
                return g.gsh(arg, 300)
        if cmd == 'sh-nowait':
            self.type(arg)
            return 'ok'
        if cmd == 'logs':
            return self._logs(arg)
        if cmd == 'console-size':
            return str(len(g.console))
        if cmd == 'console-from':
            return bytes(g.console[int(arg or 0):]).decode('latin1').replace('\r', '\n')
        if cmd == 'wait-line':
            return self._wait_line(arg)
        if cmd == 'inj':
            with self.lock:
                g.type('echo "%s" >> /dev/shmem/inj' % arg.replace('"', ''))
            return 'ok'
        if cmd == 'button':
            name, secs = (arg.split() + ['0.2'])[:2]
            if name in WHEEL:
                steps = [(most(*WHEEL[name], [1]), float(secs)), (most(*WHEEL[name], [0]), 0)]
            elif re.fullmatch(r'fav[1-8]', name):
                fav = lambda v: most(0x15, 0x0C, 0xC02, [v if k == int(name[3]) - 1 else 0 for k in range(8)])
                steps = [(fav(1), 0.3), (fav(2), float(secs)), (fav(1), 0.2), (fav(0), 0)]      # finger on it, pressed, released
            else:
                return 'ERR button: voice, phone, fav1..fav8'
            for line, wait in steps:
                with self.lock:
                    g.type('echo "%s" >> /dev/shmem/inj' % line)
                time.sleep(wait)
            return 'ok'
        if cmd == 'reset':
            return self.s.reset()
        if cmd == 'shadow':
            return self._shadow(arg)
        if cmd == 'aa':
            if arg == 'disconnect' and self.s.aa:
                self.s.aa.disconnect_phone()
                return 'ok'
            return 'ERR aa disconnect (needs a run started with --enable-apps)'
        if cmd == 'phone':
            return self.s.combox.phone(arg) if self.s.combox else 'ERR there is no Combox in this run'
        if cmd == 'stick':
            def sh(c):
                with self.lock:
                    return g.gsh(c, 120)
            try:
                return self.s.stick.pull() if arg == 'out' else self.s.stick.plug(arg, lambda p, secs, at: not self._wait_line('%d %d %s' % (secs, at, p)).startswith('ERR'), sh)
            except (RuntimeError, OSError) as e:
                return 'ERR %s' % e
        if cmd == 'status':
            return json.dumps(self.s.status(self.is_ready()))
        if cmd == 'quit':
            threading.Thread(target=self.s.quit, daemon=True).start()
            return 'bye'
        return 'ERR unknown command %r (key, hold, rot, shot, wait-quiet, sh, logs, wait-line, inj, reset, shadow, aa, phone, stick, status, quit)' % cmd

    def _logs(self, arg: str) -> str:
        w = arg.split()
        which = w[0] if w else 'console'
        n = int(w[1]) if len(w) > 1 else 40
        g = self.s.guest
        if which == 'console':
            return '\n'.join(bytes(g.console).decode('latin1').replace('\r', '\n').splitlines()[-n:])
        files = {'mtp': '/dev/shmem/mtp.log', 'aa': '/mnt/hbuser/cicapps/apps/aa/logs/naad.log /mnt/hbuser/cicapps/apps/aa/logs/cicaa.log',
                 'apps': '/mnt/hbuser/cicapps/log/cicsup.log'}.get(which)
        if files:
            with self.lock:                                   # the guest has no tail: cut the last lines here
                text = g.gsh('/bin/cat %s 2>/dev/null' % files, 120)
            return '\n'.join(text.replace('\r', '\n').splitlines()[-n:])
        return 'ERR logs console|mtp|aa|apps [N]'

    def _wait_line(self, arg: str) -> str:
        secs_s, from_s, pat = (arg.split(' ', 2) + ['', '', ''])[:3]       # wait-line SECS FROM PATTERN (the pattern may contain spaces)
        secs, start = float(secs_s or 60), int(from_s or 0)
        end = time.time() + secs
        while time.time() < end:
            for ln in bytes(self.s.guest.console[start:]).decode('latin1').replace('\r', '\n').splitlines():
                if pat in ln:
                    return ln.strip()
            if self.s.guest.q.poll() is not None:
                break
            time.sleep(0.3)
        return 'ERR no console line with %r within %s s' % (pat, secs)

    def type(self, cmd: str):
        """a guest console command, not waited for"""
        with self.lock:
            self.s.guest.type(cmd)

    def _shadow(self, arg: str) -> str:
        ms = self.s.guest.shadow
        if not ms:
            return 'ERR shadow: the run was not started with --shadow'
        if arg == 'live':
            ms.live()
        elif arg == 'dump':
            ms.br.mdump()
        elif arg == 'stats':
            ms.br.stats_probe()
        elif arg == 'status':
            rp = getattr(ms, 'rp', None)
            return json.dumps({'connected': ms.br.feeder.connected_ev.is_set(), 'rot_events': len(ms.br.model.rot_events),
                               'replay_done': bool(rp and rp.done.is_set())})
        else:
            return 'ERR shadow live|dump|stats|status'
        return 'ok'

    def close(self):
        try:
            self.srv.close()
            os.unlink(self.path)
        except OSError:
            pass


def socket_path(name: str) -> str:
    return os.path.join(paths.CTL, '%s-%d.sock' % (name, os.getpid()))


def locate(name: str) -> str:
    """control socket of the newest running session called `name`"""
    cands = sorted(glob.glob(os.path.join(paths.CTL, glob.escape(name) + '-*.sock')), key=os.path.getmtime, reverse=True)
    for p in cands:
        m = re.search(r'-(\d+)\.sock$', p)
        try:
            os.kill(int(m.group(1)), 0)
        except (OSError, AttributeError):
            try:
                os.unlink(p)
            except OSError:
                pass
            continue
        return p
    raise SystemExit('no running session %r (start it with: cic run %s)' % (name, name))


class Client:
    """talks to one session's control socket; the `cic ctl` command and the tests use it"""
    def __init__(self, path: str):
        self.path = path

    @classmethod
    def for_unit(cls, name: str) -> 'Client':
        return cls(locate(name))

    def send(self, line: str, timeout: float | None = None) -> str:
        s = socket.socket(socket.AF_UNIX)
        s.settimeout(timeout)
        s.connect(self.path)
        f = s.makefile('rw')
        f.write(line + '\n')
        f.flush()
        out = []
        for ln in f:
            if ln.rstrip('\n') == '.':
                break
            out.append(ln.rstrip('\n'))
        s.close()
        return '\n'.join(out)

    def ok(self, line: str, timeout: float | None = None) -> str:
        r = self.send(line, timeout)
        if r.startswith('ERR'):
            raise RuntimeError('%s: %s' % (line.split()[0], r))
        return r

    # -- convenience wrappers --
    def status(self) -> dict:
        return json.loads(self.send('status', 30))

    def key(self, *names: str):
        self.ok('key ' + ' '.join(names))

    def hold(self, name: str, secs: float):
        self.ok('hold %s %s' % (name, secs))

    def rot(self, n: int):
        self.ok('rot %d' % n)

    def shot(self, name: str = 'shot') -> str | None:
        """screenshot -> path of the .ppm (None when it failed)"""
        r = self.send('shot ' + name, 60)
        return None if r.startswith('ERR') else r[:-4] + '.ppm'

    def wait_quiet(self, secs: float = 4) -> str | None:
        r = self.send('wait-quiet %s' % secs, 300)
        return None if r.startswith('ERR') else r[:-4] + '.ppm'

    def sh(self, cmd: str, timeout: float = 600) -> str:
        return self.send('sh ' + cmd, timeout)

    def sh_nowait(self, cmd: str):
        self.ok('sh-nowait ' + cmd)

    def inj(self, line: str):
        self.ok('inj ' + line)

    def console_mark(self) -> int:
        return int(self.send('console-size', 30))

    def console_since(self, mark: int = 0) -> str:
        return self.send('console-from %d' % mark, 60)

    def lines(self, prefix: str, mark: int = 0, drop: tuple = ('echo',)) -> list[str]:
        """console lines containing prefix since mark, from the prefix on (lines containing a word of `drop`, e.g. command echoes, left out)"""
        return [l[l.index(prefix):].strip() for l in self.console_since(mark).splitlines() if prefix in l and not any(d in l for d in drop)]

    def wait_line(self, pattern: str, secs: float = 60, mark: int = 0) -> str | None:
        r = self.send('wait-line %s %d %s' % (secs, mark, pattern), secs + 30)
        return None if r.startswith('ERR') else r

    def wait_ready(self, secs: float = 5400) -> bool:
        end = time.time() + secs
        while time.time() < end:
            try:
                if self.status().get('hmi_ready'):
                    return True
            except (OSError, ValueError, SystemExit):
                pass
            time.sleep(2)
        return False
