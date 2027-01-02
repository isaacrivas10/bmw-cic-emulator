#!/usr/bin/env python3
"""stations.py -- TEST ONLY: plays phones at the level of 802.11 frames, against cicwlan-test in an emulated unit.

cicwlan-test is cicwlan with a TCP connection in place of the stick (tests/radio_tcp.c); everything else is the real
program: joining, the WPA2 handshake, encryption, the gate, the CIC's own network stack behind /dev/cicnet.
The phone's side of the handshake and of the encryption is written here a second time, with Python's hashlib/hmac and
the `cryptography` package, so a mistake in our C would have to be made twice in the same way to go unnoticed.

    stations.py PORT CONF check        every case, one line each, PASS or FAIL at the end
    stations.py PORT CONF ipv6 [N]     the IPv6 cases; tests/emu.sh starts and ends the program they talk to (tests/six.c)
    stations.py PORT CONF hold N S     N devices join and ping for S seconds (for the kill test); prints what they saw

PORT: a port of this computer forwarded to the unit's 7446.  CONF: the wifi.conf the unit runs with (name, password).
"""
import hashlib, hmac, os, socket, struct, sys, threading, time
from cryptography.hazmat.primitives.ciphers.aead import AESCCM
from cryptography.hazmat.primitives.keywrap import aes_key_unwrap

BC = b'\xff' * 6
RSN = bytes([48, 20, 1, 0, 0x00, 0x0f, 0xac, 4, 1, 0, 0x00, 0x0f, 0xac, 4, 1, 0, 0x00, 0x0f, 0xac, 2, 0, 0])
CIC_IP = bytes([192, 168, 50, 1])


