# cicwlan: the stick's driver

Step 2 of the in-house Wi-Fi driver ([../README.md](../README.md) is step 1, [../DESIGN.md](../DESIGN.md) the plan and what
became of it). `cicwlan` is one program that runs a TP-Link Archer T2UB Nano (Realtek RTL8821CU, USB `0bda:c820`) as
a 5 GHz access point and passes Ethernet frames to and from the CIC's interface through `/dev/cicnet`.

**State (2026-12-30): two halves.**
**Everything above the radio works end to end in the emulator against simulated phones: joining, the WPA2 handshake,
encryption, the gate, the CIC's own network stack behind it.**
**The radio starts from rtw88's knowledge alone, and the Mac next to it finds the network in every scan (92 of 92 with
the first two faults below fixed). One real Android phone joined through the stick and stayed connected, in the emulator and on 2026-12-31 in the car ([../CAR-TEST.md](../CAR-TEST.md)).**

    phone ~ stick - cicwlan - /dev/cicnet - devn-cicnet.so in io-net - en1 (192.168.50.1)
              USB:  radio_usb.c (libusbdi)   chip.c (the chip)
              802.11: mlme.c (joining)  wpa.c (handshake)  data.c (frames, CCMP)  gate.c (what may pass, DHCP, ARP)  gate6.c (the same for IPv6)

## What it does

- **Up to 4 devices**, each with its own key and its own address `192.168.50.2` to `.5` (DHCP from cicwlan itself, no
  router and no DNS, so a phone keeps its own internet). A fifth gets "no room".
- **Nobody is dropped by a timer.** A device that has its keys keeps its place, also when frames arrive that say it
  left or wants to join again: anybody in range can send those. Its keys are replaced only by a new handshake finished
  with the right password. A place is given to a fifth device only when its holder has been asked and not heard for 90 s.
- **WPA2 with CCMP, one password** of 12 to 63 characters. The handshake is ours (`wpa.c`); every cryptographic
  operation is Mbed TLS's. A key goes into use at exactly one place in the code, and packet numbers are never set back.
- **Default deny** (`gate.c`): a device reaches only `192.168.50.1`, only ping and the ports the apps name (below; ssh,
  22, is always one), and the answers to connections the CIC opened. Never telnet or FTP, also not when listed. Not the
  cable address, not another device, nothing the CIC forwards. ARP and DHCP are answered by cicwlan and never reach the CIC.
- **IPv6 only for a program that asks for it, as strict** (`gate6.c`; "IPv6" below). Nobody asks: every IPv6 frame is dropped. The CIC's own network
  never sees any.
- **5 GHz without radar channels only**: 36, 40, 44, 48, 149, 153, 157, 161. 20 MHz, 802.11a rates (6 to 54 Mbit/s).
  Transmit power comes from the stick's own calibration and is capped by the lowest limit rtw88's table has for the
  channel; a stick without calibration values is refused. The efuse is only read.
- **The stick may come and go.** Not there at the start: it waits. Pulled out: the interface stays, link down. Back: it
  starts again. If a start fails it is tried again after 5 s, then 10 s ... up to 80 s.

## Files on the unit

    DIR/wifi.conf               name=, password=, channel=36   mode 600
    DIR/../APP/network.conf     the ports each app opens: see "For apps"
    DIR/seed                    32 random bytes; replaced at every start; no seed = no start    mode 600
    DIR/rtw8821c_fw.bin         Realtek's firmware (fw/LICENCE.rtlwifi_firmware.txt)

    mount -T io-net /path/devn-cicnet.so; ifconfig en1 192.168.50.1 netmask 255.255.255.0 up
    LD_LIBRARY_PATH=/lib ./cicwlan DIR        # needs the car's /lib/libusbdi.so.2

`kill -TERM` ends it with the radio off. `kill -USR1` writes the chip's state into its log.
`/dev/shmem/cicwlan.status` has one line of counters.

