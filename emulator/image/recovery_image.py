"""The boot image of `cic run --recovery` (cic/recovery.py): BMW's recovery (programming) system from the flash itself (fs0p4), with its
own boot script (/usr/bin/boot_BL.sh), kernel and programs.

Changed, because the emulated board has other hardware (every stand-in takes the car program's path; the car's program keeps its name with
.car at the end where the stand-in starts it):
  the startup program            ours (guest/startup), as in every image of the emulator
  usr/bin/pci-sh7785             fake-recboard: /dev/pci, the IOC channels with the wake-up reason, /dev/tunnelipc, /dev/sysregs
  usr/bin/{dev-ipc,vdev-tunnelipc,dev-sysregs}   nothing to do (fake-recboard)
  usr/bin/vdev-eeprom            fake-eeprom with synthetic values (EEPROM below), not read from a car
  usr/bin/devb-eide-hbfpga       the SDK's devb-eide on the emulator's ATA channel (nopci: it must not look for a controller on fake-recboard's /dev/pci), with the image's own io-blk and fs-qnx6
  sbin/io-usb, bin/mount         the car's, with the addresses of the board's USB and network controllers
  sbin/io-display, usr/bin/{layermanager,dev-mlb,devc-ser8250hb,srv-drvflsh}   nothing: no display, MOST, tuner or DVD drive here
  etc/passwd, etc/shadow         the emulator-only login (emulator/emu.env); the image's own is never used
Everything else is the car's file, byte for byte.  The flash is not in the image: it is the emulated chip (QEMU patch 0048)."""
import json, os, subprocess, sys

here = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [here, os.path.join(here, '..')]
import ifsinfo, paths

AT, END, FLASH_SIZE, SCRIPT = 0x6dc0000, 0x7600000, 128 << 20, '#!/bin/ksh\n'
WAKE = 10                                                 # the wake-up reason the IOC reports; which one a car reports after a restart is not known
NOTHING = ('usr/bin/dev-ipc', 'usr/bin/vdev-tunnelipc', 'usr/bin/dev-sysregs', 'sbin/io-display', 'usr/bin/layermanager', 'usr/bin/dev-mlb',
           'usr/bin/devc-ser8250hb', 'usr/sbin/srv-drvflsh')
WRAP = {
    'usr/bin/vdev-eeprom': 'exec /usr/bin/fake-eeprom -r -d /etc/eeprom -l /dev/shmem/eeprom.log\n',
    'usr/bin/devb-eide-hbfpga': 'exec /sbin/devb-eide eide nopci,ioport=0x04900000:0x04900206,irq=2 blk cache=8m,vnode=128,delwri=1,marking=none,noatime cam quiet\n',
    'sbin/io-usb': 'exec /sbin/io-usb.car -dohci ioport=0x13e40000,irq=4,dis_sf -dehci ioport=0x04a00000,irq=5\n',
    'bin/mount': 'case "$*" in *devn-micrel8841.so) exec /bin/mount.car -T io-net -o ioport=0x04800000,irq=1 /lib/dll/devn-smc9000.so ;; esac\n'
                 'exec /bin/mount.car "$@"\n',
}
EEPROM = {                                                 # by the last part of the name, as fake-eeprom serves them; SYNTHETIC
    'HW_Coding': bytes([0, 0, 0, 0, 0, 0, 0x12] + [0] * 25),        # [6]: en1 = 2, the static address 160.48.199.99 (boot_BL.sh)
    'SerialNo': b'EMULATOR000001', 'Variante': b'\0' * 4, 'HW_Reference': b'\x20', 'HW_Number': b'\0' * 4, 'ResetReason': b'\0',
    'DirtyByte': b'\0', 'StorageCorrupted': b'\0', 'NAND_Usage': b'\0', 'MCGW_Disable': b'\0', 'CPS': b'\0' * 17,
    **{n: b'\0' * 32 for n in ('HWE_5', 'Variante_Idx', 'Coding_Idx', 'Diag_Idx', 'DataReference', 'resv_BAF', 'AIF_0', 'HWStar', 'ProdDate')},
}


