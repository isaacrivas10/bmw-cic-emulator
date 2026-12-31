"""The HMI watchdog model.  fake-mtp (-W) plays the car's MTP heartbeat watchdog and its reset chain: a hung HmiMain (slay -h) resets the
emulated unit 60-90 s later and a dead one (crash, slay) at once, as on the car.  A decided reset prints CIC-IOC-RESET on the console;
this side plays the IOC: QMP system_reset (a cold boot of the same image), then the normal bring-up runs again."""
import threading
import time

from .. import console
from ..config import cfg


def typed_args(guest):
    """guest console lines that add the watchdog switches to MTPARGS, for a fake-mtp that knows -W (older images: command line unchanged)"""
    if guest.spec.watchdog == 'off':
        return
    # no $(...) here: there is no pipe manager this early in the boot
    guest.type('/usr/bin/fake-mtp -? 2>/dev/shmem/fmu; while read -r l; do case "$l" in *"-W ms"*) MTPARGS="$MTPARGS -W %d -X %d -N /dev/shmem/NO_HMI_WATCHDOG";; esac; done < /dev/shmem/fmu'
               % (cfg.watchdog.tick_ms, cfg.watchdog.grace_ms))
    time.sleep(0.5)


def on_reset_line(guest, line: str):
    """CIC-IOC-RESET seen on the console: reset the machine (once at a time, off the console reader thread)"""
    if guest.spec.watchdog == 'off' or guest.resetting:
        return
    guest.resetting = True
    threading.Thread(target=reset, args=(guest, line), daemon=True).start()


def reset(guest, line: str):
    """IOC reset: QMP system_reset, then the bring-up (script, menu, NetworkMaster bootstrap) again.  Its lines are typed on the guest's
    console: until it is done, control.py lets nobody else type (a lost line of the bootstrap leaves an HMI that takes no keys)"""
    guest.bringups += 1
    try:
        _reset(guest, line)
    finally:
        guest.bringups -= 1


def _reset(guest, line: str):
    t = time.time()
    mark = guest.boot_mark = len(guest.console)      # before the reset is counted: whoever sees the count waits for lines of the new start
    guest.resets.append(t)
    console.say('[cic] %s -> IOC reset (QMP system_reset), reset #%d at %.1f s' % (line, len(guest.resets), t - guest.t_start))
    try:
        guest.qmp([{'execute': 'system_reset'}])
    except Exception as e:
        console.bad('[cic] system_reset failed: %s' % e)
        guest.resetting = False
        return
    guest.nm_prepared = False
    guest.resetting = False             # /dev/shmem is gone; a reset during the next bring-up is handled again
    ok = guest.boot_cic(start=mark)
    rec = {'at_epoch': t, 'launched': bool(ok), 'menu_back_epoch': None}
    guest.reboots.append(rec)
    if ok and guest.rebringup_menu and guest.wait_menu(cfg.boot.menu_wait):
        guest.nm_bootstrap()
        rec['menu_back_epoch'] = time.time()
        console.good('[cic] HMI back after the reset (%.0f s)' % (time.time() - t))
        if guest.shadow:
            guest.shadow.live()         # the new guest starts empty: send the car state again
