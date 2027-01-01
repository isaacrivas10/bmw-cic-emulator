#!/usr/bin/env python3
"""The Combox's own software in the emulator (docs/research/COMBOX-EMULATION.md).

Its files are part of the example car's firmware (firmware/profiles/f13-us/data/combox) and serve every profile; `cic image build` makes the boot
image from them, var/combox/combox.ifs.

  python3 emulator/combox.py import DUMP SWEDIR  how those files were made.  DUMP: a zip of the Combox's two system partitions, SWEDIR: the containers
                                                 swfl_00000b87 to 8d (.bin and .xml) of the same release from BMW's PSdZ data, for the other
                                                 partitions.  Only what the image needs; no keys, no accounts
  python3 emulator/combox.py run [--trace] [CMD ...]
                                                 boots it, runs the commands at its shell, prints the console and ends.  Default: what the MOST
                                                 driver was asked, and the system log.  Its Bluetooth chip and a phone are simulated
                                                 (combox_bt.py, needs Bumble); bt.log and bt.bin in var/runs/combox have what they said.  --trace: BMW_MAIN's and BMW_APPL's own
                                                 trace is written too, in the Combox's /hbsystem/multicore/navi/multi
  python3 emulator/combox.py test                does the Combox boot, answer the CIC, and work with a phone (about 90 s)
"""
import array
import asyncio
import glob
import importlib.util
import json
import logging
import math
import os
import re
import shutil
import subprocess
import sys
import tarfile
import threading
import time
import wave
import zipfile

import combox_swe
import paths
from cic import console
from cic.config import cfg
from cic.qemu import Qemu, free_ports, running_machines
from cic.tests.sound import quarters

HOME = os.path.join(paths.VAR, 'combox')
FILES = os.path.join(paths.profile_data(paths.DEFAULT_PROFILE), 'combox')   # at their places on the Combox
IMAGE = os.path.join(HOME, 'combox.ifs')
SWE = ('87', '88', '89', '8b', '8c', '8d')                       # HBPhone, HBMedia, HBSpeech, HBTools, HBProvisioning, HBVersion (8a: in the dump)
# the CIC image's files this one uses too: shell, small tools, RAM flash
SHARED = ('bin/ksh', 'bin/echo', 'bin/cat', 'bin/cp', 'bin/mkdir', 'bin/rm', 'bin/touch', 'bin/mv', 'bin/ls', 'bin/sleep', 'bin/ln',
          'usr/bin/pidin', 'usr/bin/sloginfo', 'usr/bin/waitfor', 'usr/bin/flashctl', 'sbin/devf-ram')
# where the dump's directories are on the Combox
MOUNTS = (('fs0p0/proc/boot', 'proc/boot'), ('fs0p0/usr/lib', 'usr/lib'), ('fs0p0/cfg', 'cfg'), ('fs0p0/etc', 'etc'), ('fs0p0/MoCCA', 'MoCCA'),
          ('fs0p0/scripts', 'scripts'), ('fs0p0/defaultdata', 'defaultdata'), ('fs0pB', 'HBRemBoard'))
# not in the image: its directory has room for some 330 files before the kernel's fixed place
LEFT_OUT = (*('HBSpeech/Dialog/' + x for x in ('en_US', 'it_IT', 'en_UK', 'es_ES', 'fr_FR', 'nl_NL', 'ja_JP')), 'HBProvisioning/',  'HBMedia/', 'HBPhone/PIM/',
            'HBTools/bin/', 'HBTools/sbin/', 'HBTools/usr/', 'HBTools/tm/certmgr/', 'HBTools/Scopes/', 'usr/lib/terminfo/')
