"""One QEMU process: command line, console capture, key serial channel, QMP, screendumps.  Stdlib only."""
import json
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

from . import console
from .config import cfg
from .keys import frame


def ifs_entry(path: str) -> str:
    """entry point of a boot image (startup_header.startup_vaddr, u32 at offset 12); it moves whenever the startup program changes size"""
    with open(path, 'rb') as f:
        head = f.read(16)
    if struct.unpack_from('<I', head, 0)[0] != 0x00ff7eeb:
        raise SystemExit('%s: not a QNX startup image' % path)
    return '0x%08x' % struct.unpack_from('<I', head, 12)[0]


def running_machines() -> int:
    out = subprocess.run('pgrep -x qemu-system-sh4 | wc -l', shell=True, capture_output=True, text=True).stdout
    return int(out.strip() or 0)


def wait_for_slot(limit: int | None = None, cap: float = 2700) -> bool:
    """wait while `limit` qemu-system-sh4 run machine-wide (other sessions may be running some)"""
    limit = limit or cfg.qemu.max_machines
    waited = 0
    while running_machines() >= limit:
        if waited == 0:
            console.warn('waiting for a QEMU slot (>= %d qemu-system-sh4 running)' % limit)
        if waited >= cap:
            return False
        time.sleep(20)
        waited += 20
    return True


def free_ports(n: int) -> list[int]:
    """n free TCP ports on 127.0.0.1"""
    socks = [socket.socket() for _ in range(n)]
    try:
        for s in socks:
            s.bind(('127.0.0.1', 0))
        return [s.getsockname()[1] for s in socks]
    finally:
        for s in socks:
            s.close()


