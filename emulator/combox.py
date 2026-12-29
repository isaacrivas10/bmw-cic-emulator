#!/usr/bin/env python3
"""The Combox's own software in the emulator (docs/research/COMBOX-EMULATION.md).

  python3 emulator/combox.py import ZIP SWEDIR   the Combox's files, without its keys: ZIP a dump of its two system partitions, SWEDIR the
                                                 containers swfl_00000b87 to 8d (.bin and .xml) of the same release from BMW's PSdZ data, for
                                                 the other partitions.  To var/combox (firmware: never in git)
  python3 emulator/combox.py build               fake-mlb and the boot image, var/combox/combox.ifs
  python3 emulator/combox.py run [--trace] [CMD ...]
                                                 boots it, runs the commands at its shell, prints the console and ends.  Default: what the MOST
                                                 driver was asked, and the system log.  Its Bluetooth chip and a phone are simulated
                                                 (combox_bt.py, needs Bumble); bt.log and bt.bin in var/runs/combox have what they said.  --trace: BMW_MAIN's and BMW_APPL's own
                                                 trace is written too, in the Combox's /hbsystem/multicore/navi/multi
  python3 emulator/combox.py test                does the Combox boot, answer the CIC, and work with a phone (about 80 s)
"""
import asyncio
import glob
import importlib.util
import json
import logging
import os
import re
import subprocess
import sys
import threading
import time
import zipfile

import combox_swe
import paths
from cic import console
from cic.qemu import Qemu, running_machines

HOME = os.path.join(paths.VAR, 'combox')
FILES, PARTS = os.path.join(HOME, 'combox-fs'), os.path.join(HOME, 'parts')
IMAGE = os.path.join(HOME, 'combox.ifs')
SWE = ('87', '88', '89', '8b', '8c', '8d')                       # HBPhone, HBMedia, HBSpeech, HBTools, HBProvisioning, HBVersion (8a: in the dump)
# the CIC image's files this one uses too: shell, small tools, RAM flash
SHARED = ('bin/ksh', 'bin/echo', 'bin/cat', 'bin/cp', 'bin/mkdir', 'bin/rm', 'bin/touch', 'bin/mv', 'bin/ls', 'bin/sleep', 'bin/ln',
          'usr/bin/pidin', 'usr/bin/sloginfo', 'usr/bin/waitfor', 'usr/bin/flashctl', 'sbin/devf-ram')
# where the dump's directories are on the Combox
MOUNTS = (('fs0p0/proc/boot', 'proc/boot'), ('fs0p0/usr/lib', 'usr/lib'), ('fs0p0/cfg', 'cfg'), ('fs0p0/etc', 'etc'), ('fs0p0/MoCCA', 'MoCCA'),
          ('fs0p0/scripts', 'scripts'), ('fs0p0/defaultdata', 'defaultdata'), ('fs0pB', 'HBRemBoard'))
# not in the image: its directory has room for some 330 files before the kernel's fixed place
LEFT_OUT = (*('HBSpeech/Dialog/' + x for x in ('en_US', 'it_IT', 'en_UK', 'es_ES', 'fr_FR', 'nl_NL', 'ja_JP')), 'HBProvisioning/', 'HBMedia/db/', 'HBMedia/qnx/bin/', 'HBMedia/qnx/etc/', 'HBMedia/qnx/ipodlogo/', 'HBMedia/qnx/lib/dll/', 'HBMedia/qnx/lib/fs-', 'HBMedia/scripts/', 'HBPhone/PIM/',
            'HBTools/bin/', 'HBTools/sbin/', 'HBTools/usr/', 'HBTools/tm/certmgr/', 'HBTools/Scopes/', 'usr/lib/terminfo/')
WRITABLE = ('HBPersistence', 'HBHK', 'HBLog', 'HBProvisioningDyn', 'HBSWup')
# the coding, where it differs from BMW's default, in which every service is off.  Byte, bits (table in its CodingAgent, ACTIVE_FBLOCKS)
CODING = ((42, 0x01),                                            # BT_EIN_AUS: starts Bluetooth, telephone, phone book, microphone
          (42, 0x04))                                            # A2DP_AVRCP_EIN_AUS: music over Bluetooth
