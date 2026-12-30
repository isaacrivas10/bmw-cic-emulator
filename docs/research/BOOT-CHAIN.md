# BOOT-CHAIN — how this CIC boots, and what a boot-path flag actually changes

**Date:** 2026-12-17  **Status:** reference (campaign T14)
**Scope:** power-on to HMI in *this unit's own code*: flash partitions, boot IFS script, service
starter's table, the app's on-off executor, the three watchdogs, and the `/mnt/HBpersistence` flags
that touch the boot path. Out of scope: MOST/FBlock bring-up, the DSP.
**Read this if** you are about to change a boot-path flag or need to know whether a unit with a
broken HMI is still reachable.  **Skip it if** you only need the HMI's internals (T2/T11).

**TL;DR**
- Boot IFS is `fs0p2` offset 0: `devc-sersci ×2 → slogger → srv-starter-QNX -c /etc/starter.cfg -vvv
  -g -u → login`. `srv-starter-QNX` **is in the dump** (`0x4ac000`, 180,224 B, `analysis/boot/`); the
  older "not recoverable" note was a `grep` over a compressed image.
- 13 of 50 packages are `RUN` on disk. Everything the driver sees — Display, Layermanager, MME, OTF,
  **HMI**, IONET/NIC/NETINIT, DEBUG/inetd — is `STOP` on disk and requested at runtime by the **app**.
- Only **one** of the three flags has a reader: `NO_HMI_WATCHDOG` (one site in `CicHighEceUsaRoot`).
  `START_L6ROOT` and `DEVHMI` have **no reader** in any artefact we hold.
- Three watchdogs, not one: HMI-liveness, **video/Carmine** (`dev-videowatchdog`), and a per-process
  startup/thread watchdog. Telnet has **no HMI edge** in its graph, but `DEBUG`/`inetd` come up ~24 s
  **after** `HMIReady`.

Labels: **PROVEN** = byte/instruction/config/log line read and quoted; **INFERRED** = reasoning on it;
**UNKNOWN** = not in our artefacts, with the missing file named.

## 0. Bottom line

| question | answer | label |
|---|---|---|
| Which partition boots, and who starts the processes? | `fs0p2` offset 0 = boot IFS (`startup_size 0xd108`, `mountpoint=/`) + root `ImageFS` at `0x4c0000`; `/proc/boot/.script` runs `/usr/bin/srv-starter-QNX -c /etc/starter.cfg -vvv -g -u` | **PROVEN** |
| Who reads `START_L6ROOT` / `DEVHMI`? | nobody we hold. `START_L6ROOT` **is present** here and the unit boots from the IFS; `DEVHMI`'s target `/mnt/hbdata/hmi` holds only `res/` | **PROVEN** absence / **INFERRED** inert |
| Who reads `NO_HMI_WATCHDOG`? | `CicHighEceUsaRoot` `0x82f06f0`/`0x82f0744`; **absent** on this car | **PROVEN** |
| Does a dead HMI stop telnet? | no graph edge; `DEBUG` is a late plan step, 24 s after `HMIReady`, and `triggerHmiReady` does not block | **PROVEN** order / **UNKNOWN** dependency |
| Could a bad HMI boot loop? | plausibly: starter will not restart `HmiMain`; app's HMI exit is `HMI_DIED` → system reset | **INFERRED** |

## 1. The boot medium

| part | size | content | mounts at | label |
|---|---|---|---|---|
| `fs0p0` | 1.75 MiB | QNX **IPL**, `PLABEL=PL_qnx_ipl-l6_B001_08253A`, `QNX_LABEL=RL_qnx_os_630SP2_PSP10_08235A` | — | **PROVEN** |
| `fs0p1` | 768 KiB | QNX4 (`QSSL_F3S` at `0x2c`) | `/mnt/equalizing` | **PROVEN** |
| `fs0p2` | 75 MiB | boot IFS `[0,~0x4a3904]` (**LZO compressed**) + root `ImageFS` at `0x4c0000` | `/` | **PROVEN** |
| `fs0p3` | 32 MiB | QNX4 | `/mnt/EFS_RO` | **PROVEN** |
| `fs0p4` | 5.25 MiB | recovery system: boot IFS at `+0x40000` (chip `0x6dc0000`), see the addition of 2026-12-30 | — | **PROVEN** |
| `fs0p5` | 12 MiB | QNX4 | `/mnt/HBpersistence` (=`/HBpersistence`,`/mnt/persistency`) | **PROVEN** |
| `fs0p6` | 768 KiB | QNX4 | `/mnt/logistics` | **PROVEN** |
| `fs0p7` | 512 KiB | "BIOSCTRL" boot block | — | **PROVEN** |

