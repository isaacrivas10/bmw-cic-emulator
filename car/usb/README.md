# car/usb: USB sticks the car runs

**The app platform without a cable** (E-series; `docs/car-setup.md` "Without a cable"): `cic usb install` and `cic usb uninstall` encode `install.sh` and
`uninstall.sh` as the stick's `copie_scr.sh`. These two are short, because the car keeps a copy on its flash; they unpack the installer to the hard disk and go on
in `car/installer/payload/stick.sh`. The rest of this page is about the dump stick; the warning applies to every stick.

## The dump stick (fallback)

A way to get a dump of your own head unit's firmware without ssh: a USB stick with one script on it. **It is the fallback**: the main
path is `cic car dump` over ssh (`docs/firmware.md`). Use the stick only when ssh is not possible, because of the warning below.
`cic usb prepare` makes the stick, the car writes its dump onto it, `cic usb import` turns the dump into an emulator profile.

| file | what it is |
|---|---|
| `dump.sh` | the one readable source of what the car runs (ksh). Edit this, never the encoded file |
| `encode.py` | the encoder: the CIC's USB update mechanism only runs an XOR-encoded script named `copie_scr.sh` (our reimplementation of the BMW scheme; it is not authentication, and the same call decodes) |
| `proof.sh` | a tiny script (writes `PROOF.TXT` to the stick) to confirm a given head unit runs a stick script at all, before trusting it with the dump. Encode it by hand: `python3 encode.py proof.sh <stick>/copie_scr.sh` (the warning below applies to it too) |
| `history/` | the earlier rounds (2026-12-15), kept as evidence: `copie_scr.as-run` is the exact encoded script the car ran, `aadump.tmpl.sh` its source (`cic test usb` rebuilds the one from the other, byte for byte), `flashdump.plain.sh` the round that produced the flash images |

`copie_scr.sh` is a **build output**: `cic usb prepare` and `cic usb zip` encode `dump.sh` on the fly, nothing generated is committed.

## Warning: the car writes the script to its flash

The script itself never writes flash. The car's USB update mechanism, which runs it, **decodes `copie_scr.sh`, stores the decoded script
as `/mnt/HBpersistence/copie_scr.sh` (flash partition fs0p5, which also holds the FSC certificates) and runs it from there**:

- **proven**: in the author's dump that file is byte-identical to the decoded `history/copie_scr.as-run`, and the run's own log shows it
  executing as `/HBpersistence/copie_scr.sh`; the later raw image of fs0p5 holds the text of both stick scripts of that day;
- **proven** from the firmware's strings: the stick's `copie_scr.sh` is opened for reading, `copie_scr_.sh` for writing, then `/bin/ksh` runs
  it, on a media-attach event;
- **inferred**: this happens on every stick run, and the stored copy is run when a stick is attached, not at a boot without one;
  **untested**: that it is inert between sticks.

So every stick run is a small flash write made by the car (CLAUDE.md H3 territory), and the file stays. Keep the power stable (engine
running or a charger on the battery). `cic usb prepare` and `cic usb zip` print this and refuse without `--accept-fs0p5-write`.
Removing the stored copy would itself be an H3 write: that is the user's decision, not a tool's.

## What `dump.sh` does

It writes **only to the stick** (`/fs/usb0`). It never writes flash itself, never remounts anything, never starts or stops a service,
and takes nothing from the environment (fixed paths). Every `cp` has a device or a directory as its source and a file under `CICDUMP/` on
the stick as its destination (`cic test usb` checks this shape). In order:

1. a write test of the stick (`_WRITETEST.txt`); if it fails, nothing else runs,
2. a lock: if `CICDUMP/` already exists the script does nothing (it runs once),
3. the raw flash partitions, `cp /dev/fs0pN` to `CICDUMP/flash/fs0pN.img` (3, 2, 5, 1, 6 are what the emulator needs; 0, 4, 7 for the
   record); an empty result is retried with a read-only `dd if=/dev/fs0pN of=<the file>`; `_DONE.txt` reports a partition as OK, with its
   size, only when the file is non-empty,
4. `/mnt/EFS_RO` to `CICDUMP/EFS_RO/`,
5. the HDD directories the emulator seeds its disk with (`hbuser`, `hbdata`, `hbdebug`) minus the profile's skip list (the same list as
   `firmware/profiles/f13-us/needs.txt`: our own platform files with their one-use entropy pools and keys, the owner's contacts, media
   databases, navigation persistence and caches, bulk content, crash dumps), and the HMI's rw store (`/usr/Hmi/data/rw`) to `CICDUMP/hmi-rw/`,
6. listings and a little recon text under `CICDUMP/info/` (mount table, `df`, `ls -l` of `/`, `/dev`, `/mnt`, `ls -lR` of the system trees,
   `pidin`, `starter.cfg`, `inetd.conf`; not `/etc/passwd`, `/etc/shadow` or the network configuration).

`CICDUMP/_DONE.txt` gets a line per finished part and ends with `CICDUMP complete`; `CICDUMP/_LOG.txt` lists every step. The stick then
holds the owner's data (the flash images carry coding and per-driver settings): treat it as private.

**Evidence.** The 2026-12-15 round (`history/`, proven) got as far as copying `/mnt/EFS_RO` and never reached the flash (FAT32 cannot hold
symlinks, the copy was slow); the flash images came from a second, flat script (`history/flashdump.plain.sh`). `dump.sh` takes the flash
first for that reason and skips symlinks silently. **`dump.sh` as it is now has run in the emulator (`cic test firmware-import`), not yet on
a car** (untested on the car).

## Use

```
cic usb prepare /Volumes/MYSTICK --accept-fs0p5-write   # a FAT32 stick; refuses a directory that is not a mounted volume unless --force-dir
# in the car (stable power), insert it, wait for CICDUMP/_DONE.txt to say "CICDUMP complete", remove it
cic usb import /Volumes/MYSTICK --name mycar
cic image build --profile mycar
cic run --profile mycar
```

Releases ship the same stick as a zip (`cic usb zip stick.zip --accept-fs0p5-write`, deterministic: identical bytes to `prepare`'s output):
unzip it onto a FAT32 stick and use it in the car; then import as above.
