# Step 2: the driver process (the design, and what was built)

Step 1 gave the CIC an Ethernet interface whose frames come from and go to `/dev/cicnet` ([README.md](README.md)).
Step 2 is the program on the other side: it runs the RTL8821CU stick as an access point for up to four devices.
Labels: **proven** = seen in a file or a test of ours, **inferred**, **untested**.

## 0. Built 2026-12-30 (`cicwlan/`, [its README](cicwlan/README.md)), against this plan

| planned | built |
|---|---|
| one process, one loop, pulses; libusbdi's thread only queues (§1) | as planned (`main.c`, `radio_usb.c`); a failure of the stick is only noted where it happens and acted on from the clock pulse, outside the access point's code |
| handover through `/dev/cicnet` (§1) | as planned; **proven** in the emulator with SIGKILL during traffic and with the stick removed |
| 4 stations, fifth refused, 90 s rule (§2) | as planned and decided; **proven** on the Mac (`test_wl.c`) and with simulated phones in the emulator |
| a station leaves when it says goodbye (§2) | **changed**: a device that has its keys keeps its place whatever unprotected frame names it; only a finished new handshake replaces its keys. A goodbye from a keyed device is counted and ignored; its place falls under the 90 s rule |
| Mbed TLS for all cryptography (§3) | as planned; plus `mbedtls_ccm` for the frames: the chip encrypts nothing |
| handshake checked against published values and a real `wpa_supplicant` (§3) | published values for the key derivation (802.11 PRF) and CCMP: **proven**. No `wpa_supplicant` on the Mac: instead the phone's side written twice more, in C and in Python with other libraries. One real Android phone: joined, **proven** (emulator with the stick) |
| chip start-up from rtw88, tables as data (§4) | came up from rtw88 alone (**proven**: beacon found by the Mac, probe requests answered); the early gaps were two faults in our USB code, fixed (cicwlan/README.md). Taken as data: the start-up tables, the power sequences, **and rtw88's register and bit names with their numbers** (`reg.h` and part of `rtw8821c.h`), all in the generated `rtw8821c_data.h` |
| 20 MHz first, 40 MHz as an option | 20 MHz with 802.11a rates only. 40 MHz needs 802.11n, and with it block acknowledgements and reordering: not built; `width=40` is refused |
| the gate (§5) | as planned, stricter: ARP in both directions is answered by cicwlan (the CIC never sees a device's ARP), IP packets with options and pieces of packets are dropped, a frame from the CIC goes to the device that holds the IP address now |
| ssh on `192.168.50.1` by a second `ListenAddress` (§5) | **not done**: it is a change to sshd's configuration, outside this step. Until then port 22 on Wi-Fi is refused by the CIC |
| start from the supervisor (§6) | nothing built for it, as decided |
| sleeping phones | **added**: frames for a device that says it sleeps are kept (8 each) and announced in the beacon |

## 1. One process, one loop

    cicwlan (priority 9, below the HMI's 11 and io-net's 10)
      one channel, one MsgReceive loop:
        pulse "frame from the CIC"   ionotify() on /dev/cicnet  ->  read() until EAGAIN
        pulse "USB transfer done"    from the libusbdi callback thread, which only queues and sends the pulse
        pulse "timer"                beacons' housekeeping, handshake timeouts
      parts, each a file with a host test:
        usb.c      libusbdi (BMW's io-usb): find 0bda:c820 / 2357:013c, bulk in, bulk out, register reads and writes
        chip.c     power on, firmware download, tables, channel, beacon, keys into the chip
        mlme.c     802.11 management: beacon content, probe, authentication, association, the 4 stations
        wpa.c      the WPA2 4-way handshake and group key, per station
        data.c     802.11 data frame <-> Ethernet frame, encryption if the chip does not do it
        gate.c     which frames may reach the CIC and which may leave it (section 5), address assignment (DHCP)
        main.c     the loop, wifi.conf, the node

One loop and pulses, because `select()` in two threads of one process failed on this QNX (reported by the earlier cicwifi work, not repeated here) and
because one thread needs no locks. The libusbdi callback thread touches nothing but a fixed queue.

**Handover to the module** is `cicnet.h` as built: `open` → `CICNET_GET_MAC` (used as the access point's own address) →
radio up → `CICNET_SET_LINK 1` → `read`/`write` of whole Ethernet frames. If `cicwlan` dies, `io-net` closes the node:
link down, the interface and its address stay (**proven** in the emulator with SIGKILL in the middle of traffic). The
supervisor starts it again; the devices' keys are gone then, so they join again by themselves (**inferred**: a device
that gets no answer re-associates; how fast is **untested**).

## 2. Four stations, nobody pushed out

A fixed table of 4 entries: address, association number 1-4, state (joining / keyed), pairwise key, counters, IP address
`192.168.50.(1 + number)`. Rules:

- A fifth device gets the association answer "no room" (status 17). No entry is ever taken from a device for being quiet.
- An entry in state *joining* that does not finish the handshake within 10 s is freed (else four failed attempts would fill the table).
- An entry is freed when its device says goodbye (deauthentication, disassociation) or joins again.
- **Decided by the user 2026-12-30:** a device that left without saying goodbye (out of range, switched off) keeps its
  place. It is reused only when a fifth device wants in **and** the holder has been asked and not heard for 90 s. A quiet
  device is asked every 10 s (a sleeping one through the beacon). No device is dropped by a timer, and no place is taken
  from a device that answers.
- Each device has its own session key: WPA2 derives one per device from the password and two random numbers (PTK).
  One password for all, as now. Separate passwords per device are possible (try each on handshake message 2) if wanted.
- Devices do not see each other: frames from one device to another are not passed on (only device ↔ CIC).

## 3. Cryptography: Mbed TLS, nothing home-made

Mbed TLS 3.6.7 is already in the repository as the Android Auto app's submodule (`third_party/bmw-cic-androidauto/third_party/mbedtls`,
`Apache-2.0 OR GPL-2.0-or-later`, **proven** from `library/ccm.c`; all needed files are there: `pkcs5.c`, `md.c`, `sha1.c`, `nist_kw.c`, `ccm.c`, `ctr_drbg.c`, `aes.c`).

| need | Mbed TLS function |
|---|---|
| password → 256-bit key (PBKDF2-HMAC-SHA1, 4096 rounds; once at start, slow on this CPU) | `mbedtls_pkcs5_pbkdf2_hmac_ext` |
| session keys (PRF-384) and message check (HMAC-SHA1-128) | `mbedtls_md_hmac` |
| group key wrapped in handshake message 3 (AES key wrap, RFC 3394) | `mbedtls_nist_kw_wrap` |
| frame encryption CCMP, if not done by the chip | `mbedtls_ccm_*` |
| random numbers (nonces, group key) | `mbedtls_ctr_drbg_*`, seeded from the one-use `seed` file as sshd's pool is; no seed = no start |

What we write ourselves is the handshake's message order and state (four messages, a retry timer, replay counters),
which is protocol, not cryptography. It is tested on the Mac against the key and check values published in IEEE 802.11
(Annex "test vectors") and against a real `wpa_supplicant` on the Mac side of the emulator test. The alternative is
hostapd's authenticator (`src/ap/wpa_auth.c`, BSD-3-Clause): established, but large and written for a newer C than the
SDK's compiler; not proposed.

## 4. Chip start-up: Linux rtw88 as the reference, Realtek's firmware file

- **Reference:** `drivers/net/wireless/realtek/rtw88` of Linux at a fixed tag (v6.12): `rtw8821c.c`, `rtw8821c_table.c`
  (the register tables), `rtw8821cu.c`, `usb.c`, `mac.c`, `fw.c`, `main.c`. All seven start with
  `SPDX-License-Identifier: GPL-2.0 OR BSD-3-Clause`, `Copyright(c) 2018-2019 Realtek Corporation` (**proven**: the file
  heads at that tag were read 2026-12-29). We use it under **BSD-3-Clause**: the tables are copied as data with Realtek's
  notice in the file and in `NOTICE.md`; the start-up sequence is written by us from reading it. Nothing from
  `third_party/bmw-cic-mmi` and nothing from `radio_rtl.c`.
- **Firmware:** `rtw88/rtw8821c_fw.bin` from linux-firmware at a fixed commit, with `LICENCE.rtlwifi_firmware.txt`
  (Realtek, 2010): redistribution of the unmodified binary is allowed with the notice; no modification, no reverse
  engineering; a patent licence for use with an open-source operating system only (**proven**: firmware and licence text were fetched
  from linux-firmware, tag 20241210, into `cicwlan/fw/`; the firmware has the same SHA-256 as the earlier copy). QNX is not open source: the
  patent sentence is a point for the user. The file is loaded into the stick, not into the CIC.
- Access-point mode with this chip and firmware works (**proven** by cicwifi with the real stick in the emulator, 5 GHz).

## 5. Only the allowed ports

What a device on the new interface reaches today, with no filter:

- telnet and FTP: inetd listens on all addresses. **Proven** in the emulator: a simulated device got the FTP greeting and the telnet negotiation at the new interface's address.
- sshd listens on `169.254.199.99:22` only, but the stack accepts a packet for any of its addresses on any interface,
  and IP forwarding is on. A device that sends to `169.254.199.99` through the CIC reaches sshd, and through forwarding
  the cable side and the car's other networks (**inferred** from the listener list and the `forward` option; not tried).
- BMW's firewall rules name only `ppp0` (cicwifi README); they are not relied on.

So `gate.c` in `cicwlan` checks every frame **before** it is written to the node, and drops by default:

| direction | passes |
|---|---|
| device → CIC | ARP for `192.168.50.1` only; DHCP (answered by `cicwlan` itself, never reaches the CIC); ping to `192.168.50.1`; TCP and UDP **to `192.168.50.1`** on ssh's port and the ports that programs or apps have opened (cicwlan/README.md, "For apps"), from the device's own assigned address; packets that belong to a connection the CIC opened |
| CIC → device | only frames from `192.168.50.1` to a joined device's address (nothing forwarded from the cable or the car's networks goes on the air) |