ADDRESS = '02:00:00:C0:4B:01'                                    # the Combox's Bluetooth address, a made-up one (combox.sh)
ENV = ['PATH=/proc/boot:/bin:/usr/bin:/sbin:/HBMedia/qnx/bin:/HBRemBoard/bin:/HBRemBoard/qnx/tools:/HBPhone/exe:/HBRemBoard/MoCCA:/HBTools/bin:/HBTools/sbin',
       # the Combox's own order (its boot script)
       'LD_LIBRARY_PATH=/proc/boot:/usr/lib:/HBRemBoard/lib:/HBPhone/exe:/HBMedia/qnx/lib:/lib:/lib/dll:/HBMedia/qnx/lib/dll/mmedia:/HBMedia/qnx/lib/dll:/HBTools/lib']


def wanted(name: str) -> bool:
    """not the key material, the accounts, or the raw copy of a partition that holds them all again"""
    base = os.path.basename(name).lower()
    return not (base.startswith(('transportkey', 'drm_', 'rootcert', 'cert.xml')) or base in ('shadow', 'passwd') or base.endswith(('.key', '.crt', '.pem', '.imagefs.bin')))


def import_(dump: str, swedir: str):
    if os.path.exists(FILES) or os.path.exists(PARTS):
        raise SystemExit('%s or %s is there already: move them away to import again' % (FILES, PARTS))
    found = {n: [glob.glob(os.path.join(swedir, 'swfl_00000b%s.%s.*' % (n, k))) for k in ('xml', 'bin')] for n in SWE}
    missing = [n for n, f in found.items() if len(f[0]) != 1 or len(f[1]) != 1]
    if missing:
        raise SystemExit('%s lacks swfl_00000b%s (one version, .xml and .bin)' % (swedir, ', '.join(missing)))
    with zipfile.ZipFile(dump) as z:
        z.extractall(HOME, [n for n in z.namelist() if n.startswith('combox-fs/') and wanted(n)])
    for xml, data in found.values():
        for _, flash in combox_swe.unpack(open(xml[0], encoding='utf-8').read(), open(data[0], 'rb').read()):
            for name, content in combox_swe.files(flash).items() if combox_swe.is_f3s(flash) else ():
                if wanted(name) and '..' not in name.split('/'):
                    p = os.path.join(PARTS, name)
                    os.makedirs(os.path.dirname(p), exist_ok=True)
                    with open(p, 'wb') as f:
                        f.write(content)
    console.good('imported to %s' % HOME)