## Build and test

    sh car/wifi/net/build.sh                 # the module
    sh car/wifi/net/cicwlan/build.sh         # cicwlan, and cicwlan-test (a TCP connection in place of the stick)
    sh car/wifi/net/cicwlan/tests/host.sh    # on this computer, with the address and undefined-behaviour sanitizers
    sh car/wifi/net/cicwlan/tests/emu.sh SSHPORT RADIOPORT     # in a running emulator unit, about three minutes; with a third word, ipv6, only that part

Mbed TLS comes from the Android Auto app's submodule; in a worktree without it set `CIC_AA_SOURCES`.

`tests/host.sh` runs `test_wl.c` (762546 checks, each case with and without a pretend chip that encrypts: published values for the key derivation and the frame encryption; a
second writing of the phone's side; frames cut at every length; 300000 frames of noise; replays; wrong password; lost
messages; the repeated message 4 of "KRACK"; the fifth device; the 90 s rule both ways; every row of both gates) and
`test_chip.c` (the chip's start-up against a pretend chip: the efuse is never written, power stays under the limits,
only our channels, and a stick that stops answering at any of the 3900 register accesses ends the start with an error).

`tests/emu.sh` runs the real program behind the real module and the CIC's real network stack; `tests/stations.py`
plays the phones and does its side of the handshake and of the encryption with Python's own libraries.

## A test with a real phone (emulator, not the car)

    sh car/wifi/net/cicwlan/tests/phone.sh start SSHPORT QMPSOCKET
    sh car/wifi/net/cicwlan/tests/phone.sh status SSHPORT QMPSOCKET     # wait for "network ... devices may join"
    ... on the phone: join the network of var/cicwlan-phone/wifi.conf ...
    sh car/wifi/net/cicwlan/tests/phone.sh stop SSHPORT QMPSOCKET

