# Drawing on the head-up display

Our own text, icons and animations can be shown on the car's head-up display (HUD) from a separate program on the CIC: no flash write,
no code in the HMI, no BMW map and no BMW route needed. This page explains how it works, the rules that keep the CIC from restarting,
and how to repeat it.

The research behind it, with every test as it happened, is in [research/HUD.md](research/HUD.md). Where the two differ, this page is newer.

**Tested on one car:** F13, CIC, HMI version `B1107-501-1123S`, on 2026-12-22, parked. Labels: **proven** = seen on that car,
**inferred** = follows from evidence, **untested**.

| What | State |
|---|---|
| Text in the street slot | proven |
| Icons at chosen places, turn arrows with distance and unit | proven (owner: "worked perfectly") |
| Animated gauge with a changing number | commands proven accepted; how it looked is not recorded yet |
| Steering wheel events readable while driving the HUD | events proven; not yet used to control a widget |
| Showing Android Auto directions | built (`car/apps/hud`), not run in a car |
| Real sensor values | not built |
| Drawing while the car is moving, for hours, or across a sleep and wake-up | untested |

## How it works

The CIC does not send a picture. A **drawing terminal** outside the CIC (probably in the instrument cluster) holds a set of *areas*, and
programs send it small commands: put this text here, add this polygon there, show or hide that area.

```
our program ──┐
              ├─► channel "mtp00-in" ─► BMW's navigation app ─► MOST ring ─► drawing terminal ─► HUD
HmiMain ──────┘                         (CicHighEceUsaSecond)                (block 0x82)
```

BMW's navigation app creates the areas when it starts, with or without a map or a route (proven). We reuse them. That app is also the
gateway to the MOST ring, and accepts commands from more than one program (proven).

