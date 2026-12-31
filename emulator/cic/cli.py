"""The `cic` command line: argument parsing and help text only; the work is in the other modules."""
import json
import os
import subprocess
from enum import Enum
from typing import Annotated, Optional

import typer

import paths

from . import console

class _Errors(typer.core.TyperGroup):
    """SystemExit('text') of any command: the text as one error line, exit code 1"""
    def invoke(self, ctx):
        try:
            return super().invoke(ctx)
        except SystemExit as e:
            if not isinstance(e.code, str):
                raise
            console.error(e.code)
            raise typer.Exit(1)


app = typer.Typer(cls=_Errors, help='Run, control and test the CIC head-unit emulator.', no_args_is_help=True, add_completion=False, rich_markup_mode='markdown')
ctl_app = typer.Typer(help='Control a running unit through its control socket.', no_args_is_help=True)
unit_app = typer.Typer(help='Emulated cars: a profile plus its state on disk.', no_args_is_help=True)
image_app = typer.Typer(help='Boot images for the emulator.', no_args_is_help=True)
qemu_app = typer.Typer(help='The patched QEMU the emulator runs on.', no_args_is_help=True)
snap_app = typer.Typer(help='Boot snapshots: save the HMI-ready state, restore it in seconds.', no_args_is_help=True)
shadow_app = typer.Typer(help='Shadow mode sessions (cic run --shadow records them).', no_args_is_help=True)
usb_app = typer.Typer(help='USB sticks the car runs: the app platform for a car without Ethernet at the OBD port (install, uninstall), and the dump when `cic car dump` is not possible.  The car stores the stick\'s script in /mnt/HBpersistence (a flash write by the car).', no_args_is_help=True)
fw_app = typer.Typer(help='Firmware: profiles made from a dump of your car.', no_args_is_help=True)
car_app = typer.Typer(help='A REAL car: install the app platform and apps, ssh, dump, rescue.  These commands talk to the connected CIC and can change it.', no_args_is_help=True)
car_coding_app = typer.Typer()
car_app.add_typer(car_coding_app, name='coding')
app.add_typer(car_app, name='car')
app.add_typer(ctl_app, name='ctl')
app.add_typer(usb_app, name='usb')
app.add_typer(fw_app, name='firmware')
app.add_typer(unit_app, name='unit')
app.add_typer(image_app, name='image')
app.add_typer(qemu_app, name='qemu')
app.add_typer(snap_app, name='snapshot')
app.add_typer(shadow_app, name='shadow')


class SnapMode(str, Enum):
    auto = 'auto'
    off = 'off'
    refresh = 'refresh'


class Watchdog(str, Enum):
    car = 'car'
    off = 'off'


