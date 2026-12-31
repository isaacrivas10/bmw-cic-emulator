# The Car app: live values and faults

`car/apps/car` shows what the car's control units say, read over the CIC's own diagnosis service (127.0.0.1:10200, "MOIP"): no OBD adapter, no
flash write. It is an app of the platform like any other ([native-apps.md](native-apps.md)): `cic car install car`.

## Pages

| Page | What |
|---|---|
| Live | the ticked values, each as a tile, a dial or a graph; engine speed also with shift lights. Press one: its last five minutes, highest and lowest, *Show on HUD*, *Shown as* |
| Faults | the fault memories of all control units that answer. Reading starts only when you ask for it. *Clear*: one unit or all, see below |
| Values | tick what Live shows, at most 16 |
| Record | the ticked values as CSV, `rec-01.csv` to `rec-12.csv` in the app's folder; the oldest is replaced |

**Max rpm** (page of the engine speed) is yours to set and only for drawing: red and all shift lights from there on. The engine does not tell it.
**On the head-up display** (with the `hud` app, [hud.md](hud.md)): engine speed as a bar or as a bent band with the gear, any other value as a bar; a second one in the
line above. Which source is shown is the user's order on the hud app's dashboard.

The connection stays open on every page and for 30 s after the last need. A fault reading takes it for itself. With the engine off and nobody
looking for ten minutes nothing is asked any more, so that the car can go to sleep.

## Clearing faults

*Clear faults of this unit* and *Clear all faults* (only units that have some) ask first, with Cancel on top. Before anything is sent the faults are saved to
`before-clear.txt` in the app's folder, replaced at each clearing; if that fails nothing is cleared. With an engine we know, its speed must be 0. A unit clears its whole memory, not a
single code, and the stored conditions of each fault are gone with it. Afterwards the unit is read again: a fault that is still there comes back at once.
**Tested against a stand-in only, not on a car.** From the emulator the real car is never cleared (`--shadow car` lets only reading through).

## Otherwise only reading

`prepare.sh` changes the transport of [cic-bmw-diagnostics](https://github.com/josemalm32/cic-bmw-diagnostics) so that it lets through five services, whoever
asks: `1A`, `22`, `17`, `18`, `19`; and `14` (clear) to one unit while a confirmed clearing has the connection, allowed by the owner on 2026-12-24. One more exception, allowed by the owner on 2026-12-23: the engine (address 12) keeps a temporary list of values in its RAM
(`2C`, lists F302 and F303), which makes one answer of up to eight values. For the diesels of the E-series `2C 10` with up to eight numbers goes to the engine: it is
only read, nothing is kept there (2026-12-31). `tests/test_car.py` tries every service byte.

## Engines

The app asks the engine computer what it is and takes that engine's row. An engine without a row is left alone; its faults are still read.

| Engine | Where | Asked with | State |
|---|---|---|---|
| MSD85, N63 (`0F1090`) | F13 650i | UDS: `22`, lists | on the car, see below |
| DDE 6, M57 (`4C52`, `4C53`) | E60 525d to 535d; "TU2 TOP" is `4C53 0050` | KWP2000: `2C 10` | **untested on a car** |
| DDE 5, M57; DDE 7, N47 and N57 | other E-series diesels | the same | **untested on a car** |

`engines_tab.h` holds the numbers and conversions. It is made, not typed: `python3 -I car/apps/car/engines.py DIR`, DIR with the `.prg` files of ISTA's `Rheingold/Ecu`.
BMW uses the same short names in every engine (`INMOT` engine speed, `ITOEL` oil, `IPLAD` boost), and `engines.py` maps our values to those. The N63's row made
this way equals the one made by hand before. For the 535d every value was compared with what BMW's own job makes of the same bytes (EdiabasLib).
Values an engine does not have are not on the lists: a diesel has rail pressure, soot in the filter and exhaust temperatures, but no fuel level or gear.

Not covered: petrol engines of the E-series. BMW's tables have them (N52, N53, N54 with the N63's numbers), but they are read through a list kept in the engine
computer (`2C F0`, `21 F0`), which `prepare.sh` does not let through.

