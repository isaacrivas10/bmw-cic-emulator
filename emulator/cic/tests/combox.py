"""The Combox beside the CIC (emulator/combox.py, features/combox.py) and a phone, used as in the car: every step is a turn or press of the
controller in BMW's own menus, and what the simulated phone has seen says whether it arrived.  Bluetooth on, pairing with the passkey, an
incoming call heard, accepted and ended, in the list with its time, a number dialled, also from the phone book and the lists of calls, Bluetooth music switched on and played.  The Combox's sound goes to a file here."""
import math
import os
import re
import shutil
import struct
import time
import wave

from .. import console
from ..features.combox import missing
from ..screen import pdiff
from .harness import Test
from .sound import quarters

CALLER = '+493023125009'                                          # numbers of the range reserved for films and tests


def run(t: Test) -> int:
    lack = missing()
    if lack:
        t.skipped.append(('the whole Combox group', 'combox'))
        console.warn('SKIP the whole Combox group: skipped: %s' % lack)
        return t.finish()
    wav = os.path.join(t.out, 'combox-sound.wav')
    # from cold, as the car: a CIC from a snapshot has sent some of its first messages before the Combox was there (COMBOX-EMULATION.md, packet channel)
    with t.emu(snapshot='off', env={'CIC_COMBOX_START': '1', 'CIC_SOUND_INPUT': 'none', 'CIC_SOUND_OUTPUT': 'driver=wav,path=' + os.path.join(t.out, 'sound.wav')}) as e:
        c = e.ctl

        def phone(event='', secs=30):
            """what the phone has seen; waits until the last of it is this event"""
            end = time.time() + secs
            while True:
                seen = c.send('phone', 20).splitlines()
                if not event or (seen and seen[-1].startswith(event)) or time.time() > end:
                    return seen
                time.sleep(0.5)

        def enter(digits, first):
            """digits on the ring of the number page, on which FIRST is marked; then its last sign, OK or the green phone, two left of 0"""
            at = first
            for d in [int(x) for x in digits] + [-2]:
                for _ in range(abs(d - at)):
                    c.rot(1 if d > at else -1)
                    time.sleep(0.7)
                c.key('fire')
                time.sleep(0.7)
                at = d

        for _ in range(60):
            up = not phone()[0].startswith('ERR')
            if up:
                break
            time.sleep(1)
        t.C('the car is coded for a Combox: it has started by itself, and its Bluetooth chip works', up, phone()[0])
        e.main_menu()
        e.nav('rot+2 fire w2', 'telephone')
        off = e.shot('bluetooth-off')
        e.nav('fire w2')                                          # "please activate Bluetooth": the box is marked
        on = e.shot('bluetooth-on')
        e.nav('w4 left rot+7 fire w4 right w3 rot+9 rot-2 fire w4')   # Telephone, Bluetooth, its options, Configure Bluetooth: "Bluetooth audio" is marked
        e.shot('audio-off')
        e.nav('fire w4')
        e.shot('audio-on')
        e.main_menu()
        e.nav('rot+2 fire w2 left rot+7 fire w1 fire')            # Telephone, Bluetooth, add new phone
        seen = phone('wants to pair')
        t.C('Bluetooth switched on in the menu; the phone finds the car and wants to pair', pdiff(off, on) > 1000 and seen[-1].startswith('wants to pair'), str(seen))
        time.sleep(2)
        e.shot('passkey')
        enter('1234', 0)
        seen = phone('music', 50)
        t.C('passkey entered with the controller: paired, connected, hands-free, and its music too', seen[-4:] == ['paired', 'connected', 'hands-free', 'music'], str(seen))
        time.sleep(6)
        e.shot('functions')
        e.nav('rot+2 fire w4')                                    # "Functions of the device: Telephone, Audio": OK
        before = e.shot('connected')
        rang = time.time()
        c.send('phone ring ' + CALLER, 20)
        time.sleep(3)
        ringing = e.shot('ringing')
        rung = quarters(wav)
        c.key('fire')                                             # "accept" is marked
        seen = phone('call')
        t.C("a call opens BMW's page; accepted there, the phone talks", pdiff(before, ringing) > 5000 and seen[-2:] == ['ringing: ' + CALLER, 'call'], str(seen))
        time.sleep(5)
        e.shot('call')
        said = quarters(wav)[len(rung) + 6:]
        for _ in range(10):
            c.key('vol-')
        time.sleep(1)
        at = len(quarters(wav))
        time.sleep(4)
        lower = quarters(wav)[at:]
        c.key('fire')                                             # "hang up" is marked
        seen = phone('call ended')
        t.C('hung up there', seen[-1] == 'call ended', str(seen))
        loudest = [max([p for p, _, _ in x] or [0]) for x in (rung, said, lower)]
        t.C("BMW's ringtone is heard, then the other end of the call", loudest[0] > 2000 and loudest[1] > 2000 and len(rung) >= 6, '%s %s' % (loudest, rung))
        t.C('the volume knob makes the call quieter, 10 dB for 10 steps', 0.2 < loudest[2] / max(loudest[1], 1) < 0.5, str(loudest))
        for _ in range(15):                                       # a key pressed before BMW's page is back lands somewhere else
            time.sleep(1)
            if pdiff(before, e.shot('after')) < 1000:
                break
        time.sleep(1)
        e.nav('left rot-1 fire w1')                               # Dial number, above Bluetooth
        e.shot('dial')
        enter('12', 1)
        seen = phone('call')
        t.C('a number dialled on the CIC reaches the phone', seen[-2:] == ['dialled: 12', 'call'], str(seen))
        time.sleep(2)
        e.shot('dialled')
        c.key('fire')
        t.C('and is ended there', phone('call ended')[-1] == 'call ended')
        time.sleep(6)
        # BMW's Combox reads the phone's book and keeps the lists; the second contact, the last number dialled, the last call received
        for row, down, name, number in ((1, 1, 'phone book', '+493023125002'), (2, 0, 'redial', '+493023125002'), (3, 0, 'received calls', CALLER)):
            e.nav('left rot-8 rot+%d fire w3' % row + (' rot+%d' % down if down else ''))
            e.shot(name.replace(' ', '-'))
            c.key('fire')
            seen = phone('call')
            time.sleep(2)
            e.shot(name.replace(' ', '-') + '-dialled')
            c.key('fire')
            t.C('%s: the entry chosen there is dialled' % name, seen[-2:] == ['dialled: ' + number, 'call'] and phone('call ended')[-1] == 'call ended', str(seen))
            time.sleep(6)
        # the clock: the computer's, in what the CIC's instrument cluster last said and in the Combox's list of calls received
        now, log = time.time(), c.sh('cat /dev/shmem/mtp.log', 300)
        told, calls = (re.findall('MTP out .*hex=.{12}%s0c00(\\w+)' % what, log)[-1:] for what in ('e0000515', '51010c6a'))
        hour, minute = list(bytes.fromhex(told[0]))[3:5] if told else (0, 0)
        t.C("the CIC's clock is the computer's", bool(told) and (time.localtime(now).tm_hour * 60 + time.localtime(now).tm_min - hour * 60 - minute) % 1440 <= 1, '%02d:%02d' % (hour, minute))
        t.C('the call received has its date and time', bool(calls) and any(time.strftime('\2%d.%m.%y\0\2%H:%M\0', time.localtime(rang + s)).encode().hex() in calls[0] for s in (0, 60)),
            str(bytes.fromhex(calls[0])) if calls else 'no list')
        e.main_menu()
        e.nav('fire w2 left rot-8 rot+2 fire w2')            # CD/Multimedia, External devices
        e.shot('external-devices')
        quiet, before = os.path.getsize(wav), len(quarters(wav))
        time.sleep(2)
        quiet = os.path.getsize(wav) - quiet
        c.key('fire')                                             # the phone
        seen = phone('song', 20)
        t.C('the phone chosen under External devices: BMW\'s player starts its music', seen[-1].startswith('song: '), str(seen))
        time.sleep(8)
        e.shot('music')
        sizes = [os.path.getsize(wav)]
        for _ in range(2):                                        # off, on again: while it is muted nothing is written
            c.key('mute')
            time.sleep(1)
            sizes.append(os.path.getsize(wav))
            time.sleep(3)
            sizes.append(os.path.getsize(wav))
        t.C('mute silences it, and pressed again brings it back', sizes[0] > 500000 and sizes[2] - sizes[1] < 20000 and sizes[4] - sizes[3] > 400000, str(sizes))
        if shutil.which('ffmpeg') and shutil.which('ffprobe'):
            own = os.path.join(t.out, 'My song.wav')              # 10 s of a tone
            with wave.open(own, 'wb') as w:
                w.setparams((2, 2, 44100, 0, 'NONE', None))
                w.writeframes(b''.join(struct.pack('<hh', *[int(9000 * math.sin(2 * math.pi * 1000 * i / 44100))] * 2) for i in range(441000)))
            old = len(quarters(wav))
            seen = c.send('phone play ' + own, 60).splitlines()
            time.sleep(5)
            e.shot('own-song')
            tone = [f for _, f, _ in quarters(wav)[old + 8:]]
            t.C('a music file of the user is played', seen[-1] == 'song: My song' and len(tone) > 4 and all(abs(f - 1000) <= 20 for f in tone), '%s %s' % (seen[-3:], tone))
        else:
            t.skipped.append(('a music file of the user', 'ffmpeg'))
            console.warn('SKIP a music file of the user: no ffmpeg here')
        songs = len(phone())
        c.key('fire')                                             # "next" is marked
        time.sleep(3)
        t.C('the next song from the CIC', len(phone()) > songs, str(phone()))

        music = quarters(wav)[before:]

        def calls():
            return [x for x in phone() if not x.startswith('song')]
        stopped = []
        for _ in range(2):
            c.send('phone ring ' + CALLER, 20)
            time.sleep(4)
            for event in ('call', 'call ended'):                  # accept, hang up
                page = e.shot('music-before-' + event.replace(' ', '-'))
                c.key('fire')
                for _ in range(30):
                    if calls()[-1] == event:
                        break
                    time.sleep(0.5)
                for _ in range(30):                               # a key before BMW's next page is there is lost
                    if pdiff(page, e.shot('music-after-' + event.replace(' ', '-'))) > 5000:
                        break
                    time.sleep(0.5)
                time.sleep(3)
            stopped.append(phone()[-1].startswith('song'))        # the phone stopped its music for the call and plays again
        at = len(quarters(wav))
        time.sleep(3)
        again = quarters(wav)[at:]
        t.C('two more calls, taken and ended while the music plays', calls()[-6:] == 2 * ['ringing: ' + CALLER, 'call', 'call ended'], str(calls()[-7:]))
        t.C('the phone goes on with its music after each', stopped == [True, True], str(phone()[-8:]))
        t.C('nothing restarted', not c.status()['resets'])
    loud = [p > 300 for p, _, _ in music]
    t.C('silent after the calls, and the music comes out of the Combox without a gap', quiet == 0 and len(loud) > 40 and all(loud), '%d %s' % (quiet, loud))
    t.C('and is back after a call', len(again) >= 8 and all(p > 300 for p, _, _ in again), str(again))
    return t.finish()
