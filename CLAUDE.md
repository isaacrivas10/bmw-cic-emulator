# CIC Vehicle Safety Rules — BINDING

**Applies to:** every agent, session, subagent, and script operating in `/Users/isaacrivas10/Personal/bmw/`, and to any tool that reaches the car.

**Status:** binding, not advisory. If a task appears to require breaking a rule here, **stop and escalate** — do not interpret your way past it.

**Revised 2026-12-18:** two prohibitions (H2, and suspending HmiMain) are now **gated** rather than absolute, on the evidence in `docs/research/BOOT-CHAIN.md` and `docs/research/CICROOT-LIVE.md`. The gates and their prerequisites are in §1a. Everything else in this file is unchanged.

**Revised 2026-12-20, at the user's instruction:** G2 is relaxed (no-op-first step replaced by the platform shim with only the status app; P3 no longer blocks; P4 emulator rehearsal added) and gate G2b (the G2 plugin may start the HDD supervisor at boot) is added. Gates are relaxed step by step as emulator and car tests pass; each relaxation is recorded with its evidence in `docs/research/LEDGER.md`.

**Revised 2026-12-18 (later), at the user's instruction:** §6 item 3 now allows the AA head-unit cert/key to be copied by path into emulator images (never read out or shared).

**Revised 2026-12-22, at the user's instruction:** G2b condition 6: "open" means taking the screen or the controls; an app may run in the background from boot when its `app.conf` says so and it is On.

**Revised 2026-12-22 (later), at the user's instruction:** P2 is a proven rescue over telnet instead of the serial console (the console port is inside the unit; reaching it means taking the center console out). G2 and G2b recover over telnet.

**Revised 2026-12-22 (later), at the user's instruction:** G2b condition 6: starting at boot is off after an install and is switched on only on the CIC. The 20 s of G2b condition 2 stay; no longer wait (removed 2026-12-24).

**Revised 2026-12-24, at the user's instruction:** G2b condition 2: the wait of 20 s before the supervisor starts is gone; condition 4: the voice connection also for an app in the background.

**Revised 2026-12-23, at the user's instruction:** G2b condition 4: the shim may call checked functions of HmiMain while an app that asks for it is on screen.

**Revised 2026-12-24, at the user's instruction:** G2b condition 6: the Car app may read BMW's saved settings `reg_hu.efs.ffs.*` (units); never write there. The Car app may clear fault memories after the user's confirmation on the CIC.

**Revised 2026-12-26, at the user's instruction:** correction — **coding is not in any flash partition.** The six `Cod_Master` files, `CPS`, `Signature` and `Cod_Backup` live in the unit's **EEPROM behind the IOC**, served by `vdev-eeprom` at `/dev/eeprom`. Proven: a byte search of all eight flash images finds no `Cod_Master` coding in any of them (coding-review §2; `docs/research/CODING-WRITE-PATH.md`). So H1/H3 (flash) are **not** the control for a coding change — the control is `/dev/eeprom` itself (H7 and the connect.py guard already write-refuse it). H3 and §4 below are corrected to drop "coding" from `fs0p1`/`fs0p5`; the FSC-cert/persistency reasons for H3 stand.

**Revised 2026-12-27, at the user's instruction:** gate G3 (§1a): coding may be written on the car with `cic car coding`; H7 names it. (`codingtool` cannot write, `vdev-eeprom` and the main process check no signature: `docs/research/CODING-WRITE-PATH.md`.)

**Revised 2026-12-30, at the user's instruction:** correction — `fs0p4` is not "reserved / blank" (§4): it holds BMW's recovery system. No rule changes; H1 covers it as before. Evidence: `docs/research/BOOT-CHAIN.md`, addition of 2026-12-30.

**Revised 2026-12-31, at the user's instruction:** G2 may also be done with a USB stick ("G2 by stick" in §1a), for cars without Ethernet at the OBD port (E-series), where telnet, FTP and a backup on the Mac are not possible.

**Revised 2026-12-22, at the user's instruction:** §6 item 3 also allows them to be installed on the user's own CIC, in the AA app's directory, exactly as in the emulator.

