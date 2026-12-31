"""A stand-in for the CIC's diagnosis service (127.0.0.1:10200, "MOIP") with the control units of an F-series car, for tests/test_car.py.  Protocol: third_party/cic-bmw-diagnostics, tests/test_link.py and third_party/cfw-diag/moip.c.  .sent: every request that arrived."""
import socket
import threading
import time

# address -> (UDS index, fault records: code24, status), or for a unit that speaks KWP2000 ((variant, index), fault records: code16, status).  0F1090 = MSD85, N63: the engine of a 650i
UNITS = {0x12: (0x0F1090, ((0x021201, 0x2C), (0x021204, 0x2F))), 0x10: (0x0F1190, ()), 0x40: (0x0F0A00, ((0x930A11, 0x28),)), 0x60: (0x0F0B00, ()), 0x63: (0x0F0C00, ())}


class Car:
    def __init__(self, port: int = 0, units=None):
        self.units, self.sent, self.sessions = dict(UNITS if units is None else units), [], 0
        self.before = None                                                 # called with each request, to change ENGINE
        self.engine_off, self.delay = False, 0.0                          # delay: seconds for an answer of the engine
        self.lists, self.allow_lists, self.most, self.open_now = {}, True, 0, 0
        self.s = socket.socket()
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind(('127.0.0.1', port))
        self.s.listen(8)
        self.port = self.s.getsockname()[1]
        threading.Thread(target=self._accept, daemon=True).start()

    def close(self):
        try:
            self.s.shutdown(socket.SHUT_RDWR)       # Linux: close() alone leaves accept() waiting and the port taken
        except OSError:
            pass
        self.s.close()

    def _accept(self):
        try:
            while True:
                threading.Thread(target=self._client, args=(self.s.accept()[0],), daemon=True).start()
        except OSError:
            pass

    @staticmethod
    def _read(c):
        b = b''
        while len(b) < 2 or len(b) < (b[0] << 8 | b[1]):
            d = c.recv(2 - len(b) if len(b) < 2 else (b[0] << 8 | b[1]) - len(b))
            if not d:
                raise OSError
            b += d
        return b

    def answer(self, unit: int, req: bytes) -> bytes:
        if self.before:
            self.before(req)
        index, faults = self.units[unit]
        if isinstance(index, tuple):
            return self.kwp(unit, req, index, faults)
        if req == b'\x22\xf1\x50':
            return b'\x62\xf1\x50' + index.to_bytes(3, 'big')
        if req[:2] == b'\x19\x02':
            return b'\x59\x02\xff' + b''.join(c.to_bytes(3, 'big') + bytes([s]) for c, s in faults)
        if req == b'\x14\xff\xff\xff':
            self.units[unit] = (index, ())
            return b'\x54'
        if unit == 0x12 and req[0] == 0x22 and len(req) == 3:
            did = req[1] << 8 | req[2]
            if did == 0x4807 and self.engine_off:
                return b'\x62\x48\x07\0\0'
            if did in ENGINE or did in BLOCKS:
                return b'\x62' + req[1:] + (ENGINE.get(did) or BLOCKS[did])
            if did in self.lists:
                return b'\x62' + req[1:] + b''.join(ENGINE[d][:n] for d, n in self.lists[did])
            return b'\x7f\x22\x31'
        if unit == 0x12 and req[0] == 0x2C and self.allow_lists:
            did = req[2] << 8 | req[3]
            if req[1] == 3:
                self.lists.pop(did, None)
            else:
                got = [(req[i] << 8 | req[i + 1], req[i + 3]) for i in range(4, len(req), 4)]
                if any(d not in ENGINE for d, _ in got):
                    return b'\x7f\x2c\x31'
                self.lists[did] = self.lists.get(did, []) + got
            return b'\x6c' + req[1:4]
        return bytes([0x7F, req[0], 0x11])

    def kwp(self, unit: int, req: bytes, index: tuple, faults: tuple) -> bytes:
        """a control unit of the E-series: only what BMW's own jobs ask it (d62m57a0.prg)"""
        if req == b'\x1a\x80':
            return b'\x5a\x80' + bytes(8) + index[1].to_bytes(2, 'big') + index[0].to_bytes(2, 'big') + bytes(range(1, 21))
        if req[:1] == b'\x18':
            return bytes([0x58, len(faults)]) + b''.join(c.to_bytes(2, 'big') + bytes([s]) for c, s in faults)
        if req == b'\x14\xff\xff':                                          # as BMW's FS_LOESCHEN
            self.units[unit] = (index, ())
            return b'\x54\xff\xff'
        if unit == 0x12 and req == b'\x22\x40\x23':
            return b'\x62\x40\x23' + DIESEL_BLOCK
        if unit == 0x12 and req[:2] == b'\x2c\x10' and len(req) > 3 and not len(req) % 2:
            ids = [req[i] << 8 | req[i + 1] for i in range(2, len(req), 2)]
            if len(ids) > 1 and not self.allow_lists or any(i not in DIESEL for i in ids):
                return b'\x7f\x2c\x31'
            return b'\x6c\x10' + b''.join((0 if i == 0x009E and self.engine_off else DIESEL[i]).to_bytes(2, 'big') for i in ids)
        return bytes([0x7F, req[0], 0x11])

    def _client(self, c):
        self.sessions += 1
        self.open_now += 1
        self.most = max(self.most, self.open_now)
        try:
            while True:
                m = self._read(c)
                if m[2] == 6:                                              # version: ours, network on, the registry with F7 and FA
                    body = b''.join(bytes([0, 0, 6, x]) for x in (0xF4, 0xF7, 0xFA))
                    c.sendall(bytes([0, 8, 6, 0xDB, 0, 1, 0, 2]) + bytes([0, 4, 3, 4]) + bytes([0, 12 + len(body), 2, 0xDB, 0, 0, 2, 0, 10, 1, 12, 0]) + body)
                elif m[2] == 2 and m[6] == 6 and m[9] == 0x50:
                    tester, target, req = m[12], m[13], m[14:]
                    self.sent.append((target, bytes(req)))
                    for u in (self.units if target in (0xDF, 0xEF) else [target] if target in self.units else []):
                        time.sleep(self.delay)
                        a = self.answer(u, req)
                        if target in (0xDF, 0xEF) and a[0] == 0x7F:        # a unit is silent when a question to all is not for it
                            continue
                        c.sendall(bytes([0, 14 + len(a), 2, 0xDB, 0, 0, 6, tester, 0, 0x50, 0x0C, 0, u, tester]) + a)
        except OSError:
            c.close()
        self.open_now -= 1