On a 2012 F13 650i, engine idling and revved without load (2026-12-23, from an emulated CIC over the OBD cable, see below): boost, oil, coolant, rpm, intake air, load, fuel,
battery (586A; 460A is always 0 there), alternator load and temperature give plausible numbers; about 40 ms per answer, 12 rounds of eight values a second.
The other values, the fault reading and the app on the CIC itself: **untested**.

## Gear

The engine's own calculated gear (`5881`), so a manual gearbox has it too, in the same answer as the engine speed. **Untested on a car**: what it says in neutral
(taken as 0) and in reverse is not known; a number above 9 is not drawn.

On the car, parked (2026-12-24, four minutes, engine off): it stayed 0 in every gear while the clutch switch (`4800`) followed the pedal. So 0 also means "not known",
not only neutral. Whether it counts while driving is still open. **Answered by the owner on 2026-12-25, driving with the manual gearbox:** it does. With the clutch
pressed it says N; with the clutch released and the car moving it shows the right gear after a short delay. How much of that delay is the engine's own is not measured. Reverse: the light module (`72`, `D540`) lists a switch; not read yet.

## Battery sensor (IBS)

| Value | F13 650i (MSD85) | E60 535d (DDE 6) and the other diesels |
|---|---|---|
| Battery charge, % | `22 403B`: charge / capacity, both in Ah | `22 4023`, not in `d50m57b1` and `d50m57e1` |
| Battery current, A | `22 402B` | in the list; not in DDE 5 |
| Battery temp. | `58AC` | in the list; not in DDE 5 |
| Battery health, % | not there | `22 4023`; not in DDE 5, whose number has another conversion |
| Battery, V | `586A`, from the sensor | the engine computer's own measurement |

`403B`, `402B` and `4023` answer with a whole block. The app asks for each once a second beside the lists, so the other values stay as quick; a block the engine refuses is
not asked again. Places and conversions: BMW's own jobs run on known bytes (EdiabasLib), for every diesel of the table. **Untested on a car**, both of them.

**Battery health is not "100 % is new":** BMW's number runs from -50 to 50 %. What it is measured against is not known. Also not known: the sign of the current while charging.

## The car's units

Temperatures, speed, boost, turbo and manifold pressure, power and torque are shown in the units of BMW's menu (Settings, Language/Units), also on the head-up display. Brake and
rail pressure stay in bar (owner). Recordings keep the units of `values.h`, whatever the menu says; the head of each column names them. `units.c`:

- **At the start** from BMW's settings, only read: `reg_hu.efs.ffs.0` and `.1` in `/usr/Hmi/data/rw`, the newer one. After `C0 3C 00 20` eight 32-bit numbers: language, date, time,
  temperature (1 = C, 2 = F), distance (1 = km, 2 = miles), consumption (3 = km/l), pressure (3 = psi; 1 = bar and 2 = kPa are assumed), fuel. BMW does not save a change right away.
- **While it runs** it listens to the message trace (127.0.0.1:7331, never sends): `05:00 0xC1F` comes after every change, 12 bytes: 3 temperature, 6 distance, 7 pressure, 9 power
  (2 = hp, 1 = kW), 10 torque (1 = Nm, 2 = lb-ft). Temperature, power and torque seen on the car on 2026-12-24; distance and pressure by their values (inferred).
- Power and torque are not in the file: hp and Nm until a change was heard, then as heard (`units` in `car.conf`).

**On the car itself untested**; the reader found the right units in a copy of the car's file. Tests: `python3 -m unittest tests.test_units`.

## Build

`sh car/apps/car/build.sh` needs `third_party/cic-bmw-diagnostics` (v0.3.3). With `third_party/cic-komplett/catalog` beside it the fault texts of more control
units are built in; those are not for passing on. The tables ship as `catalog.tar.gz`; the app's `install.sh` unpacks them on the unit when the app is installed.

## At the desk

`cic run --shadow car --enable-apps` runs the same app in the emulator on the real engine over the OBD cable, read only, and records it beside the session;
`--shadow SESSION.mirror` plays both back without the car ([emulator.md](emulator.md)). `cic test car` uses a stand-in.