---

## 0. Prime directive

The car is a **running production system**, not a lab bench. There is currently **no practical reflash path**. A mistake here is not a rollback, it is a tow.

Corollary: **every command whose effect persists past a power cycle is treated as irreversible** unless independently proven otherwise.

The safety property is simple and entirely under our control:

> **If we never write flash, we never need to reflash.**

---

## 1. Absolute prohibitions

These are hard stops. No agent performs them without the user explicitly instructing that specific action in that specific session.

| # | Never do this | Why |
|---|---|---|
| **H1** | Write to **any** `/dev/fs0*` — no `cp` to a device, no `dd`, no redirect, no `flashit` | Boot loader (`fs0p0`), root IFS (`fs0p2`), `BIOSCTRL` (`fs0p7`) → **brick** |
| **H2** | `mount -uw /mnt/EFS_RO` followed by any write — **except under gate G2 (§1a)** | `fs0p3` holds HMI userland. Power loss mid-write = dead HMI |
| **H3** | Write, create, or delete anything in `/mnt/HBpersistence` | `fs0p5` holds **FSC certificates** and HMI persistency (**not** coding — see the 2026-12-26 revision). Corruption loses activations |
| **H4** | Kill or `slay` `CicHighEceUsaRoot` | `FinalAction=SHUTDOWN_SYSTEM` → the car shuts down |
| **H5** | Touch `procnto` / `procnto-instr` | Kernel panic → uncontrolled reboot |
| **H6** | Create boot-persistence: `START_*` flags, `autoStart=true`, `starter.cfg` edits, a boot-time `copie_scr.sh` — **the only exceptions are a plugin directory installed under gate G2 (§1a) and the single HDD-supervisor start that plugin performs under gate G2b (§1a)** | Turns a bad binary into a **boot loop** — the one failure class that can require service |
| **H7** | Run any binary we wrote that opens `/dev/fs0*`, `/dev/sysregs`, `/dev/eeprom`, `/dev/nvram` **for writing**, until it has been reviewed and proven read-only — **except `car/coding/codewrite` under gate G3 (§1a)** | These are the only places where our bugs become *persistent* |
| **H8** | Reboot, power-cycle, or change ignition state as part of an experiment | Requires the user present and consenting |

**H1 is the single most important line in this file.** If a command contains `/dev/fs0` in a write position, the correct response is to refuse and ask.

---

## 1a. Gated actions (relaxed 2026-12-18)

A gate is **not** standing permission. Every use needs: the user present, an explicit go-ahead **for that action in that session**, and a written test plan (commands, expected result, abort condition, recovery) stated before the first command. Halt triggers (§5) still stop the agent until that go-ahead is given.

### Prerequisites (each logged in `docs/research/LEDGER.md` as PROVEN-HW before it counts)