def spec() -> dict:
    """the image: the CIC image's startup program and boot script, the Combox's kernel, libraries and programs, our fakes"""
    s = json.load(open(os.path.join(paths.IMAGE_BASE, 'cic.json')))
    files = {}

    def add(path, src):
        with open(src, 'rb') as f:
            elf = f.read(4) == b'\x7fELF'
        files[path] = dict({'path': path, 'src': src, 'mode': '0o555' if elf else '0o444'}, **({'align': 4096} if elf else {}))
    for top, dst in [(os.path.join(FILES, src), dst) for src, dst in MOUNTS] + [(os.path.join(PARTS, d), d) for d in sorted(os.listdir(PARTS))]:
        for d, _, names in os.walk(top):
            for n in names:
                p = os.path.join(d, n)
                path = '%s/%s' % (dst, os.path.relpath(p, top))
                path = path.replace('HBSpeech/Dialog/de_DE/', 'Dialog/')   # the language of BMW's default coding, linked there on the Combox
                if wanted(n) and n not in ('.script', 'procnto-instr') and not n.endswith('.a') and not path.startswith(LEFT_OUT):
                    add(path, p)
    for f in s['files']:
        if f['path'] in SHARED and (f['path'] == 'bin/ksh' or f['path'] not in files):
            files[f['path']] = f
    add('etc/combox.sh', os.path.join(paths.GUEST_BOOT, 'combox.sh'))
    add('usr/bin/fake-mlb', os.path.join(paths.GUEST_FAKES, 'mlb', 'build', 'fake-mlb'))
    add('usr/bin/qidle', os.path.join(paths.GUEST_DRIVERS, 'build', 'qidle'))   # an idle Combox leaves the host's processor alone
    add('etc/inic.txt', os.path.join(paths.GUEST_FAKES, 'mlb', 'inic.txt'))
    # what the two programs trace (combox.sh, TRACE): per topic a byte of levels, 1, the byte again; 22 = errors and notes, 62 = also what they do
    for n in ('BMW_MAIN', 'BMW_APPL'):
        with open(os.path.join(PARTS, 'HBTools/Scopes/persistTrace%s.bin' % n), 'rb') as f:
            topics = (len(f.read()) - 1) // 3
        levels = os.path.join(HOME, 'persistTrace%s.bin' % n)
        with open(levels, 'wb') as f:
            f.write(b'\0' + b'\x62\x01\x62' * topics)
        add('etc/persistTrace%s.bin' % n, levels)
    with open(os.path.join(PARTS, 'HBTools/coding/CodingValues.def'), 'rb') as f:
        coding = bytearray(f.read())
    for byte, bits in CODING:
        coding[4 + byte] |= bits                                 # after the version
    with open(os.path.join(HOME, 'CodingValues.cod'), 'wb') as f:
        f.write(coding)
    add('etc/CodingValues.cod', f.name)
    s['files'] = list(files.values())
    s['links'] = [{'path': 'usr/lib/ldqnx.so.2', 'target': '/proc/boot/libc.so.2'}, {'path': 'bin/sh', 'target': '/bin/ksh'},
                  # libpal_core asks for this name; the dump has the library, with the same function, under the other one only
                  {'path': 'proc/boot/libhbsystime_posix_1_0.so', 'target': '/proc/boot/libhbsystime_shm_1_0.so'},
                  # where the phone subsystem's configuration has the character tables; the files are in the tools partition
                  {'path': 'HBRemBoard/tm', 'target': '/HBTools/tm'},
                  # BMW_APPL writes the name both ways; HBPersistence.dir has the folders of both in one partition
                  {'path': 'HBpersistence', 'target': '/ram/HBPersistence'}]
    s['links'] += [{'path': n, 'target': '/ram/' + n} for n in WRITABLE]
    s['bootstrap'][0]['src'] = os.path.join(FILES, 'fs0p0/proc/boot/procnto-instr')
    for step in s['script']:
        if step.get('path') == '/proc/boot/devc-sersci':          # the second line is the Bluetooth chip's: raw, as APPL_Startup.cfg has it
            step['argv'] = [{'-e': '-E'}.get(x, x) if i > step['argv'].index('scif1') else x for i, x in enumerate(step['argv'])]
        if 'env' in step:
            step['env'] = ENV + ['TERM=vt100', 'HOME=/']
    s['_comment'] = 'made by emulator/combox.py'
    return s


def build():
    if not os.path.isdir(FILES) or not os.path.isdir(PARTS):
        raise SystemExit('no Combox files in %s: python3 emulator/combox.py import ZIP SWEDIR' % HOME)
    for d in (paths.GUEST_STARTUP, paths.GUEST_DRIVERS, os.path.join(paths.GUEST_FAKES, 'mlb')):
        subprocess.run(['sh', os.path.join(d, 'build.sh')], check=True, stdout=subprocess.DEVNULL)
    if os.path.exists(IMAGE):
        os.remove(IMAGE)                                         # a failed build leaves none
    out = os.path.join(HOME, 'combox.json')
    with open(out, 'w') as f:
        json.dump(spec(), f, indent=1)
    subprocess.run([sys.executable, '-I', os.path.join(paths.IMAGE_BUILDER, 'mkifs.py'), out, IMAGE], check=True)


class Bluetooth(threading.Thread):
    """the Bluetooth chip on its serial line, and a phone.  bt.bin: what the Combox sends the chip, bt.log: both directions, in words"""
    def __init__(self, q: Qemu, out: str):
        super().__init__(daemon=True)
        if not importlib.util.find_spec('bumble'):
            raise SystemExit("the simulated Bluetooth chip needs Bumble: pip install 'bumble==0.0.236' (or this project with [combox])")
        self.q, self.out, self.phone = q, out, None
        self.start()

    def run(self):
        import combox_bt
        handler = logging.FileHandler(os.path.join(self.out, 'bt.log'), 'w')
        handler.setFormatter(logging.Formatter('%(relativeCreated)7d %(message)s'))
        logging.getLogger().addHandler(handler)
        combox_bt.log.setLevel(logging.INFO)
        with open(os.path.join(self.out, 'bt.bin'), 'wb', buffering=0) as f:
            asyncio.run(self.serve(combox_bt, f))

    async def serve(self, combox_bt, copy):
        self.loop = asyncio.get_running_loop()
        await combox_bt.serve(self.q.key_path, ADDRESS, copy, lambda phone: setattr(self, 'phone', phone))

    def do(self, what, timeout: float = 40):
        """what(phone), in the phone's thread; its result, or the error"""
        async def call():
            r = what(self.phone)
            return await r if asyncio.iscoroutine(r) else r
        try:
            return asyncio.run_coroutine_threadsafe(call(), self.loop).result(timeout)
        except Exception as e:
            return e


