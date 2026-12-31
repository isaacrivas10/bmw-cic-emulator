# car/platform -- one shim, one supervisor, any number of apps

The app platform of the CIC: the only code of ours inside HmiMain (the shim), one supervisor on the HDD, and apps that are plain
processes on the HDD. The status app (`car/apps/status`) is the first one and, at the first car install, the only one: it shows the
platform's state and holds its switches. Native Android Auto (`car/apps/aa`) and Doom (`car/apps/doom`) are added later over ssh;
`car/apps/example` is the minimal one.

```
HmiMain (car binary)
 └─ Plugins/APP/CicApps.so  (G2: installed ONCE by car/installer; never changes when apps come and go)
     create(): ctor + handlers + vtable copy (start() posts the boot hook once)       RAM shm /cicapps (cicapps.h)
     boot hook (right after start): spawn /bin/ksh launcher ──► boot.sh ──► cicsup ◄──────────────┐
     pages: entry "Apps" -> app page / app list, terminalUI 210 (screen + keys to the app)        │
                                                                                                    │
/mnt/hbuser/cicapps  (HDD, PERSISTENT)                                                              │
  boot.sh  bin/cicsup  bin/cicprobe  bin/app.sh  etc/cicsup.conf  etc/version  log/  entropy/       │
  apps/<name>/app.conf + the app's files  ── declared in a slot, started on Open, watched ─────────┘
```

## Files

| File | What |
|---|---|
| `shim.cpp`, `CicApps.xml`, `CicApps.manifest` | the plugin (`Plugins/APP`, 3 files). Builds: `CicApps.so` (car), `CicApps-emu.so` (+ RAM log `/dev/shmem/cicapps-shim.log`, emulator only), `CicAppsCrash*.so` (fault injection, emulator only) |
| `cicsup.c`, `cicsup.conf`, `boot.sh` | the supervisor, its config, the launcher's script (kill switch `DISABLE`, a broken app install put back, then `exec cicsup`) |
| `VERSION` | the platform and installer versions: the one source (below) |
| `capstate.h`, `caplook.h` | who uses the video capture (read only), and the rear-view camera check before a call that changes what is visible; used by Android Auto, and through `caplook.h` by the supervisor and the apps' screen code |
| `hmi_versions.json`, `hmimap.py` | the versions of HmiMain the shim knows, one row each, and the tool that works a row out (below, "HMI versions") |
| `cicapps.h`, `appset.h` | the shared-memory layout (platform header + 16 app slots; per-slot settings block) |
| `cicprobe.c` | read-only helper (`apps` prints the shared memory; `ms`, `size`, `free`, `ro`, `stamp`, `asfnv`, `remote_hmi` for the installer) |
| `app.sh` | `install NAME SRCDIR` / `uninstall NAME` / `recover` / `list` on the unit (HDD only) |
| `apppkg.py` | an app's files per target from `car/apps/NAME/files.txt` (image / unit / car), its `VERSION`, tar stream for `cic car install NAME` |
| `audit_shim.py` | static audit of the car build of the shim (imports, call graph, strings, loops, XML ids; bound to the built file by its sha256); run by `build.sh`, `cic car install` and `cic test audits` |
| `audit_helpers.py` | no car binary imports an SH-4 helper with a non-standard calling convention (libgcc is linked before libc); run by the car builds and `cic test audits` |
| `build.sh` | SDK container build of all of the above |

## The shim (inside HmiMain)

Same constraints as the proven installer shim: no work in `create()` beyond registrations (the boot hook is posted from `start()`),
every handler O(slots + settings) and non-blocking, no file I/O, no allocation after `create()` but the posted closures, RAM-only shared
memory, one spawn per HmiMain process. From the boot hook on, one closure a second compares one word per slot (`can_open_itself`, below). It interprets no app-specific value: it shows the title the supervisor declared and the status text and settings
the app published, and hands Open, focus and keys back through counters, focus words and the slot's key ring.