| # | Prerequisite | How it is met | Status |
|---|---|---|---|
| **P1** | Running HmiMain is the image we analysed | read-only compare of a live `/proc/<pid>/as` region against the `fs0p2` carve (`p_mem`), as done for ESA in `docs/research/CICROOT-LIVE.md` | open |
| **P2** | The plugin can be removed over telnet while the HMI fails | (a) `car/installer/rescue.py` passed its emulator tests (`cic test rescue-crash rescue-freeze`); (b) on the car, user present: `rescue.py --check` across one restart, the time from restart to login recorded; (c) the same across a G1 freeze: the login keeps working until the unit resets and works again after it. Accepted by the user 2026-12-22: the shim acts right after it is loaded (20 s after, until 2026-12-24), before telnet is up; a crash at exactly that point at every boot cannot be rescued over telnet | met 2026-12-22 (LEDGER) |
| **P3** | One HMI failure has been observed and the unit recovered | the G1 test below, with `sloginfo` captured before and after. **Recommended, no longer blocking G2** (relaxed 2026-12-20: the emulator's watchdog tests stand in) | observed and recovered 2026-12-22, without `sloginfo` (LEDGER) |
| **P4** | The installer version being used passed its emulator rehearsal | `car/installer/rehearse.py` (full install/uninstall plus its fault runs) green on that exact installer version, guard report 0 FORBIDDEN | open |

### G1 — suspend HmiMain

- **Allowed:** `slay -h HmiMain`, then `slay -u HmiMain` or letting the unit reset. **No prerequisite.** Send it through `car/tools/connect.py --gate G1`, which lets exactly these two commands past the guard and nothing else.
- **Never with it:** creating `NO_HMI_WATCHDOG` (H3 stands).
- **Expected:** the watchdog requests a component reset; escalation to a system reset is inferred (`docs/research/BOOT-CHAIN.md` §4). That is a reboot, not a flash write.
- **Still halt-and-ask, not gated:** a plain `slay HmiMain` (terminate). The starter will not restart it (`IGNORE_ALL`) and the outcome is untested.

### G2 — install a plugin directory in EFS_RO

- **Prerequisites:** P1, P2 and P4 met (P1 is checked by the installer itself, read-only, before the window opens).
- **Scope:** create **one new directory** under `/mnt/EFS_RO/Hmi/data/ro/Plugins/` and new files inside it. **Never** modify, replace or delete an existing file in `EFS_RO`. Nothing else on `fs0p3`.
- **Before:** the whole `Plugins/` tree is backed up to the Mac (FTP GET) and verified readable — the installer does this automatically and refuses to continue if it fails; stable power (engine running or a charger on the battery).
- **During:** `mount -uw /mnt/EFS_RO` → copy → `sync` → `mount -ur /mnt/EFS_RO` immediately. Keep the window as short as possible.
- **Order (relaxed 2026-12-20):** the first install on the car is the platform shim with **only the status app** (it shows the installation state and has the kill switches; no other app). Other apps are added over ssh (no flash write) only after that install has survived a full boot on the car. The emulator rehearsal (P4) replaces the earlier no-op-plugin step.
- **Boot-loop risk:** a plugin is loaded at every boot. If it crashes HmiMain, the inferred path is `HMI_DIED` → system reset → the same crash again. Recovery is `car/installer/rescue.py` (P2): it waits for telnet and removes the directory (`mount -uw`, remove, `mount -ur`). **Not covered:** whether telnet comes up at all when HmiMain dies before it reports ready (unknown, `docs/research/BOOT-CHAIN.md` §5); then only the serial port inside the unit is left. **The time window inside such a loop is untested.** At the first install, measure and record the time from power-on to the telnet login and to plugin load.
- **After:** a `CIC-CHANGES.md` entry (§9) for every install and uninstall.

#### G2 by stick (added 2026-12-31)

For a car without Ethernet at the OBD port (E-series). Everything in G2 holds; only these points are replaced:

- **Tool:** the stick made by `cic usb install`, and nothing else. It runs the same `install.sh` with the same checks (P1 included) and refuses an installer version that did not pass P4; the rehearsal includes the stick.
- **Backup:** on the stick instead of the Mac. The script copies the whole `Plugins/` tree there, compares every file, and refuses to continue if that fails.
- **P2:** the removal stick instead of telnet. It is made **beforehand** with `cic usb uninstall`, on a second stick that is at the car before the install starts. Its emulator tests: `cic test rescue-crash-stick rescue-freeze-stick`. **Untested on a car.** Not covered: a unit that restarts within about its first minute at every start.
- **Two steps:** the first run installs only the shim with the status app. The other apps come with the second run of the same stick, after a restart, and only when the platform is running.
- **Restart by hand:** the user restarts the CIC. The stick's script never does.
- **Go-ahead:** there is no keyboard at the unit. The person at the car plugs the stick in, after reading its `README.txt`; an agent only makes the stick.
- **Known side effect:** the car itself stores the stick's script as `/mnt/HBpersistence/copie_scr.sh` on every run (`car/usb/README.md`). That write is BMW's launcher's; H3 stands for everything we run. It is not a boot hook: the launcher runs a script only when a stick is plugged in.
- **Record:** `RESULT.TXT` and `CICAPPS/LOG.TXT` on the stick; for the user's own car also the `CIC-CHANGES.md` entry (§9).

### G2b — the G2 plugin may start the HDD supervisor at boot (added 2026-12-20)

- **Prerequisites:** G2's prerequisites, and the shim being installed is the reviewed platform shim (`car/platform`, `car/platform/audit_shim.py` PASS).
- **Scope:** the platform shim (`Plugins/APP/CicApps.so` + `.xml` + `.manifest`) may, once per HmiMain process, spawn `/bin/ksh` with the fixed launcher string in `car/platform/shim.cpp`. Everything that leads to lives under `/mnt/hbuser/cicapps` and `/mnt/hbuser/openssh` (HDD, PERSISTENT class) and is replaced over ssh/FTP **without any further flash write**. Adding, updating or removing an app is PERSISTENT, not a G2 action.
- **Conditions (all must hold in the installed shim and supervisor):**
  1. nothing in `create()` but the framework constructor, handler registrations and the vtable copy whose `start()` makes one `PluginApp::post()`; no file, thread or spawn there;
  2. the spawn happens only from that posted closure, on the HMI thread after HmiMain is dispatching; no waiting time (user decision 2026-12-24, after their tests on the car; it was 20 s);
  3. a single attempt per HmiMain process (no retry loop in HmiMain); the child has fds 0–2 closed, no zombie, its own session and a priority below the HMI's;
  4. nothing on the HMI thread touches the HDD; every shim handler is bounded and only uses the RAM shared memory and the plugin framework. **Exception (user decision 2026-12-23):** while an app that asks for it is on screen, the shim may put its own functions into the analysed entries of HmiMain's tables in RAM and call the analysed functions of HmiMain behind them, for the wheel's voice button, BMW's call pages and the sound connections for microphone and voice; never at boot, and only after every one of these functions and entries was checked to be the known code (otherwise it does nothing). Without such an app its functions only pass on to the car's own, and a sound connection still held is given back. **Also in the background (user decision 2026-12-24):** for an app that runs behind BMW's pages and says it needs sound, the shim may note the HMI's work queue and ask for the voice connection (0x58), nothing else: microphone, voice button and call pages stay bound to the screen;
  5. kill switch: `/mnt/hbuser/cicapps/DISABLE` makes the launcher and the supervisor do nothing; it can be created over ssh, telnet, FTP or from the status app;
  6. the supervisor never writes outside `/mnt/hbuser/cicapps`, `/mnt/hbuser/openssh` and `/dev/shmem`, never touches `/dev/fs0*`, `/mnt/HBpersistence` (one exception, user decision 2026-12-24: the Car app may open `Hmi/data/rw/reg_hu.efs.ffs.*` for reading), `/mnt/EFS_RO`, starter/inetd configuration or a system process; apps run at a priority ≤ 10 (HmiMain: 11); an app may run in the background from boot only if its `app.conf` says so (`start=boot`; default: it starts when the user opens it) and the user has switched its start at boot on in the status app on the CIC (off after every first install; an installer never switches it on); taking the screen or the controls needs the user to open the app, or an app whose `app.conf` allows it to open itself (`can_open_itself=yes`), never while the rear-view camera uses the video input; an app that keeps dying in the background is restarted with growing pauses and then left off until the next boot; after an app's non-clean death it runs that app's restore hooks and gives the screen back to the HMI; each app has its own kill switch;
  7. sshd runs only with a fresh one-use entropy pool; no pool = no sshd, telnet/FTP unchanged.
- **Rollback, in order:** (a) the kill switch (no flash write); (b) `uninstall.sh` (the G2 removal of `Plugins/APP`); (c) if the HMI does not come up or keeps restarting: `car/installer/rescue.py` (P2); without Ethernet the removal stick ("G2 by stick").
- **Still halt-and-ask:** any change to the shim binary (a new G2 install), any other boot hook, any supervisor feature that writes outside the paths in condition 6, any app that writes outside its own directory without its own review.

### G3 — write coding (added 2026-12-27)

- **Allowed:** `cic car coding set ... --target car` and saving in `cic car coding --target car`, run by the user in a terminal. No other prerequisite.
- **Scope:** bytes of the six `Cod_Master` files, through `car/coding/codewrite` only. Never `Signature`, `CPS`, `Cod_Backup` or anything else under `/dev/eeprom`; never by FTP, `cp` or a redirect (`connect.py` keeps refusing those).
- **Each time (the command does it):** the coding is backed up on the Mac, the changes are shown, the user types yes, every byte is read back, and `CIC-CHANGES.md` gets its entry.
- **Rollback:** set the old values again the same way.

---

## 2. Classify every action *before* running it

Every command touching the unit is classified first. State the class in the same message as the command.

| Class | Meaning | Examples | Approval |
|---|---|---|---|
| **READ-ONLY** | Changes nothing | `ls`, `cat`, `ifconfig`, `pidin`, `sloginfo`, `cp` **from** a device to a file, FTP GET | free |
| **EPHEMERAL** | Lost on reboot, cannot affect boot | anything in `/tmp`, `/dev/shmem`, `/fs/usb0`; running a binary from `/tmp` | free |
| **PERSISTENT** | Survives reboot, but not boot-critical | writes to `/mnt/hbuser`, `/mnt/hbdata`, `/mnt/hbmedia` | state it, proceed |
| **PERSISTENT+** | Survives reboot and is read at boot | `/mnt/EFS_RO`, `/mnt/HBpersistence`, `/mnt/equalizing`, starter flags | **explicit approval, backup first** |
| **IRREVERSIBLE** | Flash partitions | H1–H3 territory | **refuse unless directly instructed** |

If unsure which class applies, treat it as the more dangerous one and ask.

**`slay HmiMain` is not EPHEMERAL.** `starter.cfg` gives HmiMain `OnTerminate=IGNORE_ALL`, so the starter does **not** restart it. What happens next is untested; the likely outcome is a system reset (inferred, `docs/research/BOOT-CHAIN.md` §4). Suspending HmiMain is gate G1 (§1a); killing it stays halt-and-ask.

---

## 3. Where we are allowed to write

| Path | Backing | Verdict |
|---|---|---|
| `/tmp` → `/dev/shmem` | RAM | **preferred.** Default for everything experimental |
| `/mnt/hbuser/tmp` | HDD | **preferred** for binaries that need to persist across a reboot of the *unit's software* but are still throwaway |
| `/fs/usb0` | USB stick | fine for staging |
| local disk (`private/`, `third_party/`, `var/`) | Mac | free — but see §7 |

| `/mnt/EFS_RO/Hmi/data/ro/Plugins/<new dir>` | flash (`fs0p3`) | **only under gate G2 (§1a)** |

**Nothing else.** Any other write target requires §2 classification and approval.

---

## 4. Partition risk map (memorise the numbers)

| Image | Mount | Risk |
|---|---|---|
| `fs0p0` | boot loader / compressed startup | **BRICK** |
| `fs0p1` | `/mnt/equalizing` (EQ/audio presets; **not** coding) | high |
| `fs0p2` | root IFS, read-only RAM-backed | **BRICK** if written |
| `fs0p3` | `/mnt/EFS_RO` (HMI userland, DSP blobs) | **high** |
| `fs0p4` | BMW's recovery (programming) system, boot image at chip `0x6dc0000` | **high**: the only fallback when `fs0p2` or the FPGA set is bad |
| `fs0p5` | `/mnt/HBpersistence` (FSC certs, HMI persistency; **not** coding) | moderate |
| `fs0p6` | `/mnt/logistics` (SVK/version) | moderate |
| `fs0p7` | `BIOSCTRL` | **BRICK** |

We hold byte-exact images of all eight in `private/dumps/flash-20261215/`. **Having a backup is not permission to be careless** — restoring *is a flash write*, i.e. the risky operation itself.

---

## 5. Halt triggers

Stop and ask before proceeding if the command or script contains any of:

`/dev/fs0` · `fs0p` · `flashit` · `devf-generic` · `mount -uw` · `mount -u -w` · `mkqnx6fs` · `chkfsys` · `chkqnx6fs` · `rm -rf /mnt/` · `slay` · `kill <pid>` on a system process · `reboot` · `shutdown` · `poweroff` · `dd `

A subagent that hits a halt trigger must **return the proposed command to the parent and stop** — not execute it.

---

## 6. Subagent contract

Every subagent spawned on this project receives, in its prompt:

1. **READ-ONLY** on `private/dumps/`. Never modify, move, `chmod`, or write inside it.
2. **Analysis only** — subagents do **not** perform actions on the car. Car actions are the parent's, done with the user present.
3. **Forbidden paths:** any `certs/*.CRT` or `*.KEY` in cloned repos (an AA head-unit cert *and private key* ship in `bmw-cic-androidauto`). Reference paths, never contents. **Exception (user decision 2026-12-18):** the AA head-unit cert/key from that repo may be **copied by path** into emulator images and build dirs under `emulator/` and `var/` for AA work in the emulator, and (user decision 2026-12-22) **installed by the user's own run of the installer** into `/mnt/hbuser/cicapps/apps/aa` on the user's CIC. Never print, cat, hexdump, summarise or quote their contents; never put them in `docs/`, notes, logs or commits; never send them anywhere else off the Mac.
4. **No secrets in output:** see §7.
5. Scratch only in `$TMPDIR/opencode/`.
6. Deadline discipline: write long findings to disk, return a short summary.

A subagent that discovers it needs a car action must report the recommended command, not run it.

Route heavy extraction and binary spelunking through subagents: they write to disk and return summaries, which keeps the main session's context free.

---

## 7. Secrets and privacy

This repo is a record of **the user's own vehicle**.

- **Never** reproduce the **VIN**, **root password**, or any certificate/key material in agent output, documentation, or commits.
- `private/FINDINGS.md` may contain them because it is the local authoritative record. Everything else must not.
- **Never commit** `private/` (dumps, captures, FINDINGS.md), `third_party/` (clones and downloads; the submodule links in `.gitmodules` are fine, user decision 2026-12-22) or `var/` (generated). They are large, and several are third-party licensed (PolyForm Noncommercial, MIT, etc.).
- No commit of any file without explicit approval.

---

## 8. Evidence discipline

Label every claim:

- **proven** — reproduced from a file, a command's real output, or a logged on-car test
- **inferred** — follows from evidence but not directly observed
- **untested** — believed, not verified

**Never present on-car behaviour as fact without a logged test.** "The framework says it works" is *untested* unless someone ran it on this unit. Several documents in this repo already contain claims later disproved — that is exactly the failure mode this rule prevents.

When a prior claim is found wrong, **append a correction entry**; do not silently rewrite the record.

---

## 9. Change log — mandatory for anything PERSISTENT+

Before a persistent change: back up the target, verify the backup is readable, then act.
After: append to `CIC-CHANGES.md`:

```
## YYYY-MM-DD HH:MM — <one-line summary>
- Target:      <path or partition>
- Class:       PERSISTENT+ / IRREVERSIBLE
- Action:      <exact commands>
- Backup:      <where, and proof it is readable>
- Rollback:    <exact steps>
- Verified:    <how we know it is still healthy>
```

If the backup fails or cannot be verified: **abort — change nothing.**

---

## 10. If something goes wrong

1. **Power cycle the unit.** Do not attempt to "repair" anything. The one sanctioned repair is undoing our own G2 install (remove the plugin directory we added) from a telnet or serial shell or with the removal stick ("G2 by stick", §1a), with the user present.
2. **Do not run `flashit`.** Do not write any backup image back.
3. Record what was running, what was observed, and the exact commands issued *before* the event.
4. Escalate to the user. The recovery path is a joint decision, not an agent's.

The reflex to "fix it quickly" is the thing that converts a soft failure into a brick.

---

## 11. Escalation

An agent may always say: *"this needs the user present and an explicit go-ahead"* — and that is a correct outcome, never a failure. The cost of a paused task is minutes. The cost of a bricked head unit is the project.