# but these of the media player: what music over Bluetooth takes, not USB, iPod, or the formats of files
MEDIA = ('Version/version.cfg', 'db/mme_combined.sql', 'db/mme_data.sql', 'db/qdb.cfg',
         *('qnx/bin/' + x for x in ('io-fs-media', 'io-media-generic', 'io-media.cfg.NOT_ASN', 'mcd', 'mcd.cfg', 'mme-generic', 'mme.conf.NOT_ASN', 'qdb', 'qdbc', 'srv-mmelauncher')),
         *('qnx/etc/' + x for x in ('mmelauncher.cfg', 'post_starting_qdb.sh', 'pre_starting_qdb.sh')),
         *('qnx/lib/' + x for x in ('lib_R0M0400SAACD1SQCL.so.1.0.1', 'libaoi.so.1', 'libimg.so.1', 'libmmedia.so.1', 'libmmfilter.so.1', 'libpfscrypto.so.1', 'libqdb.so.1', 'libqdb_cldr.so.1',
                                    'librenesas_aac_dec.so', 'libsqlite3.so.1', 'libxml2.so.1')),
         *('qnx/lib/dll/mmedia/' + x for x in ('audio_streamer.so', 'audio_writer.so', 'fildes_streamer.so', 'media_streamer.so', 'queue_filter.so', 'stream_reader.so', 'wav_parser.so', 'wms_control.so', 'wms_streamer.so')))
PROOF = 'HBRemBoard/MoCCA/BMW_APPL'                              # without it, it is something else
# for the build, not as files of the image
BUILD_ONLY = ('proc/boot/procnto-instr', 'HBTools/Scopes/persistTraceBMW_MAIN.bin', 'HBTools/Scopes/persistTraceBMW_APPL.bin')
WRITABLE = ('HBPersistence', 'HBHK', 'HBLog', 'HBProvisioningDyn', 'HBSWup')
# the coding, where it differs from BMW's default, in which every service is off.  Byte, bits, value (table in its CodingAgent, ACTIVE_FBLOCKS)
CODING = ((3, 0x10, 0),                                          # MAIN_BOARD_ALONE off: the Combox with the media board, else no music
          (42, 0x01, 0x01),                                      # BT_EIN_AUS: starts Bluetooth, telephone, phone book, microphone
          (42, 0x0C, 0x04),                                      # A2DP_AVRCP_EIN_AUS: music over Bluetooth
          (42, 0x40, 0x40))                                      # HANDSFREE_SECONDARY: a second phone
ADDRESS = '02:00:00:C0:4B:01'                                    # the Combox's Bluetooth address, a made-up one (combox.sh)
ENV = ['PATH=/proc/boot:/bin:/usr/bin:/sbin:/HBMedia/qnx/bin:/HBRemBoard/bin:/HBRemBoard/qnx/tools:/HBPhone/exe:/HBRemBoard/MoCCA:/HBTools/bin:/HBTools/sbin',
       # the Combox's own order (its boot script)
       'LD_LIBRARY_PATH=/proc/boot:/usr/lib:/HBRemBoard/lib:/HBPhone/exe:/HBMedia/qnx/lib:/lib:/lib/dll:/HBMedia/qnx/lib/dll/mmedia:/HBMedia/qnx/lib/dll:/HBTools/lib']


def wanted(path: str) -> bool:
    """is this file of the Combox for the image?  Never the key material, the accounts, or the raw copy of a partition that holds them all again"""
    base = os.path.basename(path).lower()
    secret = base.startswith(('transportkey', 'drm_', 'rootcert', 'cert.xml')) or base in ('shadow', 'passwd') or base.endswith(('.key', '.crt', '.pem', '.imagefs.bin'))
    return path in BUILD_ONLY or not (secret or base == '.script' or base.endswith('.a') or path.startswith(LEFT_OUT) and path.removeprefix('HBMedia/') not in MEDIA or '..' in path.split('/'))


def import_(dump: str, swedir: str):
    found = {n: [glob.glob(os.path.join(swedir, 'swfl_00000b%s.%s.*' % (n, k))) for k in ('xml', 'bin')] for n in SWE}
    missing = [n for n, f in found.items() if len(f[0]) != 1 or len(f[1]) != 1]
    if missing:
        raise SystemExit('%s lacks swfl_00000b%s (one version, .xml and .bin)' % (swedir, ', '.join(missing)))
    files = {}
    with zipfile.ZipFile(dump) as z:
        for name in z.namelist():
            for src, dst in MOUNTS:
                if name.startswith('combox-fs/%s/' % src) and not name.endswith('/'):
                    files[dst + name[len('combox-fs/' + src):]] = lambda name=name: z.read(name)
        files = {path: read() for path, read in files.items() if wanted(path)}
    for xml, data in found.values():
        for _, flash in combox_swe.unpack(open(xml[0], encoding='utf-8').read(), open(data[0], 'rb').read()):
            for name, content in combox_swe.files(flash).items() if combox_swe.is_f3s(flash) else ():
                path = name.replace('HBSpeech/Dialog/de_DE/', 'Dialog/')   # the language of BMW's default coding, linked there on the Combox
                if wanted(path):
                    files[path] = content
    if PROOF not in files:
        raise SystemExit('%s is no dump of a Combox: no %s in it' % (dump, PROOF))
    shutil.rmtree(FILES, ignore_errors=True)
    for path, content in files.items():
        p = os.path.join(FILES, path)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, 'wb') as f:
            f.write(content)
    console.good('%s: %d files' % (FILES, len(files)))


