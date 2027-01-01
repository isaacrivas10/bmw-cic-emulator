#!/usr/bin/env python3
"""clients.py -- TEST ONLY: plays phones and computers on the new interface, from the Mac.

It connects to `cicnet-peer tcp PORT` in the emulated unit (through a forwarded port) and exchanges whole Ethernet
frames with it.  Each Client has its own address, answers ARP and ping, and has a very small TCP of its own (in order
only, sends again after a pause), enough to open connections in both directions and to move a few megabytes.

    clients.py HOSTPORT ping [N]              N clients (default 1) each ping the CIC 5 times
    clients.py HOSTPORT tcpup PORT BYTES [N]  N clients each connect to the CIC's PORT+i and send BYTES
    clients.py HOSTPORT tcpdown PORT [N] [S]  N clients listen on PORT; counts what the CIC sends, for S seconds
    clients.py HOSTPORT banner PORT           one client connects to the CIC's PORT and shows the first bytes it gets
    clients.py HOSTPORT udpup PORT COUNT SIZE one client sends COUNT datagrams to the CIC's PORT
    clients.py HOSTPORT udpdown PORT S        counts datagrams for the clients' PORT for S seconds (3 clients)
    clients.py HOSTPORT junk                  frames of wrong sizes and 3000 frames of nonsense, then a ping
    clients.py HOSTPORT flood S               pings and sends UDP for S seconds from 3 clients (for the kill test)
"""
import os, random, socket, struct, sys, threading, time

CIC_IP = bytes([192, 168, 60, 1])
BCAST = b'\xff' * 6


