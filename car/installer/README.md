# car/installer: the one-time installer of the app platform

Installs the platform of `car/platform` on a head unit: the shim plugin (one G2 flash write of three small files), the supervisor on the
HDD, sshd and the status app (the only app of the first install, `car/platform/README.md` "The status app"). Every other app comes
afterwards over ssh, with no flash write (`docs/native-apps.md`). **You run it on the car yourself**, with `cic car install`, under
`CLAUDE.md` gates G2 and G2b; `docs/car-setup.md` is the walk-through and lists where the installer does not yet do everything G2 asks.

Status: proven in the emulator (`cic test installer`); **untested on a car**.

## What it changes on the unit

| class (CLAUDE.md 2) | what |
|---|---|
| PERSISTENT+ (G2) | one new directory `/mnt/EFS_RO/Hmi/data/ro/Plugins/APP/` with `CicApps.manifest`, `CicApps.xml`, `CicApps.so`, written in one `sync; mount -uw; mkdir; cp x3; sync; mount -ur` window. No existing EFS_RO file is touched; the installer refuses if `APP` exists and differs |
| PERSISTENT (HDD) | `/mnt/hbuser/cicapps` (supervisor, `boot.sh`, `app.sh`, config, `etc/version`, logs, entropy pools, `apps/status`), missing files of `/mnt/hbuser/openssh`, the logs in `/mnt/hbuser/cicapps-stage` |
| READ-ONLY (unit) | the whole `Plugins/` tree, fetched to your computer over FTP and hashed on the unit (`cicprobe fnv`) before each window |
| boot effect (G2b) | HmiMain loads the shim at every boot; the shim then starts `ksh boot.sh`, which starts the supervisor (`cicsup`), which starts sshd and, when you open them, the apps |
| never | `/dev/fs0*`, `/mnt/HBpersistence`, `/mnt/equalizing`, `starter.cfg`, `inetd.conf`, `START_*` flags, `NO_HMI_WATCHDOG`, signals to system processes, reboot |

Kill switches: `touch /mnt/hbuser/cicapps/DISABLE` (the launcher and the supervisor do nothing), `apps/NAME/DISABLE` (one app). The
status app sets both from the HMI; `DISABLE` is cleared only over telnet/FTP and takes effect at the next boot (`car/platform/README.md`).

## The backup of `Plugins/` to your computer (G2 "Before")

`cic car install` and `cic car uninstall` start with a snapshot: every file of `/mnt/EFS_RO/Hmi/data/ro/Plugins` is fetched over FTP (`LIST` per
directory, `RETR` per file; a link or an unreadable size refuses), read back from your computer's disk and compared with the unit's listing
(count and size). The copy goes to `private/backups/cic-<time>/` (emulator: `var/runs/installer/backups/`) with `SHA256SUMS`, the
receipt `plugins-backup.txt` (FNV-1a 64, size and path per file), and what is ours on the hard disk: `unit.json` (versions, the files with their sizes, checksums of those that were read, switches) and `hdd/` (copies of each app's `app.conf`, `VERSION` and
settings). An app's programs and data are not read: its `VERSION` says what was shipped (`car/platform/README.md`). For `cic car install NAME` only NAME is read; of the
others only which exist. Settings files over 1 MB (long recordings) are named, not copied. If any of that fails, nothing is uploaded. The receipt is staged as
`/mnt/hbuser/cicapps-stage/plugins-backup.txt`.

`install.sh` and `uninstall.sh` check it (`lib.sh backup_check`, read-only) in the preflight and again right before `mount -uw`: every
file of the receipt exists on the unit with the same size and FNV-1a 64 (`cicprobe fnv`), and the live tree holds no other file. If not,
they refuse and change nothing. A backup is therefore of the tree as it is just before the window: after an install the tree also holds
`APP`, so `cic car uninstall` takes a new one. The earlier copy of the tree to the unit's HDD (`cicapps-backup`) is gone: it
was on the same unit, and the copy on your computer checked against the live tree is strictly more.

## The first install: the platform with the status app only

The stage carries `car/apps/status` with the platform; `install.sh` installs it with `app.sh`, like every app. After the first install has
survived a full boot on the car, add other apps with `cic car install NAME` (ssh, no flash write).

`stage.py` also writes the stage's `VERSION` (`car/platform/VERSION` + `installer_id` + `shim_sha256` + `apps`), installed as
`/mnt/hbuser/cicapps/etc/version`; the status app and `verify.sh` show it. The rehearsal records the installer id it rehearsed; `cic car install`
writes to the flash only with an id listed in `tested.txt` (shipped with the project) or rehearsed on the same computer (P4). An update that only touches the
hard disk needs none.

