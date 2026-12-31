"""iDrive key handling: key names, the serial frames the guest's fake-ch4 reads, and the timing of taps, holds and knob repeats.

Every key event goes down one channel (2-byte frames -> QEMU SCIF0 -> guest /dev/ser2 -> fake-ch4 -S), which feeds the raw IOC ch4 path and
appends fake-mtp inject commands for HmiMain, like one physical iDrive event on the car."""
import socket
import threading
import time
from typing import Callable

from .config import cfg

# event codes: must match fake-ch4.c ser_event
EV = dict(up=1, right=2, down=3, left=4, push=5, rot=6, MENU=7, BACK=8, OPTION=9, RADIO=10, CD=11, NAV=12, TEL=13, pad0=14, vol=15, mute=16, stat=0x3E, ping=0x3F)
PAD = ('up', 'right', 'down', 'left')
HARD = ('MENU', 'BACK', 'OPTION', 'RADIO', 'CD', 'NAV', 'TEL')
TURN = {'rotl': ('rot', 0), 'rotr': ('rot', 1), 'vol-': ('vol', 0), 'vol+': ('vol', 1)}      # the two knobs: one detent, repeated while held
KEY_NAMES = PAD + HARD + ('mute', 'enter', 'fire', 'esc', 'quit') + tuple(TURN)


def frame(ev: int, down: bool) -> bytes:
    b0 = 0x80 | (0x40 if down else 0) | ev
    return bytes([b0, (~b0) & 0x7F])


class SerialSink:
    """CH4 backend: sink(name, down) writes one frame through `write(bytes)`"""
    def __init__(self, write: Callable[[bytes], None]):
        self.write = write

    def __call__(self, name, down):
        self.write(frame(EV[name] if isinstance(name, str) else name, bool(down)))


class Keys:
    """iDrive semantics on top of key edges: pad edges, knob click and long press, FIRE refire, rotate repeat, hard keys.
    Times marked guest are guest seconds (the emulated unit runs slower than the wall clock)."""
    FIRE_REFRESH, ESC_HOLD, CLICK = 0.45, 0.70, 0.08      # guest s
    BACK_QUIT = 1.3                                       # guest s: BACK held as a long press
    ROT_DELAY, ROT_RATE = 0.40, 0.09                      # host s: a held rotate key starts repeating after ROT_DELAY (a tap is one detent)

    def __init__(self, sink, speed: float | None = None):
        self.speed = speed or cfg.keys.guest_speed
        self.sink = sink
        self.down: set = set()
        self.timers: dict = {}
        self.lock = threading.Lock()

    def hs(self, guest_s: float) -> float:
        """guest seconds -> host seconds"""
        return min(guest_s / max(self.speed, 0.1), 6.0)

    def _later(self, key, dt, fn):
        t = threading.Timer(dt, fn)
        t.daemon = True
        with self.lock:
            old = self.timers.pop(key, None)
            if old:
                old.cancel()
            self.timers[key] = t
        t.start()

    def _cancel(self, key):
        with self.lock:
            t = self.timers.pop(key, None)
        if t:
            t.cancel()

    def press(self, name: str):
        if name in self.down:
            return                                         # autorepeat
        self.down.add(name)
        if name in PAD or name in HARD or name == 'mute':
            self.sink(name, 1)
        elif name == 'fire':
            self.sink('push', 1)
            self._later('fire', self.hs(self.FIRE_REFRESH), self._refire)
        elif name == 'enter':
            self.sink('push', 1)
            self._later('enter', self.hs(self.CLICK), lambda: self._end('enter'))
        elif name == 'esc':
            self.sink('push', 1)
            self._later('esc', self.hs(self.ESC_HOLD), lambda: self._end('esc'))
        elif name in TURN:
            self._turn(name)
        elif name == 'quit':                               # BACK held long
            self.sink('BACK', 1)
            self._later('quit', self.hs(self.BACK_QUIT), lambda: (self.sink('BACK', 0), self.down.discard('quit')))

    def _end(self, name):
        self.sink('push', 0)
        self.down.discard(name)

    def _refire(self):
        if 'fire' in self.down:
            self.sink('push', 0)
            self.sink('push', 1)
            self._later('fire', self.hs(self.FIRE_REFRESH), self._refire)

    def _turn(self, name, first=True):
        if name in self.down:
            self.sink(*TURN[name])
            self._later(name, self.ROT_DELAY if first else self.ROT_RATE, lambda: self._turn(name, False))

    def release(self, name: str):
        if name not in self.down:
            return
        self.down.discard(name)
        if name in PAD or name in HARD or name == 'mute':
            self.sink(name, 0)
        elif name == 'fire':
            self._cancel('fire')
            self.sink('push', 0)
        elif name in TURN:
            self._cancel(name)
        # enter and esc release themselves on their timers

    def hold(self, name: str, secs: float):
        self.press(name)
        time.sleep(secs)
        self.release(name)

    def tap(self, name: str, secs: float | None = None):
        self.hold(name, secs if secs is not None else self.hs(0.12))

    def detent(self, direction: int):
        """one knob detent: +1 clockwise, -1 counter-clockwise"""
        self.sink('rot', 1 if direction > 0 else 0)


# key names the QEMU window sends (QEMU QKeyCode, hw/sh4/cic-keys.c) -> logical keys
QCODE_MAP = {'left': 'left', 'right': 'right', 'up': 'up', 'down': 'down', 'spc': 'fire', 'ctrl': 'fire', 'ctrl_r': 'fire',
             'ret': 'enter', 'kp_enter': 'enter', 'esc': 'esc', 'q': 'rotl', 'e': 'rotr', 'comma': 'rotl', 'dot': 'rotr',
             '1': 'MENU', '2': 'BACK', '3': 'OPTION', '4': 'RADIO', '5': 'CD', '6': 'NAV', '7': 'TEL',
             'equal': 'vol+', 'kp_add': 'vol+', 'minus': 'vol-', 'kp_subtract': 'vol-', 'm': 'mute',
             'backspace': 'quit', 'delete': 'quit'}


class QemuKeySource:
    """Keys typed into the QEMU window arrive as lines 'D <qcode>' / 'U <qcode>' on a unix socket (patch 0022); this maps them to
    logical keys.  F12 calls on_quit."""
    def __init__(self, path: str, keys: Keys, on_quit: Callable[[], None] | None = None):
        self.keys = keys
        self.on_quit = on_quit
        self.sock = socket.socket(socket.AF_UNIX)
        for _ in range(100):
            try:
                self.sock.connect(path)
                break
            except OSError:
                time.sleep(0.1)
        threading.Thread(target=self._run, daemon=True).start()

    def _run(self):
        buf = b''
        while True:
            try:
                data = self.sock.recv(256)
            except OSError:
                break
            if not data:
                break
            buf += data
            while b'\n' in buf:
                line, buf = buf.split(b'\n', 1)
                w = line.decode('latin1').split()
                if len(w) != 2:
                    continue
                down, q = w[0] == 'D', w[1]
                if q == 'f12' and down:
                    if self.on_quit:
                        self.on_quit()
                    continue
                name = QCODE_MAP.get(q)
                if name:
                    (self.keys.press if down else self.keys.release)(name)
