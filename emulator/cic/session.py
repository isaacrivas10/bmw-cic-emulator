"""`cic run`: one emulated unit from start to quit.  Builds the run (image, unit, features), boots it, serves the control socket and
passes the window's keys to the guest."""
import os
import signal
import sys
import threading
import time

import paths

from . import console, control, unit as units
from .config import cfg
from .features import aa as aa_feature, apps as apps_feature, combox as combox_feature, shadow as shadow_feature, stick as stick_feature, watchdog
from .guest import Guest, Spec
from .keys import QemuKeySource
from .qemu import free_ports
from .screen import nonblack

APPS_HELP = 'Apps: CD/Multimedia (Enter), Left, rotate to "Apps", Enter: the list of apps; Enter on one, Enter on "Open"; MENU (key 1) leaves an app.'


class Session:
    def __init__(self, name: str, spec: Spec, aa: aa_feature.AaHost | None, combox: combox_feature.Combox | None, console_port: int, headless: bool):
        self.name, self.spec, self.aa, self.combox, self.headless = name, spec, aa, combox, headless
        self.done = threading.Event()
        self.console_port = console_port
        self.guest: Guest = None
        self.server: control.Server = None
        self.stick: stick_feature.Stick = None

    # ---- what the control socket reports ----
    def status(self, ready: bool) -> dict:
        g, u, sp = self.guest, self.spec.unit, self.spec
        s = g.snap
        return {'hmi_ready': ready, 'name': self.name, 'unit': u.name if u else None, 'ports': getattr(u, 'ports', None), 'ephemeral': u.ephemeral if u else None,
                'apps': sp.apps, 'shadow': sp.shadow_source or None, 'out': sp.out, 'watchdog': sp.watchdog, 'console_port': self.console_port,
                'boot': {'launched': g.boot_ok, 'boot_s': g.boot_s, 'ready_s': round(g.ready_t - g.t_start, 1) if g.ready_t else None},
                'snapshot': {'mode': s.mode, 'action': s.action, 'why': s.why, 'saved': s.saved, 'restored': s.restored, 'health': g.snap_health, 'after': g.snap_after},
                'resets': len(g.resets), 'reboots': g.reboots, 'ready_mark': g.ready_mark, 'boot_mark': g.boot_mark,
                'aa': {'overlay': self.aa.ovl, 'relay_log': self.aa.relay_log, 'vlog': self.aa.vlog} if self.aa else None}

    def quit(self):
        self.done.set()

    def reset(self) -> str:
        """the control command `reset`: IOC reset, back when the menu is"""
        g = self.guest
        self.server.ready.clear()
        g.rebringup_menu = True
        watchdog.reset(g, 'ctl reset')
        p = g.shot('ctl-reset')
        self.server.ready.set()
        return 'ok' if p and nonblack(p) > 50000 else 'ERR HMI menu not drawn after the reset'

    # ---- the run ----
    def start_guest(self):
        self.guest = Guest(self.spec, self.console_port)
        self.guest.echo = True
        self.stick = stick_feature.Stick(self.guest, self.spec.out, self.spec.unit)
        self.server = control.Server(self, control.socket_path(self.name))

    def boot_hmi(self):
        g, sp = self.guest, self.spec
        if g.wait_menu(cfg.boot.menu_wait):
            g.nm_bootstrap()
            self.server.ready.set()
            console.good('HMI ready (iDrive keys now drive the menu).')
            if b'UNIT-FLASH-ABSENT /mnt/EFS_RO' in g.console:
                console.warn("The unit's flash /mnt/EFS_RO is not there: QEMU or the image is older than this checkout.  Run `cic qemu build` and `cic image build`.")
            if g.shadow:
                if cfg.shadow.autostart:
                    g.shadow.live()
                    console.say('Shadow mode: car state + controller events from %s now drive the HMI.' % sp.shadow_source)
                else:
                    console.warn('Shadow mode: waiting for the control command `shadow live`.')
            if g.shadow and g.shadow.engine:
                self.server.type('/mnt/hbuser/emu/moip-relay %s %d > /dev/shmem/moip.log 2>&1 &' % (units.HOST_IP, g.shadow.engine.port))
                console.say('Shadow mode: the apps read the engine of %s.' % g.shadow.engine.source)
            if sp.apps:
                console.say(APPS_HELP)
            if sp.stick:
                r = self.server.run('stick ' + sp.stick)
                if r != 'ok':
                    console.bad(r)

    def serve(self) -> int:
        g, sp = self.guest, self.spec
        console.say('booting the CIC%s ... console: 127.0.0.1 port %d ; control: cic ctl%s ...  (socket %s)%s' % (
            ' (apps)' if sp.apps else ' (shadow)' if sp.shadow_source else '', self.console_port, '' if self.name == 'car' else ' --unit ' + self.name, self.server.path,
            '' if self.headless else '; type into the QEMU window (click it once if not focused).'))
        if not g.boot_cic():
            console.bad('boot failed')
            return 1
        threading.Thread(target=self.boot_hmi, daemon=True).start()
        if g.window:
            g.front()
            QemuKeySource(g.qkeys_path, self.server.keys, on_quit=self.done.set)
        try:
            while not self.done.is_set() and g.q.poll() is None:
                time.sleep(0.3)
        except KeyboardInterrupt:
            pass
        for n in list(self.server.keys.down):
            self.server.keys.release(n)
        return 0

    def finish(self):
        """end of the run: native-AA logs, the shadow report, then the machine, the helpers and the unit's guard report"""
        g, sp = self.guest, self.spec
        if g is None:
            return
        try:
            if sp.apps and g.q.poll() is None:
                try:
                    got = aa_feature.pull_logs(g, os.path.join(sp.out, 'aa-logs'))
                    if got:
                        console.say('native AA logs copied to the Mac: %s' % ', '.join(got))
                except Exception as e:
                    console.warn('native AA log pull failed: %s' % e)
            if g.shadow:
                filt = ''
                if g.q.poll() is None:
                    try:
                        filt = g.gsh('while read -r l; do case "$l" in *"MTP mirror"*|*"mirror answer"*|*"mirror:"*|*"err inject"*) echo "$l";; esac; done < /dev/shmem/mtp.log', 240)
                    except Exception:
                        pass
                self.shadow_report(g.shadow.stop(filt))
        finally:
            if self.server:
                self.server.close()
            g.stop()
            if self.stick:
                self.stick.close()
            if self.aa:
                self.aa.stop()

    def shadow_report(self, rep: dict):
        import json
        text = shadow_feature.module().report_text(rep)
        console.say(text)
        base = self.guest.shadow.br.out
        with open(base + '.report.json', 'w') as f:
            json.dump(rep, f, indent=1)
        with open(os.path.join(self.spec.out, 'shadow-report.txt'), 'w') as f:
            f.write(text + '\n')
        console.say('shadow session: %s (+ .report.json; `cic shadow report %s` decodes it again)' % (base, base))