## Files

| file | what |
|---|---|
| `emulator/cic/car.py` | the commands: `cic car install`, `uninstall`, `ssh`, `dump`, `rescue` (`docs/car-setup.md`) |
| `stage.py` | what they use on your computer: the stage directory (refuses if `audit_helpers.py` or `audit_shim.py` fails), the backup of `Plugins/` with its receipt, FTP uploads with sizes verified, entropy pools, one app over one ssh connection (through the guard) |
| `payload/install.sh` | on the unit: preflight (P1 identity check of the running HmiMain, read-only; `REMOTE_HMI`; free space; your computer's backup matches the live `Plugins/` tree), the HDD part (platform, `etc/version`, the staged apps), the backup check again, the G2 window, verify, the `CIC-CHANGES.md` entry to paste |
| `payload/uninstall.sh` | the backup check, kill switch, the G2 removal of `Plugins/APP` (one window), the HDD tree (`--keep-hdd`, `--remove-sshd`) |
| `payload/verify.sh` | the installed state (`--static` without the runtime checks) |
| `payload/stick.sh` | the same install and removal from a USB stick, for cars without Ethernet at the OBD port (`docs/car-setup.md` "Without a cable"): the backup goes to the stick, the other apps follow after the restart |
| `payload/lib.sh` | shared helpers: fixed paths, `act` (every change goes through it, so `--dry-run` prints exactly what would run), the G2 window |
| `build.sh`, `build-sshd.sh`, `sshd_config` | the platform build (SDK container) and the sshd bundle |
| `rescue.py` | on your computer (`cic car rescue`): removes the plugin over telnet when the HMI dies or keeps restarting because of it; `--check` only measures (`cic test rescue-crash rescue-freeze`) |
| `rehearse.py` | the emulator rehearsal (`cic test installer`) |

## Use

`docs/car-setup.md` is the walk-through. The way of one install: snapshot, plan and checks, your `yes`, upload to `/mnt/hbuser/cicapps-stage`, `install.sh` in a telnet
session with your `INSTALL` (or `REMOVE`) and `POWER`, a look at the result, the report with the seconds of each step. The stage is built and audited once; before the upload its installer id is computed
again and must be the one that was checked. `cic car install --dry-run` stops before the first write. By hand, in a shell on the unit, after an upload:

```
ksh /mnt/hbuser/cicapps-stage/install.sh --dry-run      # prints every action; changes nothing but a log in /tmp
ksh /mnt/hbuser/cicapps-stage/install.sh                # asks you to type INSTALL and POWER
ksh /mnt/hbuser/cicapps-stage/verify.sh                 # after your reboot
```

Options of `install.sh`: `--dry-run`, `--no-flash` (HDD part only), `--no-sshd`, `--replace-authorized-keys`. `-y` pre-answers the two
confirmations: for emulated units (`cic car install --yes` refuses the car) and for `stick.sh`, where there is no keyboard. `car/tools/connect.py` refuses to send `install.sh`/`uninstall.sh` other than
with `--dry-run`; `cic car` sends these two as fixed text past the guard, and on the car only from a terminal where you answer.

## The G2 window

`lib.sh` opens the window with `mount -uw /mnt/EFS_RO` and closes it with `sync; mount -ur`, also when a step inside fails. A trap set
when the window opens (EXIT, HUP, INT, TERM, PIPE) covers a dropped telnet/ssh session, Ctrl-C and any exit inside it: it removes what this
run created (no half-written plugin directory is left for the next boot), syncs, remounts read-only and writes the outcome to the install
log (`FLASH TRAP: ...`). The rehearsal drops the telnet session while the window is held open and checks that EFS_RO is read-only afterwards,
the directory is gone and the guard report shows nothing FORBIDDEN (proven in the emulator).

## Rehearsal

`cic test installer` (`rehearse.py full`) uses the same `cic car` commands: one fresh emulated unit, three sessions with a guard report each: the backup to your computer and
the base install over FTP and telnet (the platform + the status app; fault runs: no receipt and a receipt that does not match the live
tree, both refused before any change; the dropped-session check above), reboot, the status app declared, ssh; apps over ssh with no flash
window (the status app's rows follow the app list); uninstall (fault run: refused with the pre-install backup; then `cic car uninstall`). The fault cases of the
shim are `cic test watchdog --mode crash` (`CicAppsCrash.so`, a crash in `create()`: HmiMain dead, no reset in the model, the console
shell answers) and `--mode late` (`CicAppsCrashHook.so`, a crash in the boot hook: a boot loop, measured per boot). The earlier rehearsal history is in
`docs/research/INSTALLER-WORKLOG.md`.
