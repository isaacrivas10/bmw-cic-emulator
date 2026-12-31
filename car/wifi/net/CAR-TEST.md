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

## Part B: as apps (only after part A was good, on your separate go)

1. The branch `wifi` is merged, and the installer rehearsal on the emulator is green.
2. `cic car install wifi bt aa`: hard disk only. The plugin on the flash is already this version (update of 2026-12-28), and the installer says so
   before it does anything; if it wants to write to the flash, we stop.
3. In the Status app: Bluetooth and Wi-Fi to "Starts at boot". Restart the car.
4. Expected: Wi-Fi and Bluetooth come up by themselves. After two starts without a good minute Wi-Fi switches itself off.
5. Pair the phone, wireless Android Auto, one drive with the log.
6. **Calls:** a call through the Combox while Android Auto starts wirelessly, and one during it. Our stick poses as a headset for up to 5 s then; that
   this does not disturb a call is not proven.

Way back: Wi-Fi Off in the Status app (works without any network) and a restart; or `cic car uninstall wifi bt`.

## What we learn from it

How long the radio needs to start (20 to 100 s in the emulator), the speed, how long data waits for a dozing phone, how busy the CIC's processor is, and
with that how much of the lag was the emulator. All of it is in the driver's log.

## Open

- The cable and the stick at the same time need a USB hub in the glovebox: not tested, also not whether the port gives enough power for both.
