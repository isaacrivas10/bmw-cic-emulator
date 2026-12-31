"""The emulated CIC as a program drives it: the serial console (typing, shell round trips, history, telnet-style bridge), the boot
sequence (CIC_* exports, /etc/cic.sh, NetworkMaster bootstrap), screenshots, boot snapshots and the watchdog reset.

`Guest` is a `Qemu` plus everything that knows what the guest expects on its console."""
import glob
import os
import re
import socket
import threading
import time
from dataclasses import dataclass, field

import paths

from . import console, snapshot as snap
from .config import cfg
from .features import shadow as shadow_feature, watchdog
from .qemu import Qemu
from .screen import nonblack

NMBOOT = '/dev/shmem/nmboot'
HERE = os.path.dirname(os.path.abspath(__file__))


@dataclass
class Spec:
    """what one run is: image, features, unit, output"""
    ifs: str
    qemu: str
    out: str
    window: bool = False
    unit: object = None                    # unit.Unit, or None for images without the unit stack
    state_path: str | None = None          # host copy of the settings fake-mtp keeps (display brightness)
    snapshot: str = 'auto'                 # auto | off | refresh
    apps: bool = False                     # --enable-apps: the platform, every app, sshd
    aa_conf: str | None = None             # --aa-conf FILE
    payload: object = None                 # features.apps.Payload (--enable-apps)
    shadow_source: str = ''                # --shadow car|SOURCES
    shadow: object = None                  # features.shadow session
    watchdog: str = 'car'                  # car | off
    stick: str | None = None               # --stick DIR
    qextra: list = field(default_factory=list)


def _sources() -> list[str]:
    """the tool's own files that decide what is typed into the guest and how: part of the snapshot key"""
    files = [os.path.join(HERE, f) for f in ('guest.py', 'qemu.py', 'keys.py', 'snapshot.py', 'unit.py', 'config.py')]
    files += sorted(glob.glob(os.path.join(HERE, 'features', '*.py')))
    return files


def _norm_qextra(spec: Spec) -> list[str]:
    """QEMU arguments without what differs between two runs of the same configuration (unit dir, host ports, temp paths)"""
    out = []
    for x in spec.qextra:
        x = str(x)
        if spec.unit:
            x = x.replace(spec.unit.dir, '<UNIT>')
        x = re.sub(r'hostfwd=tcp:127\.0\.0\.1:\d+-', 'hostfwd=tcp:127.0.0.1:P-', x)
        x = re.sub(r'port=\d+', 'port=P', x)
        x = re.sub(r'host-overlay=.*', 'host-overlay=<OVL>', x)
        out.append(x)
    return out


def snap_plan(spec: Spec, state: dict) -> snap.Snap:
    """what this boot does with snapshots: restore, create or cold"""
    u = spec.unit
    ok, why = True, ''
    if 'car' in spec.shadow_source.split(','):
        ok, why = False, 'live shadow of the car: its inputs cannot be reproduced'
    if u and not u.meta['factory_done']:
        ok, why = False, 'factory boot of unit %s (formats the HDD)' % u.name
    elif u and not getattr(u, 'pristine', False):
        ok, why = False, 'unit %s has been booted before: its disks are its own, a snapshot cannot stand in for this boot (cold boot; --fresh = pristine unit)' % u.name
    if spec.snapshot == 'off' or not ok:
        return snap.Snap('cic', {}, mode=spec.snapshot, eligible=ok, why=why)
    inputs = {'qemu': snap.file_id(spec.qemu), 'ifs': snap.file_id(spec.ifs), 'qextra': _norm_qextra(spec),
              'features': {'unit': bool(u), 'apps': spec.payload.id if spec.payload else None},
              'netdelay': cfg.boot.netdelay, 'state': sorted(state.values()), 'watchdog': spec.watchdog,
              'wd': [cfg.watchdog.tick_ms, cfg.watchdog.grace_ms],
              'shadow': shadow_feature.source_ids(spec.shadow_source) if spec.shadow_source else None,
              'sources': snap.sources_id(_sources()),
              'unit': u.snap_inputs() if u else None}
    return snap.Snap('cic', inputs, files=u.snap_files() if u else [], mode=spec.snapshot)