def spec() -> dict:
    """the image: the CIC image's startup program and boot script, the Combox's kernel, libraries and programs, our fakes"""
    s = json.load(open(os.path.join(paths.IMAGE_BASE, 'cic.json')))
    files = {}

    def add(path, src):
        with open(src, 'rb') as f:
            elf = f.read(4) == b'\x7fELF'
        files[path] = dict({'path': path, 'src': src, 'mode': '0o555' if elf else '0o444'}, **({'align': 4096} if elf else {}))
    # the image's directory has no room for the media player's partition: it comes as one file, which combox.sh unpacks
    archive = os.path.join(HOME, 'media.tar')
    with tarfile.open(archive, 'w', format=tarfile.USTAR_FORMAT) as tar:
        for d, _, names in sorted(os.walk(FILES)):
            for n in sorted(names):
                path = os.path.relpath(os.path.join(d, n), FILES)
                if path.startswith('HBMedia/'):
                    info = tar.gettarinfo(os.path.join(d, n), path)
                    info.uid, info.gid, info.mtime = 0, 0, 1280000000
                    info.uname = info.gname = ''
                    info.mode = 0o755
                    with open(os.path.join(d, n), 'rb') as f:
                        tar.addfile(info, f)
                elif path not in BUILD_ONLY:
                    add(path, os.path.join(d, n))
    add('etc/media.tar', archive)
    for f in s['files']:
        if f['path'] in SHARED and (f['path'] == 'bin/ksh' or f['path'] not in files):
            files[f['path']] = f
    add('etc/combox.sh', os.path.join(paths.GUEST_BOOT, 'combox.sh'))
    add('usr/bin/fake-mlb', os.path.join(paths.GUEST_FAKES, 'mlb', 'build', 'fake-mlb'))
    add('usr/bin/fake-dspipc', os.path.join(paths.GUEST_FAKES, 'dspipc', 'build', 'fake-dspipc'))   # /dev/pci: where the sound hardware is
    add('usr/bin/qidle', os.path.join(paths.GUEST_DRIVERS, 'build', 'qidle'))   # an idle Combox leaves the host's processor alone
    add('etc/inic.txt', os.path.join(paths.GUEST_FAKES, 'mlb', 'inic.txt'))
    # what the two programs trace (combox.sh, TRACE): per topic a byte of levels, 1, the byte again; 22 = errors and notes, 62 = also what they do
    for n in ('BMW_MAIN', 'BMW_APPL'):
        with open(os.path.join(FILES, 'HBTools/Scopes/persistTrace%s.bin' % n), 'rb') as f:
            topics = (len(f.read()) - 1) // 3
        levels = os.path.join(HOME, 'persistTrace%s.bin' % n)
        with open(levels, 'wb') as f:
            f.write(b'\0' + b'\x62\x01\x62' * topics)
        add('etc/persistTrace%s.bin' % n, levels)
    with open(os.path.join(FILES, 'HBTools/coding/CodingValues.def'), 'rb') as f:
        coding = bytearray(f.read())
    for byte, bits, value in CODING:
        coding[4 + byte] = coding[4 + byte] & ~bits | value      # after the version
    with open(os.path.join(HOME, 'CodingValues.cod'), 'wb') as f:
        f.write(coding)
    add('etc/CodingValues.cod', f.name)
    s['files'] = list(files.values())
    s['links'] = [{'path': 'usr/lib/ldqnx.so.2', 'target': '/proc/boot/libc.so.2'}, {'path': 'bin/sh', 'target': '/bin/ksh'}, {'path': 'tmp', 'target': '/dev/shmem'},
                  # libpal_core asks for this name; the dump has the library, with the same function, under the other one only
                  {'path': 'proc/boot/libhbsystime_posix_1_0.so', 'target': '/proc/boot/libhbsystime_shm_1_0.so'},
                  # where the phone subsystem's configuration has the character tables; the files are in the tools partition
                  {'path': 'HBRemBoard/tm', 'target': '/HBTools/tm'},
                  # where the media player's database looks for the sort orders of the languages
                  *({'path': 'usr/lib/' + n, 'target': '/HBRemBoard/lib/' + n} for n in ('libthirdparty_qdb_icu_3_5.so', 'libasiacollation.so')),
                  # the media player's partition and its other name
                  {'path': 'HBMedia', 'target': '/ram/HBMedia'}, {'path': 'HBProject', 'target': '/ram/HBMedia'},
                  # BMW_APPL writes the name both ways; HBPersistence.dir has the folders of both in one partition
                  {'path': 'HBpersistence', 'target': '/ram/HBPersistence'}]
    s['links'] += [{'path': n, 'target': '/ram/' + n} for n in WRITABLE]
    s['bootstrap'][0]['src'] = os.path.join(FILES, 'proc/boot/procnto-instr')
    for step in s['script']:
        if step.get('path') == '/proc/boot/devc-sersci':
            # the second line is the Bluetooth chip's: raw, with 16 KB for what comes in, as APPL_Startup.cfg has it
            n = step['argv'].index('scif1') + 1
            step['argv'] = step['argv'][:n] + ['-I16384'] + [{'-e': '-E'}.get(x, x) for x in step['argv'][n:]]
        if 'env' in step:
            step['env'] = ENV + ['TERM=vt100', 'HOME=/']
    s['_comment'] = 'made by emulator/combox.py'
    return s


