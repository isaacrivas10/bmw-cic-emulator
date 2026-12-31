#!/usr/bin/env python3
"""test_aabt.py -- aabt.c on this computer, with the sanitizers, against a pretend Bluetooth driver (the socket /dev/shmem/bluetooth); about 15 s."""
import os, re, socket, struct, subprocess, sys, tempfile, time
HERE = os.path.dirname(os.path.abspath(__file__)); D = tempfile.mkdtemp(dir='/tmp'); R = D + '/r'; bad = n = 0
def ok(what, c):
    global bad, n; n += 1; bad += not c; print(('ok    ' if c else 'FAIL  ') + what)
def put(p, t):
    p = R + p; os.makedirs(os.path.dirname(p), exist_ok=True); open(p, 'w').write(t)
subprocess.check_call(['cc', '-g', '-std=gnu99', '-Wall', '-Wextra', '-fsanitize=address,undefined', '-DFIRST_MS=300', '-DAGAIN_MS=700', '-DSTANDS_MS=500', '-DTURN_MS=4000', '-o', D + '/aabt', HERE + '/aabt.c'])
put('/dev/cicnet', 'en1 mac=024349430001 driver=1 link=0 queued=0\n'); put('/mnt/hbuser/cicapps/apps/wifi/wifi.conf', '# x\nname=CIC-test\npassword=secret words\nchannel=36\n'); put('/dev/shmem/aabt.auto', '1\n')
L = socket.socket(socket.AF_UNIX); L.bind(R + '/dev/shmem/bluetooth'); L.listen(8); L.settimeout(3)
log = open(D + '/log', 'w'); P = subprocess.Popen([D + '/aabt'], env=dict(os.environ, AABT_ROOT=R), stdout=log, stderr=subprocess.STDOUT)
KEEP = []
def come(t=3):                  # the next program at the door: its socket and its line (kept open: letting go of it would close it)
    L.settimeout(t)
    try: s, _ = L.accept()
    except socket.timeout: return None, ''
    KEEP.append(s); s.settimeout(3); l = b''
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
def start(last, more=()):      # what it opens when there is something to offer; the driver says who was the last
    C = {}
    for i in range(3): s, l = come(); C[l] = s
    ok('it asks who was the last, before anybody is called', 'last aa-wireless' in C and 'serve aa-wireless' in C and not any(k.startswith('call') for k in C)); C['last aa-wireless'].send(last)
    return C
C = start(b'last 0\n'); s, l = come(); C[l] = s
ok('both there: asks who comes, serves its two services', sorted(C) == ['events', 'last aa-wireless', 'serve aa-headset', 'serve aa-wireless'])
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
for i in range(2): s, l = come(); C[l] = s
C['last aa-wireless'].send(b'last 1 A phone\n')
for i in range(2): s, l = come(); C[l] = s
ok('it waits anew: served, and the phone that was the last is told first', sorted(C) == ['call 1 serial 1112', 'last aa-wireless', 'serve aa-headset', 'serve aa-wireless']); hs = C['serve aa-headset']; aa = C['serve aa-wireless']; c = C['call 1 serial 1112']; c.send(b'failed refused\n')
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
# ---- two phones
def anew(last):                 # Android Auto ran and waits again
    os.unlink(R + '/dev/shmem/aa-wireless'); time.sleep(1.3)
    for i in range(20):
        if not come(.2)[0]: break
    put('/dev/shmem/aa-wireless', '5288 %d\n' % os.getpid()); C = {}
    for i in range(6):
        if 'last aa-wireless' in C and 'serve aa-wireless' in C: break
        s, l = come(); C[l] = s
    C['last aa-wireless'].send(last); return C
def get(C, want, t=4):          # until this one comes; the others are kept
    end = time.time() + t
    while time.time() < end:
        s, l = come(max(.1, end - time.time()))
        if not s: break
        if l == want: return s
        C[l] = s
    return None