Because the destination must be `192.168.50.1`, neither the cable address nor forwarding can be reached. No driver
process means no frames at all, so a crash closes the gate. For ssh, our own sshd gets a second `ListenAddress
192.168.50.1` (our configuration under `/mnt/hbuser/openssh`), instead of cicwifi's port rewriting. Telnet and FTP are
never listed. The gate is ours (`link.c` of cicwifi is the model) and gets a host test with every row of the table.

## 6. Start, and the rules in CLAUDE.md

Start is from the supervisor (the only boot hook we have): load the module, `ifconfig`, start `cicwlan`. That is after
the HMI is up, later than telnet; starting earlier would need a new boot hook (H6) and is not proposed.

**Needs a new exception before the car: G2b condition 6** ("the supervisor never touches ... a system process") and its
"still halt-and-ask: any other boot hook". Loading `devn-cicnet.so` into BMW's `io-net` at every boot is both. cicwifi's
README names the same condition for `pppd` loading BMW's `npm-pppmgr.so`; this is our own code inside `io-net`, which is
more. Nothing here writes flash (H1-H3 untouched); the files live under `/mnt/hbuser/cicapps` (PERSISTENT).

What makes this the riskiest thing we start at boot: if the module takes `io-net` down, the cable network is gone, and
with it telnet, ssh and FTP — the way `rescue.py` and the `DISABLE` file get in. Proposed conditions for the exception:

1. Off after every install; switched on only in the Status app on the CIC (as "starts at boot" is).
2. Tried once: the launcher writes a marker before `mount -T io-net` and removes it after 60 s of a healthy `io-net`. A marker found at boot means the last try did not end well: Wi-Fi stays off until the user switches it on again on the CIC.
3. The first load on the car is by hand over ssh, user present, not at boot, with a written test plan; `io-net`'s death there costs one restart of the unit (whether the unit resets by itself is **untested**).
4. The module is never unloaded on the car (`umount` waits while an app holds frames, **proven**; there is no need).

Built since (2026-12-30) as the app `car/apps/wifi`, without a change to the supervisor or the shim. Condition 2 differs: Wi-Fi switches
itself off after **two** starts in a row without a good minute, not after one (a short trip would look like a bad start).

Tested in the emulator (2026-12-30, **proven** there, **untested** in the car):

| what | result |
|---|---|
| installed, not switched on | nothing is loaded at boot |
| switched on, restart | starts by itself, also when `io-usb` comes up long after it; the marker is gone after a minute |
| cicwlan killed; frozen | back after 2 s; ended by the supervisor after 20 s and started again; cable and HMI untouched |
| two starts without a good minute (marker written by hand) | Wi-Fi Off, module not loaded, normal boot |
| BMW's `npm-pppmgr.so` loaded after our module | 4000 of 4000 packets there and back, cable fine |
| almost three hours with 4 simulated phones through the module and the CIC's network stack | 3,546,984 pings, all back; `io-net`'s memory the same in all 36 readings; the cable answered in all 35 checks; HMI up |
| `io-net` ended on purpose | the HMI goes on, the unit does **not** reset; cable, telnet, ssh, FTP are gone until the next restart; Wi-Fi can still be switched off in the Status app |

Proposed text for CLAUDE.md, section 1a (for the user to decide; nothing of it is in force):

> ### G4 -- the Wi-Fi app loads our network module into BMW's network process
> - **Allowed:** the app `car/apps/wifi`, started by the supervisor, loads `devn-cicnet.so` into the running `io-net` once per boot and
>   gives its interface the address 192.168.50.1. This is the one exception from G2b condition 6 ("never touches a system process").
> - **Conditions:** (1) Off after every install; switched on only on the CIC, in the Status app. (2) After two starts in a row without one
>   good minute it switches itself off. (3) The module is never taken out of `io-net` on the car; `io-net` is never ended or restarted.
>   (4) Over Wi-Fi only ssh and the ports that a running program or a switched-on app has opened answer; telnet, FTP and the cable's other addresses never do. (5) It writes
>   only its own directory and RAM; the stick's fixed memory (efuse) is only read.
> - **First time on the car:** by hand over ssh, the user present, not at boot, with a written test plan.
> - **Risk:** if the module ever ends `io-net`, cable, telnet, ssh and FTP are gone until the CIC restarts; the HMI goes on (emulator).
> - **Rollback:** Off in the Status app (works without the network), restart; or `cic car uninstall wifi`.

Still owed: `lsm-ipfilter-v4.so` next to our module (it cannot be loaded into a running `io-net` in the emulator).
