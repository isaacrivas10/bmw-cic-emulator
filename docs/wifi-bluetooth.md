# Wi-Fi and Bluetooth on the CIC

A small USB stick gives the CIC a Wi-Fi network and Bluetooth of its own. That enables **wireless Android Auto**, and any other app that needs
Wi-Fi or Bluetooth: both drivers are general, Android Auto is only their first user.

It needs the app platform on the CIC ([car-setup.md](car-setup.md)). The drivers themselves are two apps on the hard disk: installing them writes
nothing to the flash.

**Tested in one car:** F13 (US), CIC, one Android phone, on 2026-12-31.

| What | State |
|---|---|
| Wi-Fi starts with the CIC by itself | works in the car |
| Wireless Android Auto, starts by itself | works in the car: 20 to 24 pictures a second, 21 to 25 by cable |
| A call through the car's own Bluetooth while Android Auto runs, or comes back | works in the car, the call goes on |
| Bluetooth starts with the CIC by itself | works in the emulator with the real stick; in the car not tried yet |
| Several devices at once | only with simulated devices |
| Hours with everything on | not tried yet |
| Music, contacts and calls over the stick | not built: they stay with the car's own Bluetooth |

## What you need

- **The stick:** TP-Link Archer T2UB Nano (Realtek RTL8821CU, USB `0bda:c820`). The drivers take only this USB number; other sticks are ignored.
- **The CIC's USB port.** In the F13 it is the one in the glovebox. Android Auto by cable uses the same port, so it is the stick or the cable. Both
  at once would need a USB hub: not tried.
- **For wireless Android Auto:** an Android phone with 5 GHz Wi-Fi that supports it. No iPhone: CarPlay is not part of this.

## Install

```sh
sh car/apps/wifi/build.sh                     # Wi-Fi: the network module and the driver
sh car/apps/bt/build.sh                       # Bluetooth
sh car/apps/aa/build.sh                       # Android Auto, for the wireless kind
cic car install wifi bt aa --dry-run          # reads the car, writes nothing: three times "hard disk, no flash write"
cic car install wifi bt aa
```

The first build makes the network's name and a random password, in `car/apps/wifi/build/wifi.conf`. Android Auto hands them to the phone by itself; you
need them only to join with something else. To change them or the channel, edit `/mnt/hbuser/cicapps/apps/wifi/wifi.conf` on the CIC; updates keep
it, and it counts from the next start. **Use a channel that is allowed in your country** (36, 40, 44, 48, 149, 153, 157 or 161; 36 is preset).

## Switch it on

Both are off after the install. On the CIC:

1. Plug the stick in.
2. CD/Multimedia, Apps, **Status**: set **Wi-Fi** and **Bluetooth** to "Starts at boot".
3. Restart the CIC. The network is on about a minute after the menu.
4. Apps, **Bluetooth**, "Make visible". On the phone, search for new devices and choose **BMW CIC**. Compare the number on both screens and confirm it.

For Android Auto to come by itself, also set **Android Auto** to "Starts at boot" and switch on **Autoconnect** on its page. Without that, open
Android Auto when you want it. A phone on the cable always goes first.

The phone stays connected to the car's own Bluetooth as before, for calls and music.

## Limits

| | Wi-Fi | Bluetooth |
|---|---|---|
| Devices at once | 4, a fifth is refused | 4 |
| Remembered | no limit, they need the password | 8 paired devices, a ninth has to wait until you remove one |
| Speed in the car | 4 to 6 Mbit/s, measured before the stick did the encryption | |

- **The Wi-Fi is no internet connection.** Devices reach the CIC and the CIC reaches them. A phone keeps its own internet, and the CIC gets none from it.
- 5 GHz only, WPA2.
- Android Auto runs with one phone at a time.
- The two drivers take about 1 MB of memory each. The CIC's processor has little left in busy moments of wireless Android Auto.

## Safety

- The Wi-Fi app loads a module of ours into BMW's network program, once per start. If it ever ended that program, the network cable, telnet, ssh and FTP
  would be gone until the next restart. It has not happened; what else would stop in a car then is untested.