def session(cmds: list, trace: bool = False, wait: float = 10) -> str:
    """boots the image, runs the commands `wait` seconds later (BMW_APPL is up some 5 s after BMW_MAIN); the console from the start on, '' if it did not start.
    A command can also be a function: it gets the Bluetooth object"""
    if running_machines() >= 4:
        raise SystemExit('four emulators are running already')
    out = os.path.join(paths.RUNS, 'combox')
    os.makedirs(out, exist_ok=True)
    q = Qemu(paths.QEMU_BIN, IMAGE, out, False, [])
    bt = Bluetooth(q, out)
    try:
        up = q.wait_for('starting ksh', 30)
        time.sleep(0.5)
        q.type('%s. /etc/combox.sh' % ('TRACE=1; ' if trace else ''))
        up = up and q.wait_for('\nCOMBOX-STARTED', 30)
        if up:
            time.sleep(wait)
            for i, c in enumerate(cmds):
                if callable(c):
                    c(bt)
                    continue
                q.type('( %s ) ; echo END-""%d' % (c, i))
                q.wait_for('END-%d' % i, 30)
    finally:
        q.stop()
    text = bytes(q.console).decode('latin1').replace('\r', '')
    if not up:
        console.say(text)
        console.bad('the Combox did not start')
    return text if up else ''


def run(cmds: list[str], trace: bool) -> int:
    text = session(cmds or ['cat mlb.txt', 'cat pss.txt', 'pidin ar', 'sloginfo'], trace)
    console.say(text)
    return 0 if text else 1


def most(*messages) -> str:
    """shell text: MOST messages from the CIC (0100) to the Combox, each (group, instance, function, operation, data).  Operations: 0 set, 1 get, 2 start"""
    out = []
    for group, instance, function, op, data in messages:
        m = bytes((7, 5, 2, 0x10, 1, 0, group, instance)) + (function << 4 | op).to_bytes(2, 'big') + len(data).to_bytes(2, 'big') + data
        out.append('echo "%s" > /dev/mlb/say; sleep 1' % (len(m).to_bytes(2, 'big') + m).hex(' '))
    return '; '.join(out)


