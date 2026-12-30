"""`cic run --recovery DUMP`: BMW's recovery (programming) system, from a flash dump, on an emulated copy of the whole flash chip.

The flash copy is <unit>/recovery-flash.img (128 MiB, made from DUMP; the dump is only read).  It stays between runs like the
unit's hard disk, so a flash that was left half written can be looked at again; --fresh starts over.

The boot loader (IPL) itself does not run here.  `next_start` decides as it does (docs/research/BOOT-CHAIN.md, "What the IPL starts"): at the
start of the run, and again whenever the system restarts.  The normal system cannot be started from this flash copy: then the run ends and
says so."""
import os
import shutil
import struct
import sys
import threading
import time

import paths

from . import console, control, fat
from .guest import Guest, Spec
from .session import Session

sys.path.insert(0, paths.IMAGE_BUILDER)
import recovery_image

FLASH_SIZE, SECTOR = 128 << 20, 0x40000
FPGA, FPGA_COPY, TAG = 0x40000, 0x100000, b'.HDG'
SYSTEMS = {'normal': 0x280000, 'recovery': 0x6dc0000}
PLUG_WAIT = 12                          # BMW's script launcher ignores a stick for the first 10 s after its own start


def make_flash(dump: str, out: str):
    """the whole chip as one file, from a dump: a folder with the partition images, or one file"""
    parts = [os.path.join(dump, 'fs0p%d.img' % i) for i in range(8)] if os.path.isdir(dump) else [dump]
    missing = [os.path.basename(p) for p in parts if not os.path.isfile(p)]
    if missing:
        raise SystemExit('%s: %s missing; the recovery system needs a dump of the whole flash (a folder with fs0p0.img .. fs0p7.img, or one file)' % (dump, ', '.join(missing)))
    with open(out + '.tmp', 'wb') as o:
        for p in parts:
            with open(p, 'rb') as f:
                shutil.copyfileobj(f, o, 1 << 20)
        size = o.tell()
    if size != FLASH_SIZE:
        os.remove(out + '.tmp')
        raise SystemExit('%s: %d bytes, not the %d of the whole flash' % (dump, size, FLASH_SIZE))
    os.replace(out + '.tmp', out)


def clear_tag(flash: str):
    """what BMW's programming does before its first erase: 4 zero bytes over the tag"""
    with open(flash, 'r+b') as f:
        f.seek(FPGA)
        f.write(b'\0' * 4)