@app.command()
def run(
    unit: Annotated[str, typer.Argument(help='unit to start (created when new)')] = 'car',
    profile: Annotated[str, typer.Option(help='profile of a new unit')] = paths.DEFAULT_PROFILE,
    headless: Annotated[bool, typer.Option('--headless', help='no window (drive it with `cic ctl`)')] = False,
    enable_apps: Annotated[bool, typer.Option('--enable-apps', help='the app platform, every app of car/apps and sshd (default: the stock car)')] = False,
    aa_conf: Annotated[Optional[str], typer.Option(metavar='FILE', help='a file of naa.conf lines for the aa app at this boot, appended to its naa.conf (with --enable-apps); e.g. one line "screen = native"')] = None,
    shadow: Annotated[str, typer.Option(help='shadow mode: "car" (your car live, read only: its state, the controller, and with --enable-apps the engine for the apps) or recorded source(s), comma-separated; prime:FILE adds the last state of an earlier session')] = '',
    fresh: Annotated[bool, typer.Option('--fresh', help='wipe the unit first (factory state)')] = False,
    snapshot: Annotated[SnapMode, typer.Option(help='boot snapshot: auto, off or refresh')] = SnapMode.auto,
    watchdog: Annotated[Watchdog, typer.Option(help='HMI watchdog model: car (a dead or hung HmiMain resets the unit) or off (never resets; the car\'s own NO_HMI_WATCHDOG flag is modelled by creating /dev/shmem/NO_HMI_WATCHDOG in the guest)')] = Watchdog.car,
    recovery: Annotated[Optional[str], typer.Option(metavar='DUMP', help="start BMW's recovery (programming) system instead, on a copy of this dump of the whole flash (a folder with fs0p0.img .. fs0p7.img, or one 128 MiB file)")] = None,
    stick: Annotated[Optional[str], typer.Option(metavar='DIR', help='a USB stick with a copy of this folder, plugged in once the system is up; the car\'s own launcher runs its copie_scr.sh')] = None,
    wake_reason: Annotated[Optional[int], typer.Option(help='with --recovery: the wake-up reason the IOC reports (default 10); for 5, 10 and 42 BMW\'s code puts a cleared FPGA tag back at once')] = None,
    ephemeral: Annotated[bool, typer.Option('--ephemeral', hidden=True)] = False,
    out: Annotated[Optional[str], typer.Option('--out', hidden=True)] = None,
    image: Annotated[Optional[str], typer.Option('--image', hidden=True)] = None,
):
    """Start a unit (window and keyboard, or --headless): the stock car, or with --enable-apps the app platform.

    Keys in the window: arrows pad, Enter press, Q/E or ,/. rotate, Space/Ctrl fire (Doom), Esc long press, Backspace/Delete BACK held
    long, 1-7 MENU BACK OPTION RADIO CD NAV TEL, F12 quit.
    """
    from . import session
    if recovery:
        if enable_apps or aa_conf or shadow or image:
            raise typer.BadParameter('--recovery goes with --stick, --wake-reason, --fresh and --profile only')
        from . import recovery as rec
        raise typer.Exit(rec.run(unit, profile, recovery, stick, rec.recovery_image.WAKE if wake_reason is None else wake_reason, fresh, ephemeral, out))
    if wake_reason is not None:
        raise typer.BadParameter('--wake-reason needs --recovery')
    code = session.run(unit, profile, headless, enable_apps, aa_conf, shadow, fresh, snapshot.value, watchdog.value, ephemeral, out, image, stick)
    raise typer.Exit(code)


# ---- cic ctl ----
@ctl_app.callback()
def ctl_main(ctx: typer.Context, unit: Annotated[str, typer.Option('--unit', help='running unit to control')] = 'car'):
    ctx.obj = unit


def _ctl(ctx: typer.Context, line: str, timeout: float | None = 900, last: int = 0):
    from . import control
    r = control.Client.for_unit(ctx.obj).send(line, timeout)
    console.say('\n'.join(r.splitlines()[-last:]))
    if r.startswith('ERR'):
        raise typer.Exit(1)


@ctl_app.command()
def key(ctx: typer.Context, names: Annotated[list[str], typer.Argument(help='enter MENU BACK OPTION RADIO CD NAV TEL up right down left esc quit vol+ vol- mute')],
        hold: Annotated[Optional[float], typer.Option('--hold', help='hold the key this many seconds')] = None):
    """Tap one or more keys (or hold one)."""
    _ctl(ctx, ('hold %s %s' % (names[0], hold)) if hold is not None else 'key ' + ' '.join(names))


@ctl_app.command()
def rot(ctx: typer.Context, n: Annotated[int, typer.Argument(help='detents: + clockwise, - counter-clockwise')]):
    """Turn the knob."""
    _ctl(ctx, 'rot %d' % n)


@ctl_app.command()
def shot(ctx: typer.Context, name: Annotated[str, typer.Argument(help='file name stem')] = 'shot'):
    """Take a screenshot; prints the .png path."""
    _ctl(ctx, 'shot ' + name)


@ctl_app.command()
def sh(ctx: typer.Context, command: Annotated[list[str], typer.Argument(help='shell command')],
       no_wait: Annotated[bool, typer.Option('--no-wait', help='type it and return at once')] = False):
    """Run a guest shell command and print its output."""
    _ctl(ctx, ('sh-nowait ' if no_wait else 'sh ') + ' '.join(command))


@ctl_app.command()
def logs(ctx: typer.Context, which: Annotated[str, typer.Argument(help='console, mtp, aa or apps (the platform supervisor)')] = 'console',
         n: Annotated[int, typer.Option('-n', help='last N lines')] = 40):
    """Show the console, fake-mtp, Android Auto app or platform supervisor log."""
    _ctl(ctx, 'logs %s %d' % (which, n))