The root tree is **read-only and RAM-backed** (`/etc`, `/usr`, `/bin` come from the IFS), so an
`/etc/starter.cfg` edit is lost at the next boot; the HDD copy has the same `EFS_RO` tree but **no boot
image** (`/mnt/hbdata/.boot` empty). Because `fs0p2` is LZO-compressed, **a raw `grep -a` over `fs0p*.img`
proves nothing** — carve with `third_party/dump_hbcifs`, never `dd` (`analysis/boot/README.md`). **PROVEN**

## 2. Power-on → HMI, in order

| stage | deciding binary / function | what it does | label |
|---|---|---|---|
| **S0** IPL→kernel | `fs0p0` IPL; `procnto-instr` (`fs0p2 0x000f000`, 413,696 B) from `startup.*` (`0xd10c`, `paddr_bias=0x80000000`) | loads the boot image, mounts the IFS at `/` | **PROVEN** images; **INFERRED** the IPL picks `fs0p2` (it is the tree that mounts at `/`) |
| **S1** script | `/proc/boot/.script` (`0x822cc`, 2,916 B) | `devc-sersci -e -F -H -t0,48 -r60 -b57600 -c49500000/16 scif1` + `scif0` → banner `Welcome QNX6.3 - Harman/Becker BMW L6` / `STARTING OptMain BOOT SCRIPT` → `slogger -s128` → `srv-starter-QNX -c /etc/starter.cfg -vvv -g -u` → `login` on `/dev/ser1` → `pidin`, `pidin syspage`, `sloginfo` | **PROVEN** |
| **S2** parse | `srv-starter-QNX` usage text | `-g` = debug to slog, `-u` = disable APS (`Option -u is active! APS is disabled!` is boot log line 1); `ProcessCount 69, InterfaceCount 64, PackageCount 50, EnvironmentCount 6`; creates `/dev/starter/{start,status,packages,variant,version}`; `PATH` ends `:/usr/Hmi/bin:/mnt/EFS_RO/bin:…/opt/bin`, canonical `LD_LIBRARY_PATH` includes `/usr/Hmi/otf` and `/mnt/EFS_RO/Hmi/lib`; **no binary has RPATH**, so that variable is the only search path | **PROVEN** |
| **S3** gate | starter, `stat()` per interface path | a process starts iff its package is `RequestState=RUN`, its `RequiresPackage` are RUN, and every `RequiresInterface` path exists (`Checking interface. Interface %s is pending!`, `TRG_RUN_PACKAGE`) | **PROVEN** |
| **S4** boot set | `starter.cfg` | 13 of 50 packages `RUN`: PCI, MOSTSubsystem, FPGA, IPCIOC, AUDIO, PREPARE_APP, APPLICATION, DSP, DRIVE, HDDDEPENDENT, PREPARE_NAVI, LVM, IBA. The other 37 — including `Display #2, Layermanager #3, VIDEOCTRL #7, OTF #12, HMI #14, MME #20, FOURTH_PHASE #32, IONET #39, DEBUG #44, NIC #46, NETINIT #47/48` — are `STOP` on disk and were requested at runtime | **PROVEN** (cfg vs live log) |
| **S5** app | `/usr/HBproject/CicHighEceUsaRoot --bp` (proc #13, prio 10, `RESTART_ALWAYS`, `FinalAction=SHUTDOWN_SYSTEM`, needs itf 4 `/dev/ipc/ioc/ch2`, 11 `/dev/sysregs`, 13 `/proc/mount/dev/mv2trace`, 40 `/mnt/EFS_RO`) | runs `CSGOnOffExecutorCicHighCfg` (`Loaded → EarlyPersistency → Stored → IONetStarted → GuardedLoad → RegistrationComplete → HMIReady → BasicOperation → HMIApps → FullyOperable`) with a starter client (`CGSystemStarterWrapper::loadPackage`, `CGStarterWrapperDevQNX`, `DCMD_HBSRVSTR_*`), requesting packages **by name** | **PROVEN** strings/classes; **INFERRED** every request goes through that client (the `STOP`→live-`RUN` delta + log) |
| **S6** HMI | package `HMI` #14 → `/usr/Hmi/bin/HmiMain -c=MTP,mtp00-out,mtp00-in -mp=11 -p1=11 -h -z=2 -p5=9`, prio 11, `IGNORE_ALL`/`IGNORE` | requires itf **16** `/proc/mount/dev/BMWOTFagent`, **33** `/etc/IFS2Ready`, **40** `/mnt/EFS_RO`, **39** `/mnt/HBpersistence`, and package 12 `OTF` — so a failed persistence mount means no HMI. `/etc/IFS2Ready` is a *directory entry* in the root ImageFS, i.e. present the moment `/` mounts | **PROVEN** |
| **S7** ready | `PHMIWrapper::HMIReady`, `HMISyncMarkerFSM`, `CPHMIWrapper::triggerHmiReady` | the app counts the HMI as up only on the `HMIReady` sync marker; if it never comes it logs `Timeout in waiting for SyncMarker HMIReady!` (`0x847ae09`, used at `0x82f3498`) | **PROVEN** |

### 2b. The same sequence as *observed* — two live boot logs agree

`private/dumps/runtime-20261217/sloginfo.txt` and `…/post-reboot/sloginfo.txt` are full captures of real boots;
order is log order, times are the app's own `t:<ms>: STRT_MP:` markers. **PROVEN**

| t (ms) | event | package |
|---|---|---|
| 3751 | `PEthernetWrapper::IONetStarted`; `io-net` RUN | IONET #39 |
| 8343 | `HmiMain` RUN | HMI #14 |
| 10760 | `MtpHmi::Registration`, `PHMIWrapper::RegistrationComplete` | — |
| **16983** | **`PHMIWrapper::HMIReady`** | — |
| 40906 | `devc-pty` then `inetd` RUN → `DEBUG::Loaded` | DEBUG #44 |

All 37 runtime `RUN` transitions appear in that log in order (`… VIDEOCTRL … HMI, IBA, NIC, NETINIT, MME,
SPEECH, PREPARE_ONLINE, FOURTH_PHASE, DEBUG, METRICS`). **PROVEN**
## 3. The three boot-path flags — and five siblings from the same tool

`/opt/bin/config` (ksh, `analysis/boot/opt-bin-config.sh`) writes them all — `pos` creates the file, `neg`
when asked `off` — as an **empty file** (`echo -n "" >`), and every reader is a `stat()`: presence matters,
not content. **PROVEN**

| flag | written by | read by | state here | label |
|---|---|---|---|---|
| `NO_HMI_WATCHDOG` | `config hmiwatchdog off` | `CicHighEceUsaRoot` — **one** site | **absent** | **PROVEN** |
| `START_L6ROOT` | `config_start_l6root.sh` (`touch /mnt/persistency/START_L6ROOT`) | **nobody we hold** | **present** (0 B) | **PROVEN** |
| `DEVHMI` | `config devhmi on` | **nobody we hold** | absent | **PROVEN** |
| `NOSTART_BMWEE` | `config bmwee on` | `CicHighEceUsaRoot` (`/mnt/persistency/NOSTART_BMWEE`, `0x847b109`) | absent | **PROVEN** |
| `START_CSA`/`START_TACO`/`START_QCONN` | `config csa/taco/qconn on` | `starter.cfg` `/bin/if-test -f` launchers (**3** exactly) | absent | **PROVEN** |
| `MALLOC_STATS`, `NO_ARENA_CACHE`, `DEALER`, `DEVALPINE`, `LOG_GPS` | same tool | not in the binaries we hold | absent | **UNKNOWN** |

Searched for each name as raw bytes *and* through the decompressed tree (all eight `fs0p*.img`, the
decompressed `fs0p2` IFS+`ImageFS`, `fs0p3`/`fs0p5`, HDD `EFS_RO`, `hbdata`): `START_L6ROOT` occurs
**only** in the two ksh scripts and as the empty file itself, `DEVHMI` **only** in `/opt/bin/config`'s
help text. Neither occurs in `CicHighEceUsaRoot`, `CicHighEceUsaSecond`, `HmiMain`, `srv-starter-QNX`, or
`starter.cfg`. **PROVEN**

The scripts' own words matter for §8: `config_start_l6root.sh` — *"The system will then start the main
application from the original files built into the read-only IFS"*; the inverse — *"The system will not
start the main application."* The **present** state is therefore the "start from IFS" state, which is what
this car does today (**PROVEN** text / **INFERRED** equivalence to the observed boot). `starter.cfg` has
exactly **three** `if-test` launchers and never tests a boot flag: no fallback under another name.
**PROVEN**

## 4. Watchdogs — three independent ones

**(a) HMI-liveness — what `NO_HMI_WATCHDOG` disables.** *Petter:* `HmiMain` generates its own liveness
(`CHmiProcUnit::onInternalAliveTimer` `0x08d5ca54`, `IHmiCommAdapter::onWatchdogTimer` `0x08f3a504`,
`CHmiAliveEvent*`). *Watcher:* `CicHighEceUsaRoot` wraps HMI as `MtpHmi` under
`PHMIWrapper`/`PPlatformHMIWrapper` and passes the flag path in (`0x8237730` →
`0x8452d50 "/mnt/HBpersistence/NO_HMI_WATCHDOG"`). *Decision*
(`analysis/boot/mtp-watchdog-flag-check.dis`): `0x82f06f0` is `flag_exists()` = `stat()`; `0x82f074a
tst r0,r0` + `bt.s 0x82f076a` ⇒ **missing ⇒ "performing reset"**; present ⇒ `CPMtpWrapper: MTP '%s'
watchdog error, ignoring (%s exists)!`. The reset block (`0x82f078a–0x82f0812`) looks up
`"OnOffDevCtrl"`, then `"MtpHmi"`, requests a component restart and cores into `/mnt/hbdebug/core`
naming `HmiMain`. Navigation is the same shape (`MtpJNav`/`NO_JNAV_WATCHDOG`, `0x8452db4`). **PROVEN**

*Consequence:* `HmiMain` is `OnTerminate=IGNORE_ALL` and the starter's own string is `Process[%02d] '%s'
should 'ignore all': not restarted` — logged verbatim for `mount`, `ipf`, `ipnat`, `if-test` on every
boot, so **no restart request can bring `HmiMain` back**. The app is the opposite (`RESTART_ALWAYS`,
`FinalAction=SHUTDOWN_SYSTEM`, `Shut down System caused by %d restarts of %s`), and the executor's exit
vocabulary is a `0xA4`-stride reason table holding `HMI_DIED` (`0x8413650`) beside `CHILD_DIED`,
`THREAD_WATCHDOG`, `DSP_WATCHDOG`, plus the DTC text `HMI crashed or got locked up` (`0x84b2268`).
**PROVEN** (quoted) / **INFERRED** (escalation to a system reset — the ~30 s reboot after
`slay -h HmiMain`).

*Suspended, absent, not-yet-connected — three different outcomes.* **PROVEN** (`analysis/boot/watchdog-timing.md`):
the trigger is a **device counter event** (`onNoWatchdogFailuresUpdate`, `0x82f04fc`: `*ev == 2`,
`*val != 0`, `*(ev+12) != 0` → `CMtpStateFSM::wdError`, `0x838dc08`), never a `pid`/`waitpid` query — a hung
HMI and an exited HMI are **indistinguishable** here, and recovery is component-level (`"OnOffDevCtrl"` →
`"MtpHmi"` → `"HmiMain"` restart). One failure ⇒ `SingleWatchdogError`, a second while there ⇒ `MTPError`.
Decisive for boot: `wdError()` acts only from state 4 `ClientConnected`; an HMI that **never connects** leaves
the FSM in `WaitForMTP`/`FullyOperable`, logs `Not processed in state %s`, and requests **nothing** — so
`NO_HMI_WATCHDOG` is irrelevant to a boot where the HMI never starts; the reset there comes from the
executor's own SyncMarker timeout, not this handler. *Periods:* `CMtpStateFSM`'s single timer is armed with
`0xea60` = **60 000** (`0x838dfa4`; ms **INFERRED**), and HmiMain's own probe fires after `0x2af8` =
**11 000** ms of silence (`0x8204746`); the pet cadence itself is **UNKNOWN** (device property, not in
either binary).

**(b) Video/Carmine watchdog — previously undocumented, and the one a display experiment trips.**
`/usr/bin/dev-videowatchdog -c /etc/videowatchdog-L6.cfg` (carved: `analysis/boot/dev-videowatchdog.elf`,
`…/videowatchdog-L6.cfg`), package `VIDEOCTRL` (#7), prio 10, `IGNORE_ALL`, provides interface 38
`/proc/mount/dev/videowatchdog`, requires 9 `/proc/mount/dev/videoctrl`. `MaxProcessRestarts=20` — the
value 15 of the 69 processes carry (all the hardware drivers: `dev-mlb`, `io-display`, `layermanager`,
`dev-videoctrl`, `devc-eide`, …); the app and HMI carry `0`. Running live as pid 21. Config verbatim: `gpu=carmine`,
`delayStart=2000`, `timeoutWT=100`. The GPU writes a 4-bit counter ladder per window; the driver compares it
(`detected out of sequence counter`, `detected invalid counter`, `failed to synchronize`) and on error sends a
**pulse** to its client (`MsgSendPulse failed`, `Unblock for client %i due to a timeout`). The client is the
**app**: `/dev/videowatchdog`, `VWD_CONFIG/GET_STATUS/SET_NOTIFICATION_MASK/START/STOP/WAIT_FOR_ERROR`,
`VWDWorker`, `VWDWorkerThread_VideoManagementDevCtrl`, and `CVideoManager::handleWatchdogError: (errorMask:
%X)` at `0x80f2730` (walks watchdogs 0..31, maps set bits to an event, logs `Failed to get eventInfo`).
**PROVEN** (files, config, strings, cfg rows, live pid). **INFERRED:** `timeoutWT=100` is likely ms (by
analogy with `delayStart=2000`), and the app responds with an overlay/DTC (`VWDOverlayImageName`), not a
reset — the handler contains **no** reboot call. **UNKNOWN:** whether downstream policy escalates.

**(c) Startup / thread watchdog — in the app.** Every boot logs `application CicHighEceUsaRoot started
(watchdog is enabled)`; machinery is `CHBStartupWatchdogSuppressor.cpp` (`--enable-watchdog`/
`--disable-watchdog`, `thread %d (%s) exceeded watchdog time`). **PROVEN** (strings + log); action on
expiry/period are **UNKNOWN** (that implementation is in no artefact we hold).

## 5. Networking and telnet ordering

The dependency graph is interface-based and contains **no HMI edge**. **PROVEN** (cfg):

| process | requires interfaces | provides |
|---|---|---|
| `io-net` (#35, pkg IONET) | 33 `/etc/IFS2Ready` | 34 `/dev/io-net/ip0` |
| `mount -T io-net devn-micrel8841.so` (#45, pkg NIC) | 34, 40, 0, 33 | 47 `en0`, 48 `en1` |
| `netinit.sh -i en0` (#63) / `-i en1` (#64) | 47 / 48, 33, 40 | 62 `/dev/shmem/netinit.en0` |
| `devc-pty` (#65, pkg DEBUG) | 33, 34 | 61 `/dev/ptyp0` |
| **`inetd` (#66, pkg DEBUG)** | **33, 61** | — |

`/etc/inetd.conf` enables `ftp`, `telnet`, `discard` only. Addresses come from the starter's `ResArgs`:
en0 `-d -a 169.254.199.99`, en1 `-s 160.48.199.99/255.255.255.128` — telnet is reachable on either link
once `netinit` has run. **PROVEN**

**The catch, now measured — and the mechanism is not a blocked wait.** `IONET`, `NIC`, `NETINIT`, `DEBUG`
are `STOP` on disk and come up only when the app requests them; two live boots put `DEBUG`
(→`devc-pty`→`inetd`) at **t≈40.9 s, ~24 s after `HMIReady` (t≈17.0 s)**, after `PREPARE_ONLINE` and
`FOURTH_PHASE` (**PROVEN**). But `CPHMIWrapper::triggerHmiReady` is a **non-blocking** FSM trigger with zero
imported sem/sleep/devctl on its path (`0x838bd98`; the IONET trigger sits 13 table entries earlier,
`0x823b678` vs `0x823c0dc`), and the plan **detaches a failed branch** rather than halting — only an
*essential* component escalates to `STATE_EXECUTOR_ERROR` (`COnOffCtrlPlan::process()` … `Timeout: %d ms`,
`Processing time (%d ms) exceeded!`). DEBUG is a normal package component with a live starter client bound to
package id **44** (`0x82432cc`, **PROVEN**) whose position in that graph is **UNKNOWN**. So **telnet on a
no-HMI boot is UNKNOWN, not impossible**: the "app blocks on HMIReady" reading is refuted, and the remaining
failure mode is the essential/detach decision — see `analysis/boot/onoff-plan-order.md`.

## 6. Recovery from a no-HMI or bad-HMI boot

| route | effect | label |
|---|---|---|
| Serial console `/dev/ser1`, `login` | available from S1 regardless of app/HMI state; the only channel proven independent | **PROVEN** |
| Delete `NO_HMI_WATCHDOG` (telnet/ftp **or** console) | re-arms the reset for a *suspended* HMI; cannot rescue a boot where the HMI never starts (§4a) | **PROVEN** (site) |
| Inverse script/command (`config_start_l6root.sh`, `config hmiwatchdog on`, `config devhmi off`) | writes/removes its flag; here `START_L6ROOT`/`DEVHMI` change nothing observable | **PROVEN** / **INFERRED** |
| Edit `/etc/starter.cfg` at runtime | never persists — `/etc` is the read-only IFS; starter parses once (`srv-starter already running`) | **PROVEN** |
| `/dev/starter/*` devctl (`DCMD_HBSRVSTR_*`) to set package `HMI` `RUN` | mechanism exists (`startmgr_requestPackages`, `TRG_RUN_PACKAGE`); no CLI ships | **PROVEN** / **UNTESTED** |

Telnet/ftp is up only after `HMIReady` (§5), so it is not a first-line channel (**INFERRED**); never use
`slay -h HmiMain` as a recovery action — suspension is what the watchdog catches (**PROVEN**).

## 7. What is NOT in the dumps (and the exact artefact that would answer it)

| gap | what we checked | artefact needed |
|---|---|---|
| reader of `START_L6ROOT` | all 8 `fs0p*.img` raw; `fs0p2` decompressed (IFS+ImageFS); `fs0p3`/`fs0p5`; HDD `EFS_RO`; `hbdata` | any second-stage loader outside flash, **or** one boot log with the flag absent |
| reader of `DEVHMI` | same + `CicHighEceUsaSecond`, `HmiMain`, `srv-starter-QNX`, `starter.cfg`, HMI libs | a `starter.cfg`/script from a **measure-variant** unit, or a dev-HMI launcher in `/mnt/hbdata/hmi` |
| HMI watchdog **pet cadence** | trigger/period constants found (device counter event; `0xea60`=60 000 FSM timer; 11 000 probe); the pet period is a device property absent from both binaries | one `sloginfo` with `onNoWatchdogFailuresUpdate=%d` lines (their deltas are the cadence) |
| where `DEBUG` sits in the plan graph | action table `0x8453198` + emission order decoded; the plan is heap worksteps addressed `r12+imm`, so no xref | the `r12` base at `0x8239670`-style sites, or one boot with `HmiMain` killed + `pidin` |

## 8. What a boot-path flag change actually risks (documented, not guessed)

- **`NO_HMI_WATCHDOG` — real, persistent, the only proven reader.** It removes the auto-reset for a
  stopped/trapped HMI *and for every hang we cause ourselves later*, survives reboots, enables nothing, and
  cannot rescue a boot in which the HMI fails before `HMIReady`. **Creating it is the risky direction**;
  deleting it re-arms the safety net (`config hmiwatchdog on`).
- **`START_L6ROOT` — present here, and the present state is the ordinary one** ("main application from
  the original files built into the read-only IFS" = what actually boots). Its absence is documented by
  BMW's own script as *"The system will not start the main application."* So the risk is not in setting
  it — it is already set — but in **removing** it: if a reader exists where we have not looked, removal is
  the boot-blocking direction. No reader exists in any artefact we hold (**PROVEN** absence), so the
  documented effect of *changing* it is nil (**INFERRED**); treat it as load-bearing until a boot log with
  it absent proves otherwise.
- **`DEVHMI` — no reader, so "enable the BMW development HMI" is not achievable with the flag on this
  build.** Its stated target `/mnt/hbdata/hmi` holds only `res/`, no binaries: nothing to launch. If a reader
  existed, the effect is to take the HMI from that tree; an HMI that fails to register a displayable
  (`lmgrRegisterDisplayable() failed, errorcode = 3`, our probe) never sends `HMIReady`, and per §4a/§5 the
  exit vocabulary then offers `HMI_DIED` → system reset while the starter refuses to restart `HmiMain` — a
  reboot loop `NO_HMI_WATCHDOG` would **not** break.
- **The risk this doc was missing:** the **video watchdog** (§4b). Anything that stops the Carmine counter
  ladder advancing during the HMI's life produces `VWD_WAIT_FOR_ERROR` events in the app, an overlay/DTC
  path, and possibly up to 20 restarts of `dev-videowatchdog` — not a reboot in the code we read, but a
  live feedback loop we would be debugging blind. Understand it before any display experiment.
- **Unchanged by any flag:** the boot script, starter table, `RUN` set, `procnto`, IPL — none reads
  `/mnt/HBpersistence`; only the read-only `starter.cfg` and the app's runtime requests decide what runs.


### Correction 2026-12-19 — §4(a) watchdog: who watches, what reset, hung vs dead
Source: `emu/m4-notes/watchdog-model.md` §1 (disassembly of `CicHighEceUsaSecond` and `CicHighEceUsaRoot`; the reset strings are in `analysis/cicroot/CicHighEceUsaRoot.elf`, carved from the compressed boot image).
- **Wrong:** "recovery is component-level (`OnOffDevCtrl` → `MtpHmi` → `HmiMain` restart)". **Correct (PROVEN):** `handleWDError` calls `CGOnOffDevCtrl::requestReset(2)`, an IPC request to the IOC. HmiMain is never restarted (IGNORE_ALL). That the IOC then resets the whole unit is **INFERRED**.
- **Wrong:** "a hung HMI and an exited HMI are indistinguishable". **Correct (PROVEN):** they share the heartbeat path, but death also has a faster one. A channel DISCONNECT pulse while armed counts a client disconnect, which moves the state machine 4→6 or 5→6 directly.
- **Who watches (PROVEN):** the MTP server in `CicHighEceUsaSecond` (`CGMTPManager`). Its single timer (0x7530 = 30 000; ms **INFERRED**) sends the heartbeat `00 04 05 00`. HmiMain's `00 04 05 01` clears it, and an unanswered tick counts one failure. The timer arms only after HmiMain's first MTP message.
- **Timing that follows (INFERRED for the car; emulator model: 63 s hung, 1.6 s killed):**
  - Hung HMI: reset 60–90 s after the hang, not ~30 s.
  - Dead HMI after `Registration complete`: reset almost at once.
- **`HMI_DIED`:** no use of it was found on this path (**INFERRED**).
- **Open:** the car's sloginfo logs `PMtpHmiWrapper::FullyOperable` again at 53 s. If the state machine returns to 3 there, the watchdog is disarmed until a new registration.

### Addition 2026-12-30 — the recovery system, and when it is started

Source: disassembly of the IPL (`fs0p0`), of `usr/HBproject/Bootloader` and `sbin/devf-generic` (both from the unpacked
recovery image), and `boot_BL.sh`. **PROVEN** here means read in the code or the dump. **Nothing below was tried on a car.**
Addresses `0x8000….` are the IPL's, `0x080…`/`0x081…` the Bootloader's, others chip offsets in `/dev/fs0`.

**Corrects:** `fs0p4` was listed as blank (`CLAUDE.md` §4 until today, `CIC-DUMP-FORENSIC-REVIEW.md` partition table). It holds
the recovery system: 5,151,884 bytes at `0x6dc0000`, both checksums good. **PROVEN**

**What the IPL starts** (`0x80003c24`, `0x80003590`, `0x8000347c`, `0x800055f8`)

| state of the flash | started | label |
|---|---|---|
| FPGA set at `0x40000` (tag `.HDG`) loads | normal image, mark `0x1…` at header+`0x44` (`fs0p2`, `0x280000`) | **PROVEN** |
| that set has no tag or does not load | FPGA copy at `0x100000` (identical in our dump), then the image with mark `0x3…` (`0x6dc0000`) | **PROVEN** |
| first `0xd108` bytes of the normal image bad | recovery, as above | **PROVEN** |
| normal image damaged after its first `0xd108` bytes | **still the normal image, no fallback** | **PROVEN** selection; **INFERRED** it then hangs or resets |
| no FPGA set loads | IPL command line on the serial port (also: RX held low at power-on) | **PROVEN** |

The IPL command line can load a boot image or FPGA set into RAM (`zmodem`) and start it. It has no flash write command. **PROVEN**

**What runs in recovery** (`boot_BL.sh`): `Bootloader` (BMW's programming application), network (en0 `169.254.199.99`, en1
`160.48.199.99` if coded), `inetd` with telnet and no FTP, a root shell on the serial console, the HDD with `/mnt/hbuser`
read-write, the USB script launcher, `flashit` and `/opt/bin/cmp`. Each start also deletes or renames some
`/mnt/logistics/*.bst` and deletes `/mnt/hbdata/IBA/swe1/*.zip`. **PROVEN**

**How BMW switches recovery on and off**
- **On:** before the first erase of a programming session, 4 bytes are written over the tag at `0x40000` (`0x080f107c`), without
  an erase. **PROVEN** address and length; **INFERRED** value 0.
- **Off:** `0x08107590` reads the sector, puts `.HDG` back, erases and writes it. If byte 4 of the sector is `0xff` (sector was
  erased) it gives up: a fully erased sector is never repaired. **PROVEN**
- **Who calls it:** only the request handler `0x0810785c` (tries at once, arms a 5000 ms timer) and that timer's expiry
  `0x08107810` (one more try). The request has one sender, `responseCheckProgDeps` (`0x080e3c34`), and only if BMW's
  "programming dependencies" check returned OK. **PROVEN**
- **What starts that check:** once at recovery start (`onLogisticAvailableUpdate`, `0x0816416c`), only for wake-up reasons 5, 10
  or 42; the end of programming (KWP check memory, UDS check programming dependencies); a hard reset in a KWP session. **PROVEN**
- So the tag is repaired at recovery start **only under those two conditions**. Which wake-up reason the IOC reports after a
  restart is **UNKNOWN**. That the check does not notice damaged contents of `fs0p2` is **INFERRED** (it compares the list of
  installed software units).
- Until the check has answered, diagnostic messages are dropped (`FPGA is not restored. Message ignored.`). **PROVEN**

**Raw writes to `/dev/fs0`:** `devf-generic` unmounts all flash file systems first (`f3s_raw_write`), so `/mnt/EFS_RO` and
`/mnt/HBpersistence` go away under a running system. It mounts them again on close only if a driver option bit is set
(`0x08043696`). **PROVEN**; which option that is: **UNKNOWN**.

### Recovery system run in the emulator (2026-12-30)

`cic run --recovery` (`docs/emulator.md`): BMW's own kernel, boot script, `devf-generic`, `Bootloader`, USB and script launcher from our dump, on an
emulated copy of the flash chip. The IOC, MOST and the EEPROM values are stand-ins. **PROVEN-EMU** means seen there; nothing here ran on a car.

| flash at the start | wake-up reason | after about half a minute | label |
|---|---|---|---|
| tag = 4 zero bytes | 5, 10, 42 | tag back, sector identical to the dump | **PROVEN-EMU** |
| tag = 4 zero bytes | 1 | tag still cleared | **PROVEN-EMU** |
| tag = 4 times `ff` | 10 | tag back | **PROVEN-EMU** |
| whole FPGA sector erased | 10 | still erased: BMW's code does not repair it | **PROVEN-EMU** |

This confirms the code reading above. Which wake-up reason a real IOC reports after a restart stays **UNKNOWN**.

- **USB stick:** the launcher decodes `copie_scr.sh` to `/HBpersistence/copie_scr.sh` and runs it with the stick's folder as its argument. It
  ignores a stick whose attach event comes in the first 10 s after its own start ("SWITCH BREAK LK" in `sloginfo`), so one that is already in at
  the start is not run. **PROVEN** (`proc_scriptlauncher` `0x08041be0`) and **PROVEN-EMU**.
- **Network:** en0 asks for an address over DHCP and also takes one by itself, starting at `169.254.199.99` (`netinit.sh -d -a`). With a DHCP server on the
  cable the unit can be reached at the address it hands out. **PROVEN** (script); DHCP **PROVEN-EMU**.
- **Restart:** `sysmgr_reboot()` starts the CPU's watchdog in watchdog mode and waits for it (our copy of the car's callout, `0x8801129c`). **PROVEN**
