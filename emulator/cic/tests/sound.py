"""The CIC's sound: a tone played as the car's programs do it, through the car's own libasound, io-audio and FPGA driver, comes out of the
emulated sound hardware (QEMU 0043) at the right pitch and level, while the ConnectionMaster holds the output's connection to the speakers,
and is silent otherwise; the volume knob changes the level.  The sound goes to a file here, not to the speakers."""
import os
import struct
import time

from .harness import Test

HERTZ, LEVEL = 1000, 12000                                       # what emulator/guest/tools/tone plays
START, LOW = 10 ** (-12 / 20), 10 ** (-30 / 20)                    # BMW's table (fake-mtp.c): step 50, where it starts, and step 32, against the top, 62
TONE = 'LD_LIBRARY_PATH=/proc/boot:/lib:/usr/lib:/lib/dll /usr/bin/tone %s %d %d'


def quarters(path: str) -> list[tuple[int, int, int]]:
    """peak, frequency and largest step of each quarter of a second that is in the file, left voice"""
    with open(path, 'rb') as f:
        b = f.read()
    voices, rate = struct.unpack_from('<HI', b, 22)
    n = (len(b) - 44) // 2
    d, w = struct.unpack_from('<%dh' % n, b, 44)[::voices], rate // 4
    parts = [d[i:i + w] for i in range(0, len(d) - w + 1, w)]
    return [(max(map(abs, p)), 4 * sum(a < 0 <= z for a, z in zip(p, p[1:])), max(abs(a - z) for a, z in zip(p, p[1:]))) for p in parts]


def run(t: Test) -> int:
    wav = os.path.join(t.out, 'sound.wav')
    with t.emu(env={'CIC_SOUND_OUTPUT': 'driver=wav,path=' + wav}) as e:
        c = e.ctl
        outs = c.send('sh ls /dev/snd', 20).split()
        t.C("the car's io-audio has its outputs and its microphone", {'FABNavi', 'FABSDS', 'FABSys1', 'FABSys2', 'FABDMB', 'FACBMIC'} <= set(outs), ' '.join(outs))
        silent = c.send('sh ' + TONE % ('FABNavi', HERTZ, 1), 30)
        t.C('without a connection to the speakers a tone is taken and not heard', 'TONE played' in silent and os.path.getsize(wav) <= 44, silent)     # 44: the file's head
        c.send('inj conn 58', 10)
        time.sleep(1)
        heard = c.send('sh ' + TONE % ('FABNavi', HERTZ, 3), 30)
        ms = int(heard.rsplit(' in ', 1)[1].split()[0]) if 'TONE played' in heard else 0
        t.C('with the connection for navigation it is played, in real time', 2700 < ms < 3600, heard)
        c.send('key ' + ' '.join(['vol+'] * 14), 60)              # two more than there are
        time.sleep(1)
        c.send('sh ' + TONE % ('FABNavi', HERTZ, 3), 30)
        c.send('key ' + ' '.join(['vol-'] * 30), 60)
        time.sleep(1)
        c.send('sh ' + TONE % ('FABNavi', HERTZ, 3), 30)
        c.send('inj conn 58 off', 10)
        time.sleep(1)
        size = os.path.getsize(wav)
        c.send('sh ' + TONE % ('FABNavi', HERTZ, 1), 30)
        t.C('and silent again without', os.path.getsize(wav) - size < 20000, '%d %d' % (size, os.path.getsize(wav)))
        t.C('nothing restarted', not c.status()['resets'])
    q = quarters(wav)

    def tone(parts, level):                                      # that pitch, that level, no clicks
        return bool(parts) and all(abs(p - level) < 0.02 * level and abs(f - HERTZ) <= 8 and s < 1.1 * level * 6.2832 * HERTZ / 44100 for p, f, s in parts)
    t.C('what comes out is that tone, at the volume of the start', tone(q[1:10], LEVEL * START), str(q))
    t.C('the volume knob makes it louder, up to the top', tone(q[14:22], LEVEL), str(q))
    t.C("and 30 steps lower it is as quiet as in BMW's table", tone(q[26:34], LEVEL * LOW), str(q))
    return t.finish()