def start_run(out: str | None) -> str:
    """what every kind of run needs first: QEMU, and its output directory (returned)"""
    if not os.path.isfile(paths.QEMU_BIN):
        raise SystemExit('QEMU %s is missing: build it with `cic qemu build`' % paths.QEMU_BIN)
    out = os.path.abspath(out) if out else os.path.join(paths.RUNS, 'run', time.strftime('%Y%m%dT%H%M%S'))
    os.makedirs(out, exist_ok=True)
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))        # kill/pkill: still run the finally blocks (QEMU, relay, sink)
    return out


def run(name: str = 'car', profile: str = paths.DEFAULT_PROFILE, headless: bool = False, enable_apps: bool = False, aa_conf: str | None = None,
        shadow: str = '', fresh: bool = False, snapshot_mode: str = 'auto', watchdog: str = 'car', ephemeral: bool = False,
        out: str | None = None, image: str | None = None, stick: str | None = None) -> int:
    """start a unit and serve it until it is quit; returns the exit status"""
    if aa_conf and not enable_apps:
        raise SystemExit('--aa-conf needs --enable-apps')
    if aa_conf:
        if not os.path.isfile(aa_conf):
            raise SystemExit('--aa-conf %s: no such file' % aa_conf)
        aa_conf = os.path.abspath(aa_conf)
    if stick and not os.path.isdir(stick):
        raise SystemExit('--stick %s: no such folder' % stick)
    stock = units.profile(profile)['image']
    default, hint = (stock.replace('.ifs', '-apps.ifs'), ' --enable-apps') if enable_apps else (stock, '')
    ifs = os.path.abspath(image or paths.image(default))
    if not os.path.isfile(ifs):
        raise SystemExit('image %s is missing: build it with `cic image build%s`' % (ifs, hint))
    out = start_run(out)
    with open(ifs, 'rb') as f:
        has_unit_stack = b'etc/hddmgr.conf' in f.read()            # only the unit images carry the car's HDD/flash/network stack
    if enable_apps and not has_unit_stack:
        raise SystemExit('--enable-apps needs an image with the unit stack (%s has none)' % os.path.basename(ifs))
    unit = units.Unit(name, prof=profile, fresh=fresh, ephemeral=ephemeral) if has_unit_stack else None
    if enable_apps and not unit.meta['factory_done']:
        raise SystemExit('unit %s has not had its factory boot yet (the first boot of profile %s formats its HDD): start it once without '
                         '--enable-apps (cic run %s), quit, then with --enable-apps' % (name, unit.meta['profile'], name))
    spec = Spec(ifs=ifs, qemu=paths.QEMU_BIN, out=out, window=not headless, unit=unit, snapshot=snapshot_mode, apps=enable_apps, watchdog=watchdog,
                aa_conf=aa_conf, shadow_source=shadow, stick=os.path.abspath(stick) if stick else None)
    aa = combox = None
    sess = None
    try:
        if unit:
            if enable_apps:
                spec.payload = apps_feature.Payload(os.path.join(unit.dir, 'apps-payload.tar'), aa_feature.lines_for(aa_conf), engine=bool(shadow))
                unit.ssh_key = apps_feature.CLIENT_KEY if spec.payload.ssh else None
            ports = unit.start()
            if not ephemeral:
                spec.state_path = unit.state                       # the settings state lives in the unit
            if not unit.meta['factory_done'] and not os.path.exists(unit.seed):
                unit.build_seed()
            spec.qextra += unit.qemu_args(factory=not unit.meta['factory_done'])
            if spec.payload:
                spec.qextra += spec.payload.qemu_args()
                spec.payload.known_hosts(os.path.join(unit.dir, 'keys', 'known_hosts'), ports['ssh'])
            console_port = ports['console']
            console.say(unit.banner())
            if spec.payload:
                console.say('  apps: %s (payload %s)%s' % (', '.join(spec.payload.apps), spec.payload.id, '; ssh -p %d root@127.0.0.1 (key %s) once the network is up'
                      % (ports['ssh'], apps_feature.CLIENT_KEY) if spec.payload.ssh else ''))
        else:
            console_port = free_ports(1)[0]
            console.warn('[cic] image %s has no unit stack (flash, HDD, network): no network, no persistent disks' % os.path.basename(ifs))
        if enable_apps:
            aa = aa_feature.AaHost(out, cfg.aa.phone_port)
            spec.qextra += aa.qemu_args()
        if shadow:
            spec.shadow = shadow_feature.session(shadow, os.path.join(out, 'shadow.mirror'), apps=enable_apps)
            spec.qextra += spec.shadow.qemu_args()
        if cfg.combox.start and not shadow:                        # in shadow mode the car's own Combox speaks
            combox = combox_feature.Combox(out, heard=not headless)
            spec.qextra += combox.qemu_args()
        sess = Session(name, spec, aa, combox, console_port, headless)
        sess.start_guest()
        if combox:
            combox.watch(sess.guest)
        return sess.serve()
    finally:
        if combox:
            combox.stop()
        if sess:
            sess.finish()
        elif aa:
            aa.stop()
        if unit:
            unit.stop(bytes(sess.guest.console).decode('latin1') if sess and sess.guest else '')
