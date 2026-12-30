"""`cic run --recovery`: BMW's recovery system from the dump's fs0p4, on the emulated flash chip.
  offline  which system the boot loader would start, for whole and damaged flash contents
  two runs, each starting with a cleared FPGA tag: with wake-up reason 10 BMW's code puts the tag back, with 1 it does not; telnet, a USB
  stick whose script BMW's launcher runs, and what a restart starts"""
import os
import re

import paths

from .. import car, recovery, usb
from .harness import Test

DUMP = os.path.join(paths.DUMPS, 'flash-20261215')
SCRIPT = b'#!/bin/ksh\necho "stick script $1" > "$1/ran.txt"\necho "second line" >> "$1/ran.txt"\necho STICK-SCRIPT-RAN > /dev/ser1\n'


def offline(t: Test):
    img = os.path.join(t.out, 'flash.img')
    recovery.make_flash(DUMP, img)
    with open(img, 'rb') as f:
        whole = f.read()
    normal, sector = recovery.SYSTEMS['normal'], recovery.SECTOR
    for name, off, data, want in (
            ('whole flash', 0, b'', 'normal'), ('tag cleared', recovery.FPGA, b'\0' * 4, 'recovery'),
            ('FPGA sector erased', recovery.FPGA, b'\xff' * sector, 'recovery'), ('FPGA sector half written', recovery.FPGA + sector // 2, b'\xff' * (sector // 2), 'recovery'),
            ('start of the normal system damaged', normal + 0x400, b'\0' * 64, 'recovery'),
            ('normal system damaged further on', normal + 0x100000, b'\0' * 64, 'normal')):
        with open(img, 'wb') as f:
            f.write(whole[:off] + data + whole[off + len(data):])
        got, why = recovery.next_start(img)
        t.C('%s: %s' % (name, want), got == want, why)
    os.remove(img)


def log(e) -> str:
    with open(e.log_path) as f:
        return f.read()


def next_is(e, want: str) -> bool:
    return e.ctl.status()['recovery']['next_start'] == want


def bootloader(e) -> bool:
    return 'project/Bootloader' in e.ctl.sh('pidin -p Bootloader', 60)


def telnet_works(e) -> bool:
    s = car.Unit('emu:' + e.name).telnet()
    s.send('/bin/ls /usr/bin/boot_BL.sh && echo TELNET_""OK\r')
    try:
        return bool(s.expect('TELNET_OK', 20)[1])
    finally:
        s.close()


def run(t: Test) -> int:
    offline(t)
    stick = os.path.join(t.out, 'stick')
    os.makedirs(stick, exist_ok=True)
    with open(os.path.join(stick, 'copie_scr.sh'), 'wb') as f:
        f.write(usb.encoder.transform(SCRIPT))
    with t.emu('wake10', recovery=DUMP, stick=stick, wake=10) as e:
        c = e.ctl
        t.C('the run clears the tag, so the recovery system starts', 'clearing the FPGA tag' in log(e))
        t.C('the flash driver knows the chip', c.wait_line('CFI_MirrorBit U: 200 S: 040000', 5, 0))
        t.C('the launcher runs the script of the stick', c.wait_line('STICK-SCRIPT-RAN', 60, 0))
        ran = os.path.join(e.out, 'stick', 'ran.txt')
        t.C('telnet: login and a command', telnet_works(e))
        t.C('wake-up reason 10: BMW\'s code puts the tag back', next_is(e, 'normal'))
        t.C('the Bootloader runs', bootloader(e))
        c.send('reset', 30)
        t.C('reset: the normal system is next, the run ends', e.proc.wait(60) == 0 and 'Next start: normal system' in log(e))
        t.C('after the run: what the script wrote, appended lines too', os.path.isfile(ran) and re.fullmatch(r'stick script /mnt/umass\S+\nsecond line\n', open(ran).read()))
    with t.emu('wake1', recovery=DUMP, stick=stick, wake=1) as e:
        c = e.ctl
        c.wait_line('STICK-SCRIPT-RAN', 60, 0)
        t.C('wake-up reason 1: BMW\'s code leaves the tag cleared', next_is(e, 'recovery') and bootloader(e))
        n = c.console_mark()
        c.send('reset', 30)
        t.C('reset: the recovery system starts again', c.wait_line('READY.', 90, n))
        t.C('... and runs the stick again', c.wait_line('STICK-SCRIPT-RAN', 60, n))
    return t.finish()
