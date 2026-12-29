#!/usr/bin/env python3
"""tests/client.py -- the Wi-Fi client of cicwifi-test: Ethernet frames over TCP (tests/radio_test.c).  Client(host, port): DHCP, ARP, ping,
probe(ip, port) and forward(ip, port) -> a local TCP port that a normal ssh uses.   SPDX-License-Identifier: GPL-3.0-only"""
import socket, struct, threading, time
MAC, ME, CIC = bytes.fromhex('021020304050'), bytes([192, 168, 50, 2]), '192.168.50.1'


def cks(b):
    b += b'\0' * (len(b) & 1); s = sum(struct.unpack('>%dH' % (len(b) // 2), b))
    while s >> 16: s = (s & 65535) + (s >> 16)
    return ~s & 65535


class Conn:
    def __init__(s, c, ip, port):
        s.c, s.ip, s.port, s.sp = c, socket.inet_aton(ip), port, c.next_port()
        s.seq = s.una = 1000; s.ack = 0; s.state = 'syn'; s.out = []; s.rx = b''; s.fin = False; s.cv = threading.Condition()
        c.conns[(s.ip, port, s.sp)] = s; s.seg(2)

    def seg(s, fl, data=b'', seq=None):
        h = struct.pack('>HHIIBBHHH', s.sp, s.port, (s.seq if seq is None else seq) & 0xffffffff, s.ack, 0x50, fl, 65535, 0, 0) + data
        s.c.ip(6, s.ip, h[:16] + struct.pack('>H', cks(ME + s.ip + struct.pack('>HH', 6, len(h)) + h)) + h[18:])

    def got(s, t):
        seq, ack, off, fl = struct.unpack('>IIBB', t[4:14]); d = t[(off >> 4) * 4:]
        with s.cv:
            if fl & 4: s.state = 'refused' if s.state == 'syn' else 'closed'
            elif s.state == 'syn' and fl & 18 == 18: s.ack = seq + 1; s.seq = s.una = ack; s.state = 'open'; s.seg(16)
            elif s.state == 'open':
                s.una = max(s.una, ack)
                while s.out and s.out[0][0] + len(s.out[0][1]) <= s.una: s.out.pop(0)
                if d or fl & 1:
                    if seq == s.ack:
                        s.rx += d; s.ack = (s.ack + len(d) + (fl & 1)) & 0xffffffff; s.fin |= bool(fl & 1)
                    s.seg(16)
            s.cv.notify_all()

    def send(s, d):
        for i in range(0, len(d), 1400):
            with s.cv:
                while len(s.out) >= 20 and s.state == 'open':
                    if not s.cv.wait(0.7):
                        for q, x in s.out: s.seg(24, x, q)
                s.out.append((s.seq, d[i:i + 1400])); s.seg(24, d[i:i + 1400]); s.seq += len(d[i:i + 1400])

    def recv(s):
        with s.cv:
            while not s.rx and not s.fin and s.state == 'open':
                if not s.cv.wait(0.7):
                    for q, x in s.out: s.seg(24, x, q)
            d, s.rx = s.rx, b''; return d


class Client:
    def __init__(s, host, port):
        s.k = socket.create_connection((host, port), 5); s.k.settimeout(None); s.k.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1); s.lk = threading.Lock(); s.conns = {}; s.n = 20000 + int(time.time() * 7) % 40000; s.ap = b'\xff' * 6; s.dhcp = s.pong = 0
        threading.Thread(target=s.loop, daemon=True).start()

    def next_port(s): s.n += 1; return s.n
    def eth(s, dst, ty, d):
        f = dst + MAC + struct.pack('>H', ty) + d
        with s.lk: s.k.sendall(struct.pack('>H', len(f)) + f)

    def ip(s, pr, dst, d, src=ME):
        h = struct.pack('>BBHHHBBH', 0x45, 0, 20 + len(d), 1, 0, 64, pr, 0) + src + dst
        s.eth(s.ap, 0x800, h[:10] + struct.pack('>H', cks(h)) + h[12:] + d)

    def all(s, n):
        b = b''
        while len(b) < n:
            x = s.k.recv(n - len(b))
            if not x: raise EOFError
            b += x
        return b

    def loop(s):
        try:
            while True:
                f = s.all(struct.unpack('>H', s.all(2))[0]); ty, p = f[12:14], f[14:]
                if ty == b'\x08\x06': s.ap = p[8:14]
                elif ty == b'\x08\x00':
                    p = p[:struct.unpack('>H', p[2:4])[0]]; t = p[20:]
                    if p[9] == 17 and t[:2] == b'\0C': s.dhcp = t[8 + 242]; s.addr = t[8 + 16:8 + 20]
                    elif p[9] == 1 and t[0] == 0: s.pong += 1
                    elif p[9] == 6:
                        c = s.conns.get((p[12:16], *struct.unpack('>HH', t[:4])))
                        if c: c.got(t)
        except (EOFError, OSError): pass

    def join(s):
        for ty, more in ((1, b''), (3, b'\x32\x04' + ME)):
            s.dhcp = 0; b = bytearray(240); b[0:3] = b'\1\1\6'; b[28:34] = MAC; b[236:240] = b'\x63\x82\x53\x63'
            d = bytes(b) + bytes([53, 1, ty]) + more + b'\xff'
            s.ip(17, b'\xff' * 4, struct.pack('>HHHH', 68, 67, 8 + len(d), 0) + d, b'\0' * 4); s.wait(lambda: s.dhcp, 3)
            if s.dhcp != {1: 2, 3: 5}[ty]: return False
        s.eth(b'\xff' * 6, 0x806, bytes.fromhex('0001080006040001') + MAC + ME + b'\0' * 6 + socket.inet_aton(CIC)); return s.wait(lambda: s.ap != b'\xff' * 6, 3) and s.addr == ME

    @staticmethod
    def wait(f, secs):
        end = time.time() + secs
        while not f() and time.time() < end: time.sleep(0.02)
        return bool(f())

    def ping(s, ip=CIC, secs=3):
        n = s.pong; d = struct.pack('>BBHHH', 8, 0, 0, 1, 1) + b'x' * 48; s.ip(1, socket.inet_aton(ip), d[:2] + struct.pack('>H', cks(d)) + d[4:]); return s.wait(lambda: s.pong > n, secs)

    def probe(s, ip, port, secs=3):
        c = Conn(s, ip, port); s.wait(lambda: c.state != 'syn', secs); r = {'syn': 'blocked'}.get(c.state, c.state)
        if c.state == 'open': c.seg(20)
        return r

    def forward(s, ip, port):
        l = socket.create_server(('127.0.0.1', 0))

        def one(k):
            c = Conn(s, ip, port); s.wait(lambda: c.state != 'syn', 5)

            def down():
                while True:
                    d = c.recv()
                    if not d: break
                    k.sendall(d)
                k.close()
            threading.Thread(target=down, daemon=True).start()
            try:
                while True:
                    d = k.recv(16384)
                    if not d: break
                    c.send(d)
            except OSError: pass
            c.seg(20)

        def serve():
            while True: threading.Thread(target=one, args=(l.accept()[0],), daemon=True).start()
        threading.Thread(target=serve, daemon=True).start(); return l.getsockname()[1]
