# Step 2: the driver process (design, not built)

Step 1 gave the CIC an Ethernet interface whose frames come from and go to `/dev/cicnet` ([README.md](README.md)).
Step 2 is the program on the other side: it runs the RTL8821CU stick as an access point for up to four devices.
Labels: **proven** = seen in a file or a test of ours, **inferred**, **untested**.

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
- **Open, the user decides:** a device that left without saying goodbye (out of range, switched off) keeps its entry for
  ever under these rules, and after four such devices nobody can join. cicwifi's rule was: ask a quiet device every few
  seconds, and only one that has not answered for a set time *can be replaced when another device needs the place*.
  Proposed: the same, with 90 s. Nobody is dropped by a timer; a place is reused only when it is needed and its device does not answer.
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
  engineering; a patent licence for use with an open-source operating system only (**proven** from the copy of that text
  in `car/wifi/build/fw/`; that the upstream file is word for word the same is **untested**). QNX is not open source: the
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
| device → CIC | ARP for `192.168.50.1` only; DHCP (answered by `cicwlan` itself, never reaches the CIC); ping to `192.168.50.1`; TCP and UDP **to `192.168.50.1`** on the ports listed in `wifi.conf`, from the device's own assigned address; packets that belong to a connection the CIC opened |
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

Tests still owed in the emulator before any of that (step 2): `io-net` ended on purpose with the HMI running, to see
what the unit does (a halt trigger: needs a go-ahead); the module loaded together with `npm-pppmgr.so`; a run of hours.