ok('the page is told who is there', open(R + '/dev/shmem/aabt.phones').read() == 'now 1\n1 A phone\n3 Other\nend\n')
ev.send(b'here 3 Other\n'); C = anew(b'last 3 Other\n'); s = get(C, 'call 3 serial 1112'); ok('two phones here: the last one is called first', s is not None and 'call 1 serial 1112' not in C)
aa = C['serve aa-wireless']; aa.send(b'connected 1 A phone\n'); ok('the other one asks first: let go, it is not its turn', closed(aa, 1)); q = get(C, 'last aa-wireless 3', 1); ok('and the record stays with the last one', q is not None)
aa = C.get('serve aa-wireless') if closed(aa, .1) and 'x' in C else get(C, 'serve aa-wireless', 2); aa.send(b'connected 3 Other\n'); nr, m = msg(aa); ok('the last one asks: it gets it', nr == 1)
C = anew(b'last 3 Other\n'); s = get(C, 'call 3 serial 1112'); s.send(b'failed not here\n'); t0 = time.time(); s = get(C, 'call 1 serial 1112'); ok('the last one is not here: the other one has its turn at once', s is not None and time.time() - t0 < 2)
C = anew(b'last 3 Other\n'); s = get(C, 'call 3 serial 1112'); t0 = time.time(); s.send(b'failed refused\n')
for i in range(12):              # the driver answers every call
    s, l = come(3)
    if l == 'call 3 serial 1112': s.send(b'failed refused\n')
    elif l.startswith('call'): break
    elif s: C[l] = s
s = s if l == 'call 1 serial 1112' else None; ok('the last one is here but does not ask: the other one after its time (%.1f s)' % (time.time() - t0), s is not None and 2 < time.time() - t0 < 5)
put('/dev/shmem/aabt.auto', '0\n'); C2 = anew(b'last 3 Other\n'); s = get(C2, 'call 3 serial 1112'); s.send(b'failed not here\n'); s = get(C2, 'call 1 serial 1112', 6); ok('autoconnect off: the last one is not here, and nobody else is called by itself', s is None)
aa = C2['serve aa-wireless']; aa.send(b'connected 1 A phone\n'); ok('nor let in when it asks', closed(aa, 1))
put('/dev/shmem/aabt.pick', '1\n'); s = get(C2, 'call 1 serial 1112', 4); ok('but when the user chooses it', s is not None)
C2 = anew(b'last 0\n'); s = get(C2, 'call 1 serial 1112', 4) or get(C2, 'call 3 serial 1112', .1); ok('autoconnect off and no phone was ever the last one: the first may have it', s is not None)
put('/dev/shmem/aabt.auto', '1\n'); C = anew(b'last 3 Other\n'); s = get(C, 'call 3 serial 1112'); s.send(b'failed not here\n'); get(C, 'call 1 serial 1112')
aa = C.get('serve aa-wireless') or get(C, 'serve aa-wireless'); aa.send(b'connected 1 A phone\n'); nr, m = msg(aa); time.sleep(.5); ok('it asks: it gets it, and is the last one now', nr == 1 and open(R + '/dev/shmem/aabt.phones').read().startswith('now 1\n'))
put('/dev/shmem/aabt.pick', '3\n'); C = {}; s = get(C, 'last aa-wireless 3', 3); ok('the user lets another phone take over: it is the last one from now on', s is not None and closed(aa, 1) and not os.path.exists(R + '/dev/shmem/aabt.pick')); s = get(C, 'call 3 serial 1112', 3); ok('and is called at once', s is not None)
put('/dev/shmem/aabt.pick', '7\n'); time.sleep(.6); ok('a phone that nobody knows cannot be chosen', open(R + '/dev/shmem/aabt.phones').read().startswith('now 3\n'))
for i in range(20):
    if not come(.3)[0]: break
ev.close(); s, l = come(); ok('the driver starts anew: it comes in again', l in ('events', 'serve aa-wireless', 'serve aa-headset', 'last aa-wireless'))
ok('still running, nothing for the sanitizers', P.poll() is None); P.kill(); t = open(D + '/log').read(); ok('the log has no password', 'secret' not in t and 'ERROR' not in t and 'runtime error' not in t)
subprocess.call(['rm', '-rf', D]); print('FAILED: %d of %d' % (bad, n) if bad else 'aabt: all %d checks ok' % n)
if bad: print(t)
sys.exit(bad != 0)
