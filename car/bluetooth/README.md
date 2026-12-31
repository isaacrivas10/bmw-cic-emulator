# cicbt: the stick's Bluetooth

One program for the Bluetooth half of the USB stick the Wi-Fi driver uses (TP-Link Archer T2UB Nano, Realtek RTL8821CU), for any use,
not only Android Auto. Written by us; from outside come only Realtek's two firmware files. Linux's loader for them (btrtl) is GPL: none
of it is in here, only the facts (file layout, command numbers).

The app is `car/apps/bt`: `bt` is the page (make visible, confirm the code, the phones, remove one) and keeps `cicbt` running.

| what | state |
|---|---|
| firmware, name, found by phones for 3 minutes after "Make visible" | emulator with the real stick: ready in 1.3 s, next to the running Wi-Fi driver; **a real phone finds "BMW CIC"**; Wi-Fi at 5.6 Mbit/s meanwhile |
| pairing: 6-digit code on both screens, "Yes" with the knob; up to 8 devices, remembered over restarts, forgotten only by the user; the CIC calls them itself | **a real phone** pairs and comes back by itself after a restart (2026-12-31, emulator) |
| services of any app, connections to a device's services (serial and packet channels) | tests on this computer, with 1.5 million checks; the serial kind with a real phone (the start of Android Auto, 2026-12-31, before it moved to the entrance below) |

The driver knows no app. Not here: music, contacts, calls. They are programs of their own at the entrance; the sound of a call needs one thing
more from the driver (a sound connection over the stick, not built).

## For apps

An app that wants Bluetooth brings one file and opens one socket. `car/apps/aa` (wireless Android Auto) does it like this, and
`tests/btcat.c` is the smallest example.

**1. `bluetooth.conf` in the app's directory** says what the app offers. A device asks for this list once, when it is paired, and remembers the
answer. So the services of all installed apps are always in it, running or not, and a device that was paired before an app came must be paired
again to see it. Changes are noticed within 5 s; what is wrong is said in the log, and only that service left out.

    service=my-service          its name at the entrance
    title=My service            the name a phone may show
    uuid=1101                   what it is: 4 or 32 hex digits; several lines, the most exact first
    type=serial                 serial (RFCOMM) or channel (packets, L2CAP)
    number=12                   serial 1 to 30, left out: the next free one; channel: its PSM
    profile=1108 0102           if the standard asks for it
    attr=0302 2800              any other property, in hex as the standard writes it

**2. The socket `/dev/cicbt`** (local, `SOCK_STREAM`). Write one line, read lines:

| you write | you get |
|---|---|
| `serve my-service` | `ok`; later `connected DEVICE NAME`: a device has come |
| `call DEVICE serial UUID` (or its number) | `connected DEVICE NAME`, or `failed` and why; a device that is not here is called over the air |
| `call DEVICE channel PSM` | the same for a channel with packets |
| `events` | `known DEVICE NAME`, `ready`, `off`, `here DEVICE NAME`, `gone DEVICE` |

DEVICE is 1 to 8. After `connected` the socket **is** the connection: a serial one carries plain bytes, a channel packets, each with its length
before it (2 bytes, low one first). Closing the socket closes the connection, and the other way round. One socket is one connection: to serve
two devices, open two. A program that does not read stops the device, nothing is lost on a serial connection; on a channel, packets are dropped
then, as is usual for sound. Only paired, encrypted devices get through. The driver may start after your app, or start anew: open the socket
again when it closes.

At most 16 services and 16 sockets together, 4 devices connected at once.

| file | what |
|---|---|
| `hci.c`, `rtlfw.c` | the controller: start, firmware, visible or not |
| `conn.c` | connections, pairing, the remembered phones, calling them |
| `l2cap.c`, `chan.c`, `rfcomm.c` | channels, serial connections, and which program one belongs to |
| `services.c`, `sdp.c` | the apps' `bluetooth.conf`; the list a device gets |
| `clients.c` | the entrance |
| `main.c`, `btshm.h` | the stick through libusbdi, the main loop, the files; what the page and cicbt tell each other |

All but `main.c` know neither USB nor QNX: `sh tests/host.sh` runs them on this computer with the sanitizers, against a pretend controller
with pretend phones and 1.2 million pieces of noise (a few seconds).

Rules in the code: nobody pairs while the CIC is hidden; no key is kept without the user's yes to the code; a key made without a code is
refused; everything but the question "what can you do?" is for paired, encrypted phones only. The code never goes into a log. The keys are
in `phones` in the app's directory, mode 600.

`kill -USR1` makes the CIC visible for 3 minutes without the page (tests). `tests/fakebt.c` stands in for cicbt to test the page.