def csum(b):
    if len(b) & 1:
        b += b'\0'
    s = sum(struct.unpack('>%dH' % (len(b) // 2), b))
    while s >> 16:
        s = (s & 0xffff) + (s >> 16)
    return ~s & 0xffff


def prf(key, label, data, n):
    out = b''
    i = 0
    while len(out) < n:
        out += hmac.new(key, label + b'\0' + data + bytes([i]), hashlib.sha1).digest()
        i += 1
    return out[:n]


class Air:
    def __init__(self, port):
        self.s = socket.create_connection(('127.0.0.1', port), timeout=10)
        self.s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.s.settimeout(None)
        self.lock = threading.Lock()
        self.cv = threading.Condition()
        self.frames = []            # every frame from the access point, in order
        self.beacon = None
        self.beacons = 0
        self.dead = False
        self.stas = {}
        threading.Thread(target=self.reader, daemon=True).start()

    def send(self, f):
        with self.lock:
            try:
                self.s.sendall(struct.pack('>H', len(f)) + f)
            except OSError:
                self.dead = True

    def reader(self):
        buf = b''
        while True:
            try:
                d = self.s.recv(65536)
            except OSError:
                d = b''
            if not d:
                with self.cv:
                    self.dead = True
                    self.cv.notify_all()
                return
            buf += d
            while len(buf) >= 2:
                n = struct.unpack('>H', buf[:2])[0]
                if len(buf) < 2 + n:
                    break
                kind, f, buf = buf[2], buf[3:2 + n], buf[2 + n:]
                with self.cv:
                    if kind == 1:
                        self.beacon = f
                        self.beacons += 1
                    else:
                        self.frames.append(f)
                        st = self.stas.get(f[4:10])
                        if st:
                            st.rx(f)
                    self.cv.notify_all()

    def wait(self, pred, timeout=3):
        with self.cv:
            return self.cv.wait_for(pred, timeout)


class Sta:
    def __init__(self, air, n, bssid, ssid, psk):
        self.air, self.bssid, self.ssid = air, bssid, ssid
        self.mac = bytes([0x02, 0xbb, 0, 0, 0, n])
        self.pmk = hashlib.pbkdf2_hmac('sha1', psk.encode(), ssid.encode(), 4096, 32)
        self.snonce = os.urandom(32)
        self.tk = None
        self.pn = 0
        self.rpn = 0
        self.seq = 0
        self.mgmt = []              # management frames for us
        self.eapol = []
        self.eth = []               # decrypted data for us, as Ethernet frames
        self.bad = 0
        self.ip = None
        air.stas[self.mac] = self

    # frames from the access point
    def rx(self, f):
        t = f[0] & 0x0c
        if t == 0:
            self.mgmt.append(f)
        elif t == 8 and not (f[0] & 0x40):
            if f[1] & 0x40:
                if not self.tk:
                    self.bad += 1
                    return
                pn = f[24] | f[25] << 8 | f[28] << 16 | f[29] << 24 | f[30] << 32 | f[31] << 40
                aad = bytes([f[0] & 0x8f, (f[1] & 0xc7) | 0x40]) + f[4:22] + bytes([f[22] & 0x0f, 0])
                try:
                    p = AESCCM(self.tk, tag_length=8).decrypt(b'\0' + f[10:16] + pn.to_bytes(6, 'big'), f[32:], aad)
                except Exception:
                    self.bad += 1
                    return
                if pn <= self.rpn:
                    self.bad += 1           # a packet number that went back: the access point must never do that
                    return
                self.rpn = pn
            else:
                p = f[24:]
            if p[:6] != b'\xaa\xaa\x03\x00\x00\x00':
                self.bad += 1
                return
            if p[6:8] == b'\x88\x8e':
                self.eapol.append((p[8:], bool(f[1] & 0x40)))
            elif f[1] & 0x40:
                self.eth.append(f[4:10] + f[16:22] + p[6:])
            else:
                self.bad += 1               # data without encryption

    # frames to the access point
    def hdr(self, fc0, fc1, a3):
        self.seq = (self.seq + 1) & 0xfff
        return bytes([fc0, fc1, 0, 0]) + self.bssid + self.mac + a3 + struct.pack('<H', self.seq << 4)

    def send_mgmt(self, sub, body):
        self.air.send(self.hdr(sub, 0, self.bssid) + body)

    def send_data(self, dst, etype, payload, protect=True, fc1=0):
        h = bytearray(self.hdr(0x08, 0x01 | fc1 | (0x40 if protect else 0), dst))
        body = b'\xaa\xaa\x03\x00\x00\x00' + struct.pack('>H', etype) + payload
        if protect:
            self.pn += 1
            pn = self.pn
            aad = bytes([h[0] & 0x8f, (h[1] & 0xc7) | 0x40]) + bytes(h[4:22]) + bytes([h[22] & 0x0f, 0])
            ct = AESCCM(self.tk, tag_length=8).encrypt(b'\0' + self.mac + pn.to_bytes(6, 'big'), body, aad)
            body = bytes([pn & 0xff, (pn >> 8) & 0xff, 0, 0x20, (pn >> 16) & 0xff, (pn >> 24) & 0xff, (pn >> 32) & 0xff, (pn >> 40) & 0xff]) + ct
        self.air.send(bytes(h) + body)

    def send_eth(self, eth):
        self.send_data(eth[:6], struct.unpack('>H', eth[12:14])[0], eth[14:])

    def last_mgmt(self, sub):
        for f in reversed(self.mgmt):
            if f[0] == sub:
                return f
        return None

    def join(self, timeout=4):
        """authentication, association, the four messages; returns '' or what went wrong"""
        n = len(self.mgmt)
        self.send_mgmt(0xb0, struct.pack('<HHH', 0, 1, 0))
        if not self.air.wait(lambda: len(self.mgmt) > n and self.last_mgmt(0xb0), timeout):
            return 'no answer to the authentication'
        st = struct.unpack('<H', self.last_mgmt(0xb0)[28:30])[0]
        if st:
            return 'authentication refused, status %d' % st
        n = len(self.mgmt)
        ne = len(self.eapol)
        ssid = self.ssid.encode()
        self.send_mgmt(0x00, struct.pack('<HH', 0x11, 10) + bytes([0, len(ssid)]) + ssid + bytes([1, 1, 0x8c]) + RSN)
        if not self.air.wait(lambda: self.last_mgmt(0x10) is not None and len(self.mgmt) > n, timeout):
            return 'no answer to the association'
        st = struct.unpack('<H', self.last_mgmt(0x10)[26:28])[0]
        if st:
            return 'association refused, status %d' % st
        self.aid = struct.unpack('<H', self.last_mgmt(0x10)[28:30])[0] & 0x3fff
        if not self.air.wait(lambda: len(self.eapol) > ne, timeout):
            return 'no message 1'
        m1, _ = self.eapol[-1]
        if struct.unpack('>H', m1[5:7])[0] != 0x008a:
            return 'message 1 has key info %04x' % struct.unpack('>H', m1[5:7])[0]
        anonce, replay = m1[17:49], m1[9:17]
        a, s = sorted([self.bssid, self.mac]), sorted([anonce, self.snonce])
        ptk = prf(self.pmk, b'Pairwise key expansion', a[0] + a[1] + s[0] + s[1], 48)
        kck, kek, tk = ptk[:16], ptk[16:32], ptk[32:48]

        def msg(info, nonce, kd):
            e = bytearray(struct.pack('>BBHBHH', 1, 3, 95 + len(kd), 2, info, 0 if info & 0x200 else 16) + replay + nonce + bytes(16 + 8 + 8 + 16) + struct.pack('>H', len(kd)) + kd)
            e[81:97] = hmac.new(kck, bytes(e), hashlib.sha1).digest()[:16]
            return bytes(e)
        ne = len(self.eapol)
        self.send_data(self.bssid, 0x888e, msg(0x010a, self.snonce, RSN), protect=False)
        if not self.air.wait(lambda: any(struct.unpack('>H', m[5:7])[0] == 0x13ca for m, _ in self.eapol[ne:]), timeout):
            return 'no message 3 (the password?)'
        m3 = [m for m, _ in self.eapol[ne:] if struct.unpack('>H', m[5:7])[0] == 0x13ca][-1]
        if m3[17:49] != anonce:
            return 'message 3 is not one'
        chk = bytearray(m3)
        chk[81:97] = bytes(16)
        if hmac.new(kck, bytes(chk), hashlib.sha1).digest()[:16] != m3[81:97]:
            return 'message 3: wrong check value'
        kdlen = struct.unpack('>H', m3[97:99])[0]
        kd = aes_key_unwrap(kek, m3[99:99 + kdlen])
        if kd[:22] != RSN or kd[22:28] != bytes([0xdd, 0x16, 0x00, 0x0f, 0xac, 0x01]):
            return 'message 3: not our network settings and a group key inside'
        self.gtk = kd[30:46]
        replay = m3[9:17]
        self.send_data(self.bssid, 0x888e, msg(0x030a, bytes(32), b''), protect=False)
        self.tk, self.pn, self.rpn = tk, 0, 0
        return ''

    # the small packets a phone sends first
    def ipv4(self, proto, payload, dst=CIC_IP, src=None, dmac=None):
        src = src or self.ip or bytes(4)
        h = struct.pack('>BBHHHBBH', 0x45, 0, 20 + len(payload), 1, 0x4000, 64, proto, 0) + src + dst
        h = h[:10] + struct.pack('>H', csum(h)) + h[12:]
        return (dmac or self.bssid) + self.mac + b'\x08\x00' + h + payload

    def dhcp(self, timeout=3):
        def req(kind, want=None):
            b = struct.pack('>BBBBIHH', 1, 1, 6, 0, 0x1234, 0, 0) + bytes(16) + self.mac + bytes(10 + 192) + bytes([0x63, 0x82, 0x53, 0x63, 53, 1, kind])
            if want:
                b += bytes([50, 4]) + want
            b += bytes([255])
            u = struct.pack('>HHHH', 68, 67, 8 + len(b), 0) + b
            return self.ipv4(17, u, dst=b'\xff' * 4, src=bytes(4), dmac=BC)
        for kind in (1, 3):
            n = len(self.eth)
            self.send_eth(req(kind, self.ip))
            if not self.air.wait(lambda: len(self.eth) > n, timeout):
                return 'no DHCP answer'
            e = self.eth[-1]
            b = e[42:]
            if e[23] != 17 or b[0] != 2 or b[4:8] != struct.pack('>I', 0x1234):
                return 'not a DHCP answer'
            opts = b[240:]
            types, i = {}, 0
            while i < len(opts) and opts[i] != 255:
                types[opts[i]] = opts[i + 2:i + 2 + opts[i + 1]]
                i += 2 + opts[i + 1]
            if types.get(53) != bytes([2 if kind == 1 else 5]):
                return 'DHCP answer of the wrong kind'
            if 3 in types or 6 in types:
                return 'the DHCP answer names a router or DNS'
            self.ip = b[16:20]
        return ''

    def arp(self, timeout=2):
        n = len(self.eth)
        self.send_eth(BC + self.mac + b'\x08\x06' + struct.pack('>HHBBH', 1, 0x800, 6, 4, 1) + self.mac + self.ip + bytes(6) + CIC_IP)
        if not self.air.wait(lambda: any(e[12:14] == b'\x08\x06' and e[20:22] == b'\x00\x02' for e in self.eth[n:]), timeout):
            return 'no ARP answer'
        return ''

    def ping(self, seq, size=32, timeout=2, dst=CIC_IP):
        body = struct.pack('>HH', 0x4242, seq) + bytes(size)
        n = len(self.eth)
        self.send_eth(self.ipv4(1, struct.pack('>BBH', 8, 0, csum(struct.pack('>BBH', 8, 0, 0) + body)) + body, dst=dst))
        t0 = time.time()
        ok = self.air.wait(lambda: any(e[23] == 1 and e[34] == 0 and e[38:42] == struct.pack('>HH', 0x4242, seq) for e in self.eth[n:]), timeout)
        return time.time() - t0 if ok else None

    def syn(self, port, dst=CIC_IP, timeout=1.5):
        """a TCP connection request; 'open' if the CIC says yes, 'closed' if it says no, None if nothing comes back"""
        sport = 30000 + (port * 7 + self.mac[5] * 131 + int(time.time() * 1000)) % 20000
        t = struct.pack('>HHIIBBHHH', sport, port, 1000, 0, 0x50, 0x02, 8192, 0, 0)
        ps = (self.ip + dst + struct.pack('>BBH', 0, 6, 20))
        t = t[:16] + struct.pack('>H', csum(ps + t)) + t[18:]
        n = len(self.eth)
        self.send_eth(self.ipv4(6, t, dst=dst))
        got = [None]

        def seen():
            for e in self.eth[n:]:
                if e[23] == 6 and struct.unpack('>HH', e[34:38]) == (port, sport):
                    got[0] = 'open' if e[47] & 0x12 == 0x12 else 'closed'
                    return True
            return False
        self.air.wait(seen, timeout)
        if got[0] == 'open':                # be polite: end it
            r = struct.pack('>HHIIBBHHH', sport, port, 1001, 0, 0x50, 0x04, 0, 0, 0)
            r = r[:16] + struct.pack('>H', csum(ps + r)) + r[18:]
            self.send_eth(self.ipv4(6, r, dst=dst))
        return got[0]


    # IPv6: written here a second time
    def ip6(self, n=1):
        return b'\xfe\x80' + bytes(6) + bytes([0x1c, n, 0, 0, 0, 0x77, 0x10 + n, self.mac[5]])

    def v6(self, nxt, payload, dst, src=None, at=None, hops=255):
        src = src or self.ip6()
        if at is not None:                  # its check sum goes there
            payload = payload[:at] + b'\0\0' + payload[at + 2:]
            payload = payload[:at] + struct.pack('>H', csum(src + dst + struct.pack('>II', len(payload), nxt) + payload)) + payload[at + 2:]
        dmac = b'\x33\x33' + dst[12:] if dst[0] == 0xff else self.bssid
        return dmac + self.mac + b'\x86\xdd' + struct.pack('>IHBB', 0x60000000, len(payload), nxt, hops) + src + dst + payload

    def got6(self, n, pred, timeout=2):
        """the first IPv6 frame after number N for which PRED(next header, what follows it, from, to) holds"""
        hit = []

        def look():
            for e in self.eth[n:]:
                if e[12:14] == b'\x86\xdd' and pred(e[20], e[54:54 + struct.unpack('>H', e[18:20])[0]], e[22:38], e[38:54]):
                    hit.append(e)
                    return True
            return False
        self.air.wait(look, timeout)
        return hit[0] if hit else None

    def who_has(self, ip, src=None, timeout=2):
        n = len(self.eth)
        opt = b'' if src == bytes(16) else b'\x01\x01' + self.mac
        self.send_eth(self.v6(58, b'\x87\0\0\0\0\0\0\0' + ip + opt, b'\xff\x02' + bytes(9) + b'\x01\xff' + ip[13:], src=src, at=2))
        e = self.got6(n, lambda nx, p, f, t: nx == 58 and p[0] == 136 and p[8:24] == ip, timeout)
        return e and e[54 + 26:54 + 32]

    def ping6(self, seq, dst, size=32, timeout=2, src=None):
        n = len(self.eth)
        self.send_eth(self.v6(58, b'\x80\0\0\0' + struct.pack('>HH', 0x4242, seq) + bytes(size), dst, src=src, at=2))
        return self.got6(n, lambda nx, p, f, t: nx == 58 and p[0] == 129 and p[4:8] == struct.pack('>HH', 0x4242, seq) and len(p) == 8 + size and f == dst, timeout) is not None

    def udp6(self, sport, port, dst, text=b'hello', timeout=1.5, src=None, nxt=17, pre=b''):
        """what comes back from there, or None"""
        n = len(self.eth)
        u = struct.pack('>HHHH', sport, port, 8 + len(text), 0) + text
        self.send_eth(self.v6(nxt, pre + u, dst, src=src, at=6 if not pre else None))
        e = self.got6(n, lambda nx, p, f, t: nx == 17 and p[:4] == struct.pack('>HH', port, sport), timeout)
        return e and e[62:]

    def syn6(self, port, dst, timeout=1.5):
        n = len(self.eth)
        sport = 30000 + int(time.time() * 1000) % 20000
        self.send_eth(self.v6(6, struct.pack('>HHIIBBHHH', sport, port, 1000, 0, 0x50, 2, 8192, 0, 0), dst, at=16))
        e = self.got6(n, lambda nx, p, f, t: nx == 6 and p[:4] == struct.pack('>HH', port, sport), timeout)
        return e is not None and e[54 + 13] == 0x12 and e[54 + 8:54 + 12] == struct.pack('>I', 1001)


def ipv6(t, new, bssid, flood):
    """the IPv6 cases; emu.sh starts tests/six.c when it reads PROGRAM-NOW, ends it at PROGRAM-ENDS and starts the next at FLOOD-NOW"""
    cic = b'\xfe\x80' + bytes(6) + bytes([bssid[0] ^ 2]) + bssid[1:3] + b'\xff\xfe' + bssid[3:]
    mdns = b'\xff\x02' + bytes(13) + b'\xfb'
    a, b = new(1), new(2)

    def until(what, f, secs=12):            # emu.sh needs a moment to start or end the program
        print(what, flush=True)
        end = time.time() + secs
        while time.time() < end:
            if f():
                return True
        return False
    r = a.join() or a.dhcp() or a.arp() or b.join() or b.dhcp()
    t('two devices join', r == '', r)
    a.who_has(a.ip6(), src=bytes(16), timeout=0.3)          # as a phone does when it joins: "does anybody have this address?"
    t('no program has asked for IPv6: no answer to "who has the CIC\'s address", ping, UDP, TCP', a.who_has(cic, timeout=1) is None and not a.ping6(1, cic, timeout=1) and a.udp6(5000, 7000, cic, timeout=1) is None and not a.syn6(7000, cic, timeout=1))
    t('the program starts: "who has the CIC\'s address" is answered with the CIC\'s hardware address', until('PROGRAM-NOW', lambda: a.who_has(cic, timeout=0.5) == bssid))
    a.ping6(2, cic)                         # now the program knows an address, and asks back
    e = a.got6(0, lambda nx, p, f, to: nx == 58 and p[0] == 128 and f == cic)
    if e:
        a.send_eth(a.v6(58, b'\x81' + e[55:54 + struct.unpack('>H', e[18:20])[0]], cic, at=2))
    t('the program pings the device', e is not None)
    t('ping, small and with 1400 bytes', a.ping6(2, cic) and a.ping6(3, cic, size=1400))
    t('UDP and TCP to an open port (7000): answered', a.udp6(5000, 7000, cic) == b'hello' and a.syn6(7000, cic))
    t('a port nobody opened (7001), one closed again (7002), ssh, telnet, FTP: nothing comes back', all(a.udp6(5000, p, cic, timeout=0.5) is None and not a.syn6(p, cic, timeout=0.5) for p in (7001, 7002, 22, 23, 21)))
    t('7000 is not open for IPv4, and 20080 (open for IPv4) not for IPv6', a.syn(7000) is None and not a.syn6(20080, cic))
    n = len(b.eth)
    t('mDNS to the group: the answer to the group reaches both devices, each with its own key', a.udp6(5353, 5353, mdns, b'who?') == b'who?' and b.got6(n, lambda nx, p, f, to: nx == 17 and to == mdns) is not None)
    n = len(b.eth)
    t('another port of the group, all devices\' group, another device: nothing comes back, nothing reaches the other one',
      a.udp6(5353, 7000, mdns, timeout=0.5) is None and not a.ping6(4, b'\xff\x02' + bytes(13) + b'\1', timeout=0.5) and not a.ping6(5, b.ip6(), timeout=0.5) and a.who_has(b.ip6(), timeout=0.5) is None
      and b.got6(n, lambda *x: True, 0.3) is None)
    t('a piece of a packet, a header in between: nothing comes back', a.udp6(5000, 7000, cic, timeout=0.5, nxt=44, pre=b'\x11\0\0\0\0\0\0\1') is None and a.udp6(5000, 7000, cic, timeout=0.5, nxt=0, pre=b'\x11\0\1\4\0\0\0\0') is None)
    t('device 2 with its own address: answered; with device 1\'s: not, and device 1 still is', b.ping6(6, cic) and not b.ping6(7, cic, src=a.ip6(), timeout=0.7) and a.ping6(8, cic))
    n = len(a.eth)
    a.send_eth(a.v6(58, b'\x86' + bytes(15), b'\xff\x02' + bytes(13) + b'\1', at=2))       # "I am a router"
    a.send_eth(a.v6(58, b'\x85' + bytes(7), b'\xff\x02' + bytes(13) + b'\2', at=2))        # "is there a router?"
    t('routers: no answer', a.got6(n, lambda *x: True, 0.7) is None)
    t('IPv4 beside it: ping', a.ping(9) is not None)
    for sub, body in ((0xc0, b'\x03\0'), (0xa0, b'\x08\0'), (0xb0, struct.pack('<HHH', 0, 1, 0)), (0x00, struct.pack('<HH', 0x11, 10) + bytes([0, len(a.ssid)]) + a.ssid.encode() + bytes([1, 1, 0x8c]) + RSN)):
        a.send_mgmt(sub, body)              # anybody can send these in its name; the handshake they start is never finished
    r = b.join()
    t('device 2 joins again, somebody pretends that device 1 does: both are answered', r == '' and b.ping6(20, cic) and a.ping6(21, cic), r)
    t('the program is killed: nothing is answered any more', until('PROGRAM-ENDS', lambda: not a.ping6(10, cic, timeout=0.5) and not a.ping6(11, cic, timeout=0.5)) and a.who_has(cic, timeout=1) is None and a.ping(12) is not None)
    if flood:
        n0, t0 = len(a.eth), 0
        until('FLOOD-NOW', lambda: a.ping6(13, cic, timeout=0.5) or len(a.eth) > n0 + 50)
        last, t0, tl = len(a.eth), time.time(), time.time()
        base = last
        while time.time() - tl < 2 and time.time() - t0 < 25:
            time.sleep(0.1)
            if len(a.eth) != last:
                last, tl = len(a.eth), time.time()
        got, secs = last - base, max(tl - t0, 0.1)
        t('the program sends as fast as it can: every frame arrives and opens', last - n0 >= flood and a.bad == 0, '%d of %d frames; %.2f Mbit/s' % (last - n0, flood, got * 1462 * 8 / secs / 1e6))
        print('SEND-NOW', flush=True)
        pkt = a.v6(17, struct.pack('>HHHH', 9, 7000, 1408, 0) + bytes(1400), cic, at=6)
        for _ in range(flood):
            a.send_eth(pkt)
        t('the device sends as fast as it can: the program still answers', until('SENT', lambda: a.ping6(14, cic, timeout=1), 30) and a.ping(15) is not None)
        t('the program hangs and reads nothing', until('STOP-NOW', lambda: not a.ping6(16, cic, timeout=0.5) and not a.ping6(17, cic, timeout=0.5)))
        for _ in range(300):
            a.send_eth(pkt)
        t('much is sent to it all the same: the driver goes on, IPv4 and the other device work', a.ping(18, timeout=8) is not None and b.ping(19, timeout=8) is not None)      # 300 packets are in front of it: 0.6 to 1.8 s, with a program that reads as with this one
    t('no frame failed to open or came with a packet number that went back', a.bad == 0 and b.bad == 0)


def conf(path):
    c = {}
    for line in open(path):
        if '=' in line:
            k, v = line.rstrip('\n').split('=', 1)
            c.setdefault(k, v)
    return c


def main():
    port, cf, what = int(sys.argv[1]), conf(sys.argv[2]), sys.argv[3]
    air = Air(port)
    if not air.wait(lambda: air.beacon is not None, 5):
        print('FAIL  no beacon from cicwlan-test')
        sys.exit(1)
    b = air.beacon
    bssid = b[10:16]
    fails = []

    def t(name, ok, extra=''):
        print('%s  %s%s' % ('ok   ' if ok else 'FAIL ', name, ('  (' + extra + ')') if extra else ''), flush=True)
        if not ok:
            fails.append(name)

    def new(n, psk=None):
        return Sta(air, n, bssid, cf['name'], psk or cf['password'])

    if what == 'hold':
        n, secs = int(sys.argv[4]), float(sys.argv[5])
        ss = [new(i + 1) for i in range(n)]
        for s in ss:
            r = s.join() or s.dhcp() or s.arp()
            if r:
                print('device %d: %s' % (s.mac[5], r))
                sys.exit(1)
        print('joined', flush=True)
        end, k, back = time.time() + secs, 0, 0
        while time.time() < end and not air.dead:
            for s in ss:
                k += 1
                back += s.ping(k & 0xffff, timeout=0.3) is not None
        print('pings %d, back %d, connection to cicwlan-test %s' % (k, back, 'lost' if air.dead else 'still there'))
        sys.exit(0)

    if what == 'ipv6':
        ipv6(t, new, bssid, int(sys.argv[4]) if len(sys.argv) > 4 else 0)
        print('PASS' if not fails else 'FAIL: %d' % len(fails))
        sys.exit(1 if fails else 0)

    ssid_len = b[37]
    t('beacon: our name, WPA2 with CCMP and one password, nothing else', b[0] == 0x80 and b[38:38 + ssid_len].decode() == cf['name'] and b[-22:] == RSN and b[34] == 0x11)
    probe = new(99)
    air.send(bytes([0x40, 0, 0, 0]) + BC + probe.mac + BC + bytes(2) + bytes([0, 0]))
    t('probe request: answered', air.wait(lambda: probe.last_mgmt(0x50) is not None, 2))

    a = new(1)
    r = a.join()
    t('device 1 joins: authentication, association, four messages (checked with Python\'s own HMAC-SHA1 and AES key unwrap)', r == '', r)
    r = a.dhcp()
    t('it gets 192.168.50.2, no router, no DNS', r == '' and a.ip == bytes([192, 168, 50, 2]), r)
    r = a.arp()
    t('ARP for the CIC: answered', r == '', r)
    rt = a.ping(1)
    t('ping to the CIC through its own network stack, encrypted both ways (Python\'s AES-CCM opens our frames)', rt is not None and a.bad == 0, 'no answer' if rt is None else '%.0f ms' % (rt * 1000))
    rt = a.ping(2, size=1400)
    t('ping with 1400 bytes', rt is not None)
    t('TCP to a port of wifi.conf (20080): the CIC answers', a.syn(20080) == 'open')
    t('TCP to ssh (22): reaches the CIC (open or closed, an answer)', a.syn(22) is not None)
    t('TCP to telnet (23): nothing comes back', a.syn(23) is None)
    t('TCP to FTP (21): nothing comes back', a.syn(21) is None)
    t('TCP to a port nobody listed (7331): nothing comes back', a.syn(7331) is None)
    t('TCP to the cable address 169.254.199.99, port 22 and 23: nothing comes back', a.syn(22, dst=bytes([169, 254, 199, 99])) is None and a.syn(23, dst=bytes([169, 254, 199, 99])) is None)
    t('ping to the cable address and to another device\'s address: nothing comes back', a.ping(3, dst=bytes([169, 254, 199, 99]), timeout=1) is None and a.ping(4, dst=bytes([192, 168, 50, 3]), timeout=1) is None)
    n = len(a.eth)
    a.send_data(a.bssid, 0x0800, a.ipv4(1, b'\x08\x00\xf7\xff\x00\x00\x00\x00')[14:], protect=False)
    old = a.pn
    a.pn = 0
    a.send_eth(a.ipv4(1, b'\x08\x00\xf7\xff\x00\x00\x00\x00'))
    a.pn = old
    time.sleep(0.7)
    t('a frame without encryption and a replayed packet number: no answer', len(a.eth) == n)

    w = new(7, psk='this is not the password')
    r = w.join(timeout=2)
    t('a device with the wrong password does not get in', r.startswith('no message 3'), r)

    time.sleep(4.2)                         # the place of the wrong-password device is given back after its 4 tries
    more = [new(i) for i in (2, 3, 4)]
    rs = [s.join() or s.dhcp() or s.arp() for s in more]
    t('devices 2, 3 and 4 join; each has its own address', rs == ['', '', ''] and [s.ip[3] for s in more] == [3, 4, 5], repr(rs))
    t('four different keys', len({s.tk for s in [a] + more}) == 4)
    five = new(5)
    r = five.join(timeout=2)
    t('a fifth device is refused ("no room"), nobody is pushed out', 'status 17' in r and all(s.ping(10) is not None for s in [a] + more), r)
    res = {}

    def burst(s):
        res[s.mac] = sum(s.ping(100 + i, timeout=1) is not None for i in range(25))
    th = [threading.Thread(target=burst, args=(s,)) for s in [a] + more]
    t0 = time.time()
    [x.start() for x in th]
    [x.join() for x in th]
    t('4 devices ping at once, 25 times each: all back', all(v == 25 for v in res.values()), '%s in %.1f s' % (sorted(res.values()), time.time() - t0))
    x = more[0]
    n = len(x.eth)
    a.send_eth(a.ipv4(1, b'\x08\x00\xf7\xff\x00\x00\x00\x00', src=x.ip))            # device 1 with device 2's IP address
    liar = bytearray(a.hdr(0x08, 0x41, a.bssid))
    liar[10:16] = x.mac                                                                # device 1's key, device 2's hardware address
    a.pn += 1
    aad = bytes([liar[0] & 0x8f, (liar[1] & 0xc7) | 0x40]) + bytes(liar[4:22]) + bytes([liar[22] & 0x0f, 0])
    body = b'\xaa\xaa\x03\x00\x00\x00\x08\x00' + x.ipv4(1, b'\x08\x00\xf7\xff\x00\x00\x00\x00')[14:]
    ct = AESCCM(a.tk, tag_length=8).encrypt(b'\0' + x.mac + a.pn.to_bytes(6, 'big'), body, aad)
    air.send(bytes(liar) + bytes([a.pn & 0xff, a.pn >> 8, 0, 0x20, 0, 0, 0, 0]) + ct)
    time.sleep(0.7)
    t('device 1 with device 2\'s addresses: no answer to either', len(x.eth) == n and x.ping(50) is not None)
    # leaves and comes back: same place, new keys
    oldtk = a.tk
    a2 = new(1)
    a2.ip = a.ip
    r = a2.join()
    t('device 1 joins again (it lost its keys): same place, a new key, and it works', r == '' and a2.tk != oldtk and a2.aid == 1 and a2.arp() == '' and a2.ping(60) is not None, r)
    # speed: the CIC sends as fast as it can (started by emu.sh); we only count
    if len(sys.argv) > 4:
        s = more[1]
        n0, t0 = len(s.eth), time.time()
        print('READY-FOR-FLOOD %s' % socket.inet_ntoa(s.ip), flush=True)
        end = time.time() + float(sys.argv[4])
        last, tl = n0, t0
        while time.time() < end:
            time.sleep(0.25)
            if len(s.eth) != last:
                last, tl = len(s.eth), time.time()
        got = len(s.eth) - n0
        size = len(s.eth[-1]) if got else 0
        t('CIC to device, as fast as the CIC sends: frames arrive and open', got > 100 and s.bad == 0, '%d frames of %d bytes in %.1f s = %.2f Mbit/s' % (got, size, tl - t0, got * size * 8 / max(tl - t0, 0.01) / 1e6))
        t('the other devices still answer after it', a2.ping(70) is not None and more[0].ping(71) is not None)
    t('no frame for any device failed to open or came with a packet number that went back', all(s.bad == 0 for s in [a2] + more), repr([s.bad for s in [a, a2] + more]))
    print('PASS' if not fails else 'FAIL: %d' % len(fails))
    sys.exit(1 if fails else 0)


if __name__ == '__main__':
    main()
