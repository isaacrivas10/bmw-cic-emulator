"""The steering wheel's voice and phone buttons and telephone calls while an app is on screen (car/platform/shim.cpp, HMI_VOICE_BUTTON and
HMI_CALLS), with the example app and no phone: the voice button goes to the app; the phone button still reaches the HMI's own handler (it
opens the contacts / the last calls in the instrument cluster, which the emulator does not have); a call in any state, incoming or
dialled, opens none of BMW's call pages over the app; MENU leaves the app while it rings; without an app BMW's pages open as before.
The phone button still answers and ends a call while BMW's pages are held back (commands 0x255 / 0x251 to the phone module).  The
microphone: a press makes the example ask for the connection 0x2E and the next one give it back; it is given back too when the app leaves
the screen or is killed.  The unit is coded as an F13 with a Combox first: with the example's PRODUKTLINIE=l6_w the HMI opens its telephone
page on the main display at the phone button instead, and BT_PHONE_INSTANCE_ID says which phone module it listens to (the Combox: 2).  The voice connection 0x58 (SIGUSR2 to the example) is granted without any press of the button since the start,
and is kept while the app runs behind BMW's pages.  The calls are state messages of the phone module (Combox, FBlock 0x50 instance 2, CallState 0x253)."""
import re
import time

from .. import car
from ..control import most
from ..screen import pdiff
from .harness import Test

GREP = '/mnt/EFS_RO/opt/bin/grep'
RINGING, ACTIVE = 1, 2


