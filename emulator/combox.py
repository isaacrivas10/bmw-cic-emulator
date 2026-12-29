#!/usr/bin/env python3
"""The Combox's own software in the emulator (docs/research/COMBOX-EMULATION.md).

  python3 emulator/combox.py import ZIP SWEDIR   the Combox's files, without its keys: ZIP a dump of its two system partitions, SWEDIR the
                                                 containers swfl_00000b87 to 8d (.bin and .xml) of the same release from BMW's PSdZ data, for
                                                 the other partitions.  To var/combox (firmware: never in git)
  python3 emulator/combox.py build               fake-mlb and the boot image, var/combox/combox.ifs
  python3 emulator/combox.py run [--trace] [CMD ...]
                                                 boots it, runs the commands at its shell, prints the console and ends.  Default: what the MOST
                                                 driver was asked, and the system log.  What the phone software writes to the Bluetooth
                                                 chip is kept in var/runs/combox/bt.bin.  --trace: BMW_MAIN's and BMW_APPL's own
                                                 trace is written too, in the Combox's /hbsystem/multicore/navi/multi
  python3 emulator/combox.py test                does the Combox boot and answer the CIC
"""
import glob
import json
import os
import re
import socket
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


def bluetooth(q: Qemu, log: str):
    """the serial line to the Bluetooth chip: no chip yet, what comes is kept"""
    c = socket.socket(socket.AF_UNIX)
    while True:
        try:
            c.connect(q.key_path)
            break
        except OSError:
            time.sleep(0.1)
    with open(log, 'wb', buffering=0) as f:
        while data := c.recv(4096):
            f.write(data)


def session(cmds: list[str], trace: bool = False, wait: float = 10) -> str:
    """boots the image, runs the commands `wait` seconds later (BMW_APPL is up some 5 s after BMW_MAIN); the console from the start on, '' if it did not start"""
    if running_machines() >= 4:
        raise SystemExit('four emulators are running already')
    out = os.path.join(paths.RUNS, 'combox')
    os.makedirs(out, exist_ok=True)
    q = Qemu(paths.QEMU_BIN, IMAGE, out, False, [])
    threading.Thread(target=bluetooth, args=(q, os.path.join(out, 'bt.bin')), daemon=True).start()
    try:
        up = q.wait_for('starting ksh', 30)
        time.sleep(0.5)
        q.type('%s. /etc/combox.sh' % ('TRACE=1; ' if trace else ''))
        up = up and q.wait_for('\nCOMBOX-STARTED', 30)
        if up:
            time.sleep(wait)
            for i, c in enumerate(cmds):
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


def test() -> int:
    """does the Combox boot: its programs, its services on the network, an answer to the CIC, the Bluetooth chip's line"""
    services = {'5400': 'Bluetooth', '5001': 'telephone, built in', '5002': 'telephone over Bluetooth', '5100': 'phone book', '2600': 'microphone',
                '240E': 'music over Bluetooth', 'DC02': 'online connections', 'DD02': 'online data', 'DD03': 'online data, provisioning'}
    asked = {'54 00': 'Bluetooth', '50 02': 'telephone', '51 00': 'phone book'}
    # from the CIC (0100): which functions do you have
    ask = '; '.join('echo "00 0c 07 05 02 10 01 00 %s 00 01 00 00" > /dev/mlb/say; sleep 1' % who for who in asked)
    pids = 'pidin -F "PIDS %a %N"'
    text = session([pids, 'echo "CALL test:3 BSS_GAP_Open;" > /dev/scp_pss; sleep 15', ask, pids, 'cat mlb.txt', 'sloginfo'], wait=15)
    if not text:
        return 1
    part = [text[text.find('END-""%d' % i):text.find('\nEND-%d' % i)] for i in range(6)]

    def alive(t):
        return {n: sorted(re.findall(r'PIDS +(\d+) \S*%s\s' % n, t)) for n in ('BMW_MAIN', 'BMW_APPL', 'servicebroker', 'scp')}
    first, last = alive(part[0]), alive(part[3])
    with open(os.path.join(paths.RUNS, 'combox', 'bt.bin'), 'rb') as f:
        bt = f.read()
    log = part[5]
    checks = [('BMW_MAIN, BMW_APPL, servicebroker and two scp (phone, speech) run, and the same ones 18 s later',
               [len(p) for p in first.values()] == [1, 1, 1, 2] and first == last, '%s %s' % (first, last)),
              ('no network error, no restart', not re.search('NetServiceError|terminating application|WatchDogReset', log), ' '.join(re.findall('NetServiceError.*', log)))]
    checks += [('registered on the network: %s (%s)' % (what, key), 'FBlock %s registered' % key in log, '') for key, what in services.items()]
    checks += [('%s answers the CIC with its list of functions' % what, bool(re.search(r'WRITE mod1 \d+: .. .. 05 04 01 00 %s 00 0c' % who, part[4])), '') for who, what in asked.items()]
    checks += [('Bluetooth switched on: HCI Reset on the line to the chip', b'\x01\x03\x0c\x00' in bt, bt.hex())]
    for what, ok, seen in checks:
        console.good(what) if ok else console.bad('%s: %s' % (what, seen or 'no'))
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
