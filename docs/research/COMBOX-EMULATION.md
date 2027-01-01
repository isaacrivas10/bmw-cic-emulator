# The Combox's own software in the emulator (2026-12-28; speech, Bluetooth chip, phone and the link to the CIC 2026-12-29)

Goal: run the Combox's programs as we run the CIC's, and fake only the hardware around them; first with a simulated phone, later with a real one.
Nothing here touches a car. Source of the programs: the dump `COMBOX-FS.md` describes and BMW's PSdZ data. Keys, certificates and accounts are left out; it runs without them.

Its files ship with the example car (`firmware/profiles/f13-us/data/combox`) and serve every profile. `cic image build` makes its image, and `cic run` starts it beside every CIC that is coded for a Combox.
`combox.py run` starts it alone. `python3 emulator/combox.py import DUMP SWEDIR` made the files from the two sources below: 328 files at their places on the Combox, only what the image needs.

## What runs

`python3 emulator/combox.py test` checks all of this (90 s).

- **PROVEN-EMU: the Combox's kernel, C library and small programs boot** on our QEMU with our startup program; QEMU is unchanged.
- **PROVEN-EMU: `BMW_MAIN` runs**, attaches to our network chip, goes on the network, and **starts `BMW_APPL` itself**, as in the car. Both stay up.
- **PROVEN-EMU: it announces its services to the network master** (the CIC's role, played by the fake): 06.36, 26.00 microphone, 51.00 phone book, 24.0E
  Bluetooth music, D4.36 software update, DC.02, DD.02 and DD.03 online data, 50.01, 50.02 and 50.03 telephone (built in, over Bluetooth, second phone), 54.00 Bluetooth.
  **It answers the CIC**: 54.00, 50.02 and 51.00 asked for their functions send the list.
- **PROVEN-EMU: the phone and Bluetooth subsystem runs** (`/HBPhone/exe/scp`, 67 threads, all 12 services), and switches Bluetooth on when told to.
- **PROVEN-EMU: the speech subsystem runs**, a second `scp` (`sss.cfg`, 11 services, `/dev/scp_sss`): its recognizer starts and `BMW_APPL` reports
  "speech subsystem is now available". In a call it is what the sound goes through ("The sound of a call"). Its voice prompts and recognition: UNTESTED.
- **It is a background process** (measured 2026-12-29, of one host core): no window, 100 % for the first 10 s, then 9 to 18 %, 530 MB. That needs `qidle`
  and `/HBpersistence/NormalPersistencyFiles`: without that folder a thread of `BMW_APPL` tries to read it without a pause.
- **What the last services wait for** (PROVEN, runs with and without): the telephone (50) for the speech subsystem; Bluetooth (54) for `servicebroker`, through
  which `BMW_APPL` finds the services of `scp`. Correction: on 2026-12-28 this file took the speech subsystem to be the reason for both.
- **PROVEN-EMU: a simulated phone works with it as with the car** (next section): search, pairing with a PIN, phone book, calls in both directions.
- **PROVEN-EMU: the CIC uses it** (next section), and plays the phone's music through it ("Bluetooth music").
- **PROVEN-EMU: calls are heard**, both ways ("The sound of a call").
- **PROVEN-EMU: the phone's contacts and the lists of calls on the CIC** ("The phone book").

## Beside the CIC

`cic test combox` checks this, with nothing but the controller in BMW's own menus: Bluetooth switched on, a phone paired with the passkey entered on the CIC, a call
taken and ended, a number dialled, music played.

- **When it starts** (user decision 2026-12-29: no flag): the CIC's coding decides, `PHONE_TYPE=combox`. `fake-mtp` reads the unit's coding and says so on
  the console; `cic run` then starts the Combox in the background (`emulator/cic/features/combox.py`). Without its files, or without Bumble, the CIC starts alone and says why.
  `[combox] start = false` in `cic.toml` leaves it out, and the tests do so except its own.
- **How they are joined:** each side's fake of the MOST network has a QEMU byte pipe; `emulator/guest/fakes/most-link.h` has the few lines of text that go over it.
  `fake-mtp` adds the Combox's services to the network's registry when they come and takes them out when they go; what the HMI sends them goes over the pipe.
- **A Combox that starts anew** (each time the CIC comes from a snapshot) knows nothing of what the HMI had subscribed to. The HMI subscribes again when the network driver says that a service
  is gone and then new again (`mtp-protocol.md`, type 7) and the network master's registry agrees; `fake-mtp` does both (PROVEN-EMU).
- **Cost:** the CIC's menu is there after 47 s with the Combox beside it, 47 to 49 s without.
- **The CIC's coding must name the telephone** (PROVEN-EMU): `BT_PHONE_INSTANCE_ID=2` and `NAD_PHONE_INSTANCE_ID=1`, the instances of 50 in the Combox. With 0 the HMI looks for
  50.00, finds nothing, and every telephone page stays at "Please wait". The example car (`firmware/profiles/f13-us/coding.args`) has them since 2026-12-29.
- **The phone:** it pairs by itself as soon as the car is visible, passkey 1234. `cic ctl phone` says what it has seen; `ring NUMBER` and `hangup` are the caller, `play [FILE]` and `pause` its music.
- **Phone book, call lists and names** on the CIC: next section.

## The phone book

The HMI does not read them from the Combox but from 51.01 and ED.01 (PROVEN, car recording). These are the CIC's own: its main program copies the phone's book from the Combox
and keeps it (`CGFSMPIMPhonebookActionHandler` in `CicHighEceUsaRoot`; HmiMain names the instances after the CIC, `CHAMP2`).

- **Can BMW's own main program do it?** Tried 2026-12-30 on a throwaway unit (PROVEN-EMU unless marked): `CicHighEceUsaRoot --bp --disable-watchdog` starts ("application CicHighEceUsaRoot
  started"). It needs `/dev/starter/start`; BMW's `srv-starter-QNX` with an emptied list gives it that. Then it stops in its first stage: `NHBHwVariant.cpp:44` (INFERRED: no `/dev/sysregs`; BMW's
  `dev-sysregs` does not come up on our FPGA), and the essential parts `PSystemWrapper` (`IPCReady`, the IOC's `/dev/ipc/ioc/ch2`) and `PPersistencyWrapper` time out. HmiMain and the
  layer manager were gone after these tries, why was not found. The contacts themselves are in `CicHighEceUsaSecond` (34 MB, SQLite, `/mnt/hbuser/SQL/contactbook_20101214.db`). In the car's
  log the contact book is one of the last parts to be ready, 34.5 s, after media and navigation.
- **So `phonebook.h` in `fake-mtp` does that part** (user decision 2026-12-30: small, instead of the whole main program). BMW's Combox reads the phone's book and keeps the
  lists of calls; BMW's HMI shows them. Ours is only what is between them: loading, sorting, the windows on the lists, whose number it is.
- PROVEN-EMU: contacts under Telephone, Phone book; choosing one dials it; names on the call pages; Redial and Received calls, these with their time ("The clock"); 60 contacts scrolled through to the last.
- **Not there:** storing contacts on the CIC ("Edit entry", "New contact" open an empty page), a contact's address and picture, several numbers in one entry.

**The lists** (PROVEN, recordings and emulator). A long list is a "mother array" read through windows: `090` 6 opens one (sender16, list16, 0, size16; answer D: sender16, window16), `092` 6 or 8 moves it
(sender16, window16, how: 0 top, 1 end, 3 down, 4 to the tag, steps16, tag16 or FFFF; it stops at the last full window), `091` closes it, `094` says which there are. A window's content: 0 0 0, number of all16, first16, entries. A text is
its kind (1 or 2), characters, 0.

| Where | List | An entry |
|---|---|---|
| Combox 51.00 | `450`, windows from `451` | number16, name, telephone number; at the end FFFF and empty texts |
| Combox 51.00 | `400` dialled, `404` answered, `40A` missed (no windows) | number16, name, telephone number; the last two also date and time |
| CIC ED.01 | `C20` names | tag16, name, 1, from (1 the CIC, 4 a phone), kind, two texts |
| CIC ED.01 | `C30` telephone | tag16, name, from, kind of number, number |
| CIC ED.01 | `C10` contacts | tag16, 25 texts (1 the last name, 22 to 25 numbers), 4 kinds of number, a note, two addresses with position (HmiMain's decoder, 0x8c56198) |
| CIC 51.01 | `405` dialled | as `400`, then 1 |
| CIC 51.01 | `C6A` received | number16, name, number, 1, date, time, 1 answered or 0 missed (PROVEN-EMU 2026-12-31: the page shows an arrow or an x) |

- 51.00 `C00` tells that a list has changed (event 2) or that there is none (1). 51.01 `D02` says how far the CIC has copied, per kind: 0 no phone, 3 at it, 5 done; without it the page stays at "Updating
  phone book...". ED.01 `C53` finds the name for a number (answer D: tag16 or FFFF, name, from).
- A-Z search, there with many contacts: ED.01 `C50` 6 window16, what is typed; answer D: what all matches begin with, the letters that can follow, 1 if it is only one, tag16, how many16, 0
  (fields: HmiMain's decoder 0x8c5a4dc, its log text and `onResSpellMatch` 0x85557bc; the 1 and the last 0 INFERRED). With 6 matches or fewer the HMI goes to the list. The window has only the matches
  from then on, until the HMI sends an empty text, as it does when the search is left (INFERRED from that).
- The HMI asks 51.01 and ED.01 only if the network master's registry has them, and for `C6A` only with the coding `PHONE_ALL_INC_CALLS_LIST` (HmiMain 0x84f0516; the car asks for it). The example car has it since 2026-12-30.

**The clock** (2026-12-31). The time comes from the instrument cluster, E0.00 `515` (ShowTimeDate), for the CIC and the Combox alike; `emulator/guest/fakes/clock.h` is the cluster,
its time the computer's (QEMU patch 0050).

- The message (PROVEN, 528 of them in the car recordings, HmiMain's decoder 0x8be4e50): 00 00, `05`, hour, minute, second, day, `0F`, month, year16; what `05` and `0F` say is not known, they never
  differ. The car sends it every 15 s and at every full minute.
- The Combox asks the network master for E0, subscribes, and writes date and time into the lists `404` and `40A` itself: `31.12.26`, `00:27` (PROVEN-EMU).
- The HMI shows a time only when the registry has E0.00 and the units of measure have come, 10.01 `222` (PROVEN-EMU; `202` alone is not enough). Ours are those of the car recording of 2026-12-24:
  12 h, mm/dd/yyyy. Settings, Time/Date shows them, but choosing another format there sends nothing in the emulator; why was not looked into.

**The packet channel** (MOST High, `/dev/io-net/mhp0`): the Combox sends every window of `450` there, even with one entry, and resets itself if it cannot
(`NetServiceError: 15`, `WriteError MLB!`). `fake-mlb` now has it, for receiving. The protocol is copied from what `BMW_MAIN` itself answers when it is sent to (PROVEN-EMU). After the message's
address and function comes kind << 4 and length; kind 9 controls, kind 8 is data:

| From the sender | Answer | |
|---|---|---|
| 9: `CA 01 03EE 01` | 9: `F2 40 01 01 03EE 07D0` | may I; yes, up to 64 frames of 1006 bytes |
| 9: `FD` | | it begins |
| 8: `00`, frames, block, `01`, count | | frame 0; count: which message on this line |
| 8: number, frames, content | 9: `FA` frames frames block | after the last one |
| 9: `F1 00 83`, `F3 00 00` | | holds the line some 5 s for more; ends it |

## A phone (`emulator/combox_bt.py`)

The Combox's own software is unchanged; behind its serial line are a simulated chip and a phone, made with Google's Bumble (`pip install 'bumble==0.0.236'`).

**The chip** (all PROVEN-EMU). The line must be raw (`-E` in `APPL_Startup.cfg`; our `devc-sersci` had it in text mode and changed 0A to 0D 0A).

- Start: CSR commands (0xFC00: `C2`, type16, length16 in words, number16, variable16, status16, data), answered with event 0xFF, type 1, status 0. The Combox writes 13
  settings (variable 0x7003), the address among them, then restarts the chip (0x4002). **It goes on only after a Command Status for command 0** (`04 0F 04 00 01 00 00`).
  That rule is in `libpal_bt.so`: `StarRec_PAL_BT_GetStartupCommandList` makes a list of 16 bytes per command: opcode16, length8, data, check of the answer, timeout.
- Bluetooth 2.0, no secure simple pairing, "authentication" on: the two chips pair while the connection is made, before it is complete.
- The Combox has room for one voice channel. The phone must close it after the call, else the Combox refuses the next one, with either of two commands (`040A`, `042A`):
  only the channel is refused, not the connection. Until 2026-12-29 our chip ended the connection, and every fourth call with music was the last thing the Combox heard.
- The sound of a call does not go over this line; only the channel for it is made. The chip has a line of its own for it, to the sound hardware ("The sound of a call").

**What the CIC sends and gets** (group.instance function operation data; operations 0 set, 2 start with result, C status, B "still working", F error):

| Step | CIC to Combox | Combox to CIC |
|---|---|---|
| subscribe to everything | `001` 0 `00 01 00` | every value once, then each change |
| Bluetooth on, visible, open for pairing | 54.00 `200`, `420`, `421` 0 `01` | C `01` |
| a phone wants to pair | | 54.00 `423` C `01`, phone's address |
| passkey | 54.00 `224` 0: `01` text `00`, address, `00` (01 = refuse) | `423` C `00`, address |
| connected, some 20 s later, by itself | | 54.00 `221` device list with the name; 50.02 `700` C `01` |
| ringing | | 50.02 `253` C `00 00 01 00`; `25A` with the number |
| accept / hang up | 50.02 `255` / `251` 2 `00 01` (call number, 16 bits) | B, then `253` with 2 / 0, C; `254` counts the seconds |
| dial | 50.02 `250` 2: `01` number `00` | `253` with 3, then 2; `25A` with number and name |

- The call messages are those of the car recording of 2026-12-22 (`COMBOX-MOST.md`): same functions, order and states (PROVEN).
- A command sent while the one before still works is refused with F `40` (busy).
- **Ignition:** 05.00 `21F` (TerminalStatus) with `08 00 00` is terminal R on, `00 00 00` off (the other bits: not found). With R off or unknown the Combox ends the phone's
  connection after each call; that is its own rule. `BMW_MAIN` subscribes to 21 functions of 05.00; `fake-mlb` answers this one (`TELL` in `inic.txt`).
  Correction: until 2026-12-29 our `inic.txt` had the vehicle service as 05.01, an assumption; the Combox then never subscribed.
- The phone book comes over the hands-free channel (`AT+CPBS`, `AT+CPBR`), some 20 s after the phone has connected. Not made yet: messages, a second phone.

## Bluetooth music

PROVEN-EMU, all of it BMW's software: `scp` receives the stream and decodes it (SBC, in software), `io-fs-media` with `iofsmediabt` makes a file of it, the media player
(`mme-generic`, `io-media-generic`) plays that on `io-audio`'s Aux2Out, 44100 Hz stereo, which is the FPGA's output in our QEMU.

**Coding.** Combox: `MAIN_BOARD_ALONE` (byte 3, `10`) off, BMW's default is on and leaves the media player out; `A2DP_AVRCP_EIN_AUS` (byte 42). `CodingAgent` writes `pssbss.cfg` from
these and `ConfigGen_Options.ini`; with a copy of `pssbss_default.cfg` in its place there is no A2DP. CIC: `CDMM_BLUETOOTH_AUDIO`, `A2DP_PROFILE`, and `FUNCTIONALITY_VIEWER`, which
brings "Configure Bluetooth" with the box "Bluetooth audio", and "Functions of the device" after pairing.

| Step | CIC to Combox | Combox to CIC |
|---|---|---|
| the box "Bluetooth audio" | 54.00 `C0C` 6: handle16, services16 (`01` telephone, `02` audio, `10` second phone); refused while a phone is pairing; `01` after each start | `C0D` C |
| the phone chosen as source | 24.0E `101` 2 `01` (Allocate, from the ConnectionMaster) | B, C `01 00 FF FF FF FF` |
| | 24.0E `103` 2 `01 02` (SourceActivity on; `01 00` off, then `102` 2 `01`) | C `01 02`; the Combox presses the phone's PLAY button |
| playing | | 24.0E `200` DeckStatus C: 0 plays, 1 stopped, 2 paused; `432` name; `434`, `439`, `204` track; `438`, `201` time |
| title, artist, album | 24.0E `4A4` 6 | D, in parts |
| next, previous | 24.0E `439` 3, 4 | |

- **Long messages** go over the ring in parts of 45 bytes. The upper four bits of the length are the part (0 whole, 1 first, 2 middle, 3 last), the first byte of each counts them;
  the CIC's network driver joins them, so `fake-mlb` does (PROVEN: `4A4` has 47 and 123 bytes in the car recording). Without it the player's page stays at "Please wait".
- **The registry asked for one instance** (`A01` 1 `<group> <instance>`) must not answer with the others: `BMW_MAIN` then asks for DD.01 without a pause and in the end stops
  reading (PROVEN, 23,701 times in 40 s). The error F `07 <group>` ends it.
- The phone stops its music when it rings or dials and goes on 1 s after the call, as real ones do.
- The phone must begin its stream after the answer to the button (0.5 s here), else the Combox stops it; packets to the Combox are at most 339 bytes, else it restarts the chip.
- **Titles over the packet channel.** A CIC that boots with the Combox beside it sends 24.0E `436` 2 `01` first; from then on the Combox sends `4A4` over MOST High
  (`/dev/io-net/mhp0`, "The phone book"). Until 2026-12-30 we did not have it. PROVEN by its trace (`MLB_TX_DAT - write error 9 after 20 retries! (fd = -1)`, then `NetServiceError: 15`, `WriteError MLB!`,
  `PowerMng WatchDogReset`): it goes off the network and stays off, so no calls and no music reach the CIC. In all of 4 cold starts; not after a snapshot, whose CIC has sent `436`
  before the Combox was there. `fake-mlb` answered `436` itself then, and the titles came as messages.
- Open: once in some 40 starts, on a busy computer, `BMW_MAIN` missed the network chip's answer in its 6th second (`NetServiceError: 12`), reset itself and stayed off the network; in the car
  the whole Combox would start again. The media player starts later since then (Bluetooth is there after 15 s instead of 19 s); not seen in the 8 starts after that (UNTESTED as a cure).
- Open: the pitch is 0.9 % low (440 Hz comes out as 436); the cause is not known.

## The sound of a call

PROVEN-EMU, all of it BMW's software (`sss.cfg`, its log `/dev/shmem/sss.log`):

- **It rings:** `BMW_APPL` has the speech subsystem play `ringtone.wav` on `io-audio`'s MicOut (`AmxPrompting_2`), as soon as the phone rings.
- **It talks:** when the call is accepted and the source 50.02 is allocated (`101`, then `103`, as for music), it goes to `AmxHandsfreeStereo`: two microphones, echo and noise suppression.
  Without the allocation it does not.
- **The channels** of the Combox's sound hardware (PROVEN, `sss.cfg`): it records MicIN, six voices at 11025 Hz, 1 and 2 the microphones, 6 the Bluetooth chip, the other end of the call. It plays
  MicOut, two voices, 1 for the speakers, 2 for the Bluetooth chip, the driver's voice. (3 and 4 of MicIN: from the MOST network, for speech recognition.)
- **Our end of it:** `CallSound` in `combox_bt.py`. The other end of a call says a text over and over (`combox_voice.wav`, made with espeak-ng); what the phone hears of the last call is in
  `heard.wav` beside the Combox's log.
- **The microphone:** `Microphone` in `combox_bt.py` opens the computer's (PortAudio, through `sounddevice`; QEMU 11.1.4 has no input on macOS) during a call and hands it to both microphones of MicIN.
  Up to 0.3 s is kept between the two clocks; missing sound is silence. macOS blocks the opening until the user has answered its question (seen 2026-12-30), so a thread of its own does it.
  The test feeds beeps in the computer's time in its place. Speech fed the same way (2026-12-30, PROVEN-EMU) arrives for a whole call, 0.1 s later; while the other end talks too, BMW's
  software lowers it. A steady tone lasts some 2.5 s, then the phone hears something as loud, but no longer regular: BMW's noise suppression (INFERRED). A person's voice through a real microphone: UNTESTED.
- Measured with tones: 500 Hz from the other end comes out of the speakers at 500 Hz, at its own level, without a gap; 600 Hz in the car reaches the phone as 600 Hz.
- It takes much arithmetic. QEMU was too slow for it until patches 0046 and 0047: a call takes about 70 % of a host core (it was 100 %,
  with half of the sound lost).

## What `BMW_MAIN` needs before it starts `BMW_APPL`

`BMW_APPL` is started when `BMW_MAIN` first sends one of its services a message: in `StartUpApplication` (`0x80e6d14`). For that (PROVEN, disassembly and runs):

1. `/dev/FlashAgent` (the Combox's own program) must answer that the unit is not in its boot loader. It does if `/HBHK/SWE` and `/HBHK/SVK` exist and
   `/HBHK/SVK/DEP.DAT` is 1. That partition is in neither the dump nor PSdZ; `combox.sh` makes it.
2. `/dev/CodingAgent` (also its own) must be there.
3. `BMW_MAIN` must be started from `/HBRemBoard/MoCCA`: it looks for `BMW_APPL` in the current folder.

**Coding decides which services start.** BMW's default (`/HBTools/coding/CodingValues.def`: version32, then 227 bytes) has them all off. `CodingAgent`
has a table of all parameters (`0x804ce3c`; per entry name, byte16, length8, bits8, number32). `BT_EIN_AUS`, byte 42 bit 0, starts Bluetooth, telephone,
phone book and microphone. `HANDSFREE_SECONDARY` (42, `40`) adds 50.03, a second phone, which the car has too. Ours is the default with these
and `A2DP_AVRCP_EIN_AUS` on, and a made-up Bluetooth address in `/HBPersistence/hk/phone/btda.dat`. `FBLOCK_PHONEBOOK_EIN_AUS`, `SMS_EIN_AUS` and `CONTACTS_EIN_AUS` (byte 22) add no service by themselves.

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
  `CALL test:3 BSS_GAP_Open;`. The answers and all other messages are in `/dev/shmem/pss.log`, which starts with the name of every command
  (`Bluephone_Dial`, `Bluephone_Accept`, `BSS_GAP_DeviceListGet` ..). TCP ports 2020 and 2021 carry the same text (its configuration; not tried).
- `scp` is started with the original's command line (`/HBTools/StartUp/APPL_Startup.cfg`). It needs its data folders in `/HBPersistence`, TCP/IP, and
  `/HBRemBoard/tm` pointing to the tools partition (character tables).
- **The Bluetooth chip** is a CSR chip on a serial line, `/dev/serfpga1` (PROVEN: `pssbss_default.cfg`). Here that is QEMU's first serial line, a socket on
  the host, with ordinary HCI over UART (H4). A real USB Bluetooth adapter could take the place of the simulated chip; one with a CSR chip knows the
  0xFC00 commands too (INFERRED; none tried).

## Where the partitions come from

- The dump has two of the partitions. The others are in BMW's PSdZ data, which calls the Combox `CMB_MEDIA` (address 0x36) and `CMB_ECALL` (0x61); 4.40.21
  and 4.51.11 have the same files.
- PROVEN: the same release. The dump's `cfg/version.cfg` names 0b86 004.004.031 and its `Version/version.cfg` 0b8a 003.004.031, as in PSdZ.
- PROVEN: these files give the same image, file by file, as the dump and the PSdZ data did (2026-12-29).
- `emulator/combox_swe.py` unpacks them: segments compressed with NRV2B or stored, in them a QNX flash file system (version 3), its files compressed again.

| Container (`swfl_`) | Partition | | Container | Partition |
|---|---|---|---|---|
| `btld_00000b86` | boot loader, first system partition | | 00000b8a | HBRemBoard (in the dump) |
| 00000b87 | **HBPhone** | | 00000b8b | HBTools |
| 00000b88 | HBMedia | | 00000b8c | HBProvisioning |
| 00000b89 | HBSpeech | | 00000b8d | HBVersion |

- Not in the image yet: provisioning, and the speech files of other languages than German, BMW's default coding (`SPRACHE` 1; the names are in
  `CodingAgent`, `0x804c590`). An image has room for some 330 files, fewer with long names; more needs a disk.

## Tools

`archive/analysis/combox/`: `disasm.py` (a program's disassembly with strings and imports named), `imports.py` (functions no given library has).