@ctl_app.command()
def phone(ctx: typer.Context, action: Annotated[str, typer.Argument(help='ring NUMBER, hangup, play [FILE], pause; nothing: only show')] = '',
          what: Annotated[str, typer.Argument(help='the number that calls, or a music file (needs ffmpeg)')] = ''):
    """Use the simulated phone; prints what it has seen last."""
    if action == 'play' and what:
        what = os.path.abspath(os.path.expanduser(what))
    _ctl(ctx, ' '.join(('phone', action, what)).strip(), last=10)


@ctl_app.command('wait-line')
def wait_line(ctx: typer.Context, pattern: Annotated[str, typer.Argument(help='text of the console line')],
              secs: Annotated[float, typer.Option('--secs', help='give up after this many seconds')] = 60):
    """Wait for a console line containing PATTERN; prints it."""
    _ctl(ctx, 'wait-line %s 0 %s' % (secs, pattern), secs + 30)


@ctl_app.command('wait-quiet')
def wait_quiet(ctx: typer.Context, secs: Annotated[float, typer.Argument(help='quiet time')] = 4):
    """Wait until the screen stops changing."""
    _ctl(ctx, 'wait-quiet %s' % secs)


@ctl_app.command()
def button(ctx: typer.Context, name: Annotated[str, typer.Argument(help='voice, phone (steering wheel), fav1..fav8')],
           hold: Annotated[float, typer.Option(help='seconds; 3 stores a favourite')] = 0.2):
    """Press a button of the steering wheel or a favourite button."""
    _ctl(ctx, 'button %s %s' % (name, hold))


@ctl_app.command()
def inj(ctx: typer.Context, line: Annotated[list[str], typer.Argument(help="fake-mtp inject line, e.g. 'rot 1', 'click', 'hex 00 0D ...'")]):
    """Inject one fake-mtp line (a MOST telegram) into the HMI."""
    _ctl(ctx, 'inj ' + ' '.join(line))


@ctl_app.command()
def stick(ctx: typer.Context, what: Annotated[str, typer.Argument(metavar='DIR|out', help='a folder: a USB stick with a copy of it goes in; out: pull it and show where its files are')]):
    """Plug a USB stick in, or pull it out."""
    _ctl(ctx, 'stick ' + (what if what == 'out' else os.path.abspath(os.path.expanduser(what))))


@ctl_app.command()
def reset(ctx: typer.Context):
    """Reboot the unit (IOC reset); the disks keep their state."""
    _ctl(ctx, 'reset')


@ctl_app.command()
def status(ctx: typer.Context):
    """Show readiness, unit, ports, boot timings and snapshot facts."""
    from . import control
    console.say(json.dumps(control.Client.for_unit(ctx.obj).status(), indent=1))


@ctl_app.command()
def quit(ctx: typer.Context):
    """End the emulator."""
    _ctl(ctx, 'quit')


# ---- cic unit ----
@unit_app.command('list')
def unit_list():
    """List units, their profile, ports and whether they run."""
    from . import unit
    console.table('Units', ['name', 'profile', 'state', 'ports'], [
        [u['name'], u['profile'], 'running, pid %s' % u['pid'] if u['running'] else 'off' if u['factory_done'] else 'off, never booted',
         '  '.join('%s %s' % x for x in u['ports'].items())] for u in unit.list_units()])


@unit_app.command('create')
def unit_create(name: Annotated[str, typer.Argument(help='unit name')], profile: Annotated[str, typer.Option(help='profile')] = paths.DEFAULT_PROFILE):
    """Create a unit in the factory state of its profile."""
    from . import unit
    u = unit.create(name, profile)
    console.good('created unit %s (profile %s) in %s' % (name, profile, u.dir))


@unit_app.command('info')
def unit_info(name: Annotated[str, typer.Argument(help='unit name')]):
    """Show a unit's profile, state, ports and last guard report."""
    from . import unit
    console.say(json.dumps(unit.info(name), indent=1))


@unit_app.command('reset')
def unit_reset(name: Annotated[str, typer.Argument(help='unit name')]):
    """Return a unit to the factory state of its profile."""
    from . import unit
    unit.reset(name)
    console.good('unit %s reset to the factory state' % name)


@unit_app.command('delete')
def unit_delete(name: Annotated[str, typer.Argument(help='unit name')]):
    """Delete a unit and everything it stored."""
    from . import unit
    unit.delete(name)
    console.good('unit %s deleted' % name)