def test() -> int:
    """does the Combox boot, are its services on the network, and does a phone work with it as the CIC would use it: search, pair with a PIN, calls"""
    services = {'5400': 'Bluetooth', '5001': 'telephone, built in', '5002': 'telephone over Bluetooth', '5100': 'phone book', '2600': 'microphone',
                '240E': 'music over Bluetooth', 'DC02': 'online connections', 'DD02': 'online data', 'DD03': 'online data, provisioning'}
    pids, seen, caller, contact = 'pidin -F "PIDS %a %N"', {}, '+493023125009', '+493023125002'
    first_call = b'\0\1'

    def wait(bt, event, seconds):
        end = time.time() + seconds
        while time.time() < end and not (bt.phone and event in bt.phone.events):
            time.sleep(0.2)

    def pair(bt):
        seen['found'] = bt.do(lambda phone: phone.search())
        threading.Thread(target=bt.do, args=(lambda phone: phone.connect(ADDRESS, '1234'),), daemon=True).start()
        time.sleep(2)

    def ring(bt):
        wait(bt, 'hands-free', 30)
        time.sleep(4)
        bt.do(lambda phone: phone.ring(caller))
        time.sleep(3)

    def look(bt):
        wait(bt, 'call ended', 5)
        time.sleep(3)                                            # it reads the phone book after the call

    def end(bt):
        time.sleep(4)
        seen['phone'] = bt.phone.events
    text = session([pids,
                    # subscribe to Bluetooth and telephone, ask each for its functions; Bluetooth on, visible, open for pairing
                    most((0x54, 0, 1, 0, b'\0\1\0'), (0x50, 2, 1, 0, b'\0\1\0'), (0x54, 0, 0, 1, b''), (0x50, 2, 0, 1, b''), (0x51, 0, 0, 1, b''), (0x54, 0, 0x200, 0, b'\1')), 'sleep 2',
                    most((0x54, 0, 0x420, 0, b'\1'), (0x54, 0, 0x421, 0, b'\1')), pair,
                    most((0x54, 0, 0x224, 0, b'\x011234\0' + bytes.fromhex('020000000f01') + b'\0')), ring,
                    most((0x50, 2, 0x255, 2, first_call)), 'sleep 4', most((0x50, 2, 0x251, 2, first_call)), look,
                    most((0x50, 2, 0x250, 2, b'\1' + contact.encode() + b'\0')), end, pids, 'cat mlb.txt', 'sloginfo'], wait=9)
    if not text:
        return 1

    def alive(t):
        return {n: sorted(re.findall(r'PIDS +(\d+) \S*%s\s' % n, t)) for n in ('BMW_MAIN', 'BMW_APPL', 'servicebroker', 'scp')}
    half = text.find('PIDS', text.find('/dev/mlb/say'))
    first, last = alive(text[:half]), alive(text[half:])
    said = [bytes.fromhex(m) for m in re.findall(r'WRITE mod1 \d+: ((?:[0-9a-f]{2} ?)+)', text)]
    to_cic = [(b[6], b[7], b[8] << 4 | b[9] >> 4, b[9] & 15, b[12:]) for b in said if len(b) >= 12 and b[2:6] == b'\5\4\1\0']

    def cic(group, instance, function, op, has=b''):
        """did the CIC get this message, with these bytes in it"""
        return any(m[:4] == (group, instance, function, op) and has in m[4] for m in to_cic)
    states = [m[4][2] for m in to_cic if m[:4] == (0x50, 2, 0x253, 12) and len(m[4]) > 2]
    events = seen.get('phone', [])
    checks = [('BMW_MAIN, BMW_APPL, servicebroker and two scp (phone, speech) run, and the same ones at the end',
               [len(p) for p in first.values()] == [1, 1, 1, 2] and first == last, '%s %s' % (first, last)),
              ('no network error, no restart', not re.search('NetServiceError|terminating application|WatchDogReset', text), ' '.join(re.findall('NetServiceError.*', text)))]
    checks += [('registered on the network: %s (%s)' % (what, key), 'FBlock %s registered' % key in text, '') for key, what in services.items()]
    checks += [('%s answers the CIC with its list of functions' % what, cic(group, instance, 0, 12), '') for group, instance, what in ((0x54, 0, 'Bluetooth'), (0x50, 2, 'telephone'), (0x51, 0, 'phone book'))]
    checks += [('the CIC switches Bluetooth on; the phone finds the car by its name', str(seen.get('found', '')).startswith("{'%s': 'BMW " % ADDRESS), str(seen.get('found'))),
               ('the Combox asks the CIC for the passkey; with it the two pair and connect', cic(0x54, 0, 0x423, 12, b'\1\2\0\0\0\x0f\1') and events[:2] == ['paired', 'connected'], str(events)),
               ('it connects hands-free by itself and tells the CIC the phone\'s name', 'hands-free' in events and cic(0x54, 0, 0x221, 12, b'Emulator phone'), str(events)),
               ('the phone rings: the CIC gets the number', cic(0x50, 2, 0x25A, 12, caller.encode()), ''),
               ('the CIC accepts, talks, hangs up', events[3:6] == ['ringing: ' + caller, 'call', 'call ended'], str(events)),
               ('the phone stays connected; the CIC dials, the Combox knows the name from the phone\'s phone book',
                events[6:] == ['dialled: ' + contact, 'call'] and cic(0x50, 2, 0x25A, 12, b'Ben Example'), str(events)),
               ('call states as in the car: ringing 1, call 2, none 0, dialling 3, call 2', [x for i, x in enumerate(states) if i == 0 or x != states[i - 1]] == [0, 1, 2, 0, 3, 2], str(states))]
    for what, ok, got in checks:
        console.good(what) if ok else console.bad('%s: %s' % (what, got or 'no'))
    return 0 if all(ok for _, ok, _ in checks) else 1


if __name__ == '__main__':
    a = sys.argv[1:]
    if a[:1] == ['import'] and len(a) == 3:
        import_(a[1], a[2])
    elif a == ['build']:
        build()
    elif a == ['test']:
        sys.exit(test())
    elif a[:1] == ['run']:
        trace = a[1:2] == ['--trace']
        sys.exit(run(a[1 + trace:], trace))
    else:
        sys.exit(__doc__)
