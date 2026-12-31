"""What every acceptance test is built from: a `Test` that collects checks, and `Emu`, one `cic run` process driven only through
its control socket (the same interface a user has) and the unit API."""
import json
import os
import re
import subprocess
import sys
import time

import paths

from .. import console, control, screen, unit as units
from ..features import apps as apps_feature
from ..qemu import free_ports, wait_for_slot


class Emu:
    """one `cic run --headless` process; use as a context manager.  The run is up (HMI ready) inside the `with` block."""
    def __init__(self, test: 'Test', label: str, name: str, enable_apps: bool = False, ephemeral: bool = True, fresh: bool = False,
                 snapshot: str = 'auto', env: dict | None = None, shadow: str = '', aa_conf: str | None = None, image: str | None = None,
                 watchdog: str = 'car', wait_ready: bool = True, slots: int | None = None, delete_unit: bool = True, phone: bool = False,
                 profile: str | None = None, recovery: str | None = None, stick: str | None = None, wake: int | None = None):
        self.test, self.name, self.ephemeral, self.delete_unit = test, name, ephemeral, delete_unit
        self.out = os.path.join(test.out, label)
        os.makedirs(self.out, exist_ok=True)
        cmd = [sys.executable, '-m', 'cic', 'run', name, '--headless', '--out', self.out, '--snapshot', snapshot, '--watchdog', watchdog]
        for flag, val in (('--shadow', shadow), ('--aa-conf', aa_conf), ('--image', image), ('--recovery', recovery), ('--stick', stick),
                          ('--wake-reason', wake and str(wake))):
            if val:
                cmd += [flag, val]
        if profile:
            cmd += ['--profile', profile]
        if enable_apps:
            cmd.append('--enable-apps')
            if not phone:                 # never the phone's forward on 5277: a free port nobody listens on (no session can start)
                env = dict({'CIC_AA_PHONE_PORT': str(free_ports(1)[0])}, **(env or {}))
        if ephemeral:
            cmd.append('--ephemeral')
        if fresh:
            cmd.append('--fresh')
        env = dict({'CIC_COMBOX_START': '0'}, **(env or {}))              # a second emulator only for the tests of the Combox
        self.cmd, self.env, self.wait_ready, self.slots = cmd, dict(os.environ, **env), wait_ready, slots
        self.log_path = os.path.join(self.out, 'cic-run.log')
        self.proc = None
        self.ctl: control.Client = None

    def __enter__(self) -> 'Emu':
        if not wait_for_slot(self.slots):
            raise RuntimeError('no free QEMU slot')
        self.log = open(self.log_path, 'w')
        self.proc = subprocess.Popen(self.cmd, stdout=self.log, stderr=subprocess.STDOUT, env=self.env)
        self.ctl = self._connect()
        if self.wait_ready and not self.ctl.wait_ready():
            raise RuntimeError('unit %s did not become ready (see %s)' % (self.name, self.log_path))
        return self

    def _connect(self, secs: float = 5400) -> control.Client:
        end = time.time() + secs
        while time.time() < end and self.proc.poll() is None:
            try:
                return control.Client(control.locate(self.name))
            except SystemExit:
                time.sleep(1)
        raise RuntimeError('unit %s did not start (see %s)' % (self.name, self.log_path))

    def __exit__(self, *exc):
        self.quit()

    def quit(self):
        if self.proc and self.proc.poll() is None:
            try:
                self.ctl.send('quit', 30)
            except Exception:
                pass
            try:
                self.proc.wait(180)
            except subprocess.TimeoutExpired:
                self.proc.terminate()
                try:
                    self.proc.wait(60)
                except subprocess.TimeoutExpired:
                    self.proc.kill()
        if getattr(self, 'log', None):
            self.log.close()
            self.log = None
        if not self.ephemeral and self.delete_unit and not self.test.keep:
            try:
                units.delete(self.name)
            except SystemExit:
                pass

    # -- helpers shared by the tests --
    def shot(self, name: str) -> str:
        p = self.ctl.shot(name)
        if not p:
            raise RuntimeError('screenshot %s failed' % name)
        return p

    def settle(self, name: str, ref: str | None, quiet: float = 4, cap: float = 90) -> str:
        return screen.settle(self.ctl.shot, name, ref, quiet, cap)

    def settle_big(self, name: str, ref: str, minpx: int, cap: float = 150, quiet: float = 4) -> str:
        return screen.settle_big(self.ctl.shot, name, ref, minpx, cap, quiet)

    def nav(self, seq: str, tag: str = 'nav'):
        """key sequence: rot+N / rot-N, key names, wN (wait N s), s:NAME (screenshot)"""
        for c in seq.replace(',', ' ').split():
            if c.startswith('rot'):
                self.ctl.rot(int(c[3:]))
                time.sleep(2)
            elif c.startswith('w') and c[1:].replace('.', '').isdigit():
                time.sleep(float(c[1:]))
            elif c.startswith('s:'):
                self.ctl.shot('%s-%s' % (tag, c[2:]))
            else:
                self.ctl.key(c)
                time.sleep(2)

    # -- the platform's Apps entry (--enable-apps) --
    def app_slots(self) -> list[tuple[int, str, str]]:
        """(slot, name, title) of the declared apps in slot order = the rows of the Apps list.  The first call waits for the
        supervisor's first complete scan ("apps: scan complete"): it declares apps one at a time and runs each app's --settings
        program in between, so a read during the scan sees only part of the list."""
        if not getattr(self, '_scanned', False):
            if not self.ctl.wait_line('apps: scan complete', 300, 0):
                raise RuntimeError('the supervisor did not finish its first app scan (see %s)' % self.log_path)
            self._scanned = True
        p = self.ctl.sh('/mnt/hbuser/cicapps/bin/cicprobe apps', 60)
        return [(int(a), b, c) for a, b, c in re.findall(r'^slot (\d+) name="([^"]*)" title="([^"]*)"', p.replace('\r', ''), re.M) if not self.no_page(b)]

    @staticmethod
    def no_page(name: str) -> bool:
        """app.conf page=no: declared, but not a row of the Apps list"""
        p = os.path.join(paths.CAR_APPS, name, 'app.conf')
        return os.path.isfile(p) and re.search(r'^page=no\b', open(p).read(), re.M) is not None

    def app_rows(self) -> list[str]:
        return [n for _, n, _ in self.app_slots()]

    def slot(self, name: str) -> str:
        """the app's line in the supervisor's shared memory, '' when it is not declared"""
        p = self.ctl.sh('/mnt/hbuser/cicapps/bin/cicprobe apps', 60).replace('\r', '')
        return next((l + ' ' for l in p.splitlines() if ' name="%s" ' % name in l), '')

    def app_pid(self, name: str) -> int:
        """the running app's pid from its slot (a console line can be cut); raises when it does not run: kill 0 would end the shell"""
        m = re.search(r' pid=([1-9]\d*) ', self.slot(name))
        if not m:
            raise RuntimeError('%s is not running: %s' % (name, self.slot(name)))
        return int(m.group(1))

    def shim_lines(self) -> list[str]:
        return [l.strip() for l in self.ctl.sh('/bin/cat /dev/shmem/cicapps-shim.log', 120).replace('\r', '\n').splitlines() if l.startswith('SHIM ')]

    # -- the knob: turned one detent at a time, and the selection frame is read from the picture after each.  Nothing is pressed before the
    #    frame is where it should be; a test that cannot get there stops with an error, it never goes on from a wrong row --
    VISIBLE = 7                                                   # rows of a list or page on the screen

    def _frame(self, read, secs: float = 30):
        """the selection as READ sees it, once two pictures in a row agree; None when there is none within SECS"""
        end, last = time.time() + secs, None
        while time.time() < end:
            now = read(self.shot('frame'))
            if now is not None and now == last:
                return now
            last = now
            time.sleep(0.3)
        return None

    def _strip(self) -> bytes:
        """the picture of the last visible row: it changes when a longer page scrolls under the frame"""
        w, _, a = screen.read_ppm(self.shot('frame'))
        y = 71 + 58 * (self.VISIBLE - 1)
        return b''.join(a[(j * w + 480) * 3:(j * w + 1150) * 3] for j in range(y + 6, y + 44))

    def _turn(self, d: int, read, secs: float = 8):
        """one detent -> the new selection, or None when nothing moved (the end of the list, or a lost detent)"""
        old, strip = self._frame(read), self._strip()
        self.ctl.rot(d)
        end = time.time() + secs
        while time.time() < end:
            time.sleep(0.3)
            if read(self.shot('frame')) not in (None, old) or self._strip() != strip:
                return self._frame(read)
        return None

    def to_row(self, n: int, rows: int = VISIBLE, read=None):
        """select row N (0 = the first) of the list or page shown, which has ROWS rows"""
        read = read or screen.frame
        at = self._frame(read)
        if at is None:
            raise RuntimeError('no selection frame on the screen (%s)' % self.out)
        pos = at[1]
        if rows > self.VISIBLE:                                   # it scrolls: the frame alone does not tell the row; count from the top
            while self._turn(-1, read) is not None or (self._frame(read) or at)[1] != 0:
                pass
            pos = 0
        for _ in range(2 * rows + 4):
            if pos == n:
                break
            d = 1 if n > pos else -1
            now = self._turn(d, read)
            if now is not None:
                pos = pos + d if rows > self.VISIBLE else now[1]
        now = self._frame(read)
        if pos != n or not now or rows <= self.VISIBLE and now[1] != n:
            raise RuntimeError('row %d not reached: frame at %s, counted %s (%s)' % (n, now, pos, self.out))

    def wait_shim(self, start: str, n0: int, secs: float = 60) -> list[str]:
        """the shim's log lines from the N0th on, once one begins with START (or SECS are over)"""
        end = time.time() + secs
        while True:
            new = self.shim_lines()[n0:]
            if any(l.startswith(start) for l in new) or time.time() > end:
                return new
            time.sleep(1)

    def press_setting(self, i: int, rows: int) -> list[str]:
        """press setting I of the app page shown (rows: Open, Status, the settings, the hint; ROWS in all), once -> the shim's new lines"""
        self.to_row(2 + i, rows)
        n0 = len(self.shim_lines())
        self.ctl.key('enter')
        new = self.wait_shim('SHIM setting ', n0)
        if not any(l.startswith('SHIM setting %d ' % i) for l in new):
            raise RuntimeError('setting %d was not pressed: %s (%s)' % (i, new, self.out))
        return new

    def main_menu(self):
        """the HMI's main menu with its first row (CD/Multimedia) selected"""
        def read(p):
            r = screen.sel_row(p)
            return None if r is None else (0, r)
        self.ctl.key('MENU')
        self.ctl.wait_quiet(3)
        self.to_row(0, read=read)

    def to_apps(self) -> str:
        """from anywhere to the platform's entry "Apps": the list, or with one app its page -> the shim line of what is shown"""
        self.main_menu()
        n0 = len(self.shim_lines())
        self.ctl.key('enter')
        self.ctl.wait_quiet(4)
        rend = [l for l in self.shim_lines()[n0:] if l.startswith('SHIM render')]    # the HMI may reopen the plugin's last page by itself
        if not rend:                                              # on CD/Multimedia: Left, "Apps" is two below the selected entry
            self.ctl.key('left')
            self.ctl.wait_quiet(3)
            at = self._frame(screen.frame)
            if at is None or at[0] > 400:
                raise RuntimeError('the list of CD/Multimedia is not selected: %s (%s)' % (at, self.out))
            self.to_row(at[1] + 2)
            self.ctl.key('enter')
        elif rend[-1].startswith('SHIM render app page'):         # an app's page: back to the list
            n0 = len(self.shim_lines())
            self.ctl.key('BACK')
        new = [l for l in self.wait_shim('SHIM render page', n0) if l.startswith('SHIM render page')]
        if not new:
            raise RuntimeError('the Apps entry did not open (%s)' % self.out)
        self.ctl.wait_quiet(3)
        return new[-1]

    def to_app(self, name: str, tag: str = 'nav'):
        """from anywhere to the app's page, with "Open" selected"""
        slots = self.app_slots()
        if not any(n == name for _, n, _ in slots):              # restored from a snapshot taken before the supervisor declared it
            self.ctl.wait_line('app %s: declared in slot' % name, 120, 0)
            slots = self.app_slots()
        slot, title = next((k, t) for k, n, t in slots if n == name)
        self.to_apps()
        if len(slots) > 1:
            self.to_row([n for _, n, _ in slots].index(name), len(slots))
            n0 = len(self.shim_lines())
            self.ctl.key('enter')
            want = 'SHIM Open %s %d' % (title, slot)
            if want not in self.wait_shim(want, n0):
                raise RuntimeError('to_app %s: its page did not open (%s)' % (name, self.out))
            self.ctl.wait_quiet(3)
        self.to_row(0)
        self.shot('%s-%s' % (tag, name))

    def press_open(self, name: str, secs: float = 90) -> bool:
        """press "Open" on the app's page shown -> True once the app has the focus.  The screen is watched first: a command typed into the
        console while the app prints its first lines would be mixed into them, letter by letter"""
        self.to_row(0)
        page = self.shot('page')
        self.ctl.key('enter')
        end = time.time() + secs
        while time.time() < end - secs / 2 and screen.pdiff(page, self.shot('opening')) < 20000:
            time.sleep(0.5)
        time.sleep(4)
        while time.time() < end:
            if ' focus=1 ' in self.slot(name):
                return True
            time.sleep(1)
        return False

    def alive(self, process: str = 'HmiMain') -> bool:
        return process in self.ctl.sh('/usr/bin/pidin', 150)


