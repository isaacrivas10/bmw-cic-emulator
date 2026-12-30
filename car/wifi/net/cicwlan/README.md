# cicwlan: the stick's driver

Step 2 of the in-house Wi-Fi driver ([../README.md](../README.md) is step 1, [../DESIGN.md](../DESIGN.md) the plan and what
became of it). `cicwlan` is one program that runs a TP-Link Archer T2UB Nano (Realtek RTL8821CU, USB `0bda:c820`) as
a 5 GHz access point and passes Ethernet frames to and from the CIC's interface through `/dev/cicnet`.

**State (2026-12-30): two halves.**
**Everything above the radio works end to end in the emulator against simulated phones: joining, the WPA2 handshake,
encryption, the gate, the CIC's own network stack behind it.**
**The radio itself starts from rtw88's knowledge alone, sends our beacon and answers probe requests, but an open
problem remains: in some periods of a minute or more, and in some whole runs, the Mac next to it neither finds the
network nor gets our answers, while we still receive the Mac's probe requests. The cause is not found (see "The open
problem with the radio"). No real phone has joined yet; never run on a car.**

    phone ~ stick - cicwlan - /dev/cicnet - devn-cicnet.so in io-net - en1 (192.168.50.1)
              USB:  radio_usb.c (libusbdi)   chip.c (the chip)
              802.11: mlme.c (joining)  wpa.c (handshake)  data.c (frames, CCMP)  gate.c (what may pass, DHCP, ARP)

## What it does

- **Up to 4 devices**, each with its own key and its own address `192.168.50.2` to `.5` (DHCP from cicwlan itself, no
  router and no DNS, so a phone keeps its own internet). A fifth gets "no room".
- **Nobody is dropped by a timer.** A device that has its keys keeps its place, also when frames arrive that say it
  left or wants to join again: anybody in range can send those. Its keys are replaced only by a new handshake finished
  with the right password. A place is given to a fifth device only when its holder has been asked and not heard for 90 s.
- **WPA2 with CCMP, one password** of 12 to 63 characters. The handshake is ours (`wpa.c`); every cryptographic
  operation is Mbed TLS's. A key goes into use at exactly one place in the code, and packet numbers are never set back.
- **Default deny** (`gate.c`): a device reaches only `192.168.50.1`, only ping and the ports of `wifi.conf` (ssh, 22,
  is always one), and the answers to connections the CIC opened. Never telnet or FTP, also not when listed. Not the
  cable address, not another device, nothing the CIC forwards. ARP and DHCP are answered by cicwlan and never reach the CIC.
- **5 GHz without radar channels only**: 36, 40, 44, 48, 149, 153, 157, 161. 20 MHz, 802.11a rates (6 to 54 Mbit/s).
  Transmit power comes from the stick's own calibration and is capped by the lowest limit rtw88's table has for the
  channel; a stick without calibration values is refused. The efuse is only read.
- **The stick may come and go.** Not there at the start: it waits. Pulled out: the interface stays, link down. Back: it
  starts again. If a start fails it is tried again after 5 s, then 10 s ... up to 80 s.

## Files on the unit

    DIR/wifi.conf               name=, password=, channel=36, port=20080 (one line per port)   mode 600
    DIR/seed                    32 random bytes; replaced at every start; no seed = no start    mode 600
    DIR/fw/rtw8821c_fw.bin      Realtek's firmware (fw/LICENCE.rtlwifi_firmware.txt)

    mount -T io-net /path/devn-cicnet.so; ifconfig en1 192.168.50.1 netmask 255.255.255.0 up
    LD_LIBRARY_PATH=/lib ./cicwlan DIR        # needs the car's /lib/libusbdi.so.2

`kill -TERM` ends it with the radio off. `kill -USR1` writes the chip's state into its log.
`/dev/shmem/cicwlan.status` has one line of counters.

## Build and test

    sh car/wifi/net/build.sh                 # the module
    sh car/wifi/net/cicwlan/build.sh         # cicwlan, and cicwlan-test (a TCP connection in place of the stick)
    sh car/wifi/net/cicwlan/tests/host.sh    # on this computer, with the address and undefined-behaviour sanitizers
    sh car/wifi/net/cicwlan/tests/emu.sh SSHPORT RADIOPORT     # in a running emulator unit, about three minutes

Mbed TLS comes from the Android Auto app's submodule; in a worktree without it set `CIC_AA_SOURCES`.

`tests/host.sh` runs `test_wl.c` (5872 checks: published values for the key derivation and the frame encryption; a
second writing of the phone's side; frames cut at every length; 300000 frames of noise; replays; wrong password; lost
messages; the repeated message 4 of "KRACK"; the fifth device; the 90 s rule both ways; every row of the gate) and
`test_chip.c` (the chip's start-up against a pretend chip: the efuse is never written, power stays under the limits,
only our channels, and a stick that stops answering at any of the 3900 register accesses ends the start with an error).

`tests/emu.sh` runs the real program behind the real module and the CIC's real network stack; `tests/stations.py`
plays the phones and does its side of the handshake and of the encryption with Python's own libraries.

## A test with a real phone (emulator, not the car)

    sh car/wifi/net/cicwlan/tests/phone.sh start SSHPORT QMPSOCKET
    sh car/wifi/net/cicwlan/tests/phone.sh status SSHPORT QMPSOCKET     # wait for "network ... devices may join"
    ... on the phone: join the network of var/cicwlan-phone/wifi.conf ...
    sh car/wifi/net/cicwlan/tests/phone.sh stop SSHPORT QMPSOCKET