def build(flash, out, wake=WAKE):
    with open(flash, 'rb') as f:
        f.seek(AT)
        part = f.read(END - AT)
    tmp = out + '.recovery'
    with open(tmp, 'wb') as f:
        f.write(part)
    raw, sh = ifsinfo.load(tmp)
    if sh['info'][1] >> 28 != 3:
        raise SystemExit('%s: no recovery image at %#x' % (flash, AT))
    raw = ifsinfo.make_uncompressed(raw[:sh['stored_size']], sh)
    with open(tmp, 'wb') as f:
        f.write(raw)
    raw, sh = ifsinfo.load(tmp)
    h, ents = ifsinfo.parse_imagefs(raw[sh['startup_size']:])
    ifs = raw[sh['startup_size']:]
    entries = []
    replaced = set(NOTHING) | set(WRAP) | {'usr/bin/pci-sh7785', 'etc/passwd', 'etc/shadow'}
    for e in ents:
        o = {k: e[k] for k in ('type', 'path', 'ino', 'mode', 'uid', 'gid', 'mtime')}
        if e['type'] == 'symlink':
            o['target'] = e['target']
        elif e['type'] == 'file':
            data = ifs[e['offset']:e['offset'] + e['fsize']]
            if e['ino'] == h['script_ino']:
                o['script'] = True
            elif e['path'] in replaced:
                if e['path'] in ('sbin/io-usb', 'bin/mount'):
                    o['path'] += '.car'
                    o['data_hex'] = data.hex()
                else:
                    continue
            else:
                o['data_hex'] = data.hex()
            if e['ino'] in h['boot_ino']:
                o['bootstrap'] = True
        elif e['type'] != 'dir':
            raise SystemExit('%s: unexpected %s' % (e['path'], e['type']))
        entries.append(o)
    script = next(e for e in ents if e['ino'] == h['script_ino'])

    def text(path, s, mode='0o555'):
        entries.append({'type': 'file', 'path': path, 'data_text': s, 'mode': mode})

    def binary(path, src):
        entries.append({'type': 'file', 'path': path, 'src': src, 'mode': '0o555', 'align': 4096})
    for p in NOTHING:
        text(p, SCRIPT + 'exit 0\n')
    for p, s in WRAP.items():
        text(p, SCRIPT + s)
    shle = os.path.join(paths.SDK, 'target/qnx6/shle')
    binary('usr/bin/pci-sh7785', os.path.join(paths.GUEST_FAKES, 'recovery/build/fake-recboard'))
    binary('usr/bin/fake-eeprom', os.path.join(paths.GUEST_FAKES, 'eeprom/build/fake-eeprom'))
    binary('sbin/devb-eide', os.path.join(shle, 'sbin/devb-eide'))
    binary('lib/dll/devn-smc9000.so', os.path.join(shle, 'lib/dll/devn-smc9000.so'))
    text('etc/emu-recovery.conf', 'wake=%d\n' % wake, '0o444')
    for name, data in EEPROM.items():
        entries.append({'type': 'file', 'path': 'etc/eeprom/' + name, 'data_hex': data.hex(), 'mode': '0o444'})
    pw = dict(l.strip().split('=', 1) for l in open(paths.EMU_ENV_FILE) if '=' in l and l[0] != '#')['CIC_PASS']
    crypt = subprocess.run(['perl', '-e', 'print crypt($ARGV[0],"em")', pw], capture_output=True, text=True, check=True).stdout
    text('etc/passwd', 'root:x:0:0:Superuser:/:/bin/ksh\n', '0o444')
    text('etc/shadow', 'root:%s:0:0:0\n' % crypt, '0o400')
    spec = {'image_vaddr': '0x88010000', 'paddr_bias': '-0x80000000', 'machine': 42, 'flags1': 1, 'mountpoint': '/',
            # as the car's IPL leaves it in the header: the image's mark, and record 0x8004 with the flash (type 1 at 0, 128 MiB), which if-test
            # turns into $FLASHSIZE for boot_BL.sh
            'info': [0x00088000, sh['info'][1], 0x000c8004, 0x00000001, FLASH_SIZE],
            'startup': {'elf': os.path.join(paths.GUEST_STARTUP, 'build/startup-qemu-r2d.elf')},
            'bootargs': {'argv': ['startup-qemu-r2d', '-v', '-Nl6target'], 'env': []},
            'script': ifsinfo.parse_script(ifs[script['offset']:script['offset'] + script['fsize']]), 'entries': entries}
    with open(out + '.json', 'w') as f:
        json.dump(spec, f)
    os.remove(tmp)
    subprocess.run([sys.executable, '-I', os.path.join(here, 'mkifs.py'), out + '.json', out + '.tmp'], check=True, stdout=subprocess.DEVNULL)
    os.replace(out + '.tmp', out)
    os.remove(out + '.json')