# ---- cic image / qemu ----
@image_app.command('build')
def image_build(profile: Annotated[Optional[str], typer.Option(help='profile of the images (an imported one: cic firmware list)')] = None,
                enable_apps: Annotated[bool, typer.Option('--enable-apps', help='also the apps image: the app platform and every app (an app that fails to build or lacks an input is left out with a warning)')] = False):
    """Build the stock unit image (and with --enable-apps the apps image) from the tracked sources plus your profile's firmware inputs,
    and the Combox's."""
    import combox
    from . import unit
    unit.emu_creds(quiet=True)          # the emulator-only login the unit image carries (emulator/emu.env), created when missing
    script = ['sh', paths.EMULATOR + '/build.sh'] + (['--enable-apps'] if enable_apps else []) + ([profile] if profile else [])
    code = subprocess.run(script).returncode
    if not code:
        combox.build()
    raise typer.Exit(code)


@qemu_app.command('build')
def qemu_build():
    """Fetch, patch and build QEMU."""
    raise typer.Exit(subprocess.run(['sh', paths.EMULATOR + '/qemu/build.sh']).returncode)


# ---- cic usb ----
ACCEPT = typer.Option('--accept-fs0p5-write', help='acknowledge that the car\'s USB mechanism stores the script on its flash (fs0p5)')


@usb_app.command('prepare')
def usb_prepare(stick: Annotated[str, typer.Argument(help='the stick: a FAT32 volume such as /Volumes/NAME')],
                force_dir: Annotated[bool, typer.Option('--force-dir', help='write to any directory (a test directory), not only a mounted volume')] = False,
                accept: Annotated[bool, ACCEPT] = False):
    """Write the dump script (encoded as the copie_scr.sh the car runs) onto a stick and verify it.  Fallback only: prefer `cic car dump` over ssh."""
    from . import usb
    usb.require_ack(accept)
    usb.prepare(stick, force_dir)


@usb_app.command('import')
def usb_import(stick: Annotated[str, typer.Argument(help='the stick the car wrote its dump to (or the directory holding CICDUMP/)')],
               name: Annotated[Optional[str], typer.Option('--name', help='profile name (default usb-<date>)')] = None,
               force: Annotated[bool, typer.Option('--force', help='replace an existing profile of that name')] = False):
    """Read a dump from the stick, verify it holds what the emulator needs and make the profile firmware/local/NAME."""
    import time
    from . import usb
    usb.import_stick(stick, name or time.strftime('usb-%Y%m%d'), force=force)


@usb_app.command('zip')
def usb_zip(out: Annotated[str, typer.Argument(help='zip file to write')], accept: Annotated[bool, ACCEPT] = False):
    """Write the release stick zip: the files `prepare` writes, byte for byte, to unzip onto a FAT32 stick.  Fallback only."""
    from . import usb
    usb.require_ack(accept)
    usb.zip_to(out)


@usb_app.command('install')
def usb_install(out: Annotated[str, typer.Argument(metavar='STICK|FILE.zip', help='the stick (a FAT32 volume), or a zip to unpack onto one')],
                apps: Annotated[Optional[list[str]], typer.Argument(help='apps it brings after the restart, such as car hud')] = None,
                force_dir: Annotated[bool, typer.Option('--force-dir', help='write to any directory, not only a mounted volume')] = False,
                accept: Annotated[bool, ACCEPT] = False):
    """A stick that installs the app platform and APPS, for a car without Ethernet at the OBD port (E-series).  Make the removal stick too."""
    from . import usb
    usb.require_ack(accept)
    usb.write_install(out, apps or [], force_dir)


@usb_app.command('uninstall')
def usb_uninstall(out: Annotated[str, typer.Argument(metavar='STICK|FILE.zip', help='the stick (a FAT32 volume), or a zip to unpack onto one')],
                  force_dir: Annotated[bool, typer.Option('--force-dir', help='write to any directory, not only a mounted volume')] = False,
                  accept: Annotated[bool, ACCEPT] = False):
    """A stick that removes the app platform; also the rescue when the HMI does not come up with it."""
    from . import usb
    usb.require_ack(accept)
    usb.write_uninstall(out, force_dir)


# ---- cic car ----
TARGET = typer.Option('--target', help='car (default; else CIC_TARGET) or emu:NAME, a running emulated unit', show_default=False)
DRY = typer.Option('--dry-run', help='all checks and the plan; nothing is written to the unit')
YES = typer.Option('--yes', '-y', help='emulated units only: do not ask')