First see whether the phone keeps listing the network for some minutes.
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
| its IPv6 part (30 cases, 2027-01-01) | 2 simulated phones and `tests/six.c` as the program; 2000 packets of 1400 bytes each way, none lost: 6.2 Mbit/s to the phone, 5.3 from it; a program that hangs: its frames are dropped, IPv4 goes on at the same pace |
| IPv6 with a real Android phone and the stick (emulator, 2027-01-01) | beside wireless Android Auto: the phone's mDNS reaches `tests/six.c`, the phone answers its ping; the program killed: IPv6 off at once, Android Auto goes on; the phone's Wi-Fi switched off and on: the program gets `L`, then `J`, and Android Auto comes back. Untested: CarPlay, an iPhone, the car |
| CIC to a simulated phone, encrypted, as fast as the CIC sends | 1.7 to 2.1 Mbit/s (AES in software on the emulated CPU, and the test's TCP connection) |
| a real Android phone, one session of 14 minutes | joined at the first try once fault 3 below was fixed; ping answered; no disconnect, also over about 4 minutes with the screen off, ping answered after it |
| speed with that phone, 5 MB over TCP (`cnsock http`, port 20080), one frame per USB transfer | CIC to phone 2.3 Mbit/s, phone to CIC 2.6 Mbit/s |
| the same with bundles | CIC to phone 4.3 Mbit/s, phone to CIC 3.3 Mbit/s; nothing dropped by the driver |
| to the stick, 1500-byte group frames (`bench_air.c`) | one frame per transfer: 4.4 Mbit/s; bundles: 18.0 Mbit/s, 0.67 ms per frame, about what a frame needs on the air at 24 Mbit/s |
| from the stick, loopback mode 0x0b (`bench_air.c`) | 2000 of 2000 back, twice, 14.7 and 20.3 Mbit/s with 6 and 9 frames on their way; with 16 on their way 22 Mbit/s with 8 receive transfers, 9 to 12 with 4. Without a limit the chip's 16 KB buffer overflows and frames are lost |
| 300 frames to a device that is not there | 68 ms each with the chip's own limit of repeats, 23 ms with 12 (`REG_RETRY_LIMIT`); the radio stays on |
| wireless Android Auto with a real phone, its screen off for more than 3 minutes (2026-12-31) | no drop; frames waited 17 to 22 ms on average for the dozing phone, 140 ms at most, none thrown away; before the waiting frames were announced at once: answers after 96 ms on average, 309 ms at most, 99 frames a minute lost |
| **in the car** (2026-12-31, by hand, gate G4) | radio ready after 3.8 s; a phone joined at once; down 3.7 and 5.8, up 4.9 and 5.1 Mbit/s; the processor is the limit, half of it is this driver; stick pulled out and put back: on again by itself; details in `../CAR-TEST.md` |
| four hours with the stick, Bluetooth and Android Auto waiting beside it, no phone | the network found by the Mac at -40 or -41 dBm in all 48 checks; no program ended or grew |
| a phone's ssh to 192.168.50.1 | answered by the CIC's sshd |
| download by a phone while the stick's Bluetooth is visible | 5.6 Mbit/s |
| stick pulled out during such traffic, put back | removed, found, radio on again, traffic goes on |
| the unit over both sessions with the stick (48 and 39 minutes) | 0 resets, 0 watchdog failures, guard report 0 FORBIDDEN in both |

## As an app (`car/apps/wifi`)

An app without a page: `cic car install wifi`, then Off / Starts at boot in the Status app (Off after an install).  `wifi.sh` loads the
module, gives `en1` its address and starts cicwlan under the supervisor, which starts it again when it dies or gives no sign of life for
20 s.  `trying` in the app's directory counts the starts that did not reach one good minute; after two in a row Wi-Fi switches itself
Off.  The name and the password are made by `build.sh` (`car/apps/wifi/build/wifi.conf`) and kept across updates.

## For apps

The Wi-Fi is an ordinary network interface of the CIC: any program uses it with ordinary sockets, at 192.168.50.1. An app that does not use it, or
only connects to a device itself, does nothing special and needs no file.

A port of the CIC that **devices** may reach is opened in one of two ways, whichever suits the app:

- **While it runs:** open the socket `/dev/shmem/wifi` (local, `SOCK_STREAM`), write `open 5288`, read `ok` (or `failed` and why). The port is open
  until the socket is closed or the program ends.
- **Without a line of code:** `network.conf` in the app's directory, with `port=5288`, one line each. Open while the app is not switched Off in the
  Status app, from at most 5 s after a change on.

TCP and UDP, at most 15 ports for all together. Telnet (23) and FTP (20, 21) are refused. The log says what is open and for whom.

ssh to 192.168.50.1 is passed on to the cable address, where the CIC's sshd listens (`gate.c`).  Telnet and FTP never are.

### IPv6

The CIC's own network has no IPv6. A program that needs it (wireless CarPlay does) brings its own and gets the Ethernet frames from here: open the socket
`/dev/shmem/wifi`, write `frames ipv6`, read `ok MAC ADDRESS`, the CIC's hardware address and its IPv6 address `fe80::...`; the program uses these two and
no others. From then on both sides write records: 2 bytes length (high byte first) of what follows, 1 byte kind, the rest.

| kind | direction | the rest |
|---|---|---|
| `F` | both | one Ethernet frame, 14 to 1514 bytes, without check sum |
| `O` | from the program | 2 bytes, a port: devices may reach it. The same comes back with one more byte: 1 = open, 0 = never open, or more than 32 |
| `C` | from the program | 2 bytes, a port: closed again, at once, also for connections to it |
| `J`, `L` | to the program | 6 bytes: the device with this hardware address has joined, has left. A device that just goes away is not noticed: its `L` comes when it joins again, right before the new `J`, when its place is given away or when the radio goes off. A program that must know sooner needs a time limit of its own |

What passes:

- From a device's own `fe80::` address to the CIC's: ping; TCP and UDP to a port the program has opened; answers to connections the program opened.
  The list is the program's own: it opens nothing for IPv4, and `open PORT` and `network.conf` open nothing here. Telnet, FTP and ssh are refused.
- mDNS (UDP 5353 to `ff02::fb`), if the program has opened 5353. What the program sends to this group goes to each joined device as a copy of its own.
- Questions for an address ("neighbour solicitation") are answered by cicwlan, both ways; the program need not answer any, and it gets no answer to
  one about its own address, so that a stack that checks whether its address is free finds it free.
- Nothing else: no other group, router, extension header, piece of a packet or address, and nothing from one device to another.

One program at a time; another one reads `failed another program has IPv6`. The program starts with no port open, and everything ends with the socket. cicwlan
never waits for it: a frame it has no room for is dropped and counted (`full6` in the status line; `dropped6_up`, `dropped6_down`: what the gate dropped).

`tests/six.c` is the smallest such program.

The log (`/mnt/hbuser/cicapps/log/wifi.log`): once a minute with traffic the amount, the best second, repeats, lost frames, devices and how
idle the processor was; and when a device falls silent or is heard again.

## The stick encrypts (2026-12-31)

The chip encrypts what we send and opens what the devices send, each with its own key (`chip_key()`; from rtw88 `sec.c`). If it
does not take a key, the driver does the work in software as before. With us stay the handshake, the packet numbers and the check
for repeated ones. A frame the chip finds forged comes marked as such, is counted in the log's last-minute line and thrown away.

| check | result |
|---|---|
| sending, the stick's own loopback, opened by our software (`tests/seal_air.c`) | 597 and 599 of 600 arrived, none wrong |
| receiving in the loopback | nothing arrives once the chip has the sender's key, whatever the setting; so it was checked over the air: |
| receiving from a real phone, 5 MB each way (emulator) | 5700 frames opened by the stick, 0 left to software, 0 marked forged |
| wireless Android Auto with a real phone (emulator), first 2 minutes | 8584 frames opened by the stick, 0 left to software, 0 marked forged; no interruption |
| **the chip given a wrong key while the phone kept sending** (a build for this test only) | 191 frames in 50 s: **0 passed as good, all 191 marked forged** |

Not tried: a frame with the right key and single bits changed, over the air. The chip has one check value for both cases (**inferred**: caught too).

## How frames go over USB (2026-12-30)

Each USB transfer costs a fixed wait. One frame per transfer, each waited for, was 2.7 ms per frame to send; the CIC's own work
is small beside it (`tests/bench.c`, emulator: encrypt 0.35 ms, decrypt 0.39 ms, through `/dev/cicnet` 0.13 ms per 1500 bytes).

- **To the stick**: up to 3 data frames in one transfer (the chip's limit in rtw88), up to 4 transfers of the CIC's traffic on
  their way, 4 more kept for frames of our own. The main loop does not wait for them. A bundle that is not full goes out at once
  while the stick has little to do. When it is busy, frames stay in the module's queue (`radio_room()`). Login and other
  management frames still go one by one and are waited for: the login's first message must not overtake the "yes, joined".
- **From the stick**: the chip bundles frames up to 3 pages of 4 KB or about 1 ms (`REG_RXDMA_AGG_PG_TH` = 0x2003; the largest
  transfer seen was 12992 bytes, below the 16 KB rule). 8 transfers wait for it at any time.

`tests/bench_air.c` measures both with the stick and without a phone; for receiving it uses the chip's loopback mode 0x0b, in
which sent frames come back as received ones.

## What limits the speed in the emulator (2026-12-30)

With a phone: 2.3 to 4.6 Mbit/s down, 2.6 to 3.9 up, different from run to run. Measured one after the other:

| suspect | result |
|---|---|
| repeats on the air | no: 0.08 per frame to the phone, 1 % of the phone's frames; the phone sends at 54 Mbit/s |
| the CIC's TCP window (22 KB send, 16 KB receive by default) | no: with 128 KB 3.9 instead of 3.6 up, 2.3 instead of 4.6 down |
| USB | no: 17 Mbit/s with half of the processor idle |
| the processor | **yes**: 0 to 2 % idle during the download, about 10 % during the upload, 88 % at rest |

Most of it is `io-net`: about 0.9 ms per frame through our module. BMW's own cable driver is no better off there: 5 MB to the Mac at
10 Mbit/s with no idle time, 78 % of it `io-net`. In QEMU's profile the time goes into page table misses of the emulated SH-4
(`get_physical_address`, `tcg_tb_lookup`), hardly any into the guest's own code. The real processor does these in hardware and a short
handler, so the car should do better (inferred, not measured).

## Three faults (2026-12-30, fixed): two in how we used the USB library, one in the chip's settings

At first the Mac often did not find the network (5 of 42 scans; cicwifi on the same stick: 42 of 42). It was not the
radio: a recording of the USB traffic (QEMU, `usb-host` with `pcap=`) next to our own log showed two faults in `radio_usb.c`.

1. **Every second received frame was lost.** The receive transfers were 32 KB. The likely mechanism (inferred): the USB
   controller needs two parts for one that large, a frame ends the first part, and the second one takes the next frame
   without telling us. So every second probe request had no answer. With 16 KB: 10 of 10 answered, network found in 60 of
   60 scans over three starts, then 32 of 32 over four (proven). **Rule: no receive transfer above 16 KB.**
2. **Two transfers sent one after the other overwrote each other.** `usbd_io()` without a function to call came back
   from an OUT transfer before the stick had taken it. The firmware never got its first message. Now each one is waited for.

3. **A phone said "wrong password"** (found with the first real phone). The chip's receive filter `BIT_CBSSID_DATA` ("only
   data of my network") was on. It is for a device that joined a network; rtw88 never sets it. Three attempts failed alike:
   our first login message went out four times, no answer reached us, wrong passwords counted: 0. Without the filter the same
   phone joined with the same password. The log now says when a device did not finish joining, and how far it got.

Not the cause of the first, each tried alone: antenna and Bluetooth settings, "time sharing off" (H2C 0x60), our address, the
network's name, 40 MHz, EDCA and beacon timing, more elements in the beacon, the radio tables of board type 4 instead of 2
(same signal within 2 dB, so rtw88's choice stays).

## Known weaknesses

- **In the car the processor is the limit too** (2026-12-31): at 5 to 6 Mbit/s nothing is left of it, up to 48 % goes to this driver. That was with the
  encryption in software. The stick does it now (above); how much that gains in the car is unmeasured.
- A device that walked away while the CIC still sends to it holds up the others: 23 ms for each frame until TCP gives up.
- **Quick replugging can leave the stick unseen** (emulator): the car's `io-usb` then takes no new USB device at all until the unit
  restarts. It also happens without any program of ours running, so it is not cicwlan; whether it is the emulator's USB
  controller or `io-usb` itself, and so whether the car does it, is untested.
- **One phone, one session.** Untested: a second real phone, hours with a phone, range, coming back by itself after the radio was off.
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
- `cicwlan` needs `/lib/libusbdi.so.2` on the library path (`LD_LIBRARY_PATH=/lib` in the emulator's ssh shell).

## License

Our own code: PolyForm Noncommercial like the rest of `car/`. `rtw8821c_data.h` is generated from Linux rtw88 v6.12
(register names, start-up tables, power sequences; BSD-3-Clause, Copyright Realtek, notice in the file); `tools/gen_rtw88.py`
makes it. `fw/rtw8821c_fw.bin` is Realtek's, unmodified, from linux-firmware (tag 20241210), under
`fw/LICENCE.rtlwifi_firmware.txt`. Mbed TLS (Apache-2.0 or GPL-2.0-or-later) is linked in. Nothing from
`third_party/bmw-cic-mmi`.
