# Setting up a car

**You run this, with the car in front of you. Agents and scripts do not.** `CLAUDE.md` is binding for every tool in this repository; the
sections below are a summary, not a replacement. If a step conflicts with it, stop.

Everything goes through one command group, `cic car`:

| command | what it does |
|---|---|
| `cic car install [APP...]` | looks at the unit and does what is missing: the platform first, then apps |
| `cic car uninstall [APP]` | removes an app, or without a name the platform |
| `cic car ssh` | only sshd, on the hard disk, until the next restart; no flash write |
| `cic car dump [DIR]` | reads the firmware the emulator needs ([firmware.md](firmware.md)); writes nothing on the unit |
| `cic car rescue [--check]` | removes the plugin over telnet when the HMI dies because of it |

`install` and `uninstall` take `--dry-run`: all checks and the plan, nothing is written to the unit. Every command takes `--target emu:NAME` for a running emulated
unit and says first which unit it talks to. The default is the car. None of them restarts the CIC.

Nothing in `car/` has run on a real car yet. Everything below is **proven in the emulator** (the rehearsal) and **untested on a car** unless
a logged on-car test says otherwise (`docs/research/LEDGER.md`).

## What the installer changes

One time, three small files in one new directory, `/mnt/EFS_RO/Hmi/data/ro/Plugins/APP/` (the shim: `CicApps.so`, `.xml`, `.manifest`), written
inside one short `mount -uw` window. Everything else lives on the HDD under `/mnt/hbuser`: the supervisor `cicsup`, its launcher `boot.sh`,
sshd and its entropy pools, and one app, the status app. After that, other apps are installed and removed over ssh with no flash write
and no mount.

