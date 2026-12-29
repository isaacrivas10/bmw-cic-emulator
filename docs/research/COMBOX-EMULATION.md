# The Combox's own software in the emulator (2026-12-28, speech and `servicebroker` 2026-12-29)

Goal: run the Combox's programs as we run the CIC's, and fake only the hardware around them; first with a simulated phone, later with a real one.
Nothing here touches a car. Source of the programs: the dump `COMBOX-FS.md` describes and BMW's PSdZ data. Keys, certificates and accounts are not imported.

Run it: `python3 emulator/combox.py import ZIP SWEDIR`, then `build`, then `run`. The firmware and the image stay in `var/combox` (never in git).

## What runs

`python3 emulator/combox.py test` checks all of this (40 s).

- **PROVEN-EMU: the Combox's kernel, C library and small programs boot** on our QEMU with our startup program; QEMU is unchanged.
- **PROVEN-EMU: `BMW_MAIN` runs**, attaches to our network chip, goes on the network, and **starts `BMW_APPL` itself**, as in the car. Both stay up.
- **PROVEN-EMU: it announces its services to the network master** (the CIC's role, played by the fake): 06.36, 26.00 microphone, 51.00 phone book, 24.0E
  Bluetooth music, D4.36 software update, DC.02, DD.02 and DD.03 online data, 50.01 and 50.02 telephone (built in, over Bluetooth), 54.00 Bluetooth.
  **It answers the CIC**: 54.00, 50.02 and 51.00 asked for their functions send the list.
- **PROVEN-EMU: the phone and Bluetooth subsystem runs** (`/HBPhone/exe/scp`, 67 threads, all 12 services), and switches Bluetooth on when told to.
- **PROVEN-EMU: the speech subsystem runs**, a second `scp` (`sss.cfg`, 11 services, `/dev/scp_sss`): its recognizer starts and `BMW_APPL` reports
  "speech subsystem is now available". There is no audio hardware yet, so no microphone and no prompt (UNTESTED).
- **It is a background process** (measured 2026-12-29, of one host core): no window, 100 % for the first 10 s, then 9 to 18 %, 530 MB. That needs `qidle`
  and `/HBpersistence/NormalPersistencyFiles`: without that folder a thread of `BMW_APPL` tries to read it without a pause.
- **What the last services wait for** (PROVEN, runs with and without): the telephone (50) for the speech subsystem; Bluetooth (54) for `servicebroker`, through
  which `BMW_APPL` finds the services of `scp`. Correction: on 2026-12-28 this file took the speech subsystem to be the reason for both.
- **Next:** a Bluetooth chip and phone (below), then the link to the emulated CIC. Decided (user, 2026-12-29): no flag; the emulator starts the Combox when
  the CIC's coding says `PHONE_TYPE=combox` and its files are imported, and leaves it out otherwise.

## What `BMW_MAIN` needs before it starts `BMW_APPL`

`BMW_APPL` is started when `BMW_MAIN` first sends one of its services a message: in `StartUpApplication` (`0x80e6d14`). For that (PROVEN, disassembly and runs):

1. `/dev/FlashAgent` (the Combox's own program) must answer that the unit is not in its boot loader. It does if `/HBHK/SWE` and `/HBHK/SVK` exist and
   `/HBHK/SVK/DEP.DAT` is 1. That partition is in neither the dump nor PSdZ; `combox.sh` makes it.
2. `/dev/CodingAgent` (also its own) must be there.
3. `BMW_MAIN` must be started from `/HBRemBoard/MoCCA`: it looks for `BMW_APPL` in the current folder.

**Coding decides which services start.** BMW's default (`/HBTools/coding/CodingValues.def`: version32, then 227 bytes) has them all off. `CodingAgent`
has a table of all parameters (`0x804ce3c`; per entry name, byte16, length8, bits8, number32). `BT_EIN_AUS`, byte 42 bit 0, starts Bluetooth, telephone,
phone book and microphone. Ours is the default with that and `A2DP_AVRCP_EIN_AUS` on, and a made-up Bluetooth address in `/HBPersistence/hk/phone/btda.dat`.

## Looking inside: its own trace

`combox.py run --trace` starts the Combox's trace server, which writes what `BMW_MAIN` and `BMW_APPL` do to `/hbsystem/multicore/navi/multi`, every MOST message
included (`[OUT->IN]`, `[IN->OUT]`). The level per topic is in `/HBLog/persistTrace<program>.bin`: bytes `62 01 62` per topic is a good level; with everything on
(`ff`) the programs get too slow for the network's time limits and restart it.

## The MOST driver and the network chip (`emulator/guest/fakes/mlb`)

`dev-mlb` serves `/dev/mlb/common` and `mod<n>`: open, read, write, notify and about nine control commands. `BMW_MAIN` writes to `mod1` and reads from
`mod0`. Without the driver it logs "Init MOST TimeOut" after 16 s. Behind the driver is the network chip (INIC), an OS81050.

**Port messages** (PROVEN: disassembly of `BMW_MAIN` and runs; Microchip's open UNICENS library has a newer version of the same protocol):

- `length16, n, queue << 3 | type << 1 | x, ..`, then the message. n = header bytes after it; x = 1: two more header bytes.
- Queues: 0 MOST messages, 2 chip functions, 3 all. Types: 0 command, 1 status, 2 data.
- `00 03 02 18 80` = synchronise all; the chip answers `00 03 02 1a 80`. A data message is acknowledged with status `04`, else it is sent again after 0.5 s.
- A chip function: `function << 4 | operation` (16 bits), length16, data. Operations: 0 set, 1 get, 2 set and get, C status, F error. `BMW_MAIN` has 50
  functions in its table at `0x825e44c`, with the routine that reads each answer.

| Function | What | Our answer |
|---|---|---|
| 300 | attach (INFERRED: 0 detached); set to 0, then to `01 02` | what was set; then every value is reported |
| 30A | watchdog: flag, time16, 16 bits | FFFF = off |
| 200 | chip and firmware version; must match the table at `0x825e04c` | OS81050 0F, firmware 1.10.7, which is also what `HBTools/INIC/version.dat` names. With 1.9.3 it also loads three patches (E00) |
| 306, 508, 510, 304, 303 | asked for and set next; meaning not known | accepted as in `inic.txt` |

**Attaching** (PROVEN-EMU): when 300 is set to 1 the chip must report every value once (`inic.txt`), then `BMW_MAIN` sets 300 to 2. After that it makes its data
channels: functions 400 and 403 must be answered with a new one-byte number, 401 to 40d with the number they name.

**MOST messages** (queue 0, PROVEN-EMU by the trace). The last header bytes are always address16, group, instance; then `function << 4 | operation`, length16, data.

- To the Combox: `len16 07 05 02 10 <sender16> <group> <instance>`. From it: `len16 05 04 <receiver16> <group> <instance>`; its first one has `08 05 10 3f 06` in front.
- `echo "HEX" > /dev/mlb/say` gives `BMW_MAIN` any message, to try one.

**The network master** (address 0100, group 02 instance 1), played by `fake-mlb.c`: 1 s after the attaching it says "configuration OK" (`A00` C `01`). The Combox answers
with its services (`01.000` C), then asks where a group is (`A01` 1 `<group>`): answer `A01` C with address16, group, instance, or F `07 <group>`.
Open: it repeats its list of services every 2.5 s, and logs the F answer as "not expected".

## The phone and Bluetooth subsystem

- `BMW_APPL` has no Bluetooth protocol code (PROVEN, strings). It talks to `scp` through `/dev/scp_pss`, in text, for example
  `CALL test:3 BSS_GAP_Open;`. The answers and all other messages are in `/ram/pss.log`, which starts with the name of every command
  (`Bluephone_Dial`, `Bluephone_Accept`, `BSS_GAP_DeviceListGet` ..). TCP ports 2020 and 2021 carry the same text (its configuration; not tried).
- `scp` is started with the original's command line (`/HBTools/StartUp/APPL_Startup.cfg`). It needs its data folders in `/HBPersistence`, TCP/IP, and
  `/HBRemBoard/tm` pointing to the tools partition (character tables).
- **The Bluetooth chip** is a CSR chip on a serial line, `/dev/serfpga1` (PROVEN: `pssbss_default.cfg`). Here that is QEMU's first serial line, a socket on
  the host. After `BSS_GAP_Open` the software writes ordinary HCI over UART (H4), PROVEN-EMU: three CSR commands (opcode 0xFC00), then HCI Reset
  (`01 03 0c 00`). Nothing answers yet.
- So the place for a phone is this line: a simulated chip and phone, or a real USB Bluetooth adapter. An adapter with a CSR chip knows the 0xFC00 commands
  too (INFERRED; none tried).

## Where the partitions come from

- The dump has two of the partitions. The others are in BMW's PSdZ data, which calls the Combox `CMB_MEDIA` (address 0x36) and `CMB_ECALL` (0x61); 4.40.21
  and 4.51.11 have the same files.
- PROVEN: the same release. The dump's `cfg/version.cfg` names 0b86 004.004.031 and its `Version/version.cfg` 0b8a 003.004.031, as in PSdZ.
- `emulator/combox_swe.py` unpacks them: segments compressed with NRV2B or stored, in them a QNX flash file system (version 3), its files compressed again.

| Container (`swfl_`) | Partition | | Container | Partition |
|---|---|---|---|---|
| `btld_00000b86` | boot loader, first system partition | | 00000b8a | HBRemBoard (in the dump) |
| 00000b87 | **HBPhone** | | 00000b8b | HBTools |
| 00000b88 | HBMedia | | 00000b8c | HBProvisioning |
| 00000b89 | HBSpeech | | 00000b8d | HBVersion |

- Not in the image yet: media player, provisioning, and the speech files of other languages than German, BMW's default coding (`SPRACHE` 1; the names are in
  `CodingAgent`, `0x804c590`). An image has room for some 330 files, fewer with long names; more needs a disk.

## Tools

`archive/analysis/combox/`: `disasm.py` (a program's disassembly with strings and imports named), `imports.py` (functions no given library has).