How several apps are presented (evidence, emulator):

- One plugin XML may carry several `pluginApp` entries, each its own CD/Multimedia row (proven, experiment exp1), but entries can
  not be hidden or emptied at runtime (text `""` shows `?`; proven, exp2), and a runtime `updateModel` of the entry's model does not
  change the CD/Multimedia row (proven: the row kept the XML text after the update). The car's own plugins title entries from
  `textIdModel`s (fixed text ids, `PIM.xml`), not runtime strings.
- Therefore ONE entry with the fixed text **"Apps"**. Its page (state 10): with one app installed, that app's page directly
  ("Open Android Auto", Status, settings, hint), so native AA is CD/Multimedia -> Apps -> Open Android Auto; with two or more, a list
  (the Open button shows the first app's title, buttons 301-315 the apps of slots 1-15) leading to state 30, the chosen app's page.  Each of these
  buttons can be stored on one of the car's favourite buttons 1-8 (property 22); pressed there, from any other page, it opens the app directly.
- The Open button is the page's first component, where the HMI puts the focus: the shim never sets a property on it (it is never
  hidden or greyed); its text is its model ("Open <title>" or a list title).
- Leaving the app's screen: MENU (or any hard key: the page loses focus), the app's `WANT_LEAVE`, or a key while the app is not
  running. A BACK held >= 1 s is meant to leave when the app takes BACK (`WANT_BACK`), but in the emulator the page receives BACK's
  down and up ~160 ms apart whatever the hold time (proven, `SHIM BACK held ms 160` for holds of 1.5 s and 3 s), so that path never
  triggers there; on the car: untested.
- Every id in `CicApps.xml` is unique across states, components, actions, models and events: a component whose id equalled a state
  id was never drawn (proven, emulator), `audit_shim.py` checks it.

## The supervisor

`cicsup /mnt/hbuser/cicapps`, started once per boot by the shim's boot hook (`/bin/ksh` launcher, priority 9, fds closed). Kill switch
`/mnt/hbuser/cicapps/DISABLE` (checked every second). Services: entropy-pool + sshd (`ssh=off` disables both), `svc=` daemons. Apps:

- every `apps/NAME/app.conf` is declared in its slot, which it keeps over restarts, updates and a new install (`etc/slots`; rescan every 2 s: install, update and uninstall need no restart);
- an Open counted by the shim starts the app, `start=boot` lets the user have it started at boot (`exec=` in the app directory, `CICAPP_SLOT/NAME/DIR/SHM` environment, `priority` <= 10,
  output to `log/NAME.log`, or `console=` in cicsup.conf);
- heartbeat watch (`hang_ms`, SIGKILL on a hang); after a death other than `exit(0)`: each `on_death=` hook (10 s cap) in the app
  directory with the app's environment, then the HMI's displayable is shown again if the app had taken the screen (`screen_owned`; a hook
  that settles the screen itself clears it: `naad --restore`). While the rear-view camera is on nothing is shown: the screen is the HMI's then;
