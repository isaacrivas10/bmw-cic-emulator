# cicwifi: the CIC's own Wi-Fi network

A program for the CIC that runs an RTL8821CU USB stick (TP-Link Archer T2UB Nano, USB ID `2357:013c`) as a 5 GHz access point and gives
the CIC a real network interface for it, `ppp0`. A Mac or phone joins the network and reaches the CIC at `192.168.50.1`; every app on
the CIC can use the interface with normal sockets.

**State (2026-12-29): works in the emulator with the real stick (handed to it with QEMU's `usb-host`): an Android phone joined, pinged and
reached sshd. Not yet run on the car, not yet part of the installer, starts by hand only.**

    phone or Mac ~ stick - cicwifi (USB, 802.11, WPA2, filter) - pty - pppd (BMW's) - npm-pppmgr.so in io-net (BMW's) - ppp0

- **What gets in:** address and ARP requests (answered by cicwifi itself), ping, TCP to the `port=` lines of `wifi.conf`, and answers to what
  the CIC opened. All else is dropped in `link.c`: telnet, FTP, the cable address, the car's other networks. BMW's firewall is not relied
  on: its rules name only `ppp0` and did not apply to a newly made interface (emulator).
- **One device at a time**, WPA2, address `192.168.50.2`; it gets no router and no DNS, so a phone keeps its own internet.
- **No device is thrown out**, however quiet it is. cicwifi asks it every 4 s whether it is there: only one that has not been heard for 10 s
  (out of range, switched off) can be replaced by another.
- **Keys:** `seed` (32 random bytes from the Mac) is replaced at every start. Without it cicwifi does not start.
- **pppd** loads BMW's `npm-pppmgr.so` into the running `io-net`. That needs the user's go-ahead on the car (CLAUDE.md, G2b condition 6).
- **pty:** 256 bytes fit towards `pppd`, and BMW's module reads only whole frames, so larger packets go in as IP fragments.

## Files on the unit

A directory with `cicwifi`, `fw/rtw8821c_fw.bin`, `seed` and `wifi.conf` (both mode 600):

    name=BMW CIC
    password=...                      12 to 63 characters
    channel=36                        36-48 or 149-161
    port=22>169.254.199.99:22022      port 22 of 192.168.50.1 goes to sshd, which must also listen on 22022
    port=20080                        an app's own port

## Build and test

    sh car/wifi/build.sh
    cc -fsanitize=address,undefined -o /tmp/test_link car/wifi/tests/test_link.c car/wifi/link.c && /tmp/test_link

`build/cicwifi-test` has a TCP connection in place of the stick (`tests/radio_test.c`), with `tests/client.py` as the phone. Never install it: it has no password.

## License

GPL-3.0-only ([text](../../LICENSES/GPL-3.0.txt)), because it is built into one program with parts of
[bmw-cic-mmi](https://github.com/wdijahah/bmw-cic-mmi). It is a program of its own; the other apps are not linked with it.
The stick's firmware is Realtek's, under `fw/LICENCE.rtlwifi-firmware.txt`.