class Test:
    """checks of one test and where its files go"""
    def __init__(self, name: str, out: str, keep: bool = False, mode: str | None = None):
        self.name, self.out, self.keep, self.mode = name, out, keep, mode
        os.makedirs(out, exist_ok=True)
        self.checks: list = []
        self.skipped: list = []
        self.left_out = apps_feature.apppkg().available()[1]          # apps this run goes without (car/platform/apppkg.py)
        self.result: dict = {'test': name}
        self.n = 0

    def C(self, name: str, ok, extra: str = ''):
        self.checks.append((name, bool(ok), extra))
        (console.good if ok else console.bad)('%s %s %s' % ('PASS' if ok else 'FAIL', name, extra))

    def skip(self, app: str, what: str) -> bool:
        """True when APP is left out: WHAT (checks that need it) is then reported as skipped, not run"""
        if app not in self.left_out:
            return False
        self.skipped.append((what, app))
        console.warn('SKIP %s: skipped: app %s left out' % (what, app))
        return True

    def emu(self, label: str | None = None, **kw) -> Emu:
        """a `cic run` of this test; own unit name so tests never meet: <test>-<n>-<pid>"""
        self.n += 1
        label = label or 'run%d' % self.n
        name = kw.pop('name', None) or '%s-%d-%d' % (self.name, self.n, os.getpid())
        return Emu(self, label, name, **kw)

    def save(self, name: str, text: str) -> str:
        with open(os.path.join(self.out, name), 'w') as f:
            f.write(text)
        return text

    def finish(self) -> int:
        ok = bool(self.checks or self.skipped) and all(o for _, o, _ in self.checks)
        self.result.update(ok=ok, checks=self.checks, skipped=self.skipped)
        with open(os.path.join(self.out, 'result.json'), 'w') as f:
            json.dump(self.result, f, indent=1)
        console.say('%d/%d' % (sum(1 for _, o, _ in self.checks if o), len(self.checks)))
        return 0 if ok else 1