At every boot the HMI loads the shim; the shim posts one callback; it starts the supervisor from the HDD, which
brings up sshd (once the unit's network is up) and the installed apps. A kill switch on the HDD (`touch /mnt/hbuser/cicapps/DISABLE`) stops
the supervisor; `apps/NAME/DISABLE` stops one app.

The status app (CD/Multimedia -> Apps -> Status) shows that state in the HMI: the versions, the supervisor and its uptime, sshd (or why
it is not running), the apps, the last supervisor log lines. Its page switches each other app on or off, uninstalls one, and sets the
master kill switch. Setting the master kill switch stops everything within about a second, the status app included; it can be cleared only
over telnet or FTP (`rm /mnt/hbuser/cicapps/DISABLE`), and the platform comes back at the next boot. It never removes the platform: that is
a flash write; its screen shows the commands instead. Details: `car/platform/README.md` "The status app". Proven in the emulator,
untested on a car.

## The gates (from CLAUDE.md)

| rule | meaning here |
|---|---|
| H1 | never write any `/dev/fs0*`. The installer does not. |
| H2 / G2 | `mount -uw /mnt/EFS_RO` only for the install window: create **one new directory** under `Plugins/` and files in it; never modify, replace or delete an existing EFS_RO file. |
| G2b | the shim may start the HDD supervisor at boot, under the conditions in CLAUDE.md section 1a (create() does almost nothing, one delayed spawn per HmiMain process, kill switch, the supervisor writes only under `/mnt/hbuser/cicapps`, `/mnt/hbuser/openssh`, `/dev/shmem`). `car/platform/audit_shim.py` checks the shim side of them on every build; the supervisor side is by review of `cicsup.c`. The status app writes outside its own directory (other apps' kill switches, `DISABLE`, an app removal through `app.sh`), all under `/mnt/hbuser/cicapps`: its write list is in `car/apps/status/status.c` and `car/platform/README.md` for that review. |
| H3, H6 | nothing in `/mnt/HBpersistence`; no `START_*` flags, `starter.cfg` edits or other boot persistence. The plugin directory (G2) and the supervisor it starts (G2b) are the exceptions. |
| H8 | you reboot, not the tools. |
| P1, P2, P4 | before G2 may be used, each is logged in `docs/research/LEDGER.md`: P1 the running HmiMain is the analysed image (the installer checks three 1 MiB windows read-only, `cicprobe asfnv`), P2 the plugin can be removed over telnet while the HMI fails (`car/installer/rescue.py`, proven in the emulator and by two measurements on the car), P4 this installer version passed its emulator rehearsal. P3 (one HMI failure observed and recovered) is recommended, not blocking. |

Per use of G2: you present, an explicit go-ahead for that action, a written test plan, stable power (engine running or a charger), and a
`CIC-CHANGES.md` entry afterwards (the installer prints it). The installer asks you to type `INSTALL` (`REMOVE` to uninstall) and `POWER`.

### How the installer meets G2, and where it does not yet

| G2 says | the installer today |
|---|---|
| back up the whole `Plugins/` tree **to your computer** over FTP, automatically, and refuse if that fails | `cic car install` and `cic car uninstall` first fetch every file to `private/backups/cic-<time>/` (FTP GET; read back and compared with the unit's listing) and stop if that fails. The same directory gets a record of what is ours on the hard disk (`unit.json`), copies of the apps' versions and settings (`hdd/`) and the report of the run (`report.txt`). `install.sh` and `uninstall.sh` refuse to open the window unless every live file matches your computer's copy in size and FNV-1a 64 and no other file is there (checked in the preflight and right before `mount -uw`). Proven in the emulator (rehearsal fault runs), untested on a car |
| the first car install is the shim with **only the status app** | `cic car install` brings nothing else. Other apps later with `cic car install NAME` (ssh, no flash): refused until the platform is installed and has started once |
| P4: the rehearsal "plus its fault runs" passed on that exact installer version | `cic test installer` (`rehearse.py full`) includes the backup fault runs (no receipt, a mismatching receipt, uninstall with the pre-install receipt) and the dropped session inside the window; the shim's fault runs are `cic test watchdog --mode crash` and `--mode late`. `cic car install` on the car refuses an installer id without a passed rehearsal recorded on this computer (`var/runs`) |
| P1: the running image is the analysed one | the preflight hashes HmiMain's text only; the framework libraries the shim depends on (`libAppFramework`, `libCoreFramework`) are not checked (review 2026-12-20, I4) |

A plugin is loaded on every boot. If the shim crashed HmiMain, the inferred path is a reset loop. Recovery is
`cic car rescue` on your computer (P2): start it, let the unit restart; it waits for telnet, logs in and removes the `APP`
directory in one G2 window. `cic car rescue --check` changes nothing and measures, across one restart that you make, how long after it the login works. The
time window inside such a loop is untested on a car. On this unit telnet starts about 41 s after power-on, 24 s after the HMI reports ready;
whether it starts when the HMI never gets that far is unknown. A crash of the shim's boot hook itself, right after loading, comes before
telnet and cannot be rescued this way (accepted, CLAUDE.md P2). In the emulator's watchdog model (a model result, not the car): a shim that crashes after registration (`cic test watchdog --mode
late`) gives a reset loop of about 75 s per boot, with the HMI menu up for a short time in each; one that crashes in `create()`
(`--mode crash`) leaves HmiMain dead without any reset, because the HMI never registered with the heartbeat watchdog.

## Connecting: the guard

All remote commands of the tools go through `car/tools/connect.py`. (Two exceptions, both fixed text in a telnet session that you started and answer yourself:
`install.sh`/`uninstall.sh` run by `cic car install`/`uninstall`, and the removal in `cic car rescue`.) Its guard fails closed: it sends only commands it can classify. It
refuses shell syntax that hides what runs (newlines, `$` expansion, backticks, `\`, subshells, braces, `if`/`for`/`while`/`case`/`!`,
here-documents, variable assignments), wrappers and interpreters (`env`, `exec`, `nohup`, `on`, `nice`, `time`, `xargs`, `eval`, `awk`,
`sed`, `perl`), unknown programs, `find` with an action, and any write whose destination it cannot resolve to one absolute path. Among
what it can classify it refuses what CLAUDE.md prohibits: flash tools, any `mount` with arguments, writes to `/dev/fs0*` or any raw
device, writes, moves or links in EFS_RO, HBpersistence, equalizing and logistics, signals to system processes, power commands, the
section 5 halt-trigger words outside the documented read forms (`cat /dev/fs0pN`, `cp /dev/fs0pN /mnt/hbuser/<file>`), and the G2
installer other than `--dry-run`. `ksh -c '...'` is checked as a command in its own right. It is read-only unless `--allow-write` is given,
and `--gate G1` lifts exactly `slay -h/-u HmiMain`. One known gap is accepted: `kill <numeric pid>` is sent with a warning, because the
guard cannot tell which process the number is (check `/usr/bin/pidin` first). `cic test guard-offline` runs every known bypass and every
command the project's own tools send against it.

```sh
cp car/tools/cic.env.example car/tools/cic.env     # fill in; gitignored, never print it
.venv/bin/python car/tools/connect.py info          # link check, no login
.venv/bin/python car/tools/connect.py run "/bin/ls /mnt/hbuser"
.venv/bin/python car/tools/connect.py --dry-run run "cp /x /dev/fs0p3"   # prints REFUSED, sends nothing
```

The unit is at 169.254.199.99 over the OBD-to-ENET cable. `CIC_TARGET` selects the target of every car tool: unset or `car` is the car;
`emu` or `emu:NAME` is a running emulated unit through its 127.0.0.1 forwards, with the emulator-only login. The same scripts therefore
run unchanged against both.

## Coding only

Reading and changing the coding needs none of the installation below: see [coding.md](coding.md).

## Rehearse on the emulator first

```sh
.venv/bin/cic image build                # once
.venv/bin/cic test installer
```

Three sessions of one fresh unit, each with its own guard report, driven with the same `cic car` commands: the backup to your computer and the base install with the status app
(including the refused installs without a matching backup and a telnet session dropped inside the G2 window, which the installer's trap
closes), apps over ssh (`cic car install aa`, Open from the HMI, change a setting, kill the app and watch the restore hook, `cic car uninstall aa`;
no flash window at all), base uninstall (refused with the pre-install backup, then with a fresh one). Results are in
`var/runs/suite/<time>/installer/`, with the installer id (P4). The shim's fault runs: `cic test watchdog --mode crash`, `--mode late`. `cic test guard` checks that the guard and the
tripwire catch every H1-H8 action in the emulator.

## On the car

Prerequisites: P1, P2 and P4 logged, coding `REMOTE_HMI` active (HmiMain loads non-PIM plugins only then; you code it yourself),
stable power, a built platform and status app. The sequence below is the plan for the first install; none of it has run on a car.

```sh
sh car/installer/build.sh                           # SDK container: CicApps.so, cicsup, cicprobe (+ audits)
sh car/apps/status/build.sh                         # the status app
sh car/installer/build-sshd.sh                      # sshd, once
cic car install --dry-run --profile f13-us          # offline: the plan, and what can be checked without the unit
cic car install --dry-run                           # reads the car, writes nothing: read the plan and the checks
cic car install                                     # the install
```

`cic car install`:

1. reads the unit and saves the snapshot (table above);
2. shows every file it writes, and where, and its checks; a `NO` ends it, nothing is changed. The check of the running HMI (P1), of the free space and of
   EFS_RO need the unit's own help: `install.sh` makes them before it asks you anything;
3. asks you to type `yes`, then uploads to `/mnt/hbuser/cicapps-stage` (hard disk only). What the unit has of sshd, its host key and `authorized_keys` is
   kept; what is missing comes along (your ssh key: `CIC_SSH_KEY` in `car/tools/cic.env`, else `car/tools/cic_client_ed25519`, made when there is none);
4. runs `install.sh` in a telnet session and shows its output. You type `INSTALL` and `POWER` when it asks. If the connection drops inside the flash window the
   unit undoes the write itself; run `cic car install --dry-run` to see what is there before you restart anything;
5. writes `report.txt` next to the snapshot. Its last part is the entry for `CIC-CHANGES.md`: copy it there (CLAUDE.md section 9).

Restart the CIC yourself, and measure from power-on to the telnet login and to the plugin load (G2). The supervisor starts with the HMI and
sshd follows once the network is up. In the HMI, CD/Multimedia -> Apps is the status app's page, and Open shows its screen.
`ksh /mnt/hbuser/cicapps-stage/verify.sh` in a shell on the unit shows the same in detail.

Only after this install has survived a full boot: other apps. `cic car install` without a name then lists them, `cic car install NAME` installs or updates one
([native-apps.md](native-apps.md)). An app built for another version of the platform's shared memory is refused.

**Another version of the platform.** `cic car install` compares the unit with what is built here. Changed files on the hard disk are replaced
without a flash write and without a rehearsal; the apps stay as they are, update them afterwards with `cic car install NAME`. With a changed plugin it updates everything in one go: you type `UPDATE` and `POWER` once; our old plugin directory is removed
from the flash and the new one written (two short windows), then the platform and every installed app are brought to this version. The apps' settings and
switches stay. Then restart the CIC once. If it stops between the two, the HMI starts as without the platform: run `cic car install` again.

Each boot consumes one entropy pool (the unit has no random source). `cic car ssh` shows how many are left and brings new ones when they are low.

## ssh without the installer

`cic car ssh` puts sshd, its configuration, a host key, your public key and a one-use entropy file on the hard disk over FTP and starts sshd over telnet
(`car/tools/SSH-HANDOFF.md`, proven on the car 2026-12-16; this command itself is untested on a car). No flash write, no boot hook: after a restart sshd is gone, run it again. Files that are
there already are kept.

## Without a cable: E-series

E-series cars have only D-CAN at the OBD port, no Ethernet: no FTP, no telnet, so `cic car` does not reach them. There the CIC runs the
installer from a USB stick. A clone is enough, no SDK and no Docker: the compiled files ship in `car/prebuilt.tar.gz`.

```sh
git clone https://github.com/isaacrivas10/bmw-cic-emulator && cd bmw-cic-emulator
python3 -m venv .venv && .venv/bin/pip install -e .
.venv/bin/cic usb uninstall /Volumes/STICK2 --accept-fs0p5-write           # first the way back: the removal stick
.venv/bin/cic usb install /Volumes/STICK1 car hud --accept-fs0p5-write     # the platform, then the Car and HUD apps
```

Both take a FAT32 stick or a file name ending in `.zip`. `README.txt` on each stick says what to do in the car: put it into the USB port in the glovebox
once the CIC has been running for a minute, wait, read `RESULT.TXT`. The install takes two rounds: the platform with the status app, a restart by you, then the
same stick again for the other apps, which it installs only when the platform came up. `install.sh` and its checks are the same as over the cable.

What is different from the cable:

- **Backup:** the `Plugins/` tree goes to the stick (`CICAPPS/BACKUP-1`), compared file by file, and must match the unit right before the flash is written.
- **Go-ahead:** there is no keyboard. Plugging the stick in is the go-ahead.
- **Flash:** besides our three files, the car itself stores each stick's script in `/mnt/HBpersistence/copie_scr.sh` (`car/usb/README.md`).
- **Rescue:** the removal stick instead of `cic car rescue`. BMW's launcher starts with telnet (one second before it in the log of 2026-12-22) and ignores a stick in its
  first 10 s. It does not need the HMI: in the emulator the plugin goes with a dead and with a frozen HMI (`cic test rescue-crash-stick rescue-freeze-stick`).
  If the CIC restarts before that time at every start, neither telnet nor a stick helps.
- **No sshd**, and no apps that hold a private key (Android Auto).

Proven in the emulator with BMW's own launcher and a FAT stick, on the software of an F13 and of an E60; untested on a car.

## Uninstall

`cic car uninstall` (first with `--dry-run`) takes a fresh snapshot, then runs `uninstall.sh`, which checks the backup, sets the kill switch, removes the `APP`
plugin directory in one G2 window and removes the platform and every app from the hard disk. You type `REMOVE` and `POWER`, and restart the CIC yourself.
`/mnt/hbuser/openssh` stays. One app alone: `cic car uninstall NAME` or the status app's page, no flash.

Details: `car/installer/README.md`, `car/platform/README.md`, `car/tools/README-connect.md`; the rehearsal history is in
`docs/research/INSTALLER-WORKLOG.md`.