def csum(b):
    if len(b) & 1:
        b += b'\0'
    s = sum(struct.unpack('>%dH' % (len(b) // 2), b))
    while s >> 16:
        s = (s & 0xffff) + (s >> 16)
    return ~s & 0xffff


class Wire:
    """the TCP connection to cicnet-peer: frames with two bytes of length in front"""

    def __init__(self, port):
        self.s = socket.create_connection(('127.0.0.1', port), timeout=10)
        self.s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.s.settimeout(None)
        self.lock = threading.Lock()
        self.clients = {}
        self.sent = self.got = 0
        threading.Thread(target=self.reader, daemon=True).start()

    def send(self, frame):
        with self.lock:
            self.s.sendall(struct.pack('>H', len(frame)) + frame)
            self.sent += 1

    def reader(self):
        buf = b''
        while True:
            try:
                d = self.s.recv(65536)
            except OSError:
                d = b''
            if not d:
                self.dead = True
                return
            buf += d
            while len(buf) >= 2:
                n = struct.unpack('>H', buf[:2])[0]
                if len(buf) < 2 + n:
                    break
                f, buf = buf[2:2 + n], buf[2 + n:]
                self.got += 1
                for c in list(self.clients.values()):
                    if f[:6] == c.mac or f[0] & 1:
                        c.frame(f)

    dead = False


class Conn:
    """one TCP connection of a client"""

    def __init__(self, c, lport, rport):
        self.c, self.lport, self.rport = c, lport, rport
        self.iss = random.getrandbits(32)
        self.una = self.nxt = self.iss      # first byte not confirmed / next to send
        self.rcv = 0                        # next byte expected
        self.state = 'closed'
        self.out = b''                      # bytes from self.una on, not yet confirmed
        self.fin_wanted = False
        self.peer_fin = False
        self.inbytes = 0
        self.keep = bytearray()
        self.wnd = 0
        self.last = time.time()
        self.cv = threading.Condition()
        self.resent = 0

    def seg(self, flags, seq, data=b'', mss=False):
        opt = struct.pack('>BBH', 2, 4, 1460) if mss else b''
        h = struct.pack('>HHIIBBHHH', self.lport, self.rport, seq & 0xffffffff, self.rcv & 0xffffffff, (5 + len(opt) // 4) << 4, flags, 65535, 0, 0) + opt
        ps = self.c.ip + CIC_IP + struct.pack('>BBH', 0, 6, len(h) + len(data))
        ck = csum(ps + h + data)
        self.c.ip_send(6, h[:16] + struct.pack('>H', ck) + h[18:] + data)

    def connect(self):
        self.state = 'syn'
        for _ in range(5):
            self.seg(0x02, self.iss, mss=True)
            with self.cv:
                if self.cv.wait_for(lambda: self.state == 'open', 1):
                    return True
        return False

    def pump(self):
        """send what the window allows; called with cv held"""
        while self.state == 'open':
            off = self.nxt - self.una
            room = min(self.wnd, 32 * 1460) - off
            if off < len(self.out) and room > 0:
                d = self.out[off:off + min(1460, room)]
                self.seg(0x18, self.nxt, d)
                self.nxt += len(d)
            elif self.fin_wanted and off == len(self.out):
                self.seg(0x11, self.nxt)
                self.nxt += 1
            else:
                break
            self.high = max(self.high, self.nxt)

    def tick(self):
        with self.cv:
            if self.state == 'open' and self.nxt != self.una and time.time() - self.last > 0.4:
                self.nxt = self.una          # nothing confirmed for a while: again from the first unconfirmed byte
                self.resent += 1
                self.last = time.time()
                self.pump()

    def send(self, data, fin=False, timeout=60):
        """queue data (and the end), wait until the CIC confirmed all of it"""
        with self.cv:
            self.out += data
            self.queued += len(data) + (1 if fin else 0)
            self.fin_wanted = fin
            self.last = time.time()
            self.pump()
            end = time.time() + timeout
            while self.una - (self.iss + 1) < self.queued:
                if time.time() > end or self.state == 'reset':
                    return False
                self.cv.wait(0.1)
        return True

    high = queued = 0

    def segment(self, t):
        sp, dp, seq, ack, off, flags, wnd = struct.unpack('>HHIIBBH', t[:16])
        data = t[(off >> 4) * 4:]
        with self.cv:
            if flags & 0x04:
                self.state = 'reset'
                self.cv.notify_all()
                return
            if self.state == 'syn':
                if flags & 0x12 == 0x12 and ack == (self.iss + 1) & 0xffffffff:
                    self.rcv = seq + 1
                    self.una = self.nxt = self.high = self.iss + 1
                    self.wnd = wnd
                    self.state = 'open'
                    self.seg(0x10, self.nxt)
                    self.cv.notify_all()
                return
            if self.state == 'listen':
                if flags & 0x02:
                    self.rcv = seq + 1
                    self.state = 'synack'
                    self.seg(0x12, self.iss, mss=True)
                return
            if self.state == 'synack':
                if flags & 0x02:
                    self.seg(0x12, self.iss, mss=True)
                    return
                if flags & 0x10 and ack == (self.iss + 1) & 0xffffffff:
                    self.una = self.nxt = self.high = self.iss + 1
                    self.wnd = wnd
                    self.state = 'open'
                else:
                    return
            if self.state != 'open':
                return
            if flags & 0x10:
                adv = (ack - self.una) & 0xffffffff
                if 0 < adv <= self.high - self.una:
                    self.out = self.out[min(adv, len(self.out)):]
                    self.una += adv
                    self.nxt = max(self.nxt, self.una)
                    self.last = time.time()
                self.wnd = wnd
            if data or flags & 0x01:
                if seq == self.rcv & 0xffffffff:
                    self.rcv += len(data)
                    self.inbytes += len(data)
                    if len(self.keep) < 4096:
                        self.keep += data
                    if flags & 0x01:
                        self.rcv += 1
                        self.peer_fin = True
                self.seg(0x10, self.nxt)     # confirm what we have, also for a repeat or a gap
            self.pump()
            self.cv.notify_all()


class Client:
    def __init__(self, wire, n):
        self.w = wire
        self.mac = bytes([0x02, 0xc1, 0, 0, 0, n])
        self.ip = bytes([192, 168, 60, 10 + n])
        self.cic_mac = None
        self.pongs = {}
        self.conns = {}
        self.listen = {}
        self.udp = {}
        self.ev = threading.Condition()
        self.ipid = 1
        wire.clients[self.mac] = self

    def arp(self, op, tmac, tip):
        self.w.send((BCAST if op == 1 else tmac) + self.mac + b'\x08\x06' + struct.pack('>HHBBH', 1, 0x800, 6, 4, op) + self.mac + self.ip + (b'\0' * 6 if op == 1 else tmac) + tip + b'\0' * 18)

    def resolve(self):
        for _ in range(5):
            if self.cic_mac:
                return True
            self.arp(1, None, CIC_IP)
            with self.ev:
                self.ev.wait_for(lambda: self.cic_mac, 1)
        return bool(self.cic_mac)

    def ip_send(self, proto, payload):
        self.ipid = (self.ipid + 1) & 0xffff
        h = struct.pack('>BBHHHBBH', 0x45, 0, 20 + len(payload), self.ipid, 0x4000, 64, proto, 0) + self.ip + CIC_IP
        h = h[:10] + struct.pack('>H', csum(h)) + h[12:]
        self.w.send(self.cic_mac + self.mac + b'\x08\x00' + h + payload)

    def ping(self, seq, size=56, timeout=2):
        body = struct.pack('>HH', self.ip[3], seq) + bytes(size)
        t0 = time.time()
        self.ip_send(1, struct.pack('>BBH', 8, 0, csum(struct.pack('>BBH', 8, 0, 0) + body)) + body)
        with self.ev:
            if self.ev.wait_for(lambda: seq in self.pongs, timeout):
                return self.pongs[seq] - t0
        return None

    def udp_send(self, sport, dport, data):
        self.ip_send(17, struct.pack('>HHHH', sport, dport, 8 + len(data), 0) + data)

    def connect(self, rport):
        c = Conn(self, random.randint(20000, 60000), rport)
        self.conns[(c.lport, rport)] = c
        return c if c.connect() else None

    def frame(self, f):
        if f[12:14] == b'\x08\x06' and len(f) >= 42:
            op = f[21]
            if f[28:32] == CIC_IP:
                with self.ev:
                    self.cic_mac = f[22:28]
                    self.ev.notify_all()
            if op == 1 and f[38:42] == self.ip:
                self.arp(2, f[22:28], f[28:32])
            return
        if f[12:14] != b'\x08\x00' or len(f) < 34 or f[30:34] != self.ip or f[:6] != self.mac:
            return
        ihl = (f[14] & 15) * 4
        tot = struct.unpack('>H', f[16:18])[0]
        p = f[14 + ihl:14 + tot]
        proto = f[23]
        if proto == 1 and len(p) >= 8:
            if p[0] == 8:
                r = b'\0' + p[1:2] + b'\0\0' + p[4:]
                self.ip_send(1, r[:2] + struct.pack('>H', csum(r)) + r[4:])
            elif p[0] == 0:
                with self.ev:
                    self.pongs[struct.unpack('>H', p[6:8])[0]] = time.time()
                    self.ev.notify_all()
        elif proto == 17 and len(p) >= 8:
            dp = struct.unpack('>H', p[2:4])[0]
            self.udp[dp] = self.udp.get(dp, 0) + 1
        elif proto == 6 and len(p) >= 20:
            sp, dp = struct.unpack('>HH', p[:4])
            c = self.conns.get((dp, sp))
            if not c and dp in self.listen and p[13] & 0x02:
                c = Conn(self, dp, sp)
                c.state = 'listen'
                self.conns[(dp, sp)] = c
                self.listen[dp].append(c)
            if c:
                c.segment(p)


def ticker(clients):
    while True:
        time.sleep(0.1)
        for c in clients:
            for k in list(c.conns.values()):
                k.tick()


def main():
    port, what, a = int(sys.argv[1]), sys.argv[2], sys.argv[3:]
    w = Wire(port)
    ok = True

    def mk(n):
        cs = [Client(w, i + 1) for i in range(n)]
        threading.Thread(target=ticker, args=(cs,), daemon=True).start()
        for c in cs:
            if not c.resolve():
                print('client %s: no answer to ARP' % socket.inet_ntoa(c.ip))
                sys.exit(1)
        return cs

    if what == 'ping':
        for c in mk(int(a[0]) if a else 1):
            ts = [c.ping(i) for i in range(5)]
            good = [t for t in ts if t is not None]
            print('client %s ping: %d/5 back%s' % (socket.inet_ntoa(c.ip), len(good), ', %.1f ms on average' % (1000 * sum(good) / len(good)) if good else ''))
            ok &= len(good) == 5
        c = w.clients[bytes([2, 0xc1, 0, 0, 0, 1])]
        t = c.ping(100, 1400)
        print('ping with 1400 bytes: %s' % ('back' if t else 'LOST'))
        ok &= t is not None
    elif what == 'banner':
        c = mk(1)[0]
        k = c.connect(int(a[0]))
        if not k:
            print('no connection to port %s' % a[0])
            sys.exit(1)
        with k.cv:
            k.cv.wait_for(lambda: k.inbytes > 0, 5)
        print('connected to port %s, first bytes: %r' % (a[0], bytes(k.keep[:40])))
        ok = k.inbytes > 0
    elif what == 'tcpup':
        base, nbytes, n = int(a[0]), int(a[1]), int(a[2]) if len(a) > 2 else 1
        cs = mk(n)
        res = {}

        def up(i, c):
            k = c.connect(base + i)
            if not k:
                res[i] = None
                return
            t0 = time.time()
            good = k.send(os.urandom(1024) * (nbytes // 1024), fin=True, timeout=120)
            res[i] = (good, time.time() - t0, k.resent)
        th = [threading.Thread(target=up, args=(i, c)) for i, c in enumerate(cs)]
        [t.start() for t in th]
        [t.join() for t in th]
        for i in range(n):
            r = res[i]
            if not r or not r[0]:
                print('client %d: FAILED %r' % (i + 1, r))
                ok = False
            else:
                print('client %d: %d bytes up in %.2f s = %.2f Mbit/s (%d times sent again)' % (i + 1, nbytes, r[1], nbytes * 8 / r[1] / 1e6, r[2]))
    elif what == 'tcpdown':
        lp, n, secs = int(a[0]), int(a[1]) if len(a) > 1 else 1, float(a[2]) if len(a) > 2 else 30
        cs = mk(n)
        for c in cs:
            c.listen[lp] = []
        print('listening', flush=True)
        end = time.time() + secs
        t0 = {}
        while time.time() < end:
            time.sleep(0.05)
            for i, c in enumerate(cs):
                if c.listen[lp] and i not in t0:
                    t0[i] = time.time()
            if len(t0) == n and all(c.listen[lp][0].peer_fin for c in cs):
                break
        for i, c in enumerate(cs):
            k = c.listen[lp][0] if c.listen[lp] else None
            if not k or not k.peer_fin:
                print('client %d: FAILED, %s' % (i + 1, 'no connection' if not k else '%d bytes and no end' % k.inbytes))
                ok = False
            else:
                dt = time.time() - t0[i]
                print('client %d: %d bytes down in %.2f s = %.2f Mbit/s' % (i + 1, k.inbytes, dt, k.inbytes * 8 / dt / 1e6))
    elif what == 'udpup':
        c = mk(1)[0]
        t0 = time.time()
        for i in range(int(a[1])):
            c.udp_send(4000, int(a[0]), bytes(int(a[2])))
        print('sent %s datagrams of %s bytes in %.2f s' % (a[1], a[2], time.time() - t0))
        time.sleep(1)
    elif what == 'udpdown':
        cs = mk(3)
        print('listening', flush=True)
        time.sleep(float(a[1]))
        for c in cs:
            print('client %s: %d datagrams' % (socket.inet_ntoa(c.ip), c.udp.get(int(a[0]), 0)))
    elif what == 'junk':
        c = mk(1)[0]
        for n in (0, 1, 5, 13, 1515, 1516, 3000, 9000, 60000, 65535):
            w.send(os.urandom(n))
        rnd = random.Random(7)
        good_ip = lambda pl, proto: struct.pack('>BBHHHBBH', 0x45, 0, 20 + len(pl), 1, 0, 64, proto, 0) + c.ip + CIC_IP + pl
        for i in range(3000):
            kind = i % 10
            n = rnd.randint(14, 1514)
            if kind == 0:
                f = bytes(rnd.getrandbits(8) for _ in range(n))                        # all nonsense
            elif kind == 1:
                f = c.cic_mac + c.mac + b'\x08\x00' + bytes(rnd.getrandbits(8) for _ in range(n - 14))   # IP header of nonsense
            elif kind == 2:
                h = bytearray(good_ip(bytes(100), rnd.choice((1, 6, 17, 2, 47, 50, 255))))
                h[rnd.randrange(20)] = rnd.getrandbits(8)                              # one wrong byte, sum not fixed
                f = c.cic_mac + c.mac + b'\x08\x00' + bytes(h)
            elif kind == 3:
                h = bytearray(good_ip(bytes(rnd.randint(0, 60)), rnd.choice((1, 6, 17))))
                h[0] = rnd.choice((0x40, 0x41, 0x44, 0x4f, 0x65))                       # header length lies
                h[10:12] = b'\0\0'; h[10:12] = struct.pack('>H', csum(bytes(h[:20])))
                f = c.cic_mac + c.mac + b'\x08\x00' + bytes(h)
            elif kind == 4:
                h = bytearray(good_ip(bytes(rnd.randint(0, 200)), 17))
                h[2:4] = struct.pack('>H', rnd.choice((0, 19, 20, 21, 1500, 65535)))    # total length lies
                h[10:12] = b'\0\0'; h[10:12] = struct.pack('>H', csum(bytes(h[:20])))
                f = c.cic_mac + c.mac + b'\x08\x00' + bytes(h)
            elif kind == 5:
                h = bytearray(good_ip(bytes(rnd.getrandbits(8) for _ in range(rnd.randint(0, 64))), rnd.choice((6, 17, 1))))
                h[6:8] = struct.pack('>H', rnd.choice((0x2000, 0x3fff, 0x1fff, 0x2001, 0x00b9)))   # pieces of packets that never fit
                h[10:12] = b'\0\0'; h[10:12] = struct.pack('>H', csum(bytes(h[:20])))
                f = c.cic_mac + c.mac + b'\x08\x00' + bytes(h)
            elif kind == 6:
                t = bytearray(struct.pack('>HHIIBBHHH', 5000, rnd.choice((21, 22, 23, 7445)), rnd.getrandbits(32), rnd.getrandbits(32), rnd.choice((0x00, 0x10, 0x50, 0xf0)), rnd.getrandbits(8), 100, 0, rnd.getrandbits(16)) + bytes(rnd.randint(0, 40)))
                t[16:18] = struct.pack('>H', csum(c.ip + CIC_IP + struct.pack('>BBH', 0, 6, len(t)) + bytes(t[:16]) + b'\0\0' + bytes(t[18:])))
                f = c.cic_mac + c.mac + b'\x08\x00' + good_ip(bytes(t), 6)               # TCP with any flags and header lengths
                h = bytearray(f[14:34]); h[10:12] = b'\0\0'; h[10:12] = struct.pack('>H', csum(bytes(h)))
                f = f[:14] + bytes(h) + f[34:]
            elif kind == 7:
                f = BCAST + c.mac + b'\x08\x06' + bytes(rnd.getrandbits(8) for _ in range(rnd.randint(0, 60)))   # ARP of nonsense
            elif kind == 8:
                f = c.cic_mac + c.mac + rnd.choice((b'\x86\xdd', b'\x81\x00', b'\x88\x8e', b'\x00\x05', b'\xff\xff')) + bytes(rnd.getrandbits(8) for _ in range(n - 14))
            else:
                f = c.cic_mac + c.mac + b'\x08\x00' + good_ip(b'', rnd.choice((1, 6, 17)))[:rnd.randint(0, 20)]   # cut short
                f = f[:max(14, len(f))]
            w.send(f[:1514])
        time.sleep(1.5)
        c.cic_mac = None
        ok = c.resolve() and c.ping(1) is not None
        print('10 frames of wrong sizes and 3000 of nonsense sent; ping after them: %s' % ('back' if ok else 'LOST'))
    elif what == 'flood':
        cs = mk(3)
        end = time.time() + float(a[0])
        i = back = 0
        while time.time() < end and not w.dead:
            for c in cs:
                try:
                    c.udp_send(4000, 9, bytes(600))
                    if i % 20 == 0 and c.ping(i, timeout=0.3) is not None:
                        back += 1
                except OSError:
                    break
            i += 1
        print('flood: %d rounds, %d pings back, connection %s' % (i, back, 'lost' if w.dead else 'still there'))
    else:
        print(__doc__)
        sys.exit(2)
    print('frames sent %d, received %d' % (w.sent, w.got))
    sys.exit(0 if ok else 1)


if __name__ == '__main__':
    main()
