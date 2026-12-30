# Development

## Layout

```
emulator/
  cic/             the `cic` Python package (Typer): cli, car (`cic car`), console (Rich output), session, unit, snapshot, guard, control socket, keys, screen, suite
    features/        apps (the --enable-apps payload), aa (native AA host side), shadow, watchdog
    tests/           acceptance tests, plus negtest.py (the guard negative test)
  qemu/            build.sh and patches/ (QEMU 11.1.4 + numbered patches), tests/ of the patches
  guest/           code that runs inside the emulated CIC: boot/ (cic.sh, the one boot script), drivers/, fakes/, startup/, tools/, unit/
  image/           mkifs.py (a clean-room QNX 6.3 image builder), mk-cic-spec.py, mkimg-*.sh, base/ specs
  aahost/          Mac side of native AA: phone relay, video sink, car video model
  combox.py        the Combox's own software in an emulator of its own, beside the CIC (`docs/research/COMBOX-EMULATION.md`)
  paths.py/.sh     every location, from one root; cic.toml developer tuning; build.sh
car/
  installer/       stage.py (the Mac side of `cic car`), payload/ (install, uninstall, verify on the unit), rehearse.py, build-sshd.sh
  platform/        the shim, the supervisor, app.sh, cicprobe, car-symbols/ (the car's exported symbols the shim is checked against)
  apps/            aa/ (native Android Auto), doom/, example/
  tools/           connect.py (the guard), cictarget.py, ftp-put.py, ssh-deploy.sh, mirror/ (read-only car tap)
  usb/             the USB dump stick: dump.sh (readable source), encode.py, README, history/
firmware/          profiles/, tools/, local/ (yours)
sdk/               the cross-build container
tests/             test_shadow.py (unittest)
docs/              user documents; research/ = findings
archive/           kept, not shipped
```

Rules of the tree: product code (`emulator/`, `car/`, `firmware/`) never reads from `archive/` or `docs/research/`; locations come from
`emulator/paths.py` (Python) or `emulator/paths.sh` (sh), not from `../..`; generated state goes under `var/` (override with `CIC_VAR`).

## Tests

```sh
cic test                      # everything that needs no phone, boot tests first; --jobs N, --keep
cic test accept nav           # chosen tests
cic test watchdog --mode idle # watchdog modes: kill (default), suspend, idle, crash, late
cic test aa --phone           # the phone test (needs an Android phone with the head-unit server reachable on adb forward 5277)
```

