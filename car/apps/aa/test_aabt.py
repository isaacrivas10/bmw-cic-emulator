#!/usr/bin/env python3
"""test_aabt.py -- aabt.c on this computer, with the sanitizers, against a pretend Bluetooth driver (the socket /dev/shmem/bluetooth); about 15 s."""
import os, re, socket, struct, subprocess, sys, tempfile, time
HERE = os.path.dirname(os.path.abspath(__file__)); D = tempfile.mkdtemp(dir='/tmp'); R = D + '/r'; bad = n = 0
def ok(what, c):
    global bad, n; n += 1; bad += not c; print(('ok    ' if c else 'FAIL  ') + what)
def put(p, t):
    p = R + p; os.makedirs(os.path.dirname(p), exist_ok=True); open(p, 'w').write(t)
subprocess.check_call(['cc', '-g', '-std=gnu99', '-Wall', '-Wextra', '-fsanitize=address,undefined', '-DFIRST_MS=300', '-DAGAIN_MS=700', '-DSTANDS_MS=500', '-o', D + '/aabt', HERE + '/aabt.c'])
put('/dev/cicnet', 'en1 mac=024349430001 driver=1 link=0 queued=0\n'); put('/mnt/hbuser/cicapps/apps/wifi/wifi.conf', '# x\nname=CIC-test\npassword=secret words\nchannel=36\n'); put('/dev/shmem/x', '')
L = socket.socket(socket.AF_UNIX); L.bind(R + '/dev/shmem/bluetooth'); L.listen(8); L.settimeout(3)
log = open(D + '/log', 'w'); P = subprocess.Popen([D + '/aabt'], env=dict(os.environ, AABT_ROOT=R), stdout=log, stderr=subprocess.STDOUT)
def come(t=3):                  # the next program at the door: its socket and its line
    L.settimeout(t)
    try: s, _ = L.accept()
    except socket.timeout: return None, ''
    s.settimeout(3); l = b''
    while not l.endswith(b'\n'): l += s.recv(1)
    return s, l.decode().strip()
def closed(s, t=3):
    s.settimeout(t)
    try: return s.recv(10) == b''
    except socket.timeout: return False
def msg(s): h = b''; s.settimeout(3); h = s.recv(4, socket.MSG_WAITALL); k, nr = struct.unpack('>HH', h); return nr, s.recv(k, socket.MSG_WAITALL) if k else b''
ok('Android Auto does not wait: nobody comes', come(2)[0] is None)
put('/dev/shmem/aa-wireless', '5288 %d\n' % os.getpid()); ok('the Wi-Fi is off: nobody comes', come(1.5)[0] is None)
put('/dev/cicnet', 'en1 mac=024349430001 driver=1 link=1 queued=0\n')
C = {}
for i in range(3): s, l = come(); C[l] = s
ok('both there: asks who comes, serves its two services', sorted(C) == ['events', 'serve aa-headset', 'serve aa-wireless'])
ev, aa, hs = C['events'], C['serve aa-wireless'], C['serve aa-headset']; aa.send(b'ok\n'); hs.send(b'ok\n')
ev.send(b'known 1 A phone\nknown 3 Other\nready\n'); s, l = come(); t0 = time.time(); ok('a known phone that is not here is called once', l == 'call 1 serial 1112'); s.send(b'failed not here\n'); ok('its socket is closed', closed(s))
s, l = come(); ok('then the other one', l == 'call 3 serial 1112'); s.send(b'failed not here\n'); ok('and no more', come(1.5)[0] is None)
ev.send(b'he'); time.sleep(.1); ev.send(b're 1 A phone\n'); t0 = time.time(); s, l = come(); ok('it comes: called after its own chance', l == 'call 1 serial 1112' and time.time() - t0 > .25)
s.send(b'conn'); time.sleep(.1); s.send(b'ected 1 A phone\n'); t0 = time.time(); ok('the headset connection stands for a while, then is closed', closed(s) and .4 < time.time() - t0 < 1.2)
s, l = come(); ok('the phone has not asked: again', l == 'call 1 serial 1112'); s.send(b'connected 1 A phone\n'); time.sleep(.1)
aa.send(b'connected 1 A phone\n'); ok('it asks for Android Auto: the headset connections are closed', closed(s, .4) and closed(hs, .4))
nr, m = msg(aa); ok('it gets the address', nr == 1 and m == b'\x0a\x0c192.168.50.1\x10\xa8\x29')
aa.send(b'\0'); time.sleep(.05); aa.send(b'\0\0\2'); nr, m = msg(aa); ok('and the network when it asks, also in pieces', nr == 3 and m == b'\x0a\x08CIC-test\x12\x0csecret words\x1a\x1102:43:49:43:00:01\x20\x08\x28\x01')
aa.send(b'\0\x03\0\7\x0a\x01x' + b'\0\2\0\6\x08\0'); ok('nobody is called meanwhile', come(1.5)[0] is None)
aa.close(); C = {}
for i in range(2): s, l = come(); C[l] = s
ok('the phone has let go: served again', sorted(C) == ['serve aa-headset', 'serve aa-wireless']); aa, hs = C['serve aa-wireless'], C['serve aa-headset']; aa.send(b'ok\n'); hs.send(b'ok\n')
ok('a phone that has asked is not called again', come(1.5)[0] is None)
os.unlink(R + '/dev/shmem/aa-wireless'); ok('Android Auto runs: the services are gone', closed(aa) and closed(hs)); ok('but it still listens who comes', not closed(ev, .3))
put('/dev/shmem/aa-wireless', '5288 %d\n' % os.getpid()); C = {}
for i in range(3): s, l = come(); C[l] = s
ok('it waits anew: served, and the phone that is here is told', sorted(C) == ['call 1 serial 1112', 'serve aa-headset', 'serve aa-wireless']); hs = C['serve aa-headset']; aa = C['serve aa-wireless']; c = C['call 1 serial 1112']; c.send(b'failed refused\n')
k = 1
while True:
    s, l = come(2)
    if not s: break
    if l.startswith('call 1'): k += 1; s.send(b'failed refused\n')
    if l.startswith('call 3'): s.send(b'failed not here\n')
ok('three times at most (%d)' % k, k == 3)
ev.send(b'gone 1\nhere 1 A phone\n'); ok('also when it connects again', come(1.5)[0] is None)
hs.send(b'connected 1 A phone\n'); ok('a phone that takes us for a headset: closed after a while', closed(hs) and come()[1] == 'serve aa-headset')
aa.send(b'connected 1 A phone\n'); msg(aa); aa.send(b'\xff' * 700); ok('nonsense from the phone: closed', closed(aa))
ev.close(); s, l = come(); ok('the driver starts anew: it comes in again', l in ('events', 'serve aa-wireless', 'serve aa-headset'))
ok('still running, nothing for the sanitizers', P.poll() is None); P.kill(); t = open(D + '/log').read(); ok('the log has no password', 'secret' not in t and 'ERROR' not in t and 'runtime error' not in t)
subprocess.call(['rm', '-rf', D]); print('FAILED: %d of %d' % (bad, n) if bad else 'aabt: all %d checks ok' % n)
if bad: print(t)
sys.exit(bad != 0)
