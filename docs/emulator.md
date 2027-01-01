# The emulator

`cic` is the one command. `cic --help` lists the groups; each has its own `--help`.

## Running a unit

A **unit** is an emulated car: a profile (which firmware, coding, flash and disk layout) plus its state in `var/units/<name>/`.

```sh
cic run [UNIT]                    # the stock car: default unit car, created from --profile (default f13-us) when new
cic run lab --headless --fresh    # no window; --fresh wipes the unit to its factory state first
cic run --enable-apps             # the app platform: Apps entry, supervisor, sshd and every app of car/apps (aa, doom, example)
cic run --shadow car              # shadow mode, see below
cic run --recovery DUMP           # BMW's recovery (programming) system instead of the normal one, see below
```

Without `--enable-apps` the unit is the car's firmware only: telnet and FTP as on the car, no platform, no supervisor, no sshd, no
apps. `--enable-apps` boots `cic-apps.ifs` (the unit image plus the platform shim underneath the unit's EFS_RO flash: the flash itself
is not written) and attaches a payload disk that `/etc/cic.sh` unpacks into the unit's `/mnt/hbuser` as the installer leaves a car:
`cicapps/` (supervisor, `app.sh`, every app from its `files.txt`), `openssh/` and one-use entropy pools. An app's `keep=` files
(its settings) are only written where the unit has none, so settings stay across runs. An app's `install.sh` runs after the unpacking (`APPS-ENTRY NAME` on the console). sshd accepts the emulator key
`var/emu-keys/client_ed25519` and your `~/.ssh/id_ed25519.pub`; the banner prints the `ssh` command, and `CIC_TARGET=emu[:UNIT]` car
tools use the same key. A unit's first boot (its factory boot) runs without `--enable-apps`.

| option | meaning |
|---|---|
| `--profile NAME` | profile of a new unit |
| `--headless` | no window; control with `cic ctl` |
| `--enable-apps` | the app platform, every app and sshd (above); `--aa-conf FILE` applies naa.conf lines to the `aa` app at this boot |
| `--shadow car\|SRC[,SRC..]` | shadow mode: your car live (read only), or recorded sources; with `--enable-apps` also the engine, for the apps |
| `--fresh` | wipe the unit first |
| `--snapshot auto\|off\|refresh` | use, ignore, or re-create the boot snapshot |
| `--watchdog car\|off` | the HMI watchdog model (below) |
| `--recovery DUMP` | the recovery system (below), with `--stick DIR` and `--wake-reason N` |

Developer tuning (boot delays, key timing, ports, watchdog periods) is in `emulator/cic.toml`; any value can be set for one run as
`CIC_<SECTION>_<KEY>`, for example `CIC_BOOT_NETDELAY=20`.

## Units

```sh
cic unit list                  # name, profile, ports, running or not
cic unit create NAME [--profile P]
cic unit info NAME             # profile, state directory, forwarded ports, last guard report
cic unit reset NAME            # back to the factory state
cic unit delete NAME
```