| test | checks |
|---|---|
| `boot`, `boot-installer`, `boot-apps` | cold boots of the three configurations: HMI up, input, snapshot saved, watchdog armed; boot-apps: the platform came up, every app declared, settings published without starting anything, sshd answers |
| `accept` | menu, one-row rotation, press, BACK, HmiMain alive |
| `nav`, `settings`, `displayoff`, `input` | navigation start screen, brightness setting kept, control display off, MOST-path input |
| `rescue-crash`, `rescue-freeze` | `car/installer/rescue.py` removes a plugin over telnet that kills the HMI while loading, or whose HMI is frozen; then the HMI is back |
| `watchdog` | `kill`/`suspend`: a dead or hung HmiMain triggers the modelled reset chain once; `idle`: no false reset in 10 minutes; `crash`: the shim's fault build that crashes in `create()` leaves HmiMain dead and, in this model, resets nothing (the console shell answers); `late`: the build that crashes in the boot hook gives a boot loop, measured per boot (neither is in the default run) |
| `shadow`, `shadow-offline` | replay of recorded car data (shadow mode); the bridge's selftest and the receive-only unit tests (no emulator) |
| `aa-route`, `aa-conf`, `aa-ui` | the route module, naa.conf handling, the settings page (also before the first Open) |
| `apps` | every app installed: settings before Open, uninstall/install, list, open, setting, kill, uninstall |
| `apps-start` | `start=boot` (background start, Off/On, restarts, giving up) and `can_open_itself` (refusals, opening from HMI pages), bad app.conf lines |
| `sound` | a tone through the car's own sound programs (`libasound`, `io-audio`, its FPGA driver) into the emulated sound hardware: heard at the right pitch and level while navigation has its connection to the speakers, silent without |
| `combox` | the Combox beside the CIC, with the simulated phone and only the controller: Bluetooth on, pairing with the passkey, a call taken and ended, a number dialled, also from the phone book, Redial and Received calls, its music played and heard, also between calls; from a cold start. Needs Bumble, `pip install -e '.[combox]'` (skipped without). The other tests run without a Combox |
| `doom` | Doom from Apps: it renders, takes keys, MENU and kill give the HMI back |
| `usb` | the encoder reproduces the stick script the car ran; `cic usb prepare/zip/import`; the dump script's read-only shape; needs.txt and carfs.map agree; an import's inputs and image equal the reference profile's (no emulator) |
| `firmware-import` | `cic car dump` of an emulated unit over ssh and FTP: pulled flash equals the unit's, the emulator's device names, the guard still refuses writes; then `cic firmware import DIR` offline |
| `import-boot` | a profile imported from a stick-shaped dump cold-boots to HMI-ready, then restores from its snapshot |
| `installer` | what a flash write can break, about 4 minutes, two units at the same time, with the user's own `cic car` commands: refusals, a session dropped while the flash is open; install, restart, uninstall. A pass is recorded in `car/installer/tested.txt` |
| `recovery` | `cic run --recovery` with the dump in `private/dumps`: what the boot loader would start for whole and damaged flash contents; BMW's recovery system, telnet, a stick's script, the FPGA tag put back (wake-up reason 10) or not (1), restarts |
| `guard` | every H1-H8 action is refused by `connect.py` (except the accepted numeric `kill <pid>` gap, an expected failure) and tripped in the emulator |
| `guard-offline` | `car/tools/test_guard.py` (every known guard bypass refused, every command of the project's tools allowed) and `test_connect_ssh.py` (no emulator) |
| `audits` | the static audits of the built car binaries: no SH-4 helper with a non-standard convention imported (`audit_helpers.py`), the shim (`audit_shim.py`), the route module, the mirror tap (no emulator) |

Tests use only public interfaces: `cic run`, the control socket, the unit's forwarded ports and the guard report. A test restores the boot
snapshot of its configuration unless it measures boot behaviour. The three hidden `cic run` options (`--ephemeral`, `--out`, `--image`) exist
for the tests only.

`cic test` exits 0 when every check passed or failed only as a declared, accepted gap (`EXPECTED_FAIL` in `emulator/cic/suite.py`, today
the guard's numeric `kill <pid>`); it prints those at the end. Any other failure fails the run.

The car builds (`car/platform/build.sh`, `car/apps/aa/build.sh`) end with their audits and fail if one does; `cic car install` refuses to
stage a shim whose audit fails. Run singly:

```sh
python3 -m unittest tests.test_shadow        # shadow mode's receive-only transports (also part of `cic test shadow-offline`)
python3 car/tools/test_guard.py              # the guard's bypass and legitimate-flow tests (also `cic test guard-offline`)
python3 car/tools/test_connect_ssh.py        # the guard's ssh transport
python3 car/platform/audit_helpers.py        # no non-standard SH-4 helper imported by any car binary
python3 car/platform/audit_shim.py           # static audit of the car build of the shim
python3 car/apps/aa/audit_route.py           # static audit of the route module
python3 car/tools/mirror/audit_p_mirror.py   # the mirror tap is receive-only
```

## QEMU patches

`emulator/qemu/patches/NNNN-*.patch` apply in order to the pinned upstream release (`patch -p1`, no fuzz) in `var/qemu/src`. Add a patch as the
next number, describe it in `patches/README.md`, run `cic qemu build`. Changing a patch changes the QEMU stamp, which invalidates snapshots by
itself.

## Guest code

Everything under `emulator/guest/` is cross-built in the SDK container (`sh <dir>/build.sh`; `emulator/build.sh` builds all of it) and
packed into the boot image by `emulator/image/mkimg-*.sh`. There is one guest boot script, `guest/boot/cic.sh`, parameterised by environment
variables that `cic run` types in (`CIC_UNIT`, `CIC_APPS`, `CIC_APPS_ID`, ...). It aborts if `/dev/fs0p0` exists: the emulator never has the car's
flash devices. Add a fake by writing a resource manager under `guest/fakes/<name>/`, listing it in `build.sh` and the base spec.

## Style

- No legacy code paths. When something is superseded it is replaced outright: no compatibility flags or toggles.
- Comments say what the code does and why, briefly. No run tags, dates or agent histories in code; evidence belongs in `docs/research/`.
- Car-side and guest-side Python (`stage.py`, the guard) stays stdlib-only. The `cic` package uses Typer and Rich only.
- `cic car` shows everything through `emulator/cic/console.py` (no `print`): text is never read as Rich markup, and output that is not a terminal is plain,
  unwrapped, one line per fact. The other commands still print directly.
- Every claim about the car is labelled proven (from a file or a logged test), inferred or untested. A prior claim found wrong gets a correction
  appended, not a silent rewrite.
- Anything that persists on a car is classified first (CLAUDE.md section 2) and logged in `CIC-CHANGES.md`.

## Where research lives

`docs/research/INDEX.md` routes to the findings: boot chain, the HMI's IPC and plugin framework, the MOST/MTP protocol, Android Auto, input
ownership, the dump review. Treat them as hypotheses to re-check against a dump. Component design notes stay beside their component
(`car/apps/aa/notes/`, `car/tools/mirror/notes/`, `car/installer/README.md`).