def build():
    os.makedirs(HOME, exist_ok=True)
    for d in (paths.GUEST_STARTUP, paths.GUEST_DRIVERS, os.path.join(paths.GUEST_FAKES, 'mlb'), os.path.join(paths.GUEST_FAKES, 'dspipc')):
        subprocess.run(['sh', os.path.join(d, 'build.sh')], check=True, stdout=subprocess.DEVNULL)
    if os.path.exists(IMAGE):
        os.remove(IMAGE)                                         # a failed build leaves none
    out = os.path.join(HOME, 'combox.json')
    with open(out, 'w') as f:
        json.dump(spec(), f, indent=1)
    subprocess.run([sys.executable, '-I', os.path.join(paths.IMAGE_BUILDER, 'mkifs.py'), out, IMAGE], check=True)


class Bluetooth(threading.Thread):
    """the Bluetooth chip on its serial line and its line for the sound of calls (TCP port), and a phone.  bt.bin: what the Combox sends the chip,
    bt.log: both directions, in words, heard.wav: what the phone heard in the last call"""
    def __init__(self, q: Qemu, out: str, visits: bool, songs=(), line: int = 0, microphone: str = 'none'):
        super().__init__(daemon=True)
        self.visits, self.songs, self.line, self.microphone = visits, songs, line, microphone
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
        def ready(phone):
            self.phone = phone
            if self.visits:
                self.visit = self.loop.create_task(phone.visit())
        await combox_bt.serve(self.q.key_path, ADDRESS, copy, ready, self.songs, self.line, os.path.join(self.out, 'heard.wav'), self.microphone)

    def do(self, what, timeout: float = 40):
        """what(phone), in the phone's thread; its result, or the error"""
        async def call():
            r = what(self.phone)
            return await r if asyncio.iscoroutine(r) else r
        try:
            return asyncio.run_coroutine_threadsafe(call(), self.loop).result(timeout)
        except Exception as e:
            return e


