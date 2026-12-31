# First try of the Wi-Fi driver in the car

Plan for gate G4 (CLAUDE.md §1a). Part A ran in the car on 2026-12-31 (results below). The commands are one script with fixed steps,
`car/wifi/net/cicwlan/tests/car.py`; the same steps are rehearsed on an emulated unit first.

**Never in this test:** a flash write, a start at boot (part A), ending or restarting a BMW program, taking the module out again.
Each step ends with GO or STOP. After a STOP nothing further is done.

## What you need

- The car parked, engine running or a charger on the battery.
- The Mac on the car's network cable, ssh working (`cic car` works as usual). The CIC has been up for a few minutes.
- The stick, **not plugged in yet**. It goes into the **glovebox** port, the one the CIC uses. So there is no Android Auto by cable meanwhile.
- The phone.
- You in the car, watching the screen. You say go before each step.

## Part A: Wi-Fi alone, by hand

| step | what it does | good | STOP when |
|---|---|---|---|
| `look` | only reads: BMW's network, USB and menu programs, free memory, what is loaded in the network program | a list, our module not in it | the CIC uses 192.168.50.x itself, or our module is there already |
| `copy` | puts 6 files on the hard disk, `/mnt/hbuser/wifi-test` | files listed | they do not arrive |
| `load` | **the one step G4 is about:** our module into BMW's network program, then 60 s of watching | the cable goes on answering, the same programs as before | the CIC does not answer, or a BMW program has another number |
| *you* | plug the stick into the glovebox port | the menu goes on; BMW may say that it does not know the device | the screen freezes or goes dark |
| `radio` | starts our driver; the time until the network is on is measured here | "devices may join" | not on after 90 s, or the driver ends |
| `watch` | 5 minutes: you join with the phone, use radio, navigation and telephone as usual | no change to the car | anything of BMW's behaves differently |
| `speed` | the phone loads 5 MB down and up; how long waiting data waits is in the log | numbers | a STOP from the script |
| *you* | pull the stick out and plug it in again, once | "removed", then on again by itself | the CIC restarts, or the stick is not seen any more |
| `stop` | driver off, log to the Mac | radio off | |
| *you* | switch the car off, wait until the CIC is off, start it again | a normal start **without** anything of the test | |
| `clean` | removes the 6 files | nothing left | |

## What can go wrong, and the way back

| what | how it shows | way back |
|---|---|---|
| our module ends BMW's network program | the script says that the CIC does not answer; cable, telnet, ssh and FTP are gone; the menu should go on (emulator; in the car untested) | car off, wait, start: the test starts nothing by itself |
| the USB controller hangs under the traffic | the stick or everything on USB is dead; the CIC may restart by itself, as it did once with Android Auto on the cable (2026-12-20) | pull the stick out; car off and on |
| the driver has a fault | the script says so; nothing of BMW's is touched | `stop` |
| the CIC does not come up normally afterwards | | not expected: nothing was changed that is read at the start. Pull the stick out and restart once more; then stop testing and look together |

## Rehearsal (2026-12-31, emulated unit with the real stick)

All steps of part A went through with GO; after the restart nothing of the test was loaded or running. The script stopped, as it must, when a step was
taken out of order, when the driver had ended, when `clean` came before the restart, when BMW's programs had been started anew, and when BMW's
network program was ended on purpose (STOP after 24 s; the menu program went on). Not rehearsed: a phone during these steps, and pulling the stick out
while the script watches (both work with the same driver in other runs).

## In the car

- 2026-12-31 `look`: GO. 94 MB free; in `io-net`: `devn-micrel8841`, `devn-mlb`, `lsm-ipfilter-v4`, `nfm-autoip`, `npm-tcpip-v4`. The packet filter was not
  expected; before anything was loaded, our module was tested next to it in the emulator with the car's files: 51 of 51.
- `copy`: GO.
- `load`: GO. `en2`; 60 s with the same `io-net`, `io-usb` and `HmiMain`, the cable answering, memory steady.
- Stick into the glovebox: nothing on the screen. `radio` first said STOP: the network cable had been pulled out of the Mac for a moment before; after
  a minute the CIC answered again, nothing had restarted. Then GO: **radio ready after 3.8 s** (20 to 54 s in the emulator).