def _car(command: str, *args):
    """run car.COMMAND; its errors go to stderr, exit code 1"""
    from . import car, console
    try:
        code = getattr(car, command)(*args)
    except SystemExit as e:
        if not isinstance(e.code, str):
            raise
        console.error(e.code)
        code = 1
    except KeyboardInterrupt:
        console.error('Stopped.')
        code = 130
    raise typer.Exit(code)


@car_app.command('install')
def car_install(apps: Annotated[Optional[list[str]], typer.Argument(metavar='APP', help='apps to install or update; none: the platform, then a list to choose from', show_default=False)] = None,
                dry_run: Annotated[bool, DRY] = False,
                profile: Annotated[Optional[str], typer.Option('--profile', help='with --dry-run: check against the files of a local profile, offline')] = None,
                target: Annotated[Optional[str], TARGET] = None, yes: Annotated[bool, YES] = False):
    """Install the app platform, and apps.  The platform is one flash write, once; apps are none.

    Looks at the unit first and decides what is to do.  Saves a snapshot on the Mac before anything is written, shows what is written and
    where, and asks you.  Never restarts the CIC: you do.
    """
    _car('install', apps or [], dry_run, profile, target, yes)


@car_app.command('uninstall')
def car_uninstall(name: Annotated[Optional[str], typer.Argument(metavar='APP', help='the app to remove; none: the whole platform (one flash write)', show_default=False)] = None,
                  dry_run: Annotated[bool, DRY] = False, target: Annotated[Optional[str], TARGET] = None, yes: Annotated[bool, YES] = False):
    """Remove an app, or the whole platform."""
    _car('uninstall', name, dry_run, target, yes)


@car_app.command('ssh')
def car_ssh(target: Annotated[Optional[str], TARGET] = None):
    """Install and start only sshd.  Hard disk only, no flash write; it runs until the next restart of the CIC."""
    _car('ssh', target)


@car_app.command('dump')
def car_dump(directory: Annotated[Optional[str], typer.Argument(metavar='DIR', help='a new directory (default: private/car-dumps/<date>; an emulated unit: var/runs/car-dumps/<date>)', show_default=False)] = None,
             target: Annotated[Optional[str], TARGET] = None):
    """Read the firmware for the emulator.  Nothing is written on the unit; over ssh, else FTP.  Then: cic firmware import DIR."""
    _car('dump', directory, target)


@car_app.command('rescue')
def car_rescue(check: Annotated[bool, typer.Option('--check', help='change nothing: measure how long after a restart the login works')] = False,
               target: Annotated[Optional[str], TARGET] = None):
    """Remove a plugin that breaks the HMI.  Over telnet, as often as it takes (a flash write)."""
    _car('rescue', check, target)


CODING_TARGET = typer.Option('--target', metavar='car|emu:NAME', help='the unit to reach, always named: car, or emu:NAME, a running emulated unit')


@car_coding_app.callback(invoke_without_command=True)
def car_coding(ctx: typer.Context, target: Annotated[Optional[str], CODING_TARGET] = None):
    """Look at a unit's coding and change it: interactive with only --target.

    cic car coding --target car          opens the interactive session on the car

    cic car coding --target emu:NAME     the same on a running emulated unit

    In it: type to search, enter shows the values of a feature, ctrl+s shows the changes and saves them, esc leaves.  The commands
    below do one thing and end."""
    if ctx.invoked_subcommand is not None:
        if target:
            raise typer.BadParameter('put --target after `%s`' % ctx.invoked_subcommand)
    elif not target:
        raise typer.BadParameter('to open the interactive session name the unit: cic car coding --target car, or --target emu:NAME.  Nothing was reached.')
    else:
        _car('coding_session', target)


