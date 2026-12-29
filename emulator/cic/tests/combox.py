"""The Combox beside the CIC (emulator/combox.py, features/combox.py) and a phone, used as in the car: every step is a turn or press of the
controller in BMW's own menus, and what the simulated phone has seen says whether it arrived.  Bluetooth on, pairing with the passkey, an
incoming call accepted and ended, a number dialled."""
import time

from .. import console
from ..features.combox import missing
from ..screen import pdiff
from .harness import Test

CALLER = '+493023125009'                                          # numbers of the range reserved for films and tests


def run(t: Test) -> int:
    lack = missing()
    if lack:
        t.skipped.append(('the whole Combox group', 'combox'))
        console.warn('SKIP the whole Combox group: skipped: %s' % lack)
        return t.finish()
    with t.emu(env={'CIC_COMBOX_START': '1'}) as e:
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
        e.nav('fire w1 fire')                                     # Bluetooth menu, add new phone
        seen = phone('wants to pair')
        t.C('Bluetooth switched on in the menu; the phone finds the car and wants to pair', pdiff(off, on) > 1000 and seen[-1].startswith('wants to pair'), str(seen))
        time.sleep(2)
        e.shot('passkey')
        enter('1234', 0)
        seen = phone('hands-free', 40)
        t.C('passkey entered with the controller: paired, connected, hands-free', seen[-3:] == ['paired', 'connected', 'hands-free'], str(seen))
        time.sleep(4)
        before = e.shot('connected')
        c.send('phone ring ' + CALLER, 20)
        time.sleep(3)
        ringing = e.shot('ringing')
        c.key('fire')                                             # "accept" is marked
        seen = phone('call')
        t.C("a call opens BMW's page; accepted there, the phone talks", pdiff(before, ringing) > 5000 and seen[-2:] == ['ringing: ' + CALLER, 'call'], str(seen))
        time.sleep(3)
        e.shot('call')
        c.key('fire')                                             # "hang up" is marked
        seen = phone('call ended')
        t.C('hung up there', seen[-1] == 'call ended', str(seen))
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
        t.C('nothing restarted', not c.status()['resets'])
    return t.finish()