- `watch`: GO. 5 minutes with the phone on the network and the car in use: no change in any check, nothing noticed by the user.
- `speed`, 5 MB each, a real phone: down 3.7 and 5.8 Mbit/s, up 4.9 and 5.1 Mbit/s; best second 6.4 and 6.8 Mbit/s. **Not clearly faster than the
  emulator, which was expected.** On the air nothing was lost. The CIC's processor was the limit: 0 % idle in the busiest second; at full speed cicwlan
  takes up to 48 % of it, `io-net` about 20 %, `io-usb` 5 to 10 %, the rest of the car about 12 %. Probably the encryption in software (**inferred**):
  the chip can do it itself, not used yet.
- Data waited 22 to 46 ms on average for the dozing phone, 56 ms at most.
- Stick pulled out, put back 20 s later: noticed, found, radio ready after 3.5 s; the menu went on.
- Once the chip did not take a new beacon; tried again, nobody lost the connection (the fault that used to restart the radio, so it happens in the car too).
- Reboot of the CIC by the user (instead of `stop`), stick out: a normal start, our module not loaded. `clean`: GO, the test folder is gone.

**Part A is finished.** Since then (2026-12-31) the stick encrypts instead of the processor, tested in the emulator with a real phone
([cicwlan/README.md](cicwlan/README.md)). Part B shows what it gains: compare the log's "processor … idle" and the speed with the numbers above.

## Part B: as apps (on your separate go)

Installed from the branch `wifi`, main merged in (2026-12-31); installer rehearsal 28 of 28. The platform in the car (1.4.0, installer id 65492401ec3f, the
plugin of 2026-12-28) is byte for byte the one of this branch: **part B writes to the hard disk only** (class PERSISTENT).

Needed as in part A: car parked, engine running or a charger, the Mac on the network cable, the CIC up for a few minutes. **The stick and the Android Auto
cable are both out at the start**; they share the glovebox port. One thing at a time: whatever goes wrong then has one possible cause.

| # | who | what | good | STOP when |
|---|---|---|---|---|
| 1 | Claude | `look`, only reads | our module not in BMW's network program | as in part A |
| 2 | you | the install command below with `--dry-run`, then without; it asks for `yes` | three times "hard disk, no flash write" | **anything about the flash other than "no flash write"**, or a check that is not ok |
| 3 | you | Status app: Wi-Fi is Off, Bluetooth does not start at boot, Android Auto as before | as said | |
| 4 | you | Android Auto **by cable**, as always: picture, sound, voice button | like before the update | it is worse than before: stop here, the older version goes back |
| 5 | you | cable out, stick in, Status app: Wi-Fi "Starts at boot", **wait 15 s**, restart the CIC | a normal start | the start is not normal: stick out, restart, Wi-Fi Off |
| 6 | Claude | reads the logs; 5 minutes with the phone on the CIC's Wi-Fi | the same BMW programs throughout, "devices may join", the mark `trying` gone after a minute | a BMW program was started anew, or the CIC stops answering |
| 7 | you | open Bluetooth, "Make visible", pair the phone (compare the number); Android Auto comes by itself | pairing in the list, then the picture | the phone loses the car's own Bluetooth (Combox) for good |
| 8 | you | **parked:** a call through the car's own hands-free, and Android Auto started wirelessly during it; then a call while it runs | the call stays in the car, both sides hear | the call drops or goes silent: Bluetooth Off, and we look at it |
| 9 | you | Status app: Bluetooth "Starts at boot", restart with the stick in | Android Auto comes by itself | |
| 10 | you | **parked**, 20 to 30 minutes with everything at once: wireless Android Auto, BMW's navigation, radio, HUD | the CIC stays quick, nothing drops | anything of BMW's behaves differently: Wi-Fi and Bluetooth Off |
| 11 | Claude | the logs to the Mac; speed and "processor ... idle" against part A | | |

The command, in a terminal on the Mac (`partb.sh` is `cic car` with the code of this branch, whatever the main folder has checked out):

    sh /Users/isaacrivas10/Personal/bmw/var/wifi-work/var/cartest/partb.sh install wifi bt aa --dry-run --target car

Why 15 s: up to then nobody forced a change onto the disk, and a restart right after it could lose it (seen in the emulator). The supervisor does now.

Not proven until step 8: our stick is a headset in name for up to 5 s when Android Auto starts wirelessly (a phone looks for it only there). That this
leaves a call through the Combox alone is a guess.