The HUD has two parts (owner's observation): one belongs to the cluster (speed and so on), the other shows the CIC's content. We only
draw in the second one.

## Areas

| Area | Frame 1 | Frame 2 | Content |
|---|---|---|---|
| Frame | 1 | 11 | holds the others; hide it and everything in it is gone |
| Street | 2 | none | text, at the very top |
| Distance | 3 | 12 | text |
| Unit | 4 | 13 | text |
| Arrow, two of them | 5, 6 | 14, 15 | drawings; one is shown while the other is being drawn |

We use **frame 1**, because only it has the street slot. BMW starts its own guidance in frame 2 (inferred).

- **Text cannot be moved.** Each text area has its fixed place.
- **Drawings can go anywhere on their canvas**, 126 x 126 points, x to the right, y down (proven: middle and four corners).
- The canvas may overlap the texts around it (reported by m-zeb for an F11; not measured here). BMW keeps its arrows within 31 to 94.
- These numbers are **this car's**. They were the same before and after one restart. Read them from the car, never hard-code them.

### Kinds of display

BMW's navigation knows two kinds, chosen by the CIC's coding `GUIDING_KOMBI_HUD` (byte at +2948 of the renderer). Read from its code, which
is the same in `1121A` and `1123S` (**proven** in the code; `createHUDInstancesForNavi` 0x089c8c98, the parts of the frame 0x089ccb60, the texts 0x089cbf9c):

| | 2, "L6 Kombi HUD" | 1, "Rueko mit HUD" |
|---|---|---|
| Car | F13 (tested) | E60 (its owner's numbers from Pedro98XX: address `0x0102`; areas frame 1, street 2, distance 3, arrows 4 and 5) |
| Unit | an area of its own | none, its number stays 0: BMW sends the distance and the unit as one text |
| Frame 2 and 3 | yes | none, their numbers stay 0 |
| Arrow | two areas in turn | the same, drawn by the same code |

`car/apps/hud/hudlink.c` has a table with these two (`DISPLAYS`) and sends nothing to any other kind. Address and area numbers come from the car.
Kind 1 is tested in the emulator only (`cic test hud-e60`), **not on a car**; which colour numbers it shows, and how, is not known.

## Commands

One command is one message to the gateway. Numbers are big-endian.

| Byte | Value | Meaning |
|---|---|---|
| 0–1 | total length | including this header |
| 2 | `02` | a MOST message |
| 3 | `01` | subtype. **Must be 1**: otherwise the gateway replaces the area number with one of its own |
| 4–5 | `00 11` | the terminal's address, read from the car |
| 6, 7 | `82`, `00` | function block and instance |
| 8–9 | function | see below |
| 10, 11 | `06`, `01` | operation (start, with reply) and flags |
| 12–13 | area | |
| 14… | data | see below |

The gateway answers with the length as a 4-byte little-endian number. Any other answer means the message was not taken. It says nothing
about what the HUD shows.

| Function | Data | Effect |
|---|---|---|
| `204` | `00` or `01` | hide or show the area |
| `20E` | other area (2 bytes) | show that one instead of this one |
| `210` | `00`, text as UTF-16BE, `00 00` | set the text; an empty text clears it |
| `21B` | colour number | colour of the next polygons. Only `4` was used, the one BMW uses on a HUD |
| `21D` | item number (2), `03`, point count, x and y (2 bytes each) per point | add a filled polygon; it must be convex |
| `220` | none | empty the drawing |

"HELLO" in the street area, complete: `00 1B 02 01 00 11 82 00 02 10 06 01 00 02 00 00 48 00 45 00 4C 00 4C 00 4F 00 00`

### Order

1. Empty both arrow areas, hide 5, show 6, show the text areas.
2. For each picture: empty the hidden arrow area, set its colour, add the polygons, then switch to it with `20E`. This way a half-drawn
   picture is never on show.
3. Send texts only when they change.
4. Show the frame once the first picture is ready.
5. At the end hide the frame, then empty the drawings and the texts.

**Speed:** 200 commands in about 31 s, 0.12 s apart, all accepted. One gauge picture took 0.8 to 1.9 s, depending on its number of
polygons. That pause is ours; how fast the terminal can go is untested.

## Rules that keep the CIC running

Breaking one of these restarts the CIC (screen and sound go, back within about a minute). Nothing is written to flash.

1. **Never leave the channel.** When a program connected to it ends, the gateway takes it for the death of the HMI and the CIC restarts.
   **Proven on the car** (test 3 below): connecting and leaving, without sending anything, is enough. So: never kill, restart or update a
   running sender. It ends when the CIC goes to sleep; that is fine (proven once: the next start was normal).
2. **Never connect with `name_open`.** The first sender did, and the CIC restarted about 5 s later. The second one took the channel
   number from HmiMain's existing connection and attached directly with `ConnectAttach`; it caused no restart. The connect message is the
   likely cause (inferred: the second sender was also slower).
3. **Never open `mtp00-out`.** It hands out the messages meant for HmiMain; taking one means HmiMain misses it.
4. **Put a time limit on every send**, and after one failure never send again: stay connected and idle.
5. **Stay away while BMW is guiding.** The areas are shared. `hudread` shows whether a route is active.
6. **Only the functions above, only the areas of frame 1.**

The HUD's replies do not seem to be a problem: the emulated HmiMain survived the four kinds we tried, and none showed up in the car's
HmiMain trace.

## Tools

| File | Purpose |
|---|---|
| `car/tools/hudread.c` | reads the areas, the terminal's address and BMW's guidance state from the navigation app's memory. Read-only |
| `car/tools/hudread_decode.py` | explains its output; with two files, shows what changed |
| `car/tools/hudsend.c` | the sender: stays connected and plays uploaded scripts. Refuses everything outside rule 6 |
| `car/tools/hudscene.py` | writes the scripts (`positions`, `boost`) and an SVG preview. New widgets go here |
| `car/tools/hudtest.c`, `hudwatch.py` | restart tests and the monitor. `hudtest` restarts the CIC on purpose |
| `car/tools/hud-build.sh` | builds the C programs into `var/` |

### Finding the areas

`hudread` looks in the navigation app's memory for BMW's renderer object: 3684 bytes, recognised by three table addresses at +0, +24 and
+76. It first checks a few bytes of the app's code, so another program or version is refused. The offsets are in `hudread_decode.py`. They
were published for `1123B` and are proven here on `1123S`. `1121A` (E60) has the same code at the same addresses; any other version has to be checked first.

## Running a test on the car

`CLAUDE.md` applies. The owner is present, parked, knows the CIC may restart, and says go for each script. Uploading and running is
EPHEMERAL (`/tmp` is RAM); the sender also keeps a small log on the disk (PERSISTENT, `/mnt/hbuser/tmp/hudsend.log`).

The HUD must be on, not at its lowest brightness, with "Navigation" ticked in Settings > Head-up display (whether our drawing needs that
box is untested).

```sh
sh car/tools/hud-build.sh
P=.venv/bin/python; C="car/tools/connect.py"

# 1. upload, then find the process numbers of CicHighEceUsaSecond and HmiMain
$P car/tools/ftp-put.py var/hudread/hudread /tmp/hudread
$P car/tools/ftp-put.py var/hudsend/hudsend /tmp/hudsend
$P $C --allow-write --lines 200 run "/mnt/EFS_RO/opt/bin/chmod 755 /tmp/hudread /tmp/hudsend" "pidin ar"

# 2. read the areas; go on only if they match the table above, errors are 0 and BMW is not guiding
$P $C --timeout 60 --lines 600 run "/tmp/hudread SECOND_PID" > hud.txt
$P car/tools/hudread_decode.py hud.txt

# 3. start the sender, ONCE per start of the CIC. The log must end with "ready"
$P $C --allow-write run "/tmp/hudsend 0x0011 SECOND_PID HMIMAIN_PID"
$P $C --lines 60 run "/bin/cat /mnt/hbuser/tmp/hudsend.log"

# 4. draw: every upload is played once
$P car/tools/hudscene.py boost var/hudsend/boost.txt var/hudsend/boost.svg
$P car/tools/ftp-put.py var/hudsend/boost.txt /tmp/hudcmd
```

- `ftp-put.py` reports "transfer not confirmed" even when the file arrived. Read a program back (`connect.py ftp get`) and compare before
  running it.
- If `/tmp/hudsend` is already running (`pidin ar`), skip steps 1 and 3 and use it. Do not start a second one, and do not stop it.
- In the log, `done` = played and cleared; `refused, line N` = nothing was sent; `failed` = it will not send again until the next start.
- If the CIC restarts: send nothing more, let it come back, copy `/mnt/hbdebug/core/PidinRESET.log` (what every program was waiting for
  at the reset).

## Building a widget

A widget is a label (street slot), a value and a unit (distance and unit slots) and a drawing made of convex polygons. Add it to
`hudscene.py`, look at the SVG, then play it.

- About 13 capital letters fit in the street slot (reported for an E60; "7 TURN RIGHT", 12 characters, was used here).
- `hudsend` takes at most 15 points per polygon and 600 lines per script.
- Fewer polygons means faster updates: a needle and a hub cost two, each lit segment one more.

**Steering wheel.** The wheel's messages come from block `15`, instance `02`, and a program can listen to them without disturbing the HMI:

| Function | Meaning | Values |
|---|---|---|
| `C30` | scroll wheel | above 127: steps one way (value - 127); below 127: the other way (127 - value); 127: at rest |
| `C31` | scroll wheel press | 1 pressed, 0 released |
| `513` | MODE button (inferred) | 1 pressed, 0 released |
| `400` | phone button (inferred) | 1 pressed, 0 released |
| `401` | volume buttons (seen on `/dev/ipc/ioc/ch4`; the others also on the trace port `:7331`) | 2 up, 1 down (direction not checked press by press), 0 released |

We can listen, but not stop the button's normal job. A widget needs a gesture the HMI does not use, such as holding MODE (untested).

## The app (`car/apps/hud`)

Lets any app show something on the head-up display. **Not run in a car yet.** It knows no app: a source publishes finished pictures, and the
hud app decides whose is shown. A new app needs no change here.

| Program | Job |
|---|---|
| a source (any app) | publishes a picture, three texts and up to 20 polygons, in `/dev/shmem/hud-NAME` with `car/platform/hudfeed.h`; the example app shows how |
| `hud` | the app: finds the sources, chooses one, shows the dashboard |
| `hudlink` | the connection: draws the chosen picture, only what changed. Started once, when there is something to show for the first time |

**One source at a time.** The first in the user's order that is on and has something to show gets the display; when it has nothing, or its
app is silent for 3 s, the next one does. A new app is on and comes last. BMW's own guidance always goes first.

**Android Auto** is such a source. `libcicaa` asks the phone for its navigation, only while the hud app is installed and On, and `naad` draws the
arrows (`car/apps/aa/hudnav.c`).

**The dashboard** (Open): left the picture as it is sent, right whether it is on the HUD and the list of sources. Turn: select. Press: pick a source
up, turn to move it, press again. Left/right: on or off. "Test picture" needs no app. The choices are kept (`hud.conf`, written by the app). BACK or
MENU leaves. On, Off and "Starts at boot" of the hud app itself are in the status app.

**The connection.** Leaving the channel restarts the CIC (rule 1), so `hudlink` is not stopped by closing, killing, updating or switching off the app, nor
by the platform's kill switch: without the app it empties the display within 3 s and stays connected, idle. "Disconnect" on the dashboard, which
asks first, is the one way to end it, and does restart the CIC. Before it connects it checks BMW's navigation program and this display's type and
areas; anything unknown: it never connects. While BMW guides it hides our frame once and sends nothing. Log: `cicapps/log/hudlink.log`. An update
that changes the layout of `/dev/shmem/cichud` works after the next restart of the CIC; the app then says so.

Tests: `python3 -m unittest tests.test_hud` (the phone's messages, every arrow, the choice between sources; `python3 tests/test_hud.py preview OUT.svg`
draws the arrows) and `cic test hud` (the emulator; its gateway is a stand-in, so what the real display does is not covered).

### Speed and colours

The dashboard's row *Speed and colours* opens a page; left and right change a row, and the display follows at once.

- **Speed**: 1x is 120 ms between two commands, the pace of every test until 2026-12-23. It starts at 5x (24 ms): run on the car on 2026-12-24 with a simulated rev
  band, about 1900 commands, none refused, smooth (owner). 10x and 24x (5 ms) are **untested**: parked, one step at a time. It is saved when the page is left: if the CIC restarts while a speed is being tried, the old one is back.
- **Orange, Red, Green**: the display shows its sixteen colours, 0 to 3 in the first row, 12 to 15 in the last; choose the number that looks right. At first
  orange is 2, red is 3, and green is 7, a white that stays white: no green was found.

The colours of the car's display at night, seen by the owner on 2026-12-24 (PROVEN-HW, photos):

| Number | Display white | Display amber (headlight switch changed) |
|---|---|---|
| 0, 1, 4, 12, 14, 15 | white | amber |
| 7 | white | white |
| 2, 5, 6, 11 | orange | amber, the same as the rest |
| 3, 8 | red | reddish brown |
| 13 | dim greyish green | reddish brown |
| 9, 10 | not visible | not visible |
| 16 to 255 | white | amber (160 to 195 seen, the others not looked at) |

The numbers follow the car's own day and night style, for BMW's text and our shapes alike. In amber an orange warning cannot be told from the rest;
only red can. By day: not looked at. The number picks from a fixed list; colours cannot be mixed with it. Lines have a colour of their own (`218`), from the same list: no blue, no bright green there either.

**Any colour, blue too, would need a picture instead of shapes** (function `C05`, BMW's junction view): 32 bits per point, and this car has
that path switched on. Tried on the car on 2026-12-24: accepted, but **nothing was drawn**; see "Full-colour pictures" in [research/HUD.md](research/HUD.md).

`hudlink` sends the number before the drawing, and also in the middle of a long one. What only grew since the last picture (a bar, the rev band while the
speed rises) is painted over the picture on show (`grow.h`); anything else is a new picture in the hidden area.
Calculated for the rev band: 2.1 s behind at 1x while the engine speed rises, 0.1 s at 5x; falling, 2.4 and 0.4 s.

### First try in the car

Parked, owner present, phone and time for a restart of the CIC at hand. The apps go over ssh: no flash write, no restart.

1. `cic car install hud aa` (both: the arrows are in `aa`). Leave "Starts at boot" of the HUD app off.
2. Android Auto first, with the HUD app Off in the status app, then On and the phone reconnected: picture, keys and reconnecting must be the same.
   With it On the phone is also asked for its directions; that is untested with a real phone.
3. Open Head-up display. Switch "Test picture" on (left/right): a frame, a moving bar and a number. From here on the program is connected until the
   CIC sleeps or restarts. Look at size, brightness and flicker.
4. Test picture off, then a route in Google Maps or Waze: arrow, street and distance.
5. Leave it on for a while, then let the car sleep and start it again.

If something is wrong: HUD app Off in the status app, and reconnect the phone. If the CIC restarts, let it come back and copy
`cicapps/log/hudlink.log` and `/mnt/hbdebug/core/PidinRESET.log`.

## What happened on 2026-12-22

| Time | Step | Result |
|---|---|---|
| about 16:25 | read the navigation app's memory | areas exist without a map; ids and address found |
| about 16:30 | owner set a BMW route | arrow on the HUD; the state "BMW is guiding" found |
| 16:36 | first sender (connected with `name_open`) | **the CIC restarted**, back in about a minute. The owner was watching the HUD and did not notice; test 3 left the same traces |
| 16:52 | second sender, "HELLO", 5 s between commands | shown at the top; no restart |
| 17:07 | `hudsend`, eight icons, 0.12 s between commands | all shown; no restart |
| 17:14 | `hudsend`, animated gauge, 200 commands | all accepted; no restart |

Recordings are local, in `private/captures/car-20261222/`.

## Restart tests (2026-12-22, evening, owner present)

`car/tools/hudtest.c` does one thing per run, `car/tools/hudwatch.py` records the CIC's running time once a second. **SSH is the simplest
marker:** it is started by hand, so if it is off, the CIC has restarted.

| # | Test | Result |
|---|---|---|
| 1 | only listening, 3 minutes | no restart |
| 3 | connect the current way, send nothing, leave after 20 s | **restart, seen by the owner on the screen.** Traffic stopped 1 s after leaving, the unit was gone about 17 s later. SSH off, `/tmp` empty, running time from zero, `HmiMain.core` and `PidinRESET.log` written |
| 7 | sleep and start with senders still connected | normal (owner), one time |
| 2, 4, 5, 6 | the owner's own restart; leave after drawing; `name_open` without and with drawing | not run |

The 16:36 restart left the same traces as test 3, down to the waiting threads in the reset report.

## Open questions

- Does `name_open` alone restart the CIC (tests 5 and 6, not run)?
- How did the gauge look: flicker, size, readable while driving?
- How fast can the terminal take commands?
- What do the other colour numbers look like? A shape can say "warning", "red" or "green" (`hudfeed.h`); until this is known `hudlink` sends 4 for all. Does `°` display?
- Does unticking "Navigation" in the HUD settings hide our drawing?
- Do frames 2 and 3 (areas 11 to 20, one of them a bar) offer better places?
- What does the HMI do when MODE is held?

## Credits

[Pedro98XX/bmw-cic-carplay-hud](https://github.com/Pedro98XX/bmw-cic-carplay-hud) (E60) and m-zeb's cluster arrows (F11) showed that
BMW's own areas can be reused, which functions to send, that the subtype must be 1, and where the renderer keeps its numbers. Both run
inside HmiMain; the route from a separate program is ours. The drawing code is ours. `car/apps/aa/nav-guidance.patch`, which gets the directions from
the phone, is Pedro98XX's, from [bmw-cic-hud-carplay](https://github.com/Pedro98XX/bmw-cic-hud-carplay) V1.2 (NOTICE.md).
