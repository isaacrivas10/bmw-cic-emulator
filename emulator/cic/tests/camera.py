"""The rear-view camera against an app that has the screen (part of the tests apps-start (example), status and doom; Android Auto has
its own in aa.py).  vctl plays the car's part: Root puts the capture on the camera, HmiMain shows its displayable together with the
video's, {256, 28}.  The system log holds every client's lmgrShowDisplayables call, so it tells the visible set and who changed it."""
import re

from .. import console
from ..screen import nonblack, pdiff
from .harness import Test

CLEAR = '/usr/bin/sloginfo -c > /dev/null'
ON = '/usr/bin/vctl 1 src 0 vp 0,0,720,576 cap 1; %s; /usr/bin/vctl show 900,0,380,480' % CLEAR
OFF = '/usr/bin/vctl 1 cap 0'
CAMERA = (256, 28)
OURS = 301


def shows(slog: str) -> list[tuple[str, tuple[int, ...]]]:
    """(program, displayables topmost first) of every lmgrShowDisplayables call in a `sloginfo` text, in order"""
    calls = []
    for prog, n, cid in re.findall(r' (\w+): lmgrShowDisplayables\S* (?:display: \d+ number of displayables: (\d+)|enable cid (\d+))', slog):
        if n:
            calls.append((prog, []))
        else:
            own = [s for p, s in calls if p == prog]
            if own:
                own[-1].append(int(cid))
    return [(p, tuple(s)) for p, s in calls]


def check(t: Test, e, run_, name: str, leave: tuple[str, ...]):
    """NAME's own screen against the camera.  LEAVE: the keys that take the focus from it.  Ends with NAME killed and the camera off.
    Judged by the system log and the app's slot, not by console lines: those can be mixed with another program's."""
    c = e.ctl
    ours = {name, 'cicsup'}

    def slog():
        return shows(run_('/usr/bin/sloginfo'))

    def quiet(calls):                                             # nobody but the HMI (vctl plays it) changed the visible set
        return not any(p in ours or OURS in s for p, s in calls)

    def wait(secs):                                               # guest time: several of the app's 500 ms rounds
        run_('/mnt/EFS_RO/bin/sleep %d' % secs)

    def has_screen(yes: int, tries: int) -> bool:
        for _ in range(tries):
            wait(2)
            if re.search(' focus=%d .* screen_owned=%d ' % (yes, yes), e.slot(name)):
                return True
        return False

    def open_app():
        e.to_app(name, 'cam-' + name)
        if e.press_open(name) and has_screen(1, 15):
            wait(3)                                               # drawn, and the HMI's own shows of the opening page are over
            return True
        console.say('%s did not come on screen: %s' % (name, e.slot(name)))
        return False

    opened = open_app()
    run_(CLEAR)
    wait(2)
    before = slog()
    app = e.shot('cam-%s-app' % name)
    t.C('%s has the screen and shows it again and again' % name, opened and len(before) > 1 and set(before) == {(name, (OURS,))}, str(before[-3:]))
    run_(ON)
    wait(4)
    c.key('right')
    wait(2)
    calls = slog()
    cam = e.shot('cam-%s-on' % name)
    ovl = run_('/usr/bin/vctl ovl')
    t.C('camera on: %s shows nothing, not after a key either; the picture is the HMI\'s with the camera\'s' % name,
        opened and quiet(calls) and calls[-1:] == [('vctl', CAMERA)] and 'dst=900,0 size=380,480' in ovl
        and pdiff(app, cam) > 50000 and nonblack(cam) > 20000, '%s | %d px' % (calls, pdiff(app, cam)))
    run_(CLEAR + '; ' + OFF)
    wait(4)
    calls = slog()
    t.C('camera off: %s comes back by itself' % name, calls[-1:] == [(name, (OURS,))] and pdiff(cam, e.shot('cam-%s-back' % name)) > 50000, str(calls[-2:]))
    for key in leave:
        run_(ON)
        wait(1)
        c.key(key)
        left = has_screen(0, 10)
        wait(2)
        calls = slog()
        t.C('%s with the camera on: %s gives up the screen and shows nothing, not the HMI\'s displayable alone either' % (key, name),
            opened and left and quiet(calls) and calls[:1] == [('vctl', CAMERA)], str(calls))
        run_(OFF)
        opened = open_app()
    # stopped first (signal 23 = SIGSTOP), so that it dies still owning the screen, with the camera already up
    pid = e.app_pid(name)
    run_('kill -23 %d; %s; kill -9 %d' % (pid, ON, pid))
    wait(3)
    calls, slot = slog(), e.slot(name)                            # (an app that starts at boot may run again by now, in the background)
    t.C('%s killed with the camera on: the supervisor does not cover the camera' % name,
        opened and ' pid=%d ' % pid not in slot and ' focus=0 ' in slot and ' screen_owned=0 ' in slot and quiet(calls) and calls[-1:] == [('vctl', CAMERA)], '%s | %s' % (slot[:60], calls))
    run_(OFF)
