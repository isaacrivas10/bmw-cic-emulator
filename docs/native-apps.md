# Native apps

The platform lets programs run on the CIC next to the HMI without any further flash write. It is installed once ([car-setup.md](car-setup.md)).
Everything here is proven in the emulator and untested on a car.

## Pieces

```
HmiMain
 └─ Plugins/APP/CicApps.so          the shim: ONE entry "Apps" in CD/Multimedia (installed once, never changes)
     shared memory /cicapps          the contract between shim, supervisor and apps (car/platform/cicapps.h, appset.h)
/mnt/hbuser/cicapps                 on the HDD
  boot.sh  bin/cicsup  bin/app.sh   launcher, supervisor, package tool
  etc/cicsup.conf                   supervisor settings (ssh=on|off, svc= daemons, console=)
  apps/<name>/app.conf + files      one directory per app; VERSION: what was shipped
```

The **shim** only registers pages and relays: it shows the title and status text an app publishes, lists its settings, and hands "Open", focus
and keys back through shared memory. With one app installed, Apps opens that app's page directly; with several, a list. Settings are
shown and changeable before the first Open: the supervisor has the app publish them without starting it (below).

The **supervisor** `cicsup` declares each `apps/<name>/app.conf` (rescanned every 2 s, so install and update need no restart), starts an app
when the HMI opens it, watches its heartbeat, runs its restore hooks after a death, and supervises sshd. Stock limits: 16 app slots, one
of them taken by the status app (`car/apps/status`, installed with the platform: the platform's state and switches in the HMI,
`car/platform/README.md` "The status app"), so three for other apps.
For an app with `settings=`, it runs `PROGRAM --settings` when it declares the app (the page then shows the settings from the app's
file), and `PROGRAM --set KEY=INDEX` for a choice made on the page while the app is not running; the app writes its file and
republishes, nothing else starts, and the value is used at the next Open.

## app.conf

```
title=Android Auto          shown on the HMI (up to 23 characters)
exec=naad                   program, relative to the app directory
args=...                    optional
priority=10                 at most 10 (HmiMain runs at 11)
hang_ms=3000                heartbeat timeout; 0 = not watched
start=open                  open (default): starts when opened; boot: the user may also switch on a start at boot
can_open_itself=no          no (default); yes: the running app may ask to come on screen by itself
settings=naad              optional: the program of the settings protocol (--settings / --set KEY=VALUE)
refresh=apps                optional: --settings again after the app list changed (the status app)
on_death=naaroute restore   restore hook, repeatable, run after a death other than exit(0)
keep=naa.conf               file kept across an update (repeatable)
```

Every property has a default; an app names only what it changes. All of them, with defaults and allowed values:
`car/platform/README.md` "app.conf". An unknown name or a bad value is logged in `log/cicsup.log`.

## Installing and removing apps

Needs the platform installed and sshd up. Writes only under `/mnt/hbuser`, no flash, no mount, no reboot; every remote command passes the guard.

```sh
sh car/apps/aa/build.sh                       # build it (SDK container)
cic car install aa
cic car uninstall aa
```

`--target emu:NAME` points these at a running emulated unit, `--dry-run` only shows what would be done. An app's files and their sources per target (emulator image, emulated unit, car) are listed in
`car/apps/<name>/files.txt`. Every app is installed the same way, by `app.sh` on the unit: the new version is made beside the installed one, the app is stopped through its kill switch so the
restore hooks run, its `keep=` files and what the user chose in the status app (Off, Starts at boot) are taken over, and the two are swapped. If anything fails before that,
the installed version stays as it was. An app that needs more than its files copied ships an `install.sh`
(`car/platform/README.md` "install.sh"). The platform on the unit must install apps the same way: if not, `cic car install NAME` says so and asks for `cic car install` first.

In the emulator `cic run --enable-apps` installs every app of `car/apps` (files.txt, IMAGE column) together with the platform and sshd;
`cic car install NAME --target emu:UNIT` and `cic car uninstall` work on such a unit too.

## Writing an app

`car/apps/example/` is the whole contract in about 200 lines of C: find the slot from `CICAPP_SLOT` and `CICAPPS_SHM`, beat the heartbeat at
least once a second, publish a status text, declare settings and take the user's choices, own the screen and keys while `focus == 1` (the example draws a small screen of its own: title, greeting, key count, last key), exit 0 on
SIGTERM, and (with `settings=example`) publish or store its settings with `--settings` / `--set` and exit. Anything the app changes outside
its own directory is put back by an `on_death=` hook.

An app that should be ready before the user opens it sets `start=boot`. That only allows it: installing never switches it on. The user
does, in the status app: the app's row there is then Off / On / Starts at boot, and the choice counts from the next boot of the CIC and
survives an update of the app. The app then runs in the background: draw and read keys only while
`focus == 1`, and expect to run without ever being opened. If it dies it is started again three times, then left until the next boot
or the next Open. An app that may come on screen by itself sets `can_open_itself=yes` and counts up `open_req` in its slot; the platform
drops the request while the rear-view camera or another app is on screen, so wait for `focus` and do not count on it (the example asks on
SIGUSR1). Both work only while the app is On.