@car_coding_app.command('read')
def car_coding_read(feature: Annotated[Optional[list[str]], typer.Argument(metavar='FEATURE', help='only features whose name contains this text (case-insensitive)', show_default=False)] = None,
                    target: Annotated[str, CODING_TARGET] = ...,
                    block: Annotated[Optional[str], typer.Option('--block', help='only this block: HMI, ExBox, Audio_System, Telefon_Telematik_Online, System_Adjustment, APIX')] = None,
                    vs: Annotated[Optional[str], typer.Option('--vs', metavar='DIR', help='show only features that differ from the Cod_Master files saved in DIR (e.g. a capture)')] = None,
                    save: Annotated[Optional[str], typer.Option('--save', metavar='DIR', help='also save the raw Cod_Master files read, as a capture directory')] = None):
    """Print a unit's live coding by feature name.  Only reads."""
    _car('coding_read', target, save, vs, block, feature or [])


@car_coding_app.command('set')
def car_coding_set(assignments: Annotated[list[str], typer.Argument(metavar='FEATURE=VALUE', help='one or more feature settings, e.g. COUNTRY=ece NAVI_VARIANTE=2 (a number or an alias)')],
                   target: Annotated[str, CODING_TARGET] = ..., yes: Annotated[bool, YES] = False):
    """Set coding features by name.  Shows the change, asks, keeps a backup on the Mac, writes, and reads it back."""
    _car('coding_set', target, assignments, yes)


# ---- cic firmware ----
@fw_app.command('import')
def firmware_import(directory: Annotated[str, typer.Argument(metavar='DIR', help='the dump (cic car dump)', show_default=False)],
                    name: Annotated[Optional[str], typer.Option('--name', help='profile name (default car-<date>)')] = None,
                    force: Annotated[bool, typer.Option('--force', help='replace an existing profile of that name')] = False):
    """Check a dump and make the profile firmware/local/NAME from it, offline."""
    import time
    from . import firmware
    firmware.import_dump(firmware.find_dump(directory), name or time.strftime('car-%Y%m%d'), force=force)


@fw_app.command('list')
def firmware_list():
    """List the profiles (tracked and imported) and whether their firmware inputs are all there."""
    from . import firmware
    console.table('Profiles', ['name', 'kind', 'firmware'], [
        [p['name'], p['kind'], 'ready' if p['ready'] else 'missing %d input(s), e.g. %s' % (len(p['missing']), p['missing'][0])] for p in firmware.profiles()])


# ---- cic snapshot ----
@snap_app.command('list')
def snap_list():
    """List stored snapshots."""
    from . import snapshot
    console.table('Snapshots', ['name', 'kind', 'size', 'created'], [[e['name'], e['kind'], '%.1f GB' % (e['bytes'] / 2**30), e['created']] for e in snapshot.entries()])


@snap_app.command('prune')
def snap_prune():
    """Drop the oldest snapshots over the count and size caps."""
    from . import snapshot
    snapshot.prune()
    console.say('%d snapshots kept' % len(snapshot.entries()))


@snap_app.command('clear')
def snap_clear():
    """Remove every snapshot."""
    from . import snapshot
    console.say('%d snapshots removed' % snapshot.clear())


# ---- cic shadow ----
@shadow_app.command('report')
def shadow_report(session: Annotated[str, typer.Argument(help='recorded session file (*.mirror)')],
                  json_out: Annotated[Optional[str], typer.Option('--json', help='also write the report as JSON here')] = None):
    """Decode a recorded session: car state, controller and ch2/ch4 traffic, the fake values it would replace."""
    import os
    from .features import shadow_bridge
    if not os.path.isfile(session):
        raise SystemExit('no session file %s' % session)
    raise typer.Exit(shadow_bridge.report_session(session, json_out or ''))


# ---- cic test ----
def _test_names() -> list[str]:
    from .tests import REGISTRY
    return list(REGISTRY)


@app.command()
def test(
    names: Annotated[Optional[list[str]], typer.Argument(help='tests to run (default: all that need no phone): ' + ', '.join(_test_names()))] = None,
    jobs: Annotated[int, typer.Option(help='tests at once')] = 4,
    phone: Annotated[bool, typer.Option('--phone', help='include the tests that need the phone (aa)')] = False,
    keep: Annotated[bool, typer.Option('--keep', help='keep the units of the tests')] = False,
    mode: Annotated[Optional[str], typer.Option(help='watchdog test mode: kill (default), suspend, idle, crash or late')] = None,
):
    """Run the acceptance tests.

    Boot tests first (they save the snapshots), then the rest in parallel. Results in var/runs/suite/<time>/.
    """
    from . import suite
    raise typer.Exit(suite.run(names or [], jobs, phone, keep, mode))


if __name__ == '__main__':
    app()