class Qemu:
    """the emulated machine: `ifs` boot image, `out` run directory, `extra` more QEMU arguments (unit disks, host pipes)"""
    @staticmethod
    def sound(window: bool, file: str = '') -> list[str]:
        """where the unit's sound goes: with a window the default output of the system this runs on (QEMU finds it), without one nowhere.
        file: put before the name when it goes to a file (the Combox beside the CIC has its own)"""
        out = re.sub(r'path=(.*/)?', lambda m: m[0] + file, cfg.sound.output)
        return ['-audio', out] if out != 'auto' else [] if window else ['-audio', 'driver=none']

    def __init__(self, qemu_bin: str, ifs: str, out: str, window: bool, extra: list[str], sound: list[str] | None = None):
        self.out = out
        self.work = tempfile.mkdtemp(prefix='cicemu')
        self.qmp_path = os.path.join(self.work, 'qmp.sock')
        self.qkeys_path = os.path.join(self.work, 'qkeys.sock')
        self.key_path = os.path.join(self.work, 'key.sock')
        self.window = window
        disp = (['-display', 'cocoa' if sys.platform == 'darwin' else 'gtk', '-chardev', 'socket,id=keys,path=%s,server=on,wait=off' % self.qkeys_path, '-device', 'cic-keys,chardev=keys']
                if window else ['-display', 'none'])
        cmd = [qemu_bin, '-M', 'r2d', '-cpu', 'sh7785', '-monitor', 'none', '-qmp', 'unix:%s,server,nowait' % self.qmp_path,
               '-serial', 'unix:%s,server,nowait' % self.key_path, '-serial', 'stdio',
               '-rtc', 'base=localtime',             # the clock in the car (guest/fakes/clock.h)
               '-device', 'loader,file=%s,addr=0x08010000,force-raw=on' % ifs, '-device', 'loader,addr=%s,cpu-num=0' % ifs_entry(ifs),
               '-d', 'guest_errors,unimp', '-D', os.path.join(out, 'qemu.log')] + disp + (self.sound(window) if sound is None else sound) + list(extra)
        self.q = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.out_buf = bytearray()          # everything the guest console printed
        self.echo = False
        self.on_out = None                  # callable(bytes) fed with every console chunk
        self.timeline: list[str] = []
        self.t_start = time.time()
        self.ks = None                      # key serial socket
        self.klock = threading.Lock()
        threading.Thread(target=self._read, daemon=True).start()

    @property
    def console(self) -> bytearray:
        return self.out_buf

    def _read(self):
        buf = b''
        while True:
            chunk = self.q.stdout.read1(65536)
            if not chunk:
                break
            self.out_buf.extend(chunk)
            now = time.time()
            buf += chunk
            if self.on_out:
                self.on_out(chunk)
            while b'\n' in buf:
                line, buf = buf.split(b'\n', 1)
                text = line.decode('latin1').strip()
                self.timeline.append('%.1f %s' % (now - self.t_start, text[:100]))
                if self.echo and text.startswith('CH4SER'):
                    console.say('[guest]' + ' ' + text)

    def front(self):
        """best effort: bring the QEMU window to the front"""
        if os.uname().sysname != 'Darwin':
            return
        time.sleep(1.5)
        subprocess.run(['osascript', '-e', 'tell application "System Events" to set frontmost of (first process whose unix id is %d) to true' % self.q.pid],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=10)

    def has(self, text: str, start: int = 0) -> bool:
        return text.encode() in bytes(self.out_buf[start:])

    def wait_for(self, text: str, secs: float, start: int = 0) -> bool:
        end = time.time() + secs
        while time.time() < end:
            if self.has(text, start):
                return True
            if self.q.poll() is not None:
                return self.has(text, start)
            time.sleep(0.1)
        return False

    def type(self, line: str, delay: float = 0.001):
        """type one line on the guest's serial console"""
        for ch in line.encode() + b'\r':
            try:
                self.q.stdin.write(bytes([ch]))
                self.q.stdin.flush()
            except Exception:
                return
            time.sleep(delay)

    def connect_keys(self):
        k = socket.socket(socket.AF_UNIX)
        k.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 4096)
        for _ in range(100):
            try:
                k.connect(self.key_path)
                break
            except OSError:
                time.sleep(0.1)
        self.ks = k

    def write_key_bytes(self, data: bytes):
        with self.klock:
            self.ks.sendall(data)

    def send_key(self, ev: int, down: bool):
        self.write_key_bytes(frame(ev, down))

    def qmp(self, cmds: list[dict], timeout: float = 30) -> list[dict]:
        c = socket.socket(socket.AF_UNIX)
        c.settimeout(timeout)
        for _ in range(100):
            try:
                c.connect(self.qmp_path)
                break
            except OSError:
                time.sleep(0.1)
        f = c.makefile('rw')
        f.readline()

        def call(x):
            f.write(json.dumps(x) + '\n')
            f.flush()
            while True:
                r = json.loads(f.readline())
                if 'return' in r or 'error' in r:
                    return r
        call({'execute': 'qmp_capabilities'})
        res = [call(x) for x in cmds]
        c.close()
        return res

    def screendump(self, base: str) -> str | None:
        """screen -> base.ppm and base.png; returns the .ppm path"""
        try:
            self.qmp([{'execute': 'screendump', 'arguments': {'filename': base + '.ppm', 'format': 'ppm'}},
                      {'execute': 'screendump', 'arguments': {'filename': base + '.png', 'format': 'png'}}])
            return base + '.ppm'
        except Exception:
            return None

    def stop(self):
        try:
            self.q.terminate()
            self.q.wait(5)
        except Exception:
            try:
                self.q.kill()
            except Exception:
                pass
        try:
            with open(os.path.join(self.out, 'timeline.txt'), 'w') as f:
                f.write('\n'.join(self.timeline[-300:]))
            with open(os.path.join(self.out, 'console.log'), 'wb') as f:
                f.write(bytes(self.out_buf).replace(b'\r\n', b'\n').replace(b'\r', b'\n'))
        except Exception:
            pass
        shutil.rmtree(self.work, ignore_errors=True)