class Combox:
    """the Combox in its own emulator, without a window, and what is behind it (Bluetooth).  link: TCP port of the CIC's end of the network; songs: the phone's;
    heard: as the CIC's with a window, its sound goes to the system's default output, and in a call the system's microphone is the car's ([sound] in cic.toml)"""
    def __init__(self, out: str, link: int = 0, songs=(), heard: bool = False):
        os.makedirs(out, exist_ok=True)
        line = free_ports(1)[0]
        self.q = Qemu(paths.QEMU_BIN, IMAGE, out, False, ['-chardev', 'socket,id=callsound,host=127.0.0.1,port=%d,server=on,wait=off' % line] + ([
            '-chardev', 'socket,id=most,host=127.0.0.1,port=%d,reconnect-ms=500' % link, '-device', 'cic-hostpipe,chardev=most,addr=0x06000000'] if link else []), sound=Qemu.sound(heard, 'combox-'))
        try:
            self.bt = Bluetooth(self.q, out, visits=bool(link), songs=songs, line=line,      # beside a CIC the phone pairs by itself
                                microphone='none' if cfg.sound.input == 'auto' and not heard else cfg.sound.input)
        except BaseException:
            self.q.stop()
            raise

    def boot(self, trace: bool = False) -> bool:
        up = self.q.wait_for('starting ksh', 30)
        time.sleep(0.5)
        self.q.type('%s. /etc/combox.sh' % ('TRACE=1; ' if trace else ''))
        return up and self.q.wait_for('\nCOMBOX-STARTED', 30)

    def stop(self):
        self.q.stop()


