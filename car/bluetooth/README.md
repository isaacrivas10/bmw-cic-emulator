# cicbt: the stick's Bluetooth

One program for the Bluetooth half of the USB stick the Wi-Fi driver uses (TP-Link Archer T2UB Nano, Realtek RTL8821CU), for any use,
not only Android Auto. Written by us; from outside come only Realtek's two firmware files. Linux's loader for them (btrtl) is GPL: none
of it is in here, only the facts (file layout, command numbers).

The app is `car/apps/bt`: `bt` is the page (make visible, confirm the code, the phones, remove one) and keeps `cicbt` running.

| what | state |
|---|---|
| firmware, name, found by phones for 3 minutes after "Make visible" | emulator with the real stick: ready in 1.3 s, next to the running Wi-Fi driver; **a real phone finds "BMW CIC"**; Wi-Fi at 5.6 Mbit/s meanwhile |
| pairing: 6-digit code on both screens, "Yes" with the knob; up to 8 devices, remembered over restarts, forgotten only by the user; the CIC calls them itself | **a real phone** pairs and comes back by itself after a restart (2026-12-31, emulator) |
| services of any app, connections to a device's services (serial and packet channels) | tests on this computer, with 1.5 million checks; the serial kind with a real phone, both ways, by an app at the entrance below (Android Auto, 2026-12-31); a packet channel not yet with a phone; two phones at once only simulated |
| the sound of a call (by klappstuhlpy) | tests on this computer with a pretend stick. Before the changes of 2027-01-01: emulator with a real stick and an iPhone, answering and hanging up worked, sound came for about 2 s only. **Since then not tried with a stick or a phone, and never in a car** |
| a phone that searches sees what the apps offer, not only the name (by klappstuhlpy) | tests on this computer; **not tried with a phone** |

The driver knows no app. Not here: music, contacts, calls. They are programs of their own at the entrance; for a call the driver brings the sound
(`sound DEVICE` below), echo and speakers are the program's.

## For apps

Nothing is asked of an app that does not use Bluetooth, and one that does needs no file: it opens the socket `/dev/shmem/bluetooth` (local,
`SOCK_STREAM`), writes one line and reads lines. `tests/btcat.c` is the smallest example, `car/apps/aa/aabt.c` a real one.

| you write | you get |
|---|---|
| `serve my-service uuid=1101 type=serial title=My service` | `ok`; later `connected DEVICE NAME`: a device has come |
| `call DEVICE serial UUID` (or its number) | `connected DEVICE NAME`, or `failed` and why; a device that is not here is called over the air |
| `sound DEVICE` | `connected DEVICE NAME` when the phone opens the sound of a call; then plain 16 bit 8 kHz mono both ways, until it closes |
| `call DEVICE channel PSM` | the same for a channel with packets |
| `events` | `known DEVICE NAME`, `ready`, `off`, `here DEVICE NAME`, `gone DEVICE` |
| `address` | `address AA:BB:CC:DD:EE:FF`, this CIC's own, or `failed off` |

DEVICE is 1 to 8. After `connected` the socket **is** the connection: a serial one carries plain bytes, a channel packets, each with its length
before it (2 bytes, low one first). Closing the socket closes the connection, and the other way round. One socket is one connection: to serve
two devices, open two with the same line. A program that does not read stops the device, nothing is lost on a serial connection; on a channel,
packets are dropped then, as is usual for sound. Only paired, encrypted devices get through. The driver may start after your app, or start anew:
open the socket again when it closes.

**The sound of a call:** the phone opens it, and only if a program waits with `sound`; otherwise the call stays on the phone. One call at a time. Open the
next `sound` while the first runs: a phone that opens its sound again at once is turned away when nobody waits. Send as fast as you receive: what is more
than 100 ms ahead is dropped. If the stick gives no sound, the driver hangs the sound up and closes the socket (`failed no sound from the stick` when it did
not even start), so the phone can play the call itself. The log says at the end how many bytes came and went and how many transfers failed.

What a service is, after its name (`title=` last, it takes the rest of the line):

    uuid=1101                   what it is: 4 or 32 hex digits; several, the most exact first
    search=UUID                 32 hex digits, two at most: only for a phone that searches, not in the list (CarPlay has one of these)
    type=serial                 serial (RFCOMM) or channel (packets, L2CAP)
    number=12                   serial 1 to 30, left out: the next free one; channel: its PSM
    profile=1108-0102           if the standard asks for it
    attr=0302-2800              any other property, in hex as the standard writes it; numbers 0008, or 0101 on
    title=My service            the name a phone may show

**A device that is already paired needs no new pairing for a new app**, and no new connection: all programs share the one there is, each with its own
channel in it. Two ways, both without the user:

- The app calls the device (`call`): that is how a car gets at a phone's calls, music and contacts.
- The device comes to the app: a program on the phone that wants a certain service asks for it when it connects. An Android phone did so at each of
  12 later connections with one pairing (2026-12-31).

What a phone does remember from the pairing is the list its own system goes by, for the usual kinds (headset, loudspeaker): it does not come by itself to
one that was not there then. For these the app calls first; `car/apps/aa/aabt.c` does it for its headset. Tested with a real Android phone
(2026-12-31, emulator): paired while the CIC offered nothing, Android Auto added afterwards, active about 10 s after it was opened, no new pairing.

**Optional: `bluetooth.conf` in the app's directory**, for an app that wants to be in the list always, also while it does not run: the same properties, one
per line, each service begun with `service=NAME`; the program then says only `serve NAME`. Changes are noticed within 5 s; what is wrong is said in the
log, and only that service left out.

At most 16 services and 16 sockets together, 4 devices connected at once.

| file | what |
|---|---|
| `hci.c`, `rtlfw.c` | the controller: start, firmware, visible or not |
| `conn.c` | connections, pairing, the remembered phones, calling them |
| `l2cap.c`, `chan.c`, `rfcomm.c` | channels, serial connections, and which program one belongs to |
| `services.c`, `sdp.c` | the apps' `bluetooth.conf`; the list a device gets |
| `clients.c` | the entrance |
| `sound.c`, `sco.h` | the sound of a call: the stick's interface 1, its packets |
| `main.c`, `btshm.h` | the stick through libusbdi, the main loop, the files; what the page and cicbt tell each other |

All but `main.c` and `sound.c` know neither USB nor QNX: `sh tests/host.sh` runs all but `main.c` on this computer with the sanitizers, against a pretend controller
with pretend phones and 1.2 million pieces of noise (a few seconds).

Rules in the code: nobody pairs while the CIC is hidden; no key is kept without the user's yes to the code; a key made without a code is
refused; everything but the question "what can you do?" is for paired, encrypted phones only. The code never goes into a log. The keys are
in `phones` in the app's directory, mode 600.

`kill -USR1` makes the CIC visible for 3 minutes without the page (tests). `tests/fakebt.c` stands in for cicbt to test the page.