- After two starts in a row without one good minute, Wi-Fi switches itself off.
- Over Wi-Fi only ssh (with your key) and the ports an app has opened answer. Telnet and FTP never do.
- Nobody can pair while the CIC is not visible, and never without your yes to the number.
- **To get rid of it:** Off in the Status app and a restart, or `cic car uninstall wifi` and `cic car uninstall bt`.

The binding rules are in [CLAUDE.md](../CLAUDE.md), gate G4.

## When something does not work

| You see | Meaning |
|---|---|
| "not available" at an app in the list | it is switched Off in the Status app |
| the phone connects and is gone again at once | the pairing is known on one side only: remove it on the phone **and** in the Bluetooth app, then pair again |
| Bluetooth page: "No stick, or not answering" | stick not plugged in, another model, or the USB port gave up: restart the CIC with the stick in |
| Android Auto does not come by itself | Wi-Fi, Bluetooth and Android Auto must all run; see "Switch it on" |

The logs are on the CIC in `/mnt/hbuser/cicapps/log`: `wifi.log`, `bt.log`, `aa.log`.

## Use it in your own app

**Wi-Fi** is an ordinary network interface. Your app uses normal sockets at 192.168.50.1; devices get 192.168.50.2 to .5. An app that only connects *to* a
device needs nothing more. For a port that devices may reach, choose one:

- a file `network.conf` in the app's directory with the line `port=5000`; or
- while your program runs: open the local socket `/dev/shmem/wifi`, write `open 5000` and a newline, and read `ok`. The port is open until you close the socket.

This is IPv4. A program that needs IPv6 brings its own; how it gets the packets: [car/wifi/net/cicwlan/README.md](../car/wifi/net/cicwlan/README.md), "IPv6".

**Bluetooth** has one entrance for all apps, the local socket `/dev/shmem/bluetooth`. Write one line, read `ok` or `connected ...`; from then on the socket is
the connection to the device:

```
serve my-service uuid=1101 type=serial title=My service      wait for a device
call 1 serial 1112                                           connect to a service of device 1
events                                                       which devices are known, here, gone
```

A phone that is already paired needs no new pairing for a new app. The smallest working program is
[`car/bluetooth/tests/btcat.c`](../car/bluetooth/tests/btcat.c); a real one is [`car/apps/aa/aabt.c`](../car/apps/aa/aabt.c), the start of wireless Android Auto.
How to write an app at all: [native-apps.md](native-apps.md).

## How it works

```
phone ~~ Wi-Fi ~~ stick ── cicwlan ── /dev/cicnet ── our module in BMW's io-net ── 192.168.50.1 ── your app
phone ~~ Bluetooth ~~ stick ── cicbt ── /dev/shmem/bluetooth ── your app
```

`cicwlan` and `cicbt` are programs of ours that drive the two halves of the stick over BMW's USB service. For wireless Android Auto the phone gets the
Wi-Fi's name and password over Bluetooth, joins, and connects to Android Auto on the CIC. A phone looks for wireless Android Auto only at a
device it knows as a headset, so the stick shows itself as one for at most 5 seconds.

| Read more | |
|---|---|
| [car/wifi/net/cicwlan/README.md](../car/wifi/net/cicwlan/README.md) | the Wi-Fi driver: what it does, measurements, known weaknesses, a test in the emulator with a real phone |
| [car/wifi/net/README.md](../car/wifi/net/README.md) | the network module |
| [car/wifi/net/DESIGN.md](../car/wifi/net/DESIGN.md) | the design and what became of it |
| [car/bluetooth/README.md](../car/bluetooth/README.md) | the Bluetooth driver and everything an app can ask of it |
| [car/wifi/net/CAR-TEST.md](../car/wifi/net/CAR-TEST.md) | the tests in the car, step by step, with results |
| [NOTICE.md](../NOTICE.md) | whose work is in it: Linux rtw88 (chip data), Realtek (firmware), Mbed TLS |