- per-app kill switch `apps/NAME/DISABLE` (stopped, its hooks run, not started again; checked at every scan, so within ~2 s);
- settings before the first Open (`settings=PROGRAM`): at the declaration, while the app is not running, `PROGRAM --settings` publishes
  the settings block (declarations and current values from the app's own file) and exits; a choice made on the page while the app is
  not running is stored by `PROGRAM --set KEY=INDEX` (the app validates, writes its file atomically, republishes; the supervisor then
  acknowledges it). Both run in the app directory with a 10 s cap, start nothing else, and the value is used at the next Open. The shim
  keeps setting rows enabled while the supervisor runs.
- `refresh=apps` (opt-in, the status app): `PROGRAM --settings` runs again, while the app is not running, after every scan that changed the
  app list or an app's `DISABLE` file, so rows that describe the other apps stay current;
- a state file for readers, `/dev/shmem/cicsup.state` (RAM; rewritten when it changes, checked every second): `pid`, `start_ms`
  (`CLOCK_MONOTONIC` at its start: the uptime), `ssh`, `sshd` (`running pid N`, or why not: `ssh=off`, no entropy pool left, waiting for
  entropy, waiting for the network, `sshd -t` failed, restarting), `pools` (one-use pool files left). The status app and `verify.sh` read it.

The master kill switch `DISABLE` (code: `cicsup.c`, `boot.sh`): checked every second while the supervisor runs; when it appears the
supervisor stops every app (restore hooks run) and sshd/entropy-pool and exits. `boot.sh` starts nothing at any later boot while it exists.
Removing it does not restart anything: the shim's boot hook runs once per HmiMain process, so the platform comes back at the next boot.
telnet and FTP (inetd) are not affected. The status app can set it but not clear it (it is stopped with everything else, and the shim
greys the setting rows without a supervisor): clear it over telnet or FTP (`rm /mnt/hbuser/cicapps/DISABLE`).

### app.conf

An app inherits every property below and names only those it changes, one `name=value` per line. The table in `cicsup.c` (`PROPS`) is
the one place for names, defaults and allowed values. An unknown name is logged and ignored; a bad value is logged and the default used.

| name | default | values | meaning |
|---|---|---|---|
| `title` | the app's name | text, up to 23 characters | shown on the HMI |
| `exec` | none (the app cannot start) | path | the program, relative to the app directory or absolute |
| `args` | none | text | its arguments |
| `priority` | 10 | 1..10 | HmiMain runs at 11 |
| `hang_ms` | 3000 | 0..3600000 | heartbeat timeout; 0 = not watched |
| `page` | `yes` | `yes`, `no` | `no`: an app without a page (never in the Apps list, never opened); it only runs from boot, when the user switches it on in the status app |
| `start` | `open` | `open`, `boot` | `open`: started when the user opens it. `boot`: the user may also have it started in the background at boot (off after an install) |
| `can_open_itself` | `no` | `no`, `yes` | `yes`: the running app may ask to come on screen without a button press |
| `settings` | none | path | the program of the settings protocol: `--settings`, `--set KEY=INDEX` |
| `refresh` | `no` | `no`, `apps` | `apps`: run `--settings` again after app-list changes (the status app) |
| `on_death` | none | command, up to 4 lines | restore hook, run after a death other than `exit(0)` |
| `keep` | none | file name, repeatable | kept across an update (read by `app.sh`) |

**`start=boot`** only allows it: the user switches it on per app in the status app ("Starts at boot"), which creates the marker file
`apps/NAME/BOOT`. No file = off, so after an install it is off; `app.sh` keeps the file across an update, and neither `app.sh` nor
`apppkg.py` accepts it as part of an app. Switched on, it takes effect at the next boot: after the supervisor's first scan the app is
started in the background. It has no screen and gets no keys until it is opened. Off (`DISABLE`) always wins. After a death or a hang its hooks run and it starts again after 2, 4 and 8 s; the 4th failure gives it up until the
next boot. An Open still starts it, and the count starts again. A clean `exit(0)` is not restarted.

**`can_open_itself=yes`**: the running app counts up `open_req` in its slot. The supervisor refuses (and logs why) when the property is
`no`, when an app is already on screen, when the HMI uses the video capture (rear-view camera, `capstate.h`) or when the capture state
cannot be read; it withdraws a permission the shim has not used yet when the camera comes on. Otherwise the shim,
which looks once a second, puts the app on screen in the state of a user's Open (`n_opens`, `active`, page 210, focus). The app sees the focus arrive, or nothing. The shim opens the
page with an RHMI `focusEvent`, the event the car's own `TerminalUIApp.xml` declares for its page. Emulator: it opened the app from the
main menu, Radio, Navigation, Telephone, CD, the option menu and another app's page. HmiMain refuses an `actionEvent` (the Open button's
event) that comes from the main menu, BACK out of the app included; after the first self-open the shim uses the focusEvents for every page.
HmiMain itself refuses the event while its parking view is open (read from its code, not tested). On a car: untested.