def run(t: Test) -> int:
    with t.emu(enable_apps=True) as e:
        c = e.ctl

        def call(state, wait=2.5):
            c.inj(most(0x50, 2, 0x253, [0, 0, state] + [0] * 7))
            time.sleep(wait)

        def app():
            """(focus, voice presses, call pages held back) of the example, from the platform's shared memory"""
            for _ in range(3):                                   # a console line can be mixed with another program's
                m = re.search(r' focus=(\d).* voice=(\d+) calls=(\d+)', e.slot('example'))
                if m:
                    return tuple(int(x) for x in m.groups())
                time.sleep(1)
            return (-1, -1, -1)

        def mtp(pat):
            return [l for l in c.sh(GREP + " -E '%s' /dev/shmem/mtp.log" % pat, 30).replace('\r', '').splitlines() if l.startswith('MTP')]

        def sent(before, fkt):
            return any('fkt=%s' % fkt in l for l in mtp('MTP in.*fb=50.*fkt=025[15]')[before:])

        def mic():
            m = re.search(r' conn=(\w+)/(\w+)', e.slot('example'))
            return m.groups() if m else ('?', '?')

        def active(conn='2E'):
            """does the car's connection master hold it?  From the emulator's model of it"""
            r = [l for l in mtp('rule cm: .*(build|remove) connection %s' % conn)]
            return bool(r) and 'build' in r[-1]

        def handler():
            n = re.findall(r'^\d+\s*$', c.sh(GREP + ' -c onTelephoneButtonPressed /dev/shmem/otf.log', 30).replace('\r', ''), re.M)
            return int(n[-1]) if n else -1

        if not c.wait_line('UNIT-INETD-UP', 300, 0):              # FTP comes up a while after the menu
            raise RuntimeError('FTP did not come up (see %s)' % e.log_path)
        mk = c.console_mark()
        coded = car.coding_set('emu:' + e.name, ['PRODUKTLINIE=pl6', 'BT_PHONE_INSTANCE_ID=2'], yes=True) == 0 and c.send('reset', 900).strip() == 'ok'
        t.C('coded as an F13, restarted', coded)
        c.wait_line('apps: scan complete', 300, mk)
        menu = e.shot('menu')
        e.to_app('example')
        e.press_open('example')
        time.sleep(4)
        for _ in range(15):
            if any('calls: hooked' in l for l in e.shim_lines()):
                break
            time.sleep(2)
        t.C('example on screen, both hooks in place', app()[0] == 1 and all(any(w in l for l in e.shim_lines()) for w in ('voice button: hooked', 'calls: hooked')))

        def speak():
            c.sh('kill -USR2 %d' % e.app_pid('example'))
            time.sleep(5)

        ready = any('connections: queue at' in l for l in e.shim_lines())
        speak()
        t.C('voice: granted without any press of the button', ready and app()[1] == 0 and mic() == ('58', '58') and active('58'), 'ready %s %s' % (ready, mic()))
        c.key('MENU')
        time.sleep(4)
        t.C("voice: kept behind BMW's pages", app()[0] == 0 and mic() == ('58', '58') and active('58'), str(mic()))
        speak()
        t.C('voice: given back when the app is done', mic() == ('0', '0') and not active('58'), str(mic()))
        speak()
        on = active('58')
        speak()
        t.C("voice: also asked for and given back behind BMW's pages", on and not active('58'))
        e.to_app('example')
        e.press_open('example')
        time.sleep(4)
        c.ok('button voice')
        time.sleep(2)
        a = app()
        t.C('voice button: to the app, once, the app stays', a[:2] == (1, 1), str(a))
        time.sleep(1)
        t.C('microphone: asked for after the press, granted', mic() == ('2e', '2e') and active(), str(mic()))
        c.ok('button voice')
        time.sleep(6)                                            # the press itself keeps it for 3 s
        t.C('microphone: given back after the next press', mic() == ('0', '0') and not active(), str(mic()))
        n = handler()
        c.ok('button phone')
        time.sleep(2)
        a = app()
        t.C("phone button: the HMI's own handler, the app stays", a[0] == 1 and handler() == n + 1, str(a))

        call(RINGING, 4)
        a = app()
        t.C('ringing: popup held back once, the app stays', a[0] == 1 and a[2] == 1, str(a))
        k = len(mtp('MTP in.*fb=50.*fkt=025[15]'))
        c.ok('button phone')
        time.sleep(2)
        t.C('phone button while it rings: the HMI accepts the call', sent(k, '0255') and app()[0] == 1)
        call(ACTIVE)
        b = app()
        t.C('answered: call page held back, the app stays', b[0] == 1 and b[2] > a[2], str(b))
        k = len(mtp('MTP in.*fb=50.*fkt=025[15]'))
        c.ok('button phone')
        time.sleep(2)
        t.C('phone button in the call: the HMI hangs up', sent(k, '0251') and app()[0] == 1)
        call(0)
        lost = []
        for s in (3, 4, 5, 6):                                   # the other states: dialling, held, ending
            call(s, 1.5)
            if app()[0] != 1:
                lost.append(s)
            call(0, 1)
        t.C('the other call states: the app stays', not lost, 'lost at %s' % lost)

        c.ok('button voice')
        time.sleep(3)
        on = active()
        call(RINGING, 2)
        c.key('MENU')
        time.sleep(4)
        t.C('MENU while it rings leaves the app, the microphone is given back', on and app()[0] == 0 and not active(), 'before %s' % on)
        call(0)
        held = app()[2]
        call(RINGING, 5)
        p = e.shot('popup')
        t.C("no app on screen: BMW's popup opens, nothing held back", app()[2] == held and pdiff(menu, p) > 50000, 'px %d' % pdiff(menu, p))
        call(0)
        c.key('MENU')
        e.to_app('example')
        e.press_open('example')
        time.sleep(4)
        if mic()[0] != '2e':
            c.ok('button voice')
            time.sleep(3)
        on = active()
        c.sh('kill -9 %d' % e.app_pid('example'))
        time.sleep(5)
        t.C('app killed: the microphone is given back', on and not active(), 'before %s' % on)
        st = c.status()
        t.C('HmiMain alive, no reset but the test\'s own', e.alive() and st['resets'] == 1, 'resets %d' % st['resets'])
    return t.finish()