def next_start(flash: str) -> tuple[str, str]:
    """(normal | recovery | none, why): what the IPL starts from this flash"""
    with open(flash, 'rb') as f:
        def at(o, n):
            f.seek(o)
            return f.read(n)

        def startup_ok(o):
            head = at(o, 0x24)
            size = struct.unpack_from('<I', head, 0x20)[0]                    # with its own checksum, which the IPL checks
            if head[:4] != b'\xeb\x7e\xff\x00' or size % 4 or size > 1 << 20:
                return False
            return sum(struct.unpack('<%dI' % (size // 4), at(o, size))) & 0xffffffff == 0
        first, copy = at(FPGA, SECTOR), at(FPGA_COPY, SECTOR)
        ok = {k: startup_ok(o) for k, o in SYSTEMS.items()}
    if first[:4] == TAG and first == copy:
        if ok['normal']:
            return 'normal', 'the FPGA set and its tag are complete'
        why = 'the start of the normal system is damaged'
    elif first[:4] == TAG:
        # whether the FPGA takes a damaged set only the hardware can tell: it has its own check
        why = 'the FPGA set has its tag but is damaged (it is not like its copy)'
    else:
        why = 'the FPGA tag is gone (%s)' % first[:4].hex()
    if copy[:4] != TAG:
        return 'none', why + ', and the copy of the FPGA set has no tag'
    return ('recovery', why) if ok['recovery'] else ('none', why + ', and the recovery system is damaged')


class Recovery(Guest):
    """the recovery system on its serial console"""
    def boot(self, start: int = 0) -> bool:
        ok = self.wait_for('READY.', 120, start)
        self.boot_ok = ok
        self.boot_s = round(time.time() - (self.resets[-1] if self.resets else self.t_start))
        return ok


class RecoverySession(Session):
    def __init__(self, name: str, spec: Spec, console_port: int, flash: str, stick: str | None):
        super().__init__(name, spec, None, None, console_port, headless=True)       # it draws nothing here: no window
        self.flash, self.stick, self.plugs = flash, stick, 0
        self.wanted = threading.Event()          # `cic ctl reset`: done by serve(), like the unit's own restarts

    def start_guest(self):
        self.guest = Recovery(self.spec, self.console_port)
        self.server = control.Server(self, control.socket_path(self.name))

    def status(self, ready: bool) -> dict:
        return dict(super().status(ready), recovery={'flash': self.flash, 'next_start': next_start(self.flash)[0], 'stick': self.stick if self.plugs else None})

    def qmp(self, cmd: str, **args) -> dict:
        r = self.guest.qmp([{'execute': cmd, 'arguments': args}])[0]
        if 'error' in r:
            raise RuntimeError('%s: %s' % (cmd, r['error'].get('desc')))
        return r['return']

    def plug(self):
        """the stick into the socket; pulled first when it is in, as by hand"""
        if self.plugs:
            self.qmp('device_del', id='stick%d' % self.plugs)
            time.sleep(3)
        self.plugs += 1
        self.qmp('device_add', driver='usb-storage', drive='stick', id='stick%d' % self.plugs, bus='usb-bus.1')
        console.say('USB stick %s plugged in' % self.stick)

    def bring_up(self, start: int = 0):
        g = self.guest
        if not g.boot(start):
            console.bad('the recovery system did not come up')
            return self.done.set()
        self.server.ready.set()
        console.good('BMW\'s recovery system is up after %d s: telnet 127.0.0.1:%d, or the console.' % (g.boot_s, self.spec.unit.ports['telnet']))
        if self.stick:
            time.sleep(PLUG_WAIT)
            if not self.done.is_set() and not g.resetting:
                self.plug()

    def restart(self, why: str):
        """the unit restarts: go on as the IPL does"""
        g = self.guest
        g.resetting = True
        self.server.ready.clear()
        g.resets.append(time.time())
        system, reason = next_start(self.flash)
        console.say('%s. Next start: %s system (%s)' % (why, system, reason))
        if system != 'recovery':
            return self.done.set()
        mark = len(g.console)
        for cmd, args in (('set-action', {'reboot': 'reset'}), ('system_reset', {}), ('set-action', {'reboot': 'shutdown'}), ('cont', {})):
            self.qmp(cmd, **args)
        g.resetting = False
        threading.Thread(target=self.bring_up, args=(mark,), daemon=True).start()

    def reset(self) -> str:
        self.wanted.set()
        return 'ok: a restart now starts the %s system' % next_start(self.flash)[0]

    def serve(self) -> int:
        g = self.guest
        console.say('starting BMW\'s recovery system ... console: nc localhost %d ; control: cic ctl%s sh|logs|wait-line|status|quit' % (
            self.console_port, '' if self.name == 'car' else ' --unit ' + self.name))
        g.connect_keys()
        threading.Thread(target=self.bring_up, daemon=True).start()
        seen = 0
        try:
            while not self.done.is_set() and g.q.poll() is None:
                time.sleep(0.5)
                i = bytes(g.console).find(b'CIC-IOC-RESET', seen)
                if self.wanted.is_set():
                    self.wanted.clear()
                    self.restart('Reset')
                elif i >= 0:                               # the Bootloader told the IOC to restart the unit
                    seen = i + 1
                    self.restart('The IOC restarts the unit')
                elif self.qmp('query-status')['status'] == 'shutdown':
                    self.restart('The system restarted the unit')
        except KeyboardInterrupt:
            pass
        return 0 if g.boot_ok else 1


def run(name: str, profile: str, dump: str, stick: str | None = None, wake: int = recovery_image.WAKE, fresh: bool = False,
        ephemeral: bool = False, out: str | None = None) -> int:
    from . import session, unit as units
    if stick and not os.path.isdir(stick):
        raise SystemExit('--stick %s: no such folder' % stick)
    if not os.path.isfile(os.path.join(paths.GUEST_FAKES, 'recovery/build/fake-recboard')):
        raise SystemExit('the programs for the recovery system are not built: run `cic image build`')
    out = session.start_run(out)
    unit = units.Unit(name, prof=profile, fresh=fresh, ephemeral=ephemeral)
    if not unit.meta['factory_done']:
        raise SystemExit('unit %s has no formatted hard disk yet: start it once without --recovery (cic run %s)' % (name, name))
    flash = os.path.join(unit.dir, 'recovery-flash.img')
    if not os.path.exists(flash):
        make_flash(dump, flash)
    system, why = next_start(flash)
    if system == 'normal':
        console.say('the flash would start the normal system (%s): clearing the FPGA tag, as BMW\'s programming does' % why)
        clear_tag(flash)
    elif system == 'none':
        raise SystemExit('nothing on this flash can start (%s): use --fresh' % why)
    else:
        console.say('the flash starts the recovery system: %s' % why)
    ifs = os.path.join(out, 'recovery.ifs')
    recovery_image.build(flash, ifs, wake)
    spec = Spec(ifs=ifs, qemu=paths.QEMU_BIN, out=out, window=False, unit=unit, snapshot='off', watchdog='off')
    stick_img, stick_out = os.path.join(out, 'stick.img'), os.path.join(out, 'stick')
    sess = None
    try:
        ports = unit.start()
        spec.qextra += unit.recovery_args(flash) + ['-action', 'reboot=shutdown,shutdown=pause']
        if stick:
            fat.make(stick, stick_img)
            spec.qextra += ['-blockdev', 'driver=raw,node-name=stick,file.driver=file,file.filename=%s' % stick_img.replace(',', ',,')]
        console.say(unit.banner())
        sess = RecoverySession(name, spec, ports['console'], flash, stick)
        sess.start_guest()
        return sess.serve()
    finally:
        if sess:
            sess.finish()
            if stick:
                fat.extract(stick_img, stick_out)
                console.say('the stick as the unit left it: %s' % stick_out)
        unit.stop(None)