**Rehearsed on 2026-12-31** on an emulated unit set up as the car is (same platform, the older Android Auto with settings of its own; Android Auto, Car and
HUD starting at boot), without a phone: the update writes nothing to the flash and starts no BMW program anew; the Android Auto settings and the switches
stay; Wi-Fi and Bluetooth are off after it; removing the three apps works. Restarted with the real stick in, first with Wi-Fi, then with all three switched on: all
come up by themselves, BMW's programs stay the same ones, telnet and FTP answer on the cable, `trying` is gone after the first good minute.
Then, the same day, wireless Android Auto with a real phone and the stick doing the encryption (emulator): paired anew, the picture 12 s later; in the
first 2 minutes 8584 frames opened by the stick, none left to software, none forged, no interruption. About 23 pictures a second came from the phone, 16
were shown. "Laggy but functional" (user), as before: the emulated processor had 10 to 18 % left on average and nothing in the busiest second. In a 10 s
sample `naad` used the most of it, then `io-net`; cicwlan about half as much as either. How much of the lag stays in the car: step 11.

### In the car, 2026-12-31 (steps 1 to 8 passed)

- 1 `look`: GO, 95 MB free. The first try got no answer: the CIC's network was not up yet.
- 2 install: hard disk only, all files as sent, the 18 Android Auto settings and "Starts at boot" kept, no BMW program started anew.
- 4 Android Auto by cable: as before, picture after 6 s, 21 to 25 pictures a second.
- 5 the first restart changed nothing: Wi-Fi had been set to "Starts at boot" and then to "Off" (Status app's log; it shows "not available" for an app that is
  Off). Second time: our module loaded by itself, **radio ready after 33 s** (3.8 s by hand in part A; the CIC is busy at a start), no trouble in the first minute.
- 7 paired, wireless Android Auto by itself: **20 to 24 pictures a second, "equally fast as in cable"** (user). The stick opened all but 35 of the first 9975
  frames, those went to the software, none forged. Processor 44, 11, 24, 12 % idle by minute, nothing left in the busiest second. Of a 20 s sample
  naad 9 %, `io-net` 8 %, `io-usb` 3 %, cicwlan 3 %, cicbt under 1.5 %. 72 MB free (79 by cable).
- 8 calls: one with Android Auto running; during a second one Wi-Fi off at the phone and on again: Android Auto back about 8 s after its session had
  ended, our stick known as a headset meanwhile, **the call went on** (naad's log; the sound was not measured).
- Found: **the assistant's voice broke up in a long answer.** Not the Wi-Fi: our player started the sound device with its first block; the device stopped again at
  once and got one block per start until the answer's end. Reproduced in the emulator with the car's own `io-audio` (816 breaks, 68 % played; now 0 and
  100 %). Fixed in `car/apps/aa/voice-out.patch`. **In the car UNTESTED.**

**The Wi-Fi and Bluetooth work is complete** (user, 2026-12-31). Not yet seen in the car, no work open: Bluetooth starting with the CIC (its switch is the one
that started Wi-Fi) and a long time with everything on. The next time in the car also brings the two fixes:

1. You: `partb.sh install --dry-run --target car`, then without `--dry-run` (the supervisor). Good: "the plugin on the flash is this version: no flash write". STOP
   at anything else about the flash.
2. You: `partb.sh install aa --target car` (the voice), then restart the CIC once.
3. A long answer of the assistant, wireless and once by cable. Good: no breaks; in the log 0 underruns.
4. Steps 9 to 11.

Rehearsed on 2026-12-31 on an emulated unit with the car's platform (65492401ec3f): the update changes the supervisor and the version file on the hard disk,
no flash window, the switches stay, the supervisor saves a switch within 2 s. A switch set 3 s before the power goes is still set after it (three kinds; a file
nobody saves is lost).

**Way back**, from small to large; none writes to the flash:

- Status app, Wi-Fi and Bluetooth Off, then a restart. Works without any network. After two starts in a row without one good minute Wi-Fi does the first by itself.
- `cic car uninstall wifi` and `cic car uninstall bt` (the same command line as the install).
- The older Android Auto: `sh var/cartest/oldaa.sh install aa --target car` in the wifi folder (its files compared with the car's, all 12 the same). Its settings stay.

## What we learn from it

How long the radio needs to start (20 to 100 s in the emulator), the speed, how long data waits for a dozing phone, how busy the CIC's processor is, and
with that how much of the lag was the emulator. All of it is in the driver's log.

## Open

- The cable and the stick at the same time need a USB hub in the glovebox: not tested, also not whether the port gives enough power for both.