### files.txt

`DEST MODE IMAGE UNIT CAR`: one line per file of `apps/NAME`, with the source per target: `IMAGE` = the emulator (`cic run --enable-apps`),
`UNIT` = an emulated car unit (`cic car install NAME --target emu:UNIT`), `CAR` = the car. `@empty` = an empty file, `@AA_CERT/F` = the AA head
unit certificate/key copied by path (CLAUDE.md §6 item 3), `-` = not
installed for that target, `@DOOM_WAD` = the user's own Doom WAD (unit, car: installed without it when missing;
image: the app is left out).

No app makes `cic image build --enable-apps` or `cic run --enable-apps` fail: one whose build fails or whose inputs are missing is left
out with a warning (`apppkg.py`); only the platform and the status app are required.

## The status app

`car/apps/status` (title "Status"). The first car install is the platform with this app only (`car/installer`); every other app comes
later over ssh. Its page (CD/Multimedia -> Apps; with the status app alone that is its page directly), before any Open, from its
settings program (`status --settings` / `status --set`, run by the supervisor; `refresh=apps`):

| row | values | effect |
|---|---|---|
| one per other app, its title | On / Off; with `start=boot` in its app.conf also Starts at boot | Off: that app's kill switch `apps/NAME/DISABLE` (within ~2 s: a running app is stopped, its restore hooks run). Starts at boot: On, and `apps/NAME/BOOT` (from the next boot on); On and Off remove that file |
| Uninstall app | - / each other app's name | chooses an app; nothing happens yet (kept in `apps/status/status.state`) |
| Remove chosen app? | No / Yes, remove | Yes: `ksh bin/app.sh uninstall NAME` in its own process (the app's kill switch, wait, `rm` of `apps/NAME`) |
| Kill switch (all) | Off / ON: stops all | `DISABLE`: everything stops within ~1 s, this app too (see the kill switch above for clearing it) |

The two uninstall rows exist only while another app is installed; their labels are fixed because the shim redraws its page only on page
events (a row that appeared after a choice would show late). The status app never offers itself; it is removed only over ssh
(`cic car uninstall status`). The platform itself is never removed from the HMI: that is a flash write (G2).

Open shows its own screen (layermanager displayable 301 with Doom's display code, `car/apps/doom/lmgr.c`, `qnx_backend.c`; 8x8 font at
2x): the versions (this build and the installed record `etc/version`: platform, installer, installer id, shim sha256, plugin file size),
the supervisor (pid, uptime, one-use pools left), sshd (running, or why not), the kill switch, every app with its slot, state and switch,
the last supervisor log lines, and the commands that remove the platform (`cic car uninstall`). BACK or MENU
leaves; the screen is given back (displayable 256) when the page loses the focus. While it runs, its status line is
`up <h>h<mm>, ssh <on|off|no pool|...>, <n> apps`. If displayable 301 is held by another app (Doom paused), the screen is not drawn and the
next key leaves; one that a killed app left registered is removed first (its owner's pid is in `/dev/shmem/cicapps-screen.pid`).

What it writes (its own review, CLAUDE.md G2b "an app that writes outside its own directory"), all under `/mnt/hbuser/cicapps`:
`apps/status/status.state`, `apps/NAME/DISABLE` and `apps/NAME/BOOT` of another app (create/remove), `DISABLE` (create/remove), and `apps/NAME` removed by
`app.sh` (HDD only). Names are checked (`[a-z0-9_-]`, 1-15, an existing `apps/NAME/app.conf`, never the status app). It reads the shared
memory, `/dev/shmem/cicsup.state`, `etc/version`, `log/cicsup.log` and stats the plugin file. Nothing on flash, no
mount, no signal.

Evidence: emulator (`cic test status`); **untested on a car**, including its screen (displayable 301 itself is car-proven by Doom,
`docs/research/DISPLAY-PERFORMANCE.md`).

## HMI versions

The voice button, the sound connections and the calls use functions and tables of HmiMain, and those are at other addresses in every version
of the CIC software. `hmi_versions.json` has one row per version; the shim holds them all and picks the row that fits the running HmiMain when
an app first needs one of these things. In a version without a row the shim leaves HmiMain alone. The installer accepts exactly the
versions in the table (P1).

| Version | Car | State |
|---|---|---|
| `B1107-501-1123S Build 46` | F13 (C1A, 2012) | the reference, used on the car |
| `B1107-501-1121A Build 11` | E60 LCI (C1A, 2011) | worked out from BMW's `9273157A.0pb`; in the emulator with the E60's HmiMain and flash data `wheel` 18/18, `apps` 21/21, `hud-e60` 42/42, `car-e60` 13/13 and the installer rehearsal 28/28 (2026-12-31); **untested on a car** |

A new version: `python3 -I car/platform/hmimap.py FILE` with an `fs0p2.img` from a dump, BMW's own file, or HmiMain itself, then
`sh car/platform/build.sh`. The tool finds every item from the reference, checks what its code calls and refers to, and writes nothing when
anything stays unclear. A shim with a new row is a new shim: a new G2 install.

## Versions

`car/platform/VERSION` (`platform=`, `installer=`) is the one source: `car/apps/status/build.sh` compiles it into the status app,
`cic car install` (`car/installer/stage.py`) writes it into the stage's `VERSION` with `installer_id` (sha256, 12 hex, of the stage's program files: scripts, plugin,
binaries, `cicapps/`, `apps/`, the known HMI versions; not keys, pools or sshd), `shim_sha256`, `installed_by` and `apps`, and `install.sh`
installs that as `/mnt/hbuser/cicapps/etc/version`. The emulator's `--enable-apps` payload writes the same keys with `installed_by=emulator`.
The rehearsal prints the installer id of what it rehearsed; the same build staged for the car prints the same id (P4).

## Installing apps (no flash)

The base installer (`car/installer`) puts the platform on the unit once (the single G2 window). After that, apps are HDD files:

```
cic car install aa        # package over ssh into /mnt/hbuser/cicapps-stage/apps, then app.sh install
cic car uninstall aa      # app.sh uninstall over ssh
```

Class PERSISTENT (CLAUDE.md §2): only `/mnt/hbuser/cicapps/apps/NAME`, `/mnt/hbuser/cicapps/swap` (gone at the end) and the stage directory. No mount,
no `EFS_RO`, no `HBpersistence`, no boot flag, no reboot. Every remote command passes `car/tools/connect.py`'s guard; all of them go over one ssh
connection. The installer on your computer knows nothing about any app: it uploads the package and starts `app.sh`, which does the same for every app:

1. the new version is made in `swap/NAME.new`, beside the installed one (the supervisor only looks into `apps/`): copied, every file compared;
2. the app's entry point runs there, if it has one;
3. the installed version is stopped through its own kill switch (the supervisor runs its restore hooks); its `keep=` files and the user's
   switches (`DISABLE`, `BOOT`) go into the new one;
4. two renames swap them, then the old one is deleted.

A failure before step 4 leaves the installed version as it was, before step 3 also running; a new app that fails leaves nothing. A loss of power
between the renames: `boot.sh` puts the old version back at the next start (`app.sh recover`, renames only).

### install.sh, an app's entry point

Optional; shipped like any file through `files.txt`. For what copying files cannot do: the Car app unpacks its fault texts there.

| | |
|---|---|
| called as | `ksh ./install.sh`, no arguments, stdin empty, as root, over ssh or in the installer's telnet session |
| working directory | the app's new directory, holding exactly the shipped files. Its path is not the later one (`apps/NAME`): use relative paths, store none |
| result | exit status 0: the new version is ready. Anything else, or more than 5 minutes: not installed, the installed version stays |
| output | shown to the user, line by line, after it has ended: say what was done, or what is wrong |
| may use | the unit's tools by absolute path (`PATH` is empty), files in its directory |
| must not | write outside its directory, leave a process running, ask anything, change a shipped file (the installer takes a file of another size for another version) |
| does not get | the settings: the `keep=` files are put in after it, so it neither sees nor changes them |

`app.sh` enforces the time (it ends the script and everything it started) and refuses a version whose script made `BOOT` or `DISABLE` or changed `app.conf` or
`VERSION`. That it stays in its directory is a matter of review, like the rest of an app. The emulator's `--enable-apps` payload comes without
`app.sh`; `emulator/guest/boot/cic.sh` runs the same script in the same way after unpacking, also over an earlier version: a script removes what it
made before.

### VERSION

Written by the installer into every installed app (`apppkg.package`): `file SIZE SHA256 NAME` per shipped file as it was on your computer, `keep SIZE - NAME` for the
first content of a settings file. A certificate or key has `-` for its checksum. `app.sh` compares the sizes with the upload before anything
else. `cic car install` reads this file instead of the app, and compares the sizes with the unit's listing. An app without it was
installed by an earlier version and counts as another version; its settings are kept all the same.

## Writing an app

`car/apps/example/example.c` is the whole contract in ~200 lines: find the slot (`CICAPP_SLOT`, `CICAPPS_SHM`), beat at least once a
second, publish a status text, declare settings (`appset.h`) and take the user's choices, own the screen and keys while `focus == 1` (the example draws its own screen: title, greeting, key count, last key; the status app's and Doom's display path),
exit 0 on SIGTERM; on SIGUSR1 it asks to come on screen (`open_req`, only with `can_open_itself=yes`); `--settings` / `--set` for the settings protocol. Restore whatever the app changes outside its own directory in an `on_death=` hook.

**The rear-view camera always wins.** Draw with the shared screen code (`car/apps/doom/lmgr.c`, `qnx_backend.c`: the status app, Doom and
the example do) and an app needs nothing of its own for it. Right before every call that would change what is visible, that code reads who
uses the video capture (`caplook.h`: two small reads of the car's `dev-videoctrl`, found and checked once per process):

- camera on (or the capture being changed): the app's screen is not shown, neither the first time nor by the regular
  `cf_lmgr_reassert`. The app keeps running and drawing into its own buffers. Its screen comes back once the capture has been free for
  1 s, if the app still has the focus;
- giving the screen back (focus lost, exit) and the supervisor's restore after a crash leave out showing the HMI's displayable
  while the camera is on, because that alone would hide the camera's picture;
- state unreadable (another `dev-videoctrl` than the analysed one): the app gets no screen (`cf_qnx_gfx_init` fails, the reason is in its log), since
  it could cover a camera without knowing. If it becomes unreadable later, the screen is not shown again until it is readable. The HMI's
  displayable is still shown when the app ends, else the HMI would stay hidden.

## Tests (emulator)

`cic test boot-apps` (boot hook once, supervisor, every app declared, settings published before any Open, sshd), `status` (the status app:
its page, per-app off/on before and after Open, its screen, uninstall of an app from the page, the master kill switch and the next boot), `aa-route`, `aa-conf`,
`aa-ui` (native AA as the platform's app), `apps` (all apps: settings before Open, uninstall/install, list, page, Open, setting, kill,
uninstall), `apps-start` (`start=boot`, `can_open_itself`; it, `status` and `doom` also play the rear-view camera against the app's screen), `doom`, `installer` (backup to your computer -> fault runs without a matching backup -> base install with the status app -> ssh ->
install aa -> Open -> settings -> kill -> uninstall aa -> base uninstall; guard reports per session), `aa --phone`.