The rear-view camera always has priority. An app that draws with the shared screen code (`car/apps/doom/lmgr.c`, `qnx_backend.c`) gives way by
itself: nothing of it is shown while the camera is on, and its screen comes back about a second after, if it still has the focus. When
the state of the video capture cannot be read, such an app gets no screen at all. Details: `car/platform/README.md` "Writing an app".

`cic test apps` exercises the settings before Open, uninstall and install, list,
page, Open, a setting, kill and uninstall on the emulator, `cic test apps-start` the two properties above and the camera.

## Native Android Auto (`aa`)

`car/apps/aa/`: `naad` (the AA daemon, over the car's USB), upstream's `cicaalive` (feeds the CIC's video chip; asks the phone for a
fresh picture after a decode error) and `dspload` (its program patch), the route module `naaroute` (sets the CIC's video capture for the phone picture and
restores it), and `naa.conf`. The emulator runs the same programs as the car, unmodified (`cic run --enable-apps`): they see an emulated USB phone, which a relay on the
Mac connects to the real phone's head-unit server (`adb forward tcp:5277 tcp:5277`); the video chip is a stand-in. The test that needs the
phone: `cic test aa --phone`. It runs in a car (F13, 2026-12-24).

The CIC's video chip cannot decode Android Auto's picture with its own program: the first Open after each start of the CIC loads a changed
copy of that program from RAM and restarts the chip (a DVD that is playing stops). Nothing is written to flash; restarting the CIC undoes it.

Open it from the HMI: CD/Multimedia, Apps, Open Android Auto. MENU leaves it.

The rear-view camera has priority: when the HMI takes the video capture for it, Android Auto switches its picture off, shows and moves
nothing on the screen and sends no keys to the phone. The picture comes back about a second after the capture is free, if the page is
still open. Tested in the emulator only (`cic test aa-conf`).

**Which phone gets Android Auto.** The cable goes first, always: a phone that is plugged in takes over from one on Wi-Fi. One that only charges and does not
answer twice lets Wi-Fi have a turn between its tries. On Wi-Fi the phone that used Android Auto last goes first. When it is not here, or does not begin
within 20 s, another paired phone has its turn; that only with Autoconnect on. With Autoconnect off, another one gets it only when you choose it: the row
**Phone** on the settings page (there once a phone is paired; it is not in the file) lets another phone take over at once.

Settings page and file: the same keys, in `/mnt/hbuser/cicapps/apps/aa/naa.conf`, one `key = value` per line, last line wins, invalid values are
logged and defaulted. Changes apply at the next phone session; made before the first Open, they apply at that Open. The defaults are:

| key | values | meaning |
|---|---|---|
| `logging` | on, off | write `logs/cicaa.log` and `logs/naad.log` in the app directory |
| `autoconnect` | on, off | also start sessions in the background: from boot when the app is set to "Starts at boot" in the status app, else after the first Open |
| `wireless` | on, off | also take a phone on the CIC's own Wi-Fi (apps Bluetooth and Wi-Fi) |
| `audio` | bt, usb | usb is not available yet (falls back to bt) |
| `driver` | left, right | driver seat side told to the phone |
| `calls` | on, off | "Stay on in calls": BMW's call pages do not open over Android Auto; the wheel's phone button still answers and hangs up |
| `voice_button` | on, off | "Wheel voice button": starts the phone's assistant while Android Auto is on screen, through the car's microphone |
| `voice_bt` | off, on | "Voice via Bluetooth": off = directions and the assistant come from the car's speakers over USB |
| `gps` | phone, car | car is not available yet |
| `keymap` | `cic_key:android_key ...` | iDrive key to Android key code mapping |
| `video_lead_ms` | 50..1000 | how much later than its arrival a picture is shown |
| `route` | full, di, off | `full`: naaroute sets the capture and restores it; `off` shows no picture |
| `deinterlace` | weave, bob, odd | |
| `bcs` | keep, neutral | brightness/contrast/saturation while AA is shown |
| `route_viewport` | auto, `x,y,w,h` | capture crop |

`cic run --enable-apps --aa-conf FILE` applies the lines of a file at boot (naa.conf = the default plus those lines). Design and evidence: `car/apps/aa/notes/native-aa-design.md` and
`route-module.md`. The AA protocol library is a third-party component under its own licence; the head-unit certificate it ships is used only by
copying its path into emulator images and is never printed or committed.

## Doom (`doom`)

`car/apps/doom/`: doomgeneric (the submodule `third_party/doomgeneric`, GPL-2.0) with a platform layer. It
draws into its own layermanager displayable, shown alone while its page has the focus; MENU (or any hard key the HMI takes) gives the
screen back and pauses the game, Open shows it again, a kill or crash makes the supervisor show the HMI's displayable. Keys: pad =
arrows, knob press = fire and enter, knob rotation = left/right, BACK = Doom's menu. The WAD is yours: `third_party/BMWDoom_0.2/doom2.wad`
or the file `CIC_DOOM_WAD` names is installed with the app; without one an installed app shows "no WAD" and the emulator apps build leaves Doom out. The engine emulates the version of the WAD's attract demos (lump DEMO1; a v1.666 doom2.wad runs as v1.666), else a demo desyncs and ends the game. `cic test doom` covers it in the
emulator. On a car: untested (the display path was proven there with an earlier standalone build; the app has not run on a car).