A unit keeps: the emulated flash (EFS_RO, equalizing, HBpersistence, logistics: copies of the dump's partitions), an 80 GB sparse HDD with the
car's six partitions, and the settings the HMI hands to devices outside the head unit. Tests use throwaway units in `var/eph/`.

Every session writes a **guard report**: the flash copies are compared with their start-of-session state, and a guest tripwire watches
`mount -uw` windows of EFS_RO and writes to the coding store. A change to equalizing, HBpersistence or logistics, or to an existing EFS_RO file,
is reported as FORBIDDEN; a new plugin directory inside a `mount -uw` window is ALLOWED. This is how installer rehearsals are judged.

## Controlling a running unit

`cic ctl [--unit NAME] ...` talks to the unit's control socket (`var/ctl/`):

`key NAMES [--hold S]` (enter MENU BACK OPTION RADIO CD NAV TEL up right down left) · `rot N` · `shot [NAME]` · `sh COMMAND` (guest shell) ·
`logs [console|mtp|aa|apps] [-n N]` · `wait-line PATTERN` · `wait-quiet` · `inj LINE` (a fake-mtp line, for example `rot 1` or `click`) ·
`phone [ring NUMBER | hangup | play [FILE] | pause]` (the simulated phone behind the Combox; alone it shows what the phone has seen last) ·
`reset` (IOC reset; disks keep their state) · `status` · `quit`.

## Snapshots

A snapshot is the whole emulated machine (CPU, RAM, devices) plus the unit's disk files at the moment the HMI is ready. `cic test` and a pristine unit (new, or
`--fresh`) restore it instead of cold-booting; a unit that has booted before always cold-boots, because a snapshot cannot stand in for
its own disks. The key is a hash of everything that changes what the guest sees (QEMU binary, image,
QEMU arguments, profile and flash dumps, the factory HDD, the `--enable-apps` payload, the tool's own sources), so the stock car and
`--enable-apps` keep separate snapshots, so a stale snapshot is never used. `cic snapshot list|prune|clear` manage the store in `var/snapshots/`.

## The HMI watchdog

On the car, `CicHighEceUsa*` expects a heartbeat from HmiMain and resets the unit when it stops. `fake-mtp -W` plays that chain (`--watchdog car`,
the default): a hung HmiMain (`slay -h` in the guest) resets the unit 60-90 s later, a dead one at once; the reset is `CIC-IOC-RESET` on the
console and a QMP `system_reset`, then the normal bring-up runs again. An HmiMain that dies before it has registered with the watchdog
(a plugin crashing in `create()`) resets nothing in this model. On the real unit this chain is inferred from the firmware; no on-car
watchdog test has been logged (untested). `--watchdog off` runs without the model; the car's own `NO_HMI_WATCHDOG` flag is modelled by
creating `/dev/shmem/NO_HMI_WATCHDOG` in the guest (`fake-mtp -N`; the former `--no-hmi-watchdog`).

## The recovery system

`cic run --recovery DUMP [--stick DIR] [--wake-reason N]` starts BMW's recovery system, the one the unit falls back to when the FPGA tag is gone
(`docs/research/BOOT-CHAIN.md`). DUMP is a dump of the whole flash: a folder with `fs0p0.img` .. `fs0p7.img`, or one 128 MiB file of `/dev/fs0`.
It is only read. There is no HMI and no picture: use telnet, the console, or `cic ctl sh`, `logs`, `wait-line`, `reset`, `status`, `quit`.

- **Flash:** an emulated chip that is erased and written like the real one, by the car's own `devf-generic`. Its content is
  `var/units/<name>/recovery-flash.img` and stays between runs, half written states included; `--fresh` starts over. The run clears the FPGA tag when
  the flash would start the normal system. The unit's normal flash windows are not touched, but its hard disk is the same one.
- **What starts next:** the boot loader itself does not run. At every restart the tool decides as it does and prints the result. If the normal system
  is next, the run ends: it cannot be started from this flash copy.
- **USB stick:** a copy of DIR as a FAT disk, plugged in 12 s after the system is up, because BMW's launcher ignores a stick in its first 10 s.
  DIR itself is not written: the stick as the unit left it is in `stick/` of the run's output directory (`var/runs/run/<time>/`) after the run.
- **Wake-up reason:** which one a car reports after a restart is **unknown**. With 5, 10 (default) or 42 BMW's code checks the installed software at once
  and puts a cleared tag back; with any other it does not.
- Real: kernel, boot script, flash driver, `Bootloader`, USB, telnet and script launcher from the dump's `fs0p4`. Faked by `fake-recboard`: the IOC
  channels, MOST and the board's registers; the EEPROM values are made up. **What works here is not proven on a car.**

## What is real, what is faked

Real (from your dump, unmodified): the root image's kernel and libraries, HmiMain and the HMI's data, the layer manager, the car's
ksh/inetd/ftpd/telnetd/io-net, and the EFS_RO tools.

Replaced, because the hardware or the other control units are absent:

| faked | by | notes |
|---|---|---|
| CPU/board | patched QEMU `r2d` machine with `-cpu sh7785` | SH7785 interrupt controller, timers, serial; a second RAM bank; migration for snapshots |
| display | QEMU SM501 model plus the guest driver `devg-qsm501` | host layer compositor, video overlay, car video chain model (deinterlace, capture) |
| iDrive controller (ch4) | `fake-ch4` | keys arrive on a serial channel from the window or `cic ctl`; a recording can be replayed |
| MOST/MTP side (other control units) | `fake-mtp` | startup queue, rule files for devices outside the unit (settings values), heartbeat watchdog, an inject file; the CIC's own phone book, from the contacts of the Combox |
| the car's clock (instrument cluster) | QEMU (patch 0050), `fake-mtp`, `fake-mlb` | the computer's local time and date, for the CIC and the Combox; `--:--` on the CIC means that QEMU was built before this patch: `cic qemu build` |
| OTF trace agent | `fake-otf` | accepts and logs trace writes |
| coding store | `fake-eeprom` | serves `/dev/eeprom/Coding/...` from files generated from the profile's coding; writes are dropped and logged |
| video capture | `devg-qsm501` | the I2C and capture functions the car's own `dev-videoctrl` calls; its video decoder chip is a register stand-in |
| sound hardware (SH7785 DMA, FPGA channels) | QEMU (patch 0043) | the car's own `io-audio` and driver run on it; heard on the system's default output (`[sound] output` in `cic.toml`; silent with `--headless`). Navigation speech, speech output, and the Bluetooth music of the Combox, each at its volume ([SOUND.md](research/SOUND.md)) |
| video DSP (DM642) | `fake-dspipc` | `/dev/dspipc/dm642.0` as the car's `libdspipc.so` uses it, with the chip's picture size limit; decoding is done on the Mac |
| video displayable | `fake-root` | registers displayable 28, as `CicHighEceUsaRoot` does |
| phone on USB | QEMU `usb-android` | a phone with the Android Open Accessory switch, plugged in while the `adb forward` exists; the car's `io-usb` drives it |
| flash | two QEMU NV windows under `devf-ram` | byte copies of the dump's flash partitions; the emulator never has `/dev/fs0*` (the guest script aborts if it exists) |
| HDD | IDE disk image | the six qnx6 partitions, formatted on a unit's first boot |
| NIC | SMC91C111 with host forwards | ftp, ssh, telnet and the 7331 trace port on 127.0.0.1 |
| coding | synthetic best-evidence US coding | not read from the car; REMOTE_HMI active so that plugins load |

## Features

- **Apps** (`--enable-apps`): the platform and its apps, see [native-apps.md](native-apps.md). Native Android Auto (`aa`) runs the
  car's files: its USB traffic goes through the emulated phone and a relay on the Mac to the phone's head-unit server
  (`adb forward tcp:5277 tcp:5277`), and what it feeds the video DSP is decoded on the Mac. Doom (`doom`) needs your own WAD.
- **Shadow mode** (`--shadow`): real or recorded CIC bus data fed into the emulator, read-only toward the car. `cic run --shadow SRC`
  replays recordings (session files, `:7331` trace logs, ch4 dumps; comma-separated), `cic run --shadow car` runs the read-only tap
  `p_mirror` on a car over ssh (for a session with you present). The emulated menu's own requests (song title, call list names) get
  the reply the car gave to the same request. `prime:FILE` in the list adds the last state of an earlier session, for what the car sends
  only once (`--shadow prime:FILE,car`). With `--enable-apps` the apps' diagnosis service is the car's own: only read
  requests go through, at the engine's own pace, recorded beside the session (`NAME.engine.jsonl`, never the VIN) and played with it (UNTESTED on
  a car). Both record the session and print a report at the end;
  `cic shadow report SESSION` decodes a recorded session again. Notes: `car/tools/mirror/notes/`.

## Tests

`cic test [NAMES] [--jobs N] [--phone] [--keep] [--mode kill|suspend|idle]`. The boot tests run first and save the snapshots; the other
tests start from them. At most `[qemu] max_machines` QEMU processes run machine-wide. Results are in `var/runs/suite/<time>/`.
See [development.md](development.md) for what each test covers.
