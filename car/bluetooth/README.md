# cicbt: the stick's Bluetooth

One program for the Bluetooth half of the USB stick the Wi-Fi driver uses (TP-Link Archer T2UB Nano, Realtek RTL8821CU), for any use,
not only Android Auto. Written by us; from outside come only Realtek's two firmware files. Linux's loader for them (btrtl) is GPL: none
of it is in here, only the facts (file layout, command numbers).

The app is `car/apps/bt`: `bt` is the page (make visible, confirm the code, the phones, remove one) and keeps `cicbt` running.

| what | state (2026-12-30) |
|---|---|
| firmware, name, found by phones for 3 minutes after "Make visible" | emulator with the real stick: ready in 1.3 s, next to the running Wi-Fi driver; **a real phone finds "BMW CIC"**; Wi-Fi at 5.6 Mbit/s meanwhile |
| pairing: 6-digit code on both screens, "Yes" with the knob; up to 8 phones, remembered over restarts, forgotten only by the user; the CIC calls them itself | tests on this computer; **not yet with a phone** |
| what the CIC can do (SDP), serial connections (RFCOMM) | tests on this computer; not yet with a phone |
| the start of wireless Android Auto: the Wi-Fi's name, password and address to the phone, offered while `car/apps/aa` waits for a phone on Wi-Fi | tests on this computer; not yet with a phone. The messages follow what open projects describe |

All three apps together (`bt`, `wifi`, `aa`, each "Starts at boot", emulator with the real stick): after a restart Bluetooth, Wi-Fi and the offer
of wireless Android Auto are there without a button press. The page: 17 checks in the emulator with `tests/fakebt.c`.

Not here: music, contacts, calls.

| file | what |
|---|---|
| `hci.c`, `rtlfw.c` | the controller: start, firmware, visible or not |
| `conn.c` | connections, pairing, the remembered phones, calling them |
| `l2cap.c`, `chan.c` | channels, and which service one belongs to: a new service gets its line there and in `sdp.c` |
| `sdp.c`, `rfcomm.c`, `wireless.c` | the list of services; serial connections; the start of wireless Android Auto |
| `main.c`, `btshm.h` | the stick through libusbdi, the main loop, the files; what the page and cicbt tell each other |

All but `main.c` know neither USB nor QNX: `sh tests/host.sh` runs them on this computer with the sanitizers, against a pretend controller
with pretend phones and 1.2 million pieces of noise (a few seconds).

Rules in the code: nobody pairs while the CIC is hidden; no key is kept without the user's yes to the code; a key made without a code is
refused; everything but the question "what can you do?" is for paired, encrypted phones only. The code never goes into a log. The keys are
in `phones` in the app's directory, mode 600.

`kill -USR1` makes the CIC visible for 3 minutes without the page (tests). `tests/fakebt.c` stands in for cicbt to test the page.