READS = (0x1A, 0x22, 0x17, 0x18, 0x19)
# the engine's numbers: did -> bytes.  Outside 950 hPa, manifold 1570, oil 104.3, coolant 96, battery 14.1, 2140 rpm, exhaust -
ENGINE = {0x4201: b'\x2c\xc1', 0x4202: b'\x49\xf6', 0x4402: b'\x04\x13', 0x4300: b'\xc0', 0x586A: b'\x7f', 0x4807: b'\x08\x5c', 0x4200: b'\x69',
          0x4A4B: b'\x76', 0x583B: b'\x26', 0x58D1: b'\xfb', 0x5881: b'\x04', 0x4816: b'\xff\xce', 0x58AC: b'\xfb'}
# blocks of the battery sensor, 22 number.  BMW's own jobs (EdiabasLib): 402B 25 C, 14 V, -9.6 A; 403B capacity 90 Ah, charge 72 Ah
BLOCKS = {0x402B: bytes.fromhex('00fa7d00094c') + b'\x11' * 30, 0x403B: bytes([90, 1, 2, 3, 4, 5, 6, 72]) + b'\x11' * 36}
# the diesel of an E60 535d, "M57 TU2 TOP": number -> what it sends; what BMW's own job (STATUS_MESSWERTBLOCK_LESEN of d62m57a0.prg, run in EdiabasLib) made of it
E60 = {0x12: ((0x4C53, 0x0050), ((0x4232, 0x64),)), 0x40: ((0x3031, 0x0010), ())}
DIESEL = {0x0091: 0x4E20, 0x008B: 0x1F40, 0x00C1: 0x2260, 0x0095: 0x2134, 0x0093: 0x164D, 0x009E: 0x4268, 0x00AD: 0x1388, 0x00AE: 0x1770, 0x00E5:
          0x7D00, 0x0086: 0x1194, 0x0097: 0x6590, 0x15E5: 0x0FA0, 0x008E: 0x2EE0, 0x00DF: 0xA000, 0x00A0: 0x1450, 0x00D4: 0x04D2, 0x00D8: 0x0190,
          0x00CA: 0x01C2, 0x00C2: 0x01A4, 0x00B5: 0x9000, 0x00C6: 0x4E84, 0x0080: 0x9A00, 0x00F2: 0x32C8, 0x00FE: 0x0352}
DIESEL_BLOCK = bytes([90, 0x8D]) + b'\x11' * 15 + b'\xd2' + b'\x11' * 23                # STATUS_SYSTEMCHECK_PM_INFO_2
BMW_SAYS = {'IPLAD': 2500.04, 'IPUMG': 1000.02, 'ITOEL': 97.5872, 'ITKUM': 92.5511, 'IUBAT': 14.0213, 'INMOT': 2125.03, 'ITANS': 33.7966, 'ITLAL': 50.5836, 'IVKMH': 122.08, 'IFPWG': 13.734, 'IMOAK': 475.511, 'ITUMG': 17.0096, 'IGENL': 36.624, 'IPRDR': 1250.02, 'ITKRS': 37.154, 'IMRUP': 12.34, 'IPDIP': 50.0008, 'ITAVP1': 399.024, 'ITAVO': 369.017, 'IMEIA': 12.5099, 'SPLAD': 2512.54, 'ILMKG': 325.063,
            'IIBAT': -1.633, 'ITBAT': 25.0, 'LADUNGSZUSTAND': 82.03125, 'SOH': -5.078125}