First see whether the phone lists the network at all and keeps listing it for some minutes (the open problem below).
Expected then: the phone joins and says "no internet"; its address is `192.168.50.2`; `status` shows `devices=1 joined=1`.
From the unit, `ping 192.168.50.2` is answered. From the phone, `192.168.50.1` answers ping; port 22 is refused
until an sshd listens on `192.168.50.1` (ours listens on the cable address only: see DESIGN.md); telnet and FTP stay silent.
With a second and third phone: `.3`, `.4`. Things worth trying: phone screen off for some minutes and then a ping from
the unit (frames are kept while it sleeps); Wi-Fi off and on at the phone; `kill -9` of cicwlan and start again.

## Measured (emulator, 2026-12-30)

| what | result |
|---|---|
| start with the real stick, from "found" to "radio ready" | 17 to 96 s, most runs about 20 s (about 3900 register accesses; the emulator needs 5 to 25 ms for each; the car is untested) |
| beacon | found by the Mac's scan for our name: channel 36, -34 to -39 dBm, interval 100, WPA2 Personal, 802.11a. **Not in every period: see below** |
| probe requests | received and answered; handling one, the answer's USB transfer included, took at most 5 ms |
| clean exit (SIGTERM) | radio off: not found 20, 44, 68 and 92 s later |
| started without the stick, stick plugged in later | waits, then starts |
| stick removed while running (QMP `device_del`), plugged in again | "removed", link down, interface and io-net stay, starts again by itself |
| SIGTERM or SIGKILL, then start, stick not unplugged | starts (the chip is switched off and on first) |
| `tests/emu.sh` (46 cases; PASS on its last two runs, the last with the final build) | see the script; 4 simulated phones, 25 pings each at once: all back; SIGKILL during traffic: link down at once, io-net alive |
| CIC to a simulated phone, encrypted, as fast as the CIC sends | 1.7 to 2.1 Mbit/s (AES in software on the emulated CPU, and the test's TCP connection) |
| the unit over both sessions with the stick (48 and 39 minutes) | 0 resets, 0 watchdog failures, guard report 0 FORBIDDEN in both |

## The open problem with the radio (2026-12-30, not solved)

Seen with the Mac 30 cm away as the only receiver; it scans for our network's name and says "found" or not.

- In one run of 8 minutes with nothing changed (registers read every 10 s: all the same): not found for 2.6 minutes,
  found, lost, found for 1.8 minutes, then not found for 2 minutes.
- In two runs it was not found in 110 s after the start; in others at the first scan, 4 s after "radio ready".
- In a run where it was not found in 10 scans we received and answered 4 of the Mac's probe requests, each within
  5 ms. So we hear the Mac in such a period and the Mac does not hear us.
- The chip says in every state that it puts the beacon on its way each interval (the same event bits), its queues are
  empty, the transmit pause register is 0, the grant lines read "Wi-Fi yes, Bluetooth no".
- The Mac's scan is a weak instrument: it keeps a found network listed for about 20 s, repeats old results when asked
  quickly, and seems to probe channel 36 only for a name it has seen before. That explains some of the pattern, not the
  unanswered probe answers.

Tried without settling it: the antenna switch position (rtw88's for this board type is in the code now), rtw88's
coexistence register setup (added; before it, four starts in a row after a restart were not found), "Bluetooth never"
on the grant lines (no better; three starts without any reception), the calibration a second time.

Suspects, in the order we would look: (1) the stick's Bluetooth half and the antenna path the two share on this board
type (rtw88 has some 4000 lines of coexistence logic; we took only the register settings it ends with at 5 GHz);
(2) what rtw88 does every 2 s and we do not: adjusting the receiver's gain to the noise, which also decides when the
chip thinks the air is free to send; (3) the calibration by the firmware.
A phone (or a second Wi-Fi adapter that only counts our beacons) is the next test: it tells in a minute whether the
beacon stops.

## Known weaknesses

- **The open problem above.**
- **No real phone yet.** Everything about real radio conditions is untested: timing of the answers, sleeping phones,
  range, speed.
- After `kill -9`, and when the stick loses its USB connection but keeps power, the chip may go on sending its beacon
  by itself until cicwlan starts it again; nobody can join meanwhile.
- 802.11a only: at most 54 Mbit/s on the air, fixed at 24 Mbit/s with the chip's fallback to slower rates. No 40 MHz,
  no 802.11n/ac, no rate adaptation, no adjustment of the receiver's gain or of power over temperature (rtw88 does these
  in its periodic work; not built).
- No protected management frames: somebody in range can keep sending "this device sleeps" for a device and so hold
  its traffic back, as with any WPA2 network without them. It cannot make us drop the device.
- The group key is handed out (devices expect one) and never changed; we send nothing to groups.
- Each change of "frames are waiting for a sleeping device" rewrites the beacon in the chip: a few register accesses,
  slow in the emulator.
- A frame whose USB size is a multiple of 512 bytes is followed by an empty transfer; that path was not hit on the stick yet.
- The CCMP speed on the car's CPU is untested.
- `cicwlan` needs `/lib/libusbdi.so.2` on the library path (`LD_LIBRARY_PATH=/lib` in the emulator's ssh shell).

## License

Our own code: PolyForm Noncommercial like the rest of `car/`. `rtw8821c_data.h` is generated from Linux rtw88 v6.12
(register names, start-up tables, power sequences; BSD-3-Clause, Copyright Realtek, notice in the file); `tools/gen_rtw88.py`
makes it. `fw/rtw8821c_fw.bin` is Realtek's, unmodified, from linux-firmware (tag 20241210), under
`fw/LICENCE.rtlwifi_firmware.txt`. Mbed TLS (Apache-2.0 or GPL-2.0-or-later) is linked in. Nothing from
`third_party/bmw-cic-mmi`.