def load_state(path: str) -> dict:
    """host settings state: {(fb, inst, fkt): 'stat FB INST FKT PAYLOAD..'}"""
    st = {}
    try:
        with open(path) as f:
            for line in f:
                w = line.split()
                if len(w) >= 4 and w[0] == 'stat':
                    st[tuple(x.upper() for x in w[1:4])] = ' '.join(w)
    except OSError:
        pass
    return st


class Guest(Qemu):
    def __init__(self, spec: Spec, console_port: int = 0):
        self.spec = spec
        self.state_path = spec.state_path
        self.state = load_state(self.state_path) if self.state_path else {}
        self.t_created = time.time()
        self.snap = snap_plan(spec, self.state)
        self.skip_menu = self.skip_nm = self.ready_done = False
        self.boot_ok = None
        self.launch_t = self.boot_s = self.ready_t = None
        self.ready_mark = None
        self.boot_mark = 0                            # where the console of the present start begins
        self.snap_health: dict = {}
        self.snap_after: dict = {}
        self.nm_prepared = False
        self.resetting = False
        self.bringups = 0                             # bring-ups after a reset under way: the console is theirs (control.py)
        self.rebringup_menu = True
        self.resets: list = []
        self.reboots: list = []
        self.shadow = spec.shadow
        self.nsh = 0
        self.typ_wait = False
        if spec.unit:
            spec.unit.pristine = False          # this boot (cold or restored) makes the unit's disks its own
        if self.snap.mode != 'off':
            console.say('[snapshot] %s: %s' % (self.snap.action, self.snap.why))
        extra = list(spec.qextra)
        if self.snap.action == 'restore':
            self.snap.prepare_restore()
            if self.shadow:
                self.shadow.br.feeder.skip_backlog_once = True    # the restored guest already has the backlog (in its pipe FIFO or consumed)
            extra += self.snap.qemu_args()
        super().__init__(spec.qemu, spec.ifs, spec.out, spec.window, extra)
        self.clients: list = []
        self.cl = threading.Lock()
        self.on_out = self._fan
        self._lb = b''
        if console_port:
            self._serve(console_port)

    # ---- console bridge: QEMU stdio <-> any number of telnet/nc clients ----
    def _state_line(self, line: str):
        """'CIC-STATE stat FB INST FKT PAYLOAD..' from fake-mtp: keep it in the host state file"""
        w = line.split('CIC-STATE', 1)[1].split()
        if not self.state_path or len(w) < 4 or w[0] != 'stat':
            return
        self.state[tuple(x.upper() for x in w[1:4])] = ' '.join(w)
        os.makedirs(os.path.dirname(self.state_path) or '.', exist_ok=True)
        with open(self.state_path + '.tmp', 'w') as f:
            f.write('# settings state of fake-mtp (rules format)\n' + ''.join(v + '\n' for v in self.state.values()))
        os.replace(self.state_path + '.tmp', self.state_path)

    def _fan(self, b: bytes):
        self._lb += b
        while b'\n' in self._lb:
            ln, self._lb = self._lb.split(b'\n', 1)
            if ln.lstrip().startswith(b'CIC-STATE stat'):
                self._state_line(ln.decode('latin1'))
            if ln.lstrip().startswith(b'CIC-IOC-RESET'):
                watchdog.on_reset_line(self, ln.decode('latin1').strip())
            if ln.strip() == b'UNIT-FACTORY-DONE' and self.spec.unit:
                threading.Thread(target=self.spec.unit.factory_finished, daemon=True).start()
        if len(self._lb) > 4096:
            self._lb = self._lb[-512:]
        with self.cl:
            for c in list(self.clients):
                try:
                    c.sendall(b)
                except OSError:
                    self.clients.remove(c)

    def _serve(self, port: int):
        srv = socket.socket()
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        try:
            srv.bind(('127.0.0.1', port))
            srv.listen(4)
        except OSError as e:
            console.warn('console port %d unavailable: %s' % (port, e))
            return

        def accept():
            while True:
                c, _ = srv.accept()
                with self.cl:
                    self.clients.append(c)
                threading.Thread(target=self._client_in, args=(c,), daemon=True).start()
        threading.Thread(target=accept, daemon=True).start()

    def _client_in(self, c):
        try:
            while True:
                d = c.recv(256)
                if not d:
                    break
                d = bytes(x for x in d if x != 0xFF)        # drop telnet IAC bytes (rough)
                self.q.stdin.write(d.replace(b'\n', b'\r') if b'\r' not in d else d)
                self.q.stdin.flush()
        except Exception:
            pass
        with self.cl:
            if c in self.clients:
                self.clients.remove(c)

    # ---- boot ----
    def boot_cic(self, start: int = 0) -> bool:
        """run the guest bring-up (or restore the snapshot); True when the HMI launched"""
        if self.snap.action == 'restore' and not self.ready_done:
            return self._restore()
        ok = self._cold_boot(start)
        self.boot_ok = ok
        return ok

    def _restore(self) -> bool:
        facts, con = self.snap.restore(self.qmp)
        self.out_buf.extend(con)
        self.timeline = facts.get('tl', []) + self.timeline
        for ln in con.replace(b'\r', b'\n').split(b'\n'):         # host files the cold run wrote from these lines (settings state)
            if ln.lstrip().startswith(b'CIC-STATE stat'):
                self._state_line(ln.decode('latin1').strip())
        now = time.time()
        self.t_start = now - facts['ready_rel']
        self.launch_t = self.t_start + facts['launch_rel']
        self.boot_s = facts['boot_s']
        self.nm_prepared = self.skip_menu = self.skip_nm = True
        self.boot_ok = facts['launched']
        self.connect_keys()
        ch = self._chardevs_connected()
        self.qmp([{'execute': 'cont'}])
        console.say('[snapshot] restored in %.1f s (state load %.2f s; cold boot to HMI-ready was %.0f s)' % (time.time() - self.t_created, self.snap.load_s, facts['ready_rel']))
        self._at_ready(chardevs=ch)
        return facts['launched']

    def _chardevs_connected(self, secs: float = 15) -> bool:
        """every client socket chardev (host pipes: video sink, shadow feeder) connected to its host end; not the USB phone's (aa):
        disconnected = no phone on the cable (hprelay.py), nor the Combox's: it comes later"""
        end = time.time() + secs
        bad: list = []
        while time.time() < end:
            r = self.qmp([{'execute': 'query-chardev'}])[0].get('return', [])
            bad = [c['label'] for c in r if c.get('filename', '').startswith('disconnected:') and c['label'] not in ('aa', 'combox')]
            if not bad:
                return True
            time.sleep(0.1)
        console.warn('[snapshot] WARNING: chardevs not connected: %s' % bad)
        return False

    def _at_ready(self, chardevs=None):
        """first HMI-ready of this process: save the snapshot (cold boot), then the same health check on every path"""
        self.ready_done = True
        self.ready_t = time.time()
        if self.snap.action == 'create':
            if not self.boot_ok or b'CIC-IOC-RESET' in bytes(self.out_buf) or self.resets:
                console.warn('[snapshot] not saved: the boot was not clean (launched %s, resets %s)' % (self.boot_ok, len(self.resets)))
            else:
                facts = {'launched': self.boot_ok, 'boot_s': self.boot_s, 'launch_rel': self.launch_t - self.t_start, 'ready_rel': time.time() - self.t_start,
                         'tl': self.timeline[-300:]}
                try:
                    self.snap.save(self.qmp, facts, bytes(self.out_buf))
                    console.say('[snapshot] saved %s in %.1f s (cold boot to HMI-ready %.0f s)' % (self.snap.saved, self.snap.save_s, facts['ready_rel']))
                except Exception as e:
                    console.warn('[snapshot] save failed: %s' % e)
        self.ready_mark = len(self.out_buf)
        if self.snap.mode == 'off':
            return
        if chardevs is None:
            chardevs = self._chardevs_connected()
        t = time.time()
        self.gsh('/bin/sleep 1', 60)
        dt = time.time() - t
        self.snap_health = {'console_and_timer': bool(self.typ_wait), 'sleep1_host_s': round(dt, 2), 'chardevs': chardevs, 'restored': self.snap.restored}
        (console.say if self.typ_wait and chardevs else console.warn)('[snapshot] health at HMI-ready (%s): console + guest timer %s (guest sleep 1 took %.2f s host), host pipes/chardevs %s' % (
            'restored' if self.snap.restored else 'cold', 'ok' if self.typ_wait else 'FAILED', dt, 'connected' if chardevs else 'NOT connected'))

    def stop(self):
        if self.ready_mark is not None and self.snap.mode != 'off' and self.q.poll() is None:
            t = bytes(self.out_buf[self.ready_mark:]).decode('latin1')
            self.snap_after = {'heartbeats_answered': t.count('Processed Heartbeat Response Message'), 'watchdog_failures': t.count('Watchdog failure '),
                               'ioc_resets': t.count('CIC-IOC-RESET')}
            console.say('[snapshot] after HMI-ready (%s run, %.0f s): %s' % ('restored' if self.snap.restored else 'cold', time.time() - self.t_start, self.snap_after))
        super().stop()

    def _cold_boot(self, start: int = 0) -> bool:
        """wait for the console shell, type the exports, run /etc/cic.sh, wait for the HMI launch"""
        sp = self.spec
        t0 = time.time()
        ok = self.wait_for('starting ksh', 90, start)
        time.sleep(3)
        u = sp.unit
        if u:                                         # the emulated car's bring-up (flash, HDD, network) runs inside cic.sh
            self.type('export UNIT_FACTORY="%s" NETDELAY="%d"' % ('' if u.meta['factory_done'] else '1', cfg.boot.netdelay))
            time.sleep(0.5)
        self.type('export CIC_UNIT="%s" CIC_APPS=""' % ('1' if u else ''))
        time.sleep(0.5)
        if sp.payload:
            self.type(sp.payload.guest_exports())                         # the payload disk /dev/hd1 is unpacked by cic.sh
            time.sleep(0.5)
        mtp = '-q /etc/mtp-queue.txt -i /dev/shmem/inj'
        for v in self.state.values():
            self.type('echo "%s" >> /dev/shmem/mtp-state.txt' % v)      # Settings devices + the saved state
        self.type('export HMIARGS="" LMARGS="" MTPARGS="%s" OTF="1" EEP="1" CH4OPTS=""' % mtp)
        time.sleep(1)
        # only images that carry the rules (older images' fake-mtp takes a single -R)
        self.type('[ -e /etc/cic-most.txt ] && MTPARGS="$MTPARGS -R /etc/cic-most.txt -R /dev/shmem/mtp-state.txt -S /dev/shmem/mtp-state.txt"')
        time.sleep(0.5)
        watchdog.typed_args(self)
        if sp.shadow:
            self.type(shadow_feature.guest_cmd())                         # guest end of the host pipe
            time.sleep(0.5)
        mark = len(self.out_buf)
        self.type('ksh /etc/cic.sh')
        factory = bool(u and not u.meta['factory_done'])
        if factory:
            console.say('[cic] FACTORY boot of unit %s: formatting the HDD partitions + seed (one time per profile, ~15-20 min)' % u.name)
        end = time.time() + 400 + (1800 if factory else 0)
        while ok and time.time() < end and not self.has('M4-HMI-LAUNCHED', mark):
            if u and any(self.has(t, mark) for t in ('UNIT-FACTORY-FAILED', 'UNIT-HDD-MOUNT-FAILED', 'UNIT-ABORT', 'CIC-ABORT')):
                text = bytes(self.out_buf[mark:]).decode('latin1')
                bad = [l.strip() for l in text.splitlines() if 'FAILED' in l or 'ABORT' in l]
                console.bad('[cic] UNIT BRING-UP FAILED (unit %s, state %s): %s\n  The HDD/flash of this unit is not usable. A QEMU older than patch 0034 '
                      '(emulator/qemu/patches/README.md) corrupts HDD writes: rebuild it with `cic qemu build`, then start the unit again with --fresh.'
                      % (u.name, u.dir, ' | '.join(bad[:4])))
                ok = False
                break
            if self.q.poll() is not None:
                break
            time.sleep(0.5)
        ok = ok and self.has('M4-HMI-LAUNCHED', mark)
        self.launch_t = time.time()
        self.boot_s = round(self.launch_t - t0)
        self.wait_for('fake-ch4: key serial', 30, mark)
        if not self.ks:
            self.connect_keys()                       # after an emulated IOC reset the host key channel is still connected
        return ok

    # ---- screen ----
    def shot(self, name: str) -> str | None:
        """screendump -> <out>/shot-<name>.ppm and .png; returns the .ppm path"""
        return self.screendump(os.path.join(self.out, 'shot-%s' % name))

    def wait_menu(self, secs: float = 240) -> bool:
        if self.skip_menu:
            self.skip_menu = False                    # restored: the menu was drawn when the snapshot was taken
            return True
        self.nm_prepare()                             # typed while the menu is still loading, so the bootstrap itself is one short line
        end = time.time() + secs
        while time.time() < end and self.q.poll() is None:
            time.sleep(1.5)
            p = self.shot('boot')
            if p and nonblack(p) > 50000:
                time.sleep(1)
                return True
        return False

    # ---- NetworkMaster / Monitor bootstrap ----
    # HmiMain answers each of the four telegrams within ~0.1 s (registry -> proxies active + notification registrations + C30 config,
    # acknowledged 130 ms later; Monitor / UserMonitorControl status -> enableScreen + second C30 config 20 ms later).  The sequence is
    # stored in the guest (/dev/shmem/nmboot) while the menu loads; fake-mtp's own 'wait MS' inject command spaces the telegrams and
    # nm_bootstrap appends the stored lines to the inject file with one short console line.
    def _type_fast(self, line: str):
        self.type(line, 0.012)

    def nm_prepare(self):
        if self.nm_prepared:
            return
        self.nm_prepared = True
        ent = [(0xE5, 1), (0xE5, 0xF), (0xE5, 2), (5, 0), (0xD1, 2), (0xC9, 0), (0xCF, 1), (0x10, 1), (0x6F, 1), (0x82, 0), (0xE1, 0),
               (3, 0), (0x50, 2)]              # audio ConnectionMaster, phone module (Combox): asked for connections, accept, hang up
        if self.shadow:                               # HmiMain only asks devices the registry lists
            ent += [x for x in shadow_feature.module().CAR_FBLOCKS if x not in ent]
        pl = b''.join(bytes([0x01, i + 1, fb, inst]) for i, (fb, inst) in enumerate(ent))
        n = 12 + len(pl)
        t = bytes([n >> 8, n & 255, 2, 0, 1, 0, 2, 0, 0x0A, 0x01, 0x0C, 0]) + pl
        c = bytes([0, 13, 2, 0, 1, 0, 2, 0, 0x0A, 0x00, 0x0C, 0, 2])
        seq = ['hex ' + ' '.join('%02X' % x for x in t), 'wait 300', 'hex ' + ' '.join('%02X' % x for x in c), 'wait 300']
        for fb, inst, fkt in ((0x6F, 1, 0x400), (0xD1, 2, 0x432)):      # screen enable: Monitor 6F.01 0x400, D1.02 0x432 UserMonitorControl
            seq += ['hex 00 0D 02 00 01 00 %02X %02X %02X %02X 0C 00 01' % (fb, inst, fkt >> 8, fkt & 255), 'wait 200']
        for i, line in enumerate(seq):
            self._type_fast('echo "%s" %s %s' % (line, '>>' if i else '>', NMBOOT))

    def nm_bootstrap(self, prime_wait: float = 2.5):
        """NetworkMaster 02.00 registry + Configuration=2, then Monitor 6F.01 / D1.02 status (screen enable)"""
        if self.skip_nm:
            self.skip_nm = False                      # restored: the bootstrap ran before the snapshot was taken
            return
        self.nm_prepare()
        self._type_fast('while read -r l; do echo "$l"; done < %s >> /dev/shmem/inj' % NMBOOT)
        time.sleep(1.0 + prime_wait)        # 1.0 s = the 'wait' lines; prime_wait lets the enableScreen redraw finish before a first shot
        if not self.ready_done:
            self._at_ready()

    def gsh(self, cmd: str, secs: float = 60) -> str:
        """run a guest shell command on the console, return its output (the text between two markers)"""
        self.nsh += 1
        m = 'GSH%dEND' % self.nsh
        mark = len(self.out_buf)
        self.type('%s; echo %s""%s' % (cmd, m[:3], m[3:]))      # marker split by "" so the echoed command line does not match
        self.typ_wait = self.wait_for(m + '\r', secs, mark) or self.wait_for(m + '\n', 1, mark)
        t = bytes(self.out_buf[mark:]).decode('latin1')
        e = t.find('%s""%s' % (m[:3], m[3:]))         # end of the echoed command (may wrap)
        i = t.find('\n', e if e >= 0 else 0)
        j = t.rfind(m)
        return t[i + 1:j] if j > i >= 0 else t
