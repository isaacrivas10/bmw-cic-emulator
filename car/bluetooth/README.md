# cicbt: the stick's Bluetooth

One program for the Bluetooth half of the same USB stick the Wi-Fi driver uses (TP-Link Archer T2UB Nano, Realtek RTL8821CU). For any
use, not only Android Auto: other programs will open their connections through it. Written by us; from outside come only Realtek's two
firmware files. Linux's loader for them (btrtl) is GPL: none of it is in here, only the facts (file layout, command numbers).

| step | state (2026-12-30) |
|---|---|
| 1. firmware, name, can be found for 3 minutes after "make visible" | done; emulator with the real stick, next to the running Wi-Fi driver: ready in 1.3 s; the Wi-Fi network in 8 of 8 scans meanwhile. **Not yet looked for with a phone** |
| 2. pairing: code on the CIC, confirmed with the iDrive knob; remembered; connects again by itself | open |
| 3. the start of wireless Android Auto: the Wi-Fi's name and password to the phone | open |

`hci.c`, `rtlfw.c`, `bt.h`: the logic, no USB and no QNX in it; `tests/host.sh` runs it on this computer against a pretend chip.
`main.c`: the stick through libusbdi, the main loop. `sh build.sh`, then `cicbt DIR` with `rtl8821c_bt.bin`, `rtl8821c_bt.cfg` and
`bt.conf` (`name=`) in DIR. `kill -USR1`: visible for 3 minutes, until the page with its button exists.