def session(cmds: list, trace: bool = False, wait: float = 10) -> str:
    """boots the image, runs the commands `wait` seconds later (BMW_APPL is up some 5 s after BMW_MAIN); the console from the start on, '' if it did not start.
    A command can also be a function: it gets the Bluetooth object"""
    if running_machines() >= 4:
        raise SystemExit('four emulators are running already')
    c = Combox(os.path.join(paths.RUNS, 'combox'))
    try:
        up = c.boot(trace)
        if up:
            time.sleep(wait)
            for i, cmd in enumerate(cmds):
                if callable(cmd):
                    cmd(c.bt)
                    continue
                c.q.type('( %s ) ; echo END-""%d' % (cmd, i))
                c.q.wait_for('END-%d' % i, 30)
    finally:
        c.stop()
    text = bytes(c.q.console).decode('latin1').replace('\r', '')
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
    """does the Combox boot, are its services on the network, and does a phone work with it as the CIC would use it: search, pair with a PIN, calls and
    their sound, which goes to a file here: a tone from the other end of the call, beeps in the car (BMW's noise suppression takes a steady tone for noise)"""
    services = {'5400': 'Bluetooth', '5001': 'telephone, built in', '5002': 'telephone over Bluetooth', '5003': 'second phone', '5100': 'phone book', '2600': 'microphone',
                '240E': 'music over Bluetooth', 'DC02': 'online connections', 'DD02': 'online data', 'DD03': 'online data, provisioning'}
    pids, seen, caller, contact = 'pidin -F "PIDS %a %N"', {}, '+493023125009', '+493023125002'
    first_call = b'\0\1'
    wav, far, near = os.path.join(paths.RUNS, 'combox', 'combox-sound.wav'), 500, 600
    cfg.sound.output = 'driver=wav,path=' + os.path.join(paths.RUNS, 'combox', 'sound.wav')
    # until its list of services on the network has Bluetooth (54.00); how soon depends on how busy the computer is
    ready = ('up=; for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25; do while read -r l; do case "$l" in *"01 00 01 00 00 0c "*" 54 00"*) up=1;; esac; '
             'done < mlb.txt; [ -n "$up" ] && break; sleep 1; done')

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

        def tone(hertz, first, n):
            return array.array('h', (int(6000 * math.sin(2 * math.pi * hertz * i / 11025)) for i in range(first, first + n)))

        def listen(over):
            """in place of the computer's microphone: a beep of 0.3 s in every 0.75 s, in the computer's time"""
            start, said = time.time(), 0
            while not over.wait(0.02):
                n = int((time.time() - start) * 11025) - said
                microphone.got(array.array('h', (s if (said + i) % 8269 < 3307 else 0 for i, s in enumerate(tone(near, said, n)))).tobytes())
                said += n
        microphone = bt.phone.sound.microphone
        microphone.which, microphone.listen = 'test', listen
        bt.phone.sound.voice = tone(far, 0, 11025)                       # one second, over and over
        seen['rang'] = time.time()
        bt.do(lambda phone: phone.ring(caller))
        time.sleep(3)

    def talk(bt):
        time.sleep(9)
        with wave.open(os.path.join(bt.out, 'heard.wav')) as w:
            seen['heard'] = array.array('h', w.readframes(w.getnframes()))

    def look(bt):
        wait(bt, 'call ended', 5)
        time.sleep(3)                                            # it reads the phone book after the call

    def end(bt):
        time.sleep(4)
        seen['phone'] = bt.phone.events
    text = session([pids, ready,
                    # subscribe to Bluetooth and telephone, ask each for its functions; Bluetooth on, visible, open for pairing
                    most((0x54, 0, 1, 0, b'\0\1\0'), (0x50, 2, 1, 0, b'\0\1\0'), (0x54, 0, 0, 1, b''), (0x50, 2, 0, 1, b''), (0x51, 0, 0, 1, b''), (0x54, 0, 0x200, 0, b'\1')), 'sleep 2',
                    most((0x54, 0, 0x420, 0, b'\1'), (0x54, 0, 0x421, 0, b'\1')), pair,
                    most((0x54, 0, 0x224, 0, b'\x011234\0' + bytes.fromhex('020000000f01') + b'\0')), ring,
                    # as the CIC's ConnectionMaster does it: the source for the telephone, allocated and switched on
                    most((0x50, 2, 0x101, 2, b'\1')), 'sleep 1', most((0x50, 2, 0x103, 2, b'\1\2')), 'sleep 2',
                    most((0x50, 2, 0x255, 2, first_call)), talk, most((0x50, 2, 0x251, 2, first_call)), look,
                    most((0x50, 2, 0x250, 2, b'\1' + contact.encode() + b'\0')), end,
                    # as the CIC reads the phone book: a window of 16 on the list 450; and the calls answered
                    most((0x51, 0, 0x090, 6, bytes.fromhex('01010450000010')), (0x51, 0, 1, 0, b'\0\1\0')), 'sleep 1', pids, 'cat mlb.txt', 'sloginfo'], wait=9)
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
    checks += [("the phone's contacts come over the packet channel, all in one message", 'MHP 51.00: 106 bytes' in text and 'WatchDogReset' not in text, ' '.join(re.findall('MHP.*', text)))]
    checks += [('the call answered is in its list with date and time, the clock is the computer\'s', any(cic(0x51, 0, 0x404, 12, time.strftime('%d.%m.%y\0\1%H:%M', time.localtime(
        seen.get('rang', 0) + s)).encode()) for s in (0, 60)), str([m[4] for m in to_cic if m[:3] == (0x51, 0, 0x404)]))]
    out = quarters(wav)
    first = next((i for i, (peak, hertz, _) in enumerate(out) if peak and abs(hertz - far) <= 4 and abs(peak - 6000) < 120), 0)
    voice, phone = out[first:first + 28], seen.get('heard', [])
    parts = [phone[i:i + 551] for i in range(11025, len(phone) - 551, 551)]                    # 50 ms each, after the first second
    driver = [20 * sum(a < 0 <= z for a, z in zip(p, p[1:])) if max(map(abs, p)) > 1000 else 0 for p in parts]      # their frequency, 0: quiet
    beeps = [hertz for hertz in driver if hertz]
    checks += [("BMW's ringtone plays until then", sum(peak > 5000 for peak, _, _ in out[:first]) >= 8, str(out[:first])),
               ('the other end of the call comes out of the speakers, without a gap', len(voice) == 28 and all(abs(hertz - far) <= 8 and abs(peak - 6000) < 600 for peak, hertz, _ in voice), str(voice)),
               ('the voice in the car reaches the phone', len(driver) * 0.25 < len(beeps) < len(driver) * 0.65 and sum(abs(hertz - near) <= 20 for hertz in beeps) >= len(beeps) * 0.6, str(driver))]
    for what, ok, got in checks:
        console.good('PASS ' + what) if ok else console.bad('FAIL %s: %s' % (what, got or 'no'))
    return 0 if all(ok for _, ok, _ in checks) else 1


if __name__ == '__main__':
    a = sys.argv[1:]
    if a[:1] == ['import'] and len(a) == 3:
        import_(a[1], a[2])
    elif a == ['test']:
        sys.exit(test())
    elif a[:1] == ['run']:
        trace = a[1:2] == ['--trace']
        sys.exit(run(a[1 + trace:], trace))
    else:
        sys.exit(__doc__)
