# LEDGER — open items, one line each

**Updated:** 2026-12-17 (QEMU emulator boots the car's QNX: D7 corrected, B32–B38; M3b layermanager, 256 MB RAM, fake-mtp done; M4 HmiMain draws its main menu, B39–B40)
**How to use:** every open thread in the project has an ID. Nothing is "remembered
in conversation" — if it is not here, it is not tracked. Update the status cell,
never delete a row; close it with a pointer to its evidence.

**Status values:** `OPEN` · `WIP` (in progress) · `DONE` · `CAR` (needs the unit) ·
`DEFER` (deliberately later) · `BLOCKED` (needs something outside our control)

**Types:** `static` (binary/dump analysis, no car) · `code` (write something) ·
`probe` (run something on the unit) · `design` (decide something)

---

## A. Blocked on the car — probes already designed

| ID | item | type | status | pointer |
|---|---|---|---|---|
| A1 | Read `/dev/ipc/ioc/ch4`, compare byte stream against our trace text | probe | **DONE 2026-12-16 — SUPERSEDED by A23.** Live read delivered the same families/payloads as `:7331` (rotation, knob press, `0xC30`); reading does not disturb the HMI. | `FINDINGS.md` §0.5 |
| A1b | **Hex-dump one `0xC10` and one `0xC20` frame** (`ipc-test` style, undecoded) — the only way to confirm `L = plen + 11` | probe | **DONE 2026-12-16 — byte-exact.** Raw frames for `0xC10`/`0xC20` (`L=0x12, plen=7`) and `0xC30` (`L=0x0f, plen=4`): **`L = plen + 11` confirmed**, plus the full 14-byte header field map. | `FINDINGS.md` §0.4.8 |
| A2 | Derive + confirm the binary wire framing (`seq … FF <payload> FA DE`) against a live stream | probe | **DONE 2026-12-16.** Framing confirmed live: corrected parser read **177/177 messages, 0 resyncs** on a live capture, including the `0xC10`/`0xC20`/`0xC30` families. | `CH4-WIRE-FORMAT.md` §parser corrected, `FINDINGS.md` §0.5 |
| A3 | Passive trace capture during camera activation and release | probe | **DONE 2026-12-16 — with a null result.** The camera was on for ~340 captured messages and **no camera-specific frame appeared on `ch4`**; only the knob press and the `E5:0F 0xC06` counter. Consequence: `ch4` is HMI-bound only → carried forward as **A26**. | `FINDINGS.md` §0.4.3 |
| A4 | `gf_vcap` source scan: set `1`, then `2`, while a real video source is active | probe | **DONE 2026-12-16.** Sources 1 and 2 both accepted (`rc=0`, dirty word cleared as the disassembly predicted); source 1 then rendered live video on our plane. | `FINDINGS.md` §0.4, §0.4.4 |
| A5 | `gf_vcap_enable` + `update` — do pixels flow, or is `bind_to_layer` also required | probe | **DONE 2026-12-16 — pixels flow, no bind needed.** `enable` + `update` + `set_input_source` was sufficient to composite live video on CID 28; `gf_vcap_bind_to_layer` was never called (and is unreachable under A24). | `FINDINGS.md` §0.4.4 |
| A6 | `lmgrSetOpacity` — **re-scoped 2026-12-16**: the call takes a displayable **cid** (never a gf layer index), refuses the HMI's own cids (0x200/0x201/0x210/0x211) with rc 5, and has **no getter** for the original value. The open question is now only "does it dim a displayable we name, and does the third (unknown) argument matter" — asked by `p_plane --opacity --cid --orig-opacity` | probe | CAR | `GF-API-PROTOTYPES.md` §`lmgrSetOpacity`, `PROBE-BINARIES.md` §6.1 |
| A7 | Take the plane for 30 s during DVD/camera playback, then hand back — `p_plane` is the program; guard `p_guard --state` first | probe | **DONE 2026-12-16.** `--source 1 --show 28 --hold 30 --reassert 500` with a live camera: plane held, video shown, `show 256` handed back to the HMI. (DVD was not tested — no disc available; the plane path is source-agnostic.) | `FINDINGS.md` §0.4.4 |
| A8 | `kill -9` the plane owner; guard must restore | probe | **DONE 2026-12-16 — visually confirmed.** Found and fixed a real defect first: the guard read the watched pid **once at startup**, so with the documented guard-first order it was a *timer*, not a watchdog. After the fix it **adopts the pid from the record file within one 200 ms poll**, detects `kill -9` in <200 ms, and restores via the proven `show 256` path (`rc=0`). User saw the black, then the HMI menu came back by itself. | `FINDINGS.md` §0.4.6 |
| A9 | Is `NO_HMI_WATCHDOG` present in HBpersistence? (persistent safety net) | probe | CAR | `CIC-THIRD-PARTY-ARTIFACTS.md` §1 |
| A10 | Stock video playback gate: parked + **parking brake** activated | probe | CAR | `CIC-THIRD-PARTY-ARTIFACTS.md` (ResDB strings) |
| A11 | Pull `CicHighEceUsaRoot` (+ `srv-starter-QNX`) from `/mnt/hbdata/IBA/swe1` via FTP | probe | CAR | starter.cfg + mount.txt chain, see §D1 |
| A12 | Capture a hard-key press (MENU/BACK/OPTION/RADIO/MEDIA/NAV/TEL) to confirm codes | probe | **DONE 2026-12-16 — all seven codes proven by deliberate presses.** MENU `0x01`, BACK `0x02`, OPTION `0x04`, RADIO `0x08`, **CD/MEDIA `0x10`**, NAV `0x20`, TEL `0x40`, carried in `0xC20` `pay[6]` as press/release pairs. The earlier "identity is not on `ch4`" verdict was **wrong** — `p_ch4` had been decoding these as `HARDKEY` on every run. | `FINDINGS.md` §0.4.9 |
| A13 | USB AOA enumeration on `io-usb` with a phone | probe | CAR | `AA-INTEGRATION-BLUEPRINT.md` §4.4 |
| A14 | DSP: our own H.264 clip on the plane — **no `dspload`, no DSP reset**: boot stock, feed a **≤720 px** stream | probe | **PARTIAL 2026-12-17 — DECODE PROVEN, DISPLAY NOT.** The DM642 decoded our clip (~950 frames/run, 0 errors, clock started with `aPipeFull=0`), but the output does not reach CID 28: the plane shows its live video input (camera). Remaining step: bind the video sink to the decoder output → **B29**. | `FINDINGS.md` §0.4.12 |
| A15 | Audio: which stream is audible without connection `0x31`; mixer element? | probe | DEFER | `NATIVE-API-RECOVERY.md` §8, §audio part 3 |
| A16 | Trace port two-reader contention | probe | DEFER | `probes/trace-contention.py` — less important now that `ch4` exists |
| A17 | **Combox presence via `MOIPSPY`** — set `MOIPSPY`/`MOIPSPYLOGNAME` on the main app, trigger a phone connect, grep the log for `COMBOX`. Writes nothing. | probe | CAR | `BLUETOOTH-COMBUS-ARCHITECTURE.md` §5.5 |
| A20 | **`p_layers` — read-only layer inventory** (writes nothing) | probe | **DONE 2026-12-16** — result recorded in `D18` | `docs/PROBE-BINARIES.md`; needs `LD_LIBRARY_PATH=/proc/boot:/lib:/lib/dll:/usr/lib` (SSH sessions don't source `/etc/profile`) |
| A21 | **`p_vcap` — capture-source scan** (`1` then `2`, no plane ownership, HMI stays visible) | probe | **DONE 2026-12-16 — all calls rc=0** | `FINDINGS.md` §0.4; both sources accepted, dirty-word behaved as the disassembly predicted. **Visual result still needs a human report** |
| A22 | **`p_plane` — video-plane takeover** | probe | **DONE 2026-12-16 — VIDEO PROVEN.** With `--source 1 --show 28 --reassert 500` the camera rendered on our plane, held against HMI takeover, then handed back cleanly. All calls rc=0. | `FINDINGS.md` §0.4.4 |
| A25 | **Measure HMI push-back with `--reassert MS`** | probe | **DONE 2026-12-16 — re-assert wins.** 60 re-asserts at 500 ms, all `rc=0`; after the HMI took the screen on camera activation, the next re-assert re-took it and the camera appeared. Independently explains the AA plugin's 500 ms fallback loop. | `FINDINGS.md` §0.4.4 |
| A26 | **Locate the outbound direction** (HMI→device). No longer needed for input identity (A12 solved in `0xC20`). | probe | **PARTIAL 2026-12-16 — `ch5` ruled out.** Idle sweep of `ch2`–`ch8`: `ch3/ch6/ch7/ch8` **silent**; **`ch2`** light (~9 B/s, one repeating 9-byte message); **`ch5`** busy (**372 B/s**, non-faximile length-prefixed protocol). Correlated captures taken with deliberate presses; protocol decode delegated to a subagent → `CH5-CH2-PROTOCOL-ANALYSIS.md`. **`ch5` is CLOSED as a candidate**: clock-locked telemetry, `T:u8 S:u8 L:u16le body[L] tick:u16le`, 372.000 B/s identical idle vs active, zero correlation with input. `ch2` remains the only live candidate — `FINDINGS.md` §1 says it carries the CAN byte stream, the vendor `iocecho.ipc` opens it **RDWR**, and its bytes 6–7 did change once (`00 00`→`0a 55`). Plain reads show one periodic message, so a **subscribe/register step may be required**; untested. `--allsrc` now exposes 33 distinct `src`/`fktid` pairs on `ch4` that were previously invisible. | `CH5-CH2-PROTOCOL-ANALYSIS.md`, `FINDINGS.md` §0.4.11 |
| A23 | **`p_ch4` — input device read**, cross-checked against the same presses on `:7331` | probe | **DONE 2026-12-16 — SAME DATA.** `ch4` delivered 13 rotation frames during a coordinated 25 s rotation (counter `7f→8a`, position `8003→800a` and back); same source `E5:01`, same FktID `0x0C10`, same payload shape as the trace port. Reading it does **not** stop the HMI (user watched the screen respond). `:7331` is intermittent by comparison. | `FINDINGS.md` §0.5 |
| A24 | **Derived from A20's unexpected output:** `gf_layer_attach` returns `rc=2` for all eight valid indices, `rc=7` only at index 8 | probe | **DONE (a) 2026-12-16 — stable**: three consecutive runs gave `2 2 2 2 2 2 2 2 / 7 7 7 7 7 7 7 7`, so it is deterministic, not transient. (b) `flags=1` and (c) `gf_display_attach` index ≠ 0 are **not yet tried** and would need the probe extended. **Consequence:** a layer handle is unavailable while HMI runs, so `gf_vcap_bind_to_layer` is likely unreachable — **A22 is revised to drop the bind** and rely on `lmgrShowDisplayables` + opacity, on the hypothesis that the compositor already has VCAP bound to its plane. That hypothesis makes **A21 the decisive probe**, because it needs no layer handle. | `p_layers` ×3; `docs/GF-API-PROTOTYPES.md` |
| A18 | **Steering-wheel buttons** | probe | **PARTIAL, PARKED 2026-12-16 (user decision: low value, not needed for AA/Doom).** Wheel controls are their own family — single-byte press/release on `15:02`: volume-up `0x512`, volume-down `0x400`, voice `0x513` (+ `40:01 0x001`, confirmed by the assistant responding). Voice and phone both produced `0x513` in separate windows → **unresolved**, and MODE produced **nothing**. Not needed for the current path. | `FINDINGS.md` §0.4.10 |

---

## B. Car-free investigations

| ID | item | type | status | pointer |
|---|---|---|---|---|
| B1 | **Can SDL render into a layermanager-provided surface (by SID)?** | static | **DONE — no** | `SDL-INTO-LAYERMANAGER.md`: driver attaches hardcoded SID 2 (front) / 3 (back) on layer index 2; no env var, no config, no setter. Our VFB SID is 66. |
| B1b | **GLES without SDL**: build a `gf_3d_target_t` from our VFB surface and use libgf's own EGL on it | code+static | OPEN | `SDL-INTO-LAYERMANAGER.md` §GLES — needs a car test (T-series there) |
| B2 | Derive the `ch4` binary framing from the `ipc-test` samples and map it onto our trace payloads | static | **DONE** (families `0x220/0x221/0x621` proven) | `CH4-WIRE-FORMAT.md` |
| B2b | **Extend the framing to the families we actually parse** — `0xC20`, `0xC10`, soft buttons | static | **DONE — all three fit** | `CH4-WIRE-FORMAT.md` §coverage gap |
| B3 | `p_ch4` reader — **built**, 27,849 B, imports libc only (0 `gf_`/`lmgr`), framing logic host-tested 9/9 | code | **DONE** | `docs/PROBE-BINARIES.md`; gates `plen ≤ 244`, `src == E5` |
| B4 | Reconstruct the IOC channel map (`ch2`/`ch4`/`ch7`) from `dev-ipc` if that binary is in the dump | static | **DONE 2026-12-17 (T5)** — `dev-ipc` carved (`analysis/inputown/`, sha256 in its README). `-c 7` creates `onoff`, `watchdog`, and `ch2…ch8` (table index = channel number, so there is no `ch0`/`ch1`); the driver's whole control surface is 7 devctl codes. | `docs/INPUT-OWNERSHIP.md` §1–§3; FINDINGS §0.1 |
| B5 | SHA-256 (the one library worth writing ourselves) | code | OPEN | `LIBRARY-INVENTORY.md` |
| B6 | Host fake harness: pseudo `libgf`/layermanager/`dspipc` + canary checks | code | OPEN | `EMULATION-AND-DEV-LOOP.md` §2 |
| B7 | `p_guard` — separate restore-only binary, proven before `p_plane` exists | code | **DONE (built, not yet hardware-tested)** | `out/gfx/p_guard_main.c`; waits on a pid/timeout then calls proven `cf_qnx_gfx_restore()`, with a direct `show 256` + unregister fallback |
| B8 | `p_layers` (24,346 B, libgf only) and `p_vcap` (24,034 B, libgf only) — **built**; build isolation fixed after I found they were importing the whole backend | code | **DONE** | `docs/PROBE-BINARIES.md` |
| B17 | `p_plane` — **built** (31,161 B, import hygiene verified: forbidden symbols absent), plus `p_guard --state` (34,348 B). `lmgrSetOpacity` recovered as 3 args and independently confirmed | code | **DONE** | `docs/PROBE-BINARIES.md` §6, `docs/GF-API-PROTOTYPES.md` |
| B19 | Screenshot feasibility — **ANSWERED: graphics only, cannot see the video plane** | static | **DONE** | `docs/SCREENSHOT-FEASIBILITY.md`: `devctl(fd, 0x8008050d, {u32 id; char path[]}, strlen(path)+8, NULL)` is class-5 code 0x0d — the same family as get-dimension/update-vfb-rect, i.e. displayables, not the VCAP overlay. No pixels return to the caller. Needs `lmgrComponentConnect` first. **`/etc/layermanager.cfg` has `disableSnapshots=1`, so a missing file proves nothing.** |
| B9 | Host transport fake for `aa_session()` (`aa_transport_t`) | code | OPEN | `EMULATION-AND-DEV-LOOP.md` §3 |
| B10 | What do `dspload`'s three word-patches actually change — codec enablement or framing? | static | **DONE — neither** | `docs/DSP-PATCH-ANALYSIS.md`: 720→800 px ceiling (2 words) + late-frame-drop removal (1 word). Not codec, not framing. |
| B11 | Verify `cicinput`'s hard-key codes against our captures (needs a capture that contains them → A12) | static | BLOCKED | `CIC-THIRD-PARTY-ARTIFACTS.md` §5 |
| B14 | **Where the Bluetooth stack lives** — CIC or external Combox over MOST; who imports `libpal_bt.so`; BT daemon; HCI transport | static | **DONE** (§1–3) | `BLUETOOTH-COMBUS-ARCHITECTURE.md` §1–3; verdict: **external**, direct-BT path compiled but unwired |
| B15 | **Combox presence detection** + the `CPxyBluetooth`/`CPxyTelephone` client surface + whether A2DP stays outside the CIC + what talking to the BT bus would unlock | static | **DONE** (§4–7) | `BLUETOOTH-COMBUS-ARCHITECTURE.md` §4–7 |
| B16 | **Retrofit the R2 front-matter** (TL;DR + "read this if / skip if") to the 20 legacy documents — `CONVENTIONS.md` requires it, only `INDEX`/`CONVENTIONS` have it today. Do one document per pass as it is next touched, plus the five biggest (`CIC-VEHICLE-NETWORK-REVIEW`, `AA-INTEGRATION-BLUEPRINT`, `NATIVE-API-RECOVERY`, `BLUETOOTH-COMBUS-ARCHITECTURE`, `GF-API-PROTOTYPES`) first. | code/docs | OPEN | `docs/CONVENTIONS.md` R2 |
| B18 | **Obtain `miDrive_CAN.h`** — the numeric CAN IDs behind the twelve symbolic names in the miDrive sketch. Without it we know the semantics but not the frame IDs. | static | BLOCKED (needs original source) | `docs/CIC-THIRD-PARTY-ARTIFACTS.md` §6.1 |
| B20 | **Build the OpenSSH payload ourselves** | code | **DONE** | built offline: `sshd` 853,248 · `sshd-session` 1,189,124 · `sshd-auth` 1,160,700 · `entropy-pool` 7,632 = **3,210,704 B**; `--with-privsep-user=nobody --prefix=/mnt/hbuser/openssh`; `docs/SSH-ON-CIC.md` §build result |
| B21 | **Boot persistence for sshd** | design | **DECLINED 2026-12-16 — not possible without a rule violation.** The only boot hooks are three `if-test` entries in the read-only `starter.cfg`, each gating a **fixed** BMW binary (`START_CSA`, `START_TACO`, `START_QCONN`) — none can run our script, and every flag lives in `/mnt/HBpersistence`, which `CLAUDE.md` H3 forbids writing (FSC certs/coding) and H6 classifies as the boot-loop class. `/mnt/hbuser/.boot` exists but no captured binary references it. **Decision: start sshd manually per session.** | `FINDINGS.md` §0.3, `bench/ssh-deploy.sh` |
| B22 | **`p_plane` needs a no-bind variant.** `gf_layer_attach` returns `rc=2` on every valid index while HMI runs (A24), so `gf_vcap_bind_to_layer` is unreachable — the probe as built would fail at its first layer call. Add a mode that does **`lmgrShowDisplayables` + `lmgrSetOpacity` only**, assuming the compositor already has VCAP bound to its plane. Keep the layer/bind path behind a flag so it can be retried if A24(b)/(c) ever succeed. | code | **DONE 2026-12-16** (`--show`, `--opacity`, and `--source` without `--layer`) | A24, `docs/PROBE-BINARIES.md` |
| B23 | **DSP writer (`p_dsp`) — the real video proof.** Feed a local H.264 clip (≤720 px, so **no `dspload` and no DSP reset**) into `/dev/dspipc` using the packet format documented from `cicaalive.c`, then `lmgrShowDisplayables(28)`. HMI does not react to this, so no takeover. Inputs: a short clip encoded to the DSP's expectations; the writer; the plane already proven. | code | **OPEN — critical path** | `AA-INTEGRATION-BLUEPRINT.md` §4.1, `DSP-PATCH-ANALYSIS.md`, `FINDINGS.md` §0.4.2 |
| B24 | Encode the test clip to the DSP's expectations (≤720 px wide, AAC or silent, known GOP) | code | OPEN — feeds B23 | same |
| B32 | **Find the `DEVHMI` / `START_L6ROOT` reader — absent from every artefact we hold.** T14 searched all eight `fs0p*.img` (raw + decompressed IFS/ImageFS), `EFS_RO`, `hbdata`, `CicHighEceUsaRoot`, `CicHighEceUsaSecond`, `HmiMain`, `srv-starter-QNX` and `starter.cfg`: `START_L6ROOT` appears **only** as the empty file and inside the two ksh scripts; `DEVHMI` **only** in `/opt/bin/config`'s help text. The live `/usr` differs from the IFS and was never captured, so the reader may live there. Until found, the `devhmi` route is **inert by evidence**, not merely untested. | static | **OPEN — needs the car (read-only: copy live candidate binaries, grep offline)** | `docs/BOOT-CHAIN.md` §0, §4 |
| B31 | **Second-HmiMain route — TESTED AND CLOSED (2026-12-17).** Carved HmiMain (exact build) staged in `/mnt/hbuser/f13`, run with `-ro=…/ro -rw=…/rw`. It starts, prints `B1107-501-1123S Build 46 Rev 76617`, then dies at **`lmgrRegisterDisplayable() failed, errorcode = 3`** in under a second. The layermanager refuses a second HMI, so this route cannot exist while the stock HMI runs. No display disturbance, process exited by itself. **Note added 2026-12-18 (user-reported, from the same test session; no log of this step is in the repo):** the first launch died earlier, with `libBMWOTFapi.so.2` not found. That library is in `/usr/Hmi/otf`, which is on the boot `.script`'s canonical `LD_LIBRARY_PATH` (`analysis/boot/proc-boot-.script`); adding that one entry fixed it, and the run then reached the rc 3 failure above. So the early failure was the environment, not a missing file or filesystem (see `CIC-DUMP-FORENSIC-REVIEW.md` addendum row 13). **Correction, same date:** "the layermanager refuses a second HMI" is INFERRED, not shown. rc 3 is the client wrapper's generic "sendReceiveCtrl failed or timed out" (`LMGR-SERVER-FINDINGS.md:20`). A clash on HmiMain's own CIDs (256/257) or a missing starter environment variable would give the same code. | probe | **DONE — negative** | this row |
| B41 | (was a duplicate B32, renumbered 2026-12-18) Emulator: input pasted all at once into the serial console loses characters; drivers must type slowly (50 ms per character). Cause not found; suspect the SCIF receive FIFO model | code | OPEN (update 2026-12-18: on the dedicated key channel scif0 `-t0,1`, 200 back-to-back 2-byte frames lost 0; console paste loss itself not re-tested) | `EMULATION-AND-DEV-LOOP.md` §1a, `emu/m1-notes/user-mode.md` |
| B33 | Emulator: idle thread kept a host core at 100% | code | **DONE 2026-12-18.** Cause: the car's procnto idle loop never executes `sleep`; it only calls an empty function. Fix: our guest daemon `emu/m3/qidle.c` installs an InterruptHookIdle hook that executes `sleep`; the car's kernel is unmodified. Host CPU with the CIC idle at the menu went from 99% to 15% (agent-measured). Started by every guest script | `emu/m3-notes/host-compositor.md` §5 |
| B34 | Emulator: `ocbi` has no address-translation check (`ocbp`/`ocbwb` got one in patch 0009); the SH-4A exception list for these instructions was not checked against the manual | code | OPEN | `emu/m1-notes/stability.md` |
| B35 | Emulator RAM | code | **DONE 2026-12-18.** 256 MB: 128 MB at `0x08000000` + 128 MB at `0x14000000` (patch 0018). memtest 200 MB PASS. The car's PMB layout (428 MB) is not modelled | `EMULATION-AND-DEV-LOOP.md` §1a |
| B36 | Does the SDK installer (`third_party/downloads/6.3.2-linux-*.iso` → `momentics-*.bin`) contain an x86 QNX target? The extracted SDK has only `shle`; the ISO's top-level listing shows no x86 tree | static | OPEN, low priority | `EMULATION-AND-DEV-LOOP.md` §1 |
| B37 | Emulator `fake-ch4`: replays at a fixed interval only. Recorded timing needs a car capture with per-read timestamps (a `p_ch4` change plus a car run). Host live injection is not built, and only `ch4`/`onoff` are served | code/probe | OPEN, not blocking | `emu/m2-notes/ch4-fake.md` |
| B38 | Emulator display layers and HMI rendering | code | **DONE 2026-12-18.** 8 software-composited layers, host-surface blits, per-pixel alpha, two-pass planemask alpha, texture byte order. The car's 8-layer layermanager.cfg runs, and the HMI main menu renders cleanly and deterministically (md5-identical over 7 runs). Not yet handled: scaled two-pass blits, alpha polylines and polygons, per-lane blend factors | `emu/m4-notes/menu-composition.md`, `emu/m3-notes/compositor.md` |
| B39 | Emulator coding: HmiMain reads 6 files under `/dev/eeprom/Coding/Cod_Master` (HMI, ExBox, Audio_System, Telefon_Telematik_Online, System_Adjustment, APIX_CID; the car has APIX, not APIX_CID). Ours are synthetic. **Updated 2026-12-18 (Fable review, `emu/m4-notes/coding-review.md`):** real bytes are in no dump. `fs0p1` = EQ presets, `fs0p5` = FSC/persistency/HMI rw with no coding files, `fs0p6` = SVK. `vdev-eeprom` reads the EEPROM over `/dev/tunnelipc/e2p_ctrl`, and its optional image `/mnt/logistics/e2pimg` is absent on this car. The car is US-market (inferred, strong: `country=US` collation, en_US speech, NA nav, Sirius), so the ECE baseline is wrong. A US-coding experiment round ran (see below). A car read (READ-ONLY + EPHEMERAL: `cp` of the Cod_Master files to /tmp, FTP GET; not `codingtool`, not CPS/Signature) would settle it **CAFD route (2026-12-18, `emu/m4-notes/cafd.md`):** PSdZ v4.40.21 and v4.51.11 both carry 110 versions of `cafd_000000f9` (the CAFD HmiMain's table comes from; no `f8`, the car's SVK id). All are CMS EnvelopedData (RSA-1024 recipient `FZGSec-CA`, AES-128-CBC), so the rules and defaults can't be read without BMW's key, which isn't in PSdZ (PROVEN). We did not try to obtain the key. BAUREIHE conflict resolved 2026-12-18: 0x0d is correct (A/B test, PROVEN: 0x0d opens `ResDB.vehicle-f13`, 0xdf opens no vehicle DB); generators fixed. US best-evidence coding gives the English 8-entry menu; entry gates are in `emu/m4-notes/coding-experiments.md`. Real coding would come from the user's own FA / NCD / E-Sys export, or a later read-only read. | probe | OPEN | `emu/m4-notes/coding-review.md` §6 |
| B40 | Emulator M4: HmiMain init stall | code/static | **DONE 2026-12-18.** Unblocked by IgnitionKey 05.00/0x224, PowerState D1.02/0x430 (=3), EVA status D9.01/0x200 (=2, stopped) via fake-mtp. The main menu renders and was reproduced by the parent. Payloads are probed, not car values; exact values would come from a read-only :7331 boot capture | `emu/m4-notes/hmimain-boot.md` |
| B42 | Emulator: HMI plugin dev loop | code | **DONE 2026-12-18 (emulator).** The car's unmodified HmiMain finds, allows, loads and creates our no-op `NopPlugin` (`emu/plugin/`: `build.sh`, `run.sh X nop --set REMOTE_HMI=-`). The menu stays pixel-identical, and the parent session reproduced it. Allowed means coding `REMOTE_HMI != nicht_aktiv` (HMI byte 19, mask 0x38); there is no signature or FSC check. A plugin that crashes in create kills HmiMain before the first frame. **G2 impact:** if the car's REMOTE_HMI is nicht_aktiv, a G2-installed plugin is rejected, and making it load would need a coding write, which is outside G2. Settle this with the read-only Cod_Master copy (B39) before any G2 install. Open: a visible contribution (the plugin's Multimedia app shows no row yet) | code | DONE (loop) / OPEN (visible) | `emu/plugin-notes/plugin-loop.md`, `docs/PLUGINAPP-CONNECTOR.md` correction **Update 2026-12-19 (user):** REMOTE_HMI is not a blocker. The user can set it with their own coding tool (standard BMW coding, done by the user, not an agent write) |
| B43 | Emulator: rendering is slow (Radio submenu opens in 13–33 s wall) and HmiMain's spinner starves the guest shell (after pressing Telefon the console never answers). Guest clock roughly half speed under load (inferred) | code | OPEN (update 2026-12-18: host compositor + 2D, patch 0023: rotate settles in 7 s → 1 s, menu 30 → 18 s, Doom-in-CIC 0.44× → 0.78×; Back unchanged. Patch 0027: the real cost was ITLB-eviction thrash in QEMU (696k → 160k softmmu fills/s); press 5.5 → 3 s, Back 4 → 2.8 s, menu 21 → 12 s. The ASID flush was small. Remaining: guest waits, 44–60% vCPU halted, `emu/m1-notes/qemu-perf.md`. Patch 0028: guest clock 0.76× → 1.0×, menu → first key 65 s → ~4 s, press 2.2 s, Back 1.9 s; key → frame ≈ HMI animation length. Remaining: 8–15 fps during transitions, `emu/m1-notes/responsiveness.md`) | `emu/review-2026-12-18.md` §4 R2 |
| B44 | Emulator: forked Doom display driver | code | **DONE 2026-12-18.** The single driver (`emu/m3/devg-qsm501.c`, patch 0023) converts by surface type: textures are Carmine RGBA, layers ARGB, and plain driver-allocated canvases are treated as RGBA, as Doom's canvas is on the car. The fork `emu/doom/devg-qsm501-doom.c` and `rgbaword=1` are deleted. Parent check: `doom-run.py` ok, colours correct. The `m3b` test client was changed to write the car layout (RGBA) into that canvas type; its pixel checks are unchanged | `emu/m3-notes/host-compositor.md` |
| B30 | **Load the AA plugin without writing EFS_RO.** `devhmi` needs a flag in `/mnt/HBpersistence` (**forbidden**). Remaining route: a second `HmiMain` from `/mnt/hbuser` with its own `ro/Plugins` (documented, and the shipped F30 profile comment says the author did exactly that). Risk: two HMIs competing for display/input; untested by us.  **Update 2026-12-18:** HmiMain's own loader (proven in the emulator, B42) accepts any new `Plugins/<X>/` directory when coding REMOTE_HMI != nicht_aktiv. That makes the EFS_RO route a G2-gated option: one new directory, no existing file modified (inferred for AAPlugin, which is a manifest plugin on that exact path; `emu/aa-notes/aa-feasibility.md`). Open user decisions: (a) the car's REMOTE_HMI value (B39 read); (b) whether G2's plugin-directory exception covers the manifest's `<autoStart>true</autoStart>`, which H6 names; (c) `/mnt/hbdebug` staging, which needs classifying under §2. The upstream USB `copie_scr.sh` installer breaks H2/H6/H8 and must never be used | design/probe | **OPEN — decision needed** | `docs/F13-PROFILE.md`, `AA-INTEGRATION-BLUEPRINT.md:180`, `emu/aa-notes/aa-feasibility.md` **Update 2026-12-19 (user):** REMOTE_HMI is not a blocker. The user can set it with their own coding tool (standard BMW coding, done by the user, not an agent write) |
| B29 | **Route the decoder to the screen.** `CPxyVideoSink::SetSource` + `VideoConnectionMaster::BuildVideoConnection(src=8,sink=1)` + `StartVideo` are local records in HmiMain; the provider is `CicHighEceUsaRoot` (`VideoSinkDevImpl.HBMOSTDevice` etc.) over a TCP + `bmw::Parcel` component transport. Need: endpoint, `(componentId,eventId)` ids, parcel field order → then a native client. | code/static | **OPEN — critical path for AA video** | `docs/PXY-VIDEO-SERVICE.md`, `FINDINGS.md` §0.4.12 |
| B27 | **Fast full-screen canvas — the blocker after B26.** `lmgrUpdateVfb` costs a **fixed ~1.1 s per call** (no-op, full frame, and even after writing directly into the real VFB `vaddr` all measure ~1,110–1,160 ms; rect 200×100 = 55 ms; `show` = 5–17 ms). So a CPU-rendered full-screen displayable app is capped at ~0.9 fps and cannot be tuned around. Next: obtain a real **GF layer** to blit into (A24(b)/(c)), else accept the ceiling and move to the DSP plane. | code/probe | **OPEN — decide by measurement. RE-SCOPED 2026-12-17:** the "fixed 1.1 s" premise is withdrawn (bench timed blit2+update together; the rect row ran the same update in 55 ms). Candidate: VRAM 320×200 + `gf_draw_blitscaled` + `lmgrUpdateVfb`, no layer needed. **MEASURED 2026-12-17 (PROVEN-HW):** `lmgrUpdateVfb` 13–17 ms; old cost = software blit from uncached staging ×2 VFBs; `gf_surface_create(flags=8)` source + one `blit2` = full 1280×480 frame at **9.64 fps, 0/270 readback mismatches**. `blitscaled` is software (unusable). Next: move the backend + Doom onto this path. See `DOOM-PERF-HANDOFF.md` RESULTS. | `docs/DOOM-PERF-HANDOFF.md` §2–§3 |
| B28 | **Input handoff: stop the HMI acting on knob/pad/hard keys while our app runs.** Reading `ch4` is a copy; the HMI still acts on every press (user: NAV pulled the map over Doom, 2026-12-17). The sanctioned mechanism is plugin page focus (AA: `terminalUI` 210 + `addHandlerWithMap`), but plugins load only at boot from `/mnt/EFS_RO/.../Plugins` (H2/H6 — off limits). **Lead:** the stock, autoStart **`TerminalUIApp`** (ICE id 140, full-screen `terminalUI` page 3, `focusEvent 16`, 'No TUI capable device found') plus HmiMain classes `CTerminalUIInputHandler`, `CTerminalUIService`, `CA4ATerminalUIDispatcher`, `CTerminalUIA4ARHMIAdapter` — an external-device terminal mode whose remote peer receives the keys. Question: can a local process act as that peer at run time (ICE transport? A4A/RHMI?) with nothing installed. Also noted: `lmgrLockDisplay`/`lmgrUnlockDisplay` (may block HMI takeover), `lmgrSet{Source,Destination}Viewport` (may allow HW upscale). | static + user test | **CLOSED — negative within current rules (2026-12-18).** **TerminalUI lead:** tested by the user in an earlier session; the TUI/aux-input path is controlled by **`CicHighEceUsaRoot`, not by HmiMain** (user-reported; no capture or log of that test is in the repo, so per CLAUDE.md §8 this is **reported, not logged**). Statically consistent: the key forwarder `CTerminalUIState::onKeyInputEvent` `0x8f43934` delivers to `CTerminalUIAuxiliaryInputHelperMOST` (`HMIMAIN-CLIENT-IDIOM.md` §4), a MOST device proxy whose provider lives outside HmiMain. Acting as that peer means joining Root's MoCCA channel, which is joined only by inherited fd (T13, `IPC-PROTOCOL.md`), so there is no seat for a third process. With this, every route that would stop the HMI acting on input needs a protected write (EFS_RO plugin, H2) or stopping the HMI (`slay`, halt trigger). Remaining mitigations only: plane override + `show(301)` re-assert. Note: the "client count" step below was **withdrawn** (`INPUT-OWNERSHIP.md` correction, measured constant `1`). Earlier status: **T5 done, verdict NO.** `docs/INPUT-OWNERSHIP.md`: `dev-ipc`'s full control surface is 7 devctl codes, all per-client (blocking mode `0x80010507`, priority `0x80010502`/`0x40010501`) or the whole-driver `/dev/ipc/onoff` start/stop (`0x503`/`0x504`); nothing gates another client. HmiMain has **0** `/dev/ipc` strings and no dev-ipc interface at boot, so it is not even the `ch4` reader — the consumer is not in the dumps. Settle the remainder on car with `devctl(fd, 0x40040505)` (client count) on `ch4`. | `PLUGINAPP-CONNECTOR.md`, `AA-INTEGRATION-BLUEPRINT.md` §1–2, stock `Plugins/TerminalUIApp/*`, `docs/INPUT-OWNERSHIP.md` |
| B26 | **Doom on the CIC — `doomgeneric` port to our own display path.** Stock `bmw_doom` is unusable (SDL attaches layer 2 and needs `slay -h HmiMain`, which is forbidden). Port `doomgeneric` with a `DG_*` layer over `cf_lmgr_present` (proven overlay, 1280×480 BGRA) and `ch4` input (pad + knob, press-edge only); build with the existing `qnx632` docker toolchain. Offline build first; one guarded car run at the end. Proves a real-time loop over our own display and input — the harness an AA renderer plugs into. | code | **WIP 2026-12-16** (subagent building) | `docs/DOOM-PORT.md` |
| B25 | **Fix the residue: our teardown leaves the HMI's camera view black** until the camera is toggled. Cause INFERRED: we `show 256` then `vcap disable/update/detach`, possibly disabling the engine HMI composes against. Candidates, untested: restore the original source before detach; leave the capture enabled and only re-point it; re-select source after `show 256`. | code | **OPEN — blocks production use of the plane near a live camera** | `FINDINGS.md` §0.4.5 |

---

## C. Defects confirmed in our own code

| ID | item | type | status | pointer |
|---|---|---|---|---|
| C1 | `gf_surface_get_info` returns its out-pointer; both call sites treat it as a status → one dead branch, one unreachable failure path | code | OPEN | `GF-API-PROTOTYPES.md` §call-site defects (`qnx_backend.c:152`, `:301`) |
| C2 | `t_knob2` hold detection broken (0 holds on a real attempt) | code | OPEN | `FINDINGS.md` §0.2 |
| C3 | `t_knob2` tearing on fast rotation — union the *actual* old and new rects | code | OPEN | `FINDINGS.md` §0.2 |
| C4 | Knob press (key 8) never exercised under v2 | probe | CAR | `FINDINGS.md` §0.2 |

---

## D. Resolved this session (kept so the trail is not lost)

| ID | item | resolution | evidence |
|---|---|---|---|
| D1 | Where is `CicHighEceUsaRoot`? | **on the HDD**, not flash: `hd0t77.2 → /mnt/hbdata/IBA/iso1/iba_text.iso → /mnt/IBASWE1 → /mnt/hbdata/IBA/swe1`, launched as `/usr/HBproject/CicHighEceUsaRoot`. Pullable by FTP. | `starter.cfg` + `mount.txt`; `ifs_table.txt` lists only `Second` and `HmiMain` |
| D2 | Chip: is `gf_vcap` used by anything? | no — zero importers across 453 ELFs; HmiMain has zero `gf_vcap` imports | `SYMBOL-USAGE-AUDIT.md`, `HMIMAIN-VIDEO-PATH.md` |
| D3 | `iod_vcap_update` payload size dispute | resolved: `__movstr_i4_even`, `N=10`, ~152 B copied, **88 B transmitted** | `VCAP-STRUCT-VALIDATION.md` §6.1 |
| D4 | Which source value is DSP642? | **`2`** (INFERRED ~75%) — driver accepts only 1 and 2 | `VCAP-STRUCT-VALIDATION.md` |
| D5 | Do we need `HmiMain` for layer alpha? | no — HmiMain itself calls `lmgrSetOpacity`/`lmgrShowDisplayables` | `HMIMAIN-VIDEO-PATH.md` |
| D6 | Audio routing layer | not `AudioMatrix` (local model), not MME (player service); ALSA is the transport; **BT Audio mode** removes the need for v1 | `NATIVE-API-RECOVERY.md` §2.4, §8, §audio part 3 |
| D7 | Is there a QNX runtime locally? | **Yes (corrected 2026-12-17; was "no, QEMU SH4 not viable").** The car's own procnto, libc and shell boot on patched QEMU (`emu/`), with 10/10 clean boots. The host fakes stay for fast protocol and UI loops. The "no x86 target tree" part is open as B36 | `EMULATION-AND-DEV-LOOP.md` §1, §1a |
| D8 | `elf_exports.py --needed` | fixed; validated against 125 SONAMEs, 0 mismatches | script |
| D9 | Our 24 live `gf_`/`lmgr` declarations | all match real argument counts | `GF-API-PROTOTYPES.md`, `prototypes-recovered.json` |
| D10 | Does SDL's video driver own the screen? | **No — it attaches surfaces it did not create, but the SID is a compile-time constant** (2 front, 3 back) on **layer index 2**, so it cannot be pointed at ours. No injection point exists. | `SDL-INTO-LAYERMANAGER.md`, decisive site `qnxgf_videoinit+0x4da` |
| D11 | Can we get GLES into our cooperative displayable? | **Yes, without SDL**: libgf's own EGL, native window = a `gf_3d_target_t` built from a layer + `gf_surface_t[]`; our VFB is such a surface. Caveat: `gf_3d_target_create` may allocate internal buffers — car test. | `SDL-INTO-LAYERMANAGER.md` §GLES |
| D12 | `ch4` framing for the families we parse | **Confirmed three ways.** `0xC20`/`0xC10` at plen 7 → `12 00 00 E5 01 0C 20 0C 00 07 00 FF`; FktID = BE16 at body 5–6, FBlock at body 7, source = `srcFBlock:srcInst` at body 3–4 (which is exactly our text's `E5:01`). Independently matches **14 literal patterns inside `cicinput.c`** and our own captures. | `CH4-WIRE-FORMAT.md` §coverage gap |
| D13 | Soft buttons 1–8 FktID | **`0xC02`, not `0xC0C`** — the `0C 0C` in the author's pattern is srcInst + FktID-hi, and his pattern omits the leading `seq` byte. `0xC0C` has 0 hits across all 9 captures. | same |
| D14 | `0x0C27` (author sample `D0`) | captured 291× in `cic7331-*.log` (all plen 1, src `C0:03`) and **0×** in the input captures — not input traffic. | `CH4-WIRE-FORMAT.md` §coverage gap |
| D15 | Where does a fact belong? | **Documentation reorganised 2026-12-16**: 23 documents moved from the repo root into `docs/`, plus `docs/INDEX.md` (routing table + fact-ownership table), `docs/CONVENTIONS.md` (ten rules, anti-patterns), and generated `docs/CONTENTS.md` (every section, with line numbers). Root now holds only `README.md`, `CLAUDE.md`, `AGENTS.md`. | `docs/INDEX.md`, `docs/CONVENTIONS.md` |
| D16 | Why were tools reading markdown? | **They no longer do.** `probes/connect.py` scraped the root password out of `FINDINGS.md`; it now reads `config/cic.env` (chmod 600, gitignored) with `CIC_USER`/`CIC_PASS` env override. `probes/decl-check.py` parsed a markdown table for ABI prototypes; it now requires `prototypes-recovered.json` and refuses to parse prose. New rule **R10** ("tools read data, never prose"). | `docs/CONVENTIONS.md` R10, `config/cic.env.example` |
| D17 | Do we need to patch/reset the DSP for H.264? | **No.** The stock image already has the H.264 decoder (`IS_H264_MP_Dec_C64x`, `vddSelectDecoder`) selected by fourcc at run time. The three `dspload` patches are a **720→800 px ceiling** (`0x094518`, `0x1ddcfc`) and a **late-frame-drop removal** (`0x09ba68`, store→NOP). A ≤720 px stream decodes unpatched. | `docs/DSP-PATCH-ANALYSIS.md` |
| D18 | **The layer map, from the live unit** (`p_layers`, PROVEN-HW, 2026-12-16) | `nlayers=8`, **`main_layer=2`**, 1280×480, `format=0x1420`, `refresh=60`. Order array = **0,6,1,3,4,5,7,2** — identical to `layersOrder` in `layermanager.cfg`. `main_layer=2` independently matches the layer index SDL's video driver hardcodes (`mov #2,r6`). **But `gf_layer_attach` returns `rc=2` for indices 0–7 and `rc=7` at 8** — open question A24: likely compositor ownership while HMI runs. | `p_layers` output; `docs/PROBE-BINARIES.md` |
| D19 | **Native video path works** (PROVEN-HW 2026-12-16) | With `--source 1 --show 28`, the camera image appeared on our plane for **~1 s** before the HMI reclaimed the screen. So `set_input_source` → VCAP → plane CID 28 → composite all work with no HmiMain involvement. The takeover is intended behaviour and must stay. | `FINDINGS.md` §0.4.2 |
| D20 | **`ch4` is HMI-bound traffic only** | Across ~340 messages with the camera on, `ch4` carried only the knob press and the periodic `E5:0F 0xC06` counter — **no camera-specific message**. So `ch4` delivers traffic addressed *to* the HMI; outbound commands are elsewhere (A26). | `FINDINGS.md` §0.4.3 |
| D21 | **Which input channel to use** | `ch4` is a duplicated (per-client) stream: **reading it does not stop the HMI** (user watched the screen respond while we read). It delivered 13 rotation frames in a coordinated 25 s run with counter + position. `:7331` is **intermittent** under identical conditions (103 lines vs 2 lines). Use `ch4`. | `FINDINGS.md` §0.5 |
| D22 | **`ch4` parser was over-fitted** | Two body bytes treated as constants (`00 00` at 1–2, `00 ff` at 10–11) are family-specific (`01 02`, `06 00`). Corrected parser: **177/177 messages, 0 resyncs** on replay (was 45 parsed / 2,845 resyncs); `0x220` heartbeats no longer misread as input. | `CH4-WIRE-FORMAT.md` §parser corrected |
| D23 | **VIDEO ON OUR PLANE — milestone** (PROVEN-HW 2026-12-16) | `--source 1 --show 28 --reassert 500` → black plane → HMI took over on camera activation → **re-assert re-took it and the camera rendered on our plane** → clean handback to the PDC menu. Whole native path proven: source select → VCAP → CID 28 → composite, no HmiMain involvement. Also explains the AA plugin's 500 ms re-assert loop. | `FINDINGS.md` §0.4.4 |
| D27 | **The three video funcIds are known** (PROVEN-HW 2026-12-17) | Live read of `CicHighEceUsaRoot` (pid 14, `/proc/14/as`): node layout 16 B stride `0x10`, LE; `u16` at `+12` = `(u16)(registry count-1)`. `buildVideoConnection` **1009** (`0x3F1`), `startVideoGrabbing` **1030** (`0x406`), `requestStartVideoSource` **1034** (`0x40A`). 57 records, ids 990–1046, descending 1 per node, all within the 1983-entry vector. | `docs/CICROOT-LIVE.md` |
| D30 | **Boot chain documented; three watchdogs; `DEVHMI` has no reader** (2026-12-17/18) | Boot: `fs0p0` IPL → `procnto-instr`; `fs0p2` = boot IFS (LZO) + root `ImageFS`, mounted at `/`; `/proc/boot/.script` → `srv-starter-QNX -c /etc/starter.cfg -vvv -g -u`; starter starts a process iff its package is `RUN`, deps are `RUN`, and every interface path `stat`s; 13 packages `RUN` on disk. Live timings: HMI ≈8.3 s, `HMIReady` ≈17.0 s, `DEBUG`/`inetd` ≈40.9 s. **Watchdog is a device counter event, not a pid check — absent and suspended HMI are indistinguishable**; 1 miss → `SingleWatchdogError`, 2nd → `MTPError`, recovery = component restart; `NO_HMI_WATCHDOG` read at `0x82f06f0`/`0x82f0744` (absent here). **Three** watchdogs exist; `dev-videowatchdog` (`gpu=carmine`, `timeoutWT=100`) is the one display experiments trip. `DEVHMI`/`START_L6ROOT`: **no reader in any artefact** → `devhmi` inert by evidence. Bad-HMI boot looping: plausible (`HMI_DIED` → system reset), INFERRED. | `docs/BOOT-CHAIN.md` |
| D29 | **The ESA↔HMI transport is brokered; no external seat** (PROVEN 2026-12-17) | MoCCA's area is created, `shm_unlink`ed and joined by an **inherited fd** (FD_CLOEXEC cleared) — no name to open and no attach entry point. `CHBIpcProtocol` is the `/dev/ipc/ioc/ch%u` main-CPU↔IO-CPU link (**`ch4`**), not the peer channel. HmiMain holds none of MoCCA. Conclusion: the only legal seat for component calls is **inside HmiMain** (a plugin). | `docs/IPC-PROTOCOL.md`, `docs/MOCCA-TRANSFER.md` |
| D28 | **MoCCA is alive, but its area is anonymous** (PROVEN sites / INFERRED meaning) | The constructor `shm_unlink`s the name *after* a successful `shm_open` and keeps the fd (`0x808cc54`), so an empty `/dev/shmem` is **success**, not absence — the earlier "dormant" verdict is withdrawn. **Consequence:** a foreign process cannot join the area by name, which invalidates the "open `/HarmanBecker.MoCCAV2.*` and claim a slot" premise of the native client plan. Cross-process transport may instead be `CHBIpcProtocol`/`CGIpcProtocol`. | `docs/CICROOT-LIVE.md`, `docs/MOCCA-TRANSFER.md` |
| D26 | **This car's HMI software is the F30-Rev76617 build** (PROVEN 2026-12-17) | 47/47 plugin fingerprints match our `fs0p2` carve; zero-padded to its allocation size it hashes to the exact SHA256 the shipped `kXlatF30` profile names; the regenerated tables reproduce `kXlatF30`/`kSigFixF30` row for row. All six IBA video/audio call addresses translate uniformly **+0x408** (32/32 bytes on real prologues). So "fs0p2 is a fallback variant" is **wrong**, and the AA plugin is **compatible with this car's build**. Residual: whether the *running* HmiMain is this same copy | `docs/F13-PROFILE.md` |
| D25 | **The displayable update path has a ~1.1 s floor** (PROVEN-HW 2026-12-16) | `p_bench`: full update ~1,120 ms, **no-op update ~1,110 ms**, direct-VFB-write then update ~1,120 ms, `show` 5–17 ms, `update_rect` 200×100 = 55 ms (~1.8 µs/px), direct 2.4 MB write = 509 ms, 10 back-to-back updates = 11,213 ms. Fixed per call, not bandwidth, not a timeout. **Consequence:** Doom renders at 0.9 fps through a displayable; AA video must go via the DSP/video plane. **CORRECTION 2026-12-17:** the numbers stand, the attribution does not — every "update" sample included a full-frame `gf_draw_blit2`; `lmgrUpdateVfb` alone was never timed, and the rect row (same update call) bounds it at ≤55 ms. The 0.9 fps consequence is withdrawn pending `p_bench` v2. | `docs/DOOM-PERF-HANDOFF.md` §2 |
| D24 | **Side effect: HMI's camera view left black after our exit** | PDC menu returned, but its camera box showed black until the camera was toggled off/on. Recoverable, no restart needed, but a real effect on a shared device → `B25`. | `FINDINGS.md` §0.4.5 |

---

## E. Deferred design decisions

| ID | decision | why deferred | pointer |
|---|---|---|---|
| E1 | Rendering stack for the UI and any 3D | **RESOLVED (2026-12-16), three tiers:** (1) presentation always via our own `gf_draw_blit2` + `lmgrUpdateVfb` — proven; (2) 3D/GLES via libgf's own EGL on a `gf_3d_target_t` built from our VFB — promising, car test; (3) SDL only as a *library* (`SDL_CreateRGBSurfaceFrom` over our VFB) — always works, no video init, no `slay`, no watchdog flag. **SDL's video driver is rejected**: it needs HmiMain suspended. | `SDL-INTO-LAYERMANAGER.md` |
| E2 | BT Audio mode vs USB audio | **RESOLVED for our car (2026-12-16): A2DP never enters the CIC.** No BT radio in the unit (`libpal_bt` is a chip PAL with no host stack and nothing imports it), and the CIC's complete PCM inventory is 5 playback + 1 capture device with no telephony/BT sink. The CIC owns telephone *volume*, not audio. Combox presence is `fPHONE_TYPE` = `vCOMBOX` in coding, and at runtime a MOST logical-device connect event. | `BLUETOOTH-COMBUS-ARCHITECTURE.md` §5–6 |
| E3 | Boot persistence (`START_*`, autostart) | off the table until a payload is proven on hardware | `CLAUDE.md` H6 (sole exception: a G2 plugin directory, §1a) |
| E4 | Supervisor priority stack and camera preemption semantics | needs A3/A7 results | `REVIEW-PACKET.md` §4 |

---

## F. Unresolved claims (small, deliberately not acted on)

| ID | claim | status |
|---|---|---|
| F1 | `gf_dev_attach` arg2 is a device-slot count, not a name | undetermined — moot while we pass NULL |
| F2 | `iod_layer_query` body only partially disassembled (320/768 B) | open, low value |
| F3 | Exact `__movstr_i4_even` copy length (152 vs 160 B) | immaterial — both fully populate the 88 transmitted bytes |
| F4 | SpoolStreet artifacts validated on an **F30**, not our F13 | unknown until we run them on our unit |
| F5 | **`lmgrSetOpacity`'s third argument (`reserved`)** — 3 args are PROVEN (r4/r5/r6, r7 written before read, nothing read from the stack), arg1 is a cid and arg2 is clamped to 0..255, but the 12-byte payload's third dword has no recovered meaning. `HmiMain` feeds it a scalar from its own object and passes the *same* field as `lmgrShowDisplayables`' 0/1 filter, so it is small and scalar — not a pointer. We pass **0** everywhere (INFERRED, not proven). No header, no second library variant and no layermanager server binary exist in our dumps, so this cannot be closed offline | open, low risk — 0 is in the observed domain; would be settled by a car run of `p_plane --opacity` |
| F7 | **`0xC30`'s trigger** — it is `01 1d <counter> 00`, the counter increments monotonically across sessions (`09`→`0a`→…→`3c`), and it is **not** one-per-press: 6 supervised presses produced 2 events, 8 wheel presses produced 0. Not an input frame, carries no identity. Harmless to ignore; closed only by a targeted stimulus test | open, low value — deliberately not chased |
| F6 | **The OpenSSH port's "hardware-proven payload" does not extend to a binary we build.** Their 3.06 MiB payload is proven *as they built it* (their privsep overlay remaps `/etc/passwd`/`/etc/group` process-wide). We cannot ship it — no vendored source archive, so we must build — and we intend a different privsep config (`--with-privsep-user=nobody`). Their `cksum` gate therefore cannot apply; our gate becomes `sshd -t` plus one key-only login on the unit | open — transfers as *platform* evidence (same OS, CPU, libs), not as proof of our artifact |

---

## Next three actions

1. **B26** — finish the `doomgeneric` port offline (build + import-table check), then one guarded car run: overlay up, play, clean exit, HMI restored.
2. **B25** — fix the teardown residue that leaves the HMI's camera view black; do this before anything touches the plane near a live camera, because the DSP writer will want that plane.
3. **B23/B24** — DSP writer + a ≤720 px clip: the AA video path. Expect `libdspipc` re-derivation first, since the blueprint's §3 addresses are wrong for this build.

### Correction 2026-12-17 — F5 and "no layermanager server in the dumps"
- **Wrong:** F5 (and `SCREENSHOT-FEASIBILITY.md` §6) state that no layermanager server binary exists in our dumps.
- **Correct (PROVEN):** the server is inside the compressed boot image at the start of `fs0p2.img`; extracted read-only for analysis (see `docs/LMGR-SERVER-FINDINGS.md`).
- **F5 closed (PROVEN from server log strings):** the third argument of `lmgrSetOpacity` and `lmgrShowDisplayables` is the display number; passing 0 is correct.
- **New (INFERRED, untested on car):** `lmgrLockDisplay` is a global batch-commit lock with no owner check — the nav process unlocks on every map commit, so it cannot stop the NAV takeover, and holding it freezes our own updates. Source/destination viewports crop/pan; they do not scale (no scaled-blit in the server's layer path).
- Probe `out/p_lock` built (decl-check 0 mismatches), not yet run; runners `bench/plock-lock-run.ksh`, `bench/plock-viewport-run.ksh`.

### Update 2026-12-17 — B27 CLOSED; Doom work stopped (user decision)
- **B27 → DONE.** Full-screen CPU-rendered canvas measured end to end (PROVEN-HW): 9.64 fps at 1280×480; Doom 14–15 fps at 640×480 (0.9 fps at the start). The ceiling is DMA ~38 MB/s plus the `lmgrUpdateVfb` floor of ~15 ms, before any rendering; GPU scaling is software only. A present thread did not help (`doom-v5`: 13.7 fps, CPU 61%). The authoritative reference is now **`docs/DISPLAY-PERFORMANCE.md`**.
- **Decision (user, 2026-12-17):** degraded full-screen graphics performance is accepted and documented. Games are not a goal; AA video uses the DSP plane (B23), not the graphics engine.
- **B28** stays OPEN. Mitigation in use: re-assert `show(301)` every 500 ms (107/107 ok in `doom-v5`) and an app-level exit on a ≥1 s BACK press.
- **New, UNTESTED:** after an app has already restored the HMI, `p_guard`'s direct fallback returns rc=3 (`pfmt`, `doom-v5`). Its crash-path rescue is unverified (`DISPLAY-PERFORMANCE.md` §7).

### Update 2026-12-19 — HMI watchdog modelled in the emulator; shadow-mode mirror built
- **Watchdog (emulator, PROVEN in emulator; car timings INFERRED):** `fake-mtp -W` models Second's 30 s heartbeat watchdog and Root's `CMtpStateFSM`. `cic-play` plays the IOC: a decided reset becomes a QMP `system_reset` and a re-boot. Default `--hmi-wd car`; `--no-hmi-watchdog` simulates the flag.
  - Results: 10 min idle → 0 resets.
  - `slay -h HmiMain` → reset at +63 s.
  - `slay HmiMain` → reset at +1.6 s.
  - Plugin crash in `create()` → **no boot loop** (the watchdog is not armed yet; black screen).
  - Crash after registration on every boot → boot loop, period ~65 s.
  - Details: `emu/m4-notes/watchdog-model.md`; correction appended to `BOOT-CHAIN.md` §4.
- **G2 input (P3 / boot-loop window):** emulator power-on → shell 0.1 s, → HMI launch ~32 s, → plugin `create()` ~35 s. These are emulator times, **not car times**; the car still has to be measured.
- **Mirror (B-mirror, emulator only; UNTESTED on the car):**
  - The car-side tap `emu/mirror/p_mirror` opens ch4/ch2 `O_RDONLY|O_NONBLOCK` only; `audit_p_mirror.py` passes 9/9.
  - The Mac bridge `emu/mirror/mirror.py` only receives (`tests/test_mirror.py` 9/9, 0 bytes toward the car).
  - Replay acceptance: `cic-play --test mirror` 8/8.
  - Runbook for the first live session: `emu/mirror-notes/live-runbook.md`.
  - Not answered by any data we hold: C9.00 ServiceInquiry (why the clock stays `--:--`), and a ch2 → CAN-id mapping.

### Update 2026-12-19 — native AA: paths moved to /mnt/hbuser/naa; route module built (emulator only)
- **Paths (user decision 2026-12-19):** native AA uses `/mnt/hbuser/naa`, not the repo's `/mnt/hbdebug/aap`.
  - libcicaa is built unmodified with `emu/naa/include/aap_paths.h`, which re-points `AAP_DIR`; the results are `libcicaa-naa.so` (car) and `libcicaa-naa-pipe.so` (emulator).
  - Both contain 0 `/mnt/hbdebug` strings (checked).
- **Native vs plugin route (PROVEN in the emulator; one baseline run):** while streaming, HmiMain uses 0.14–0.21 s CPU per 30 s on the native route and 1.41 s on the repo's plugin route.
  - A `kill -9` of the native daemon leaves HmiMain untouched (0 resets).
- **Route module `emu/naa/naaroute`** (notes `emu/naa-notes/route-module.md`):
  - It replays Root's own `/dev/videoctrl` devctls: source, viewport, input size, capture, deinterlace and update. The codes are present in `CicHighEceUsaRoot.elf` (checked).
  - It hashes the running dev-videoctrl before acting, records the prior state in `/dev/shmem`, and restores it on focus loss, exit or daemon death. It changes RAM state only.
  - Checks: `audit_route.py` PASS; `cic-play --test naaroute` 11/11 (reproduced); `--test naa` 16/16 (agent run NR2).
  - **Settings:** WEAVE deinterlace; new Native layout 720x480 → 718x480 (scale factors 0x800, no scaling).
  - **Untested on the car.** The staged car test plan is in route-module.md §7: stage 0 read-only, stages 1–3 change dev-videoctrl RAM state only. Every stage needs the user present.

## 2026-12-20 — Gate relaxation: G2 relaxed, G2b added (user decision)

- **Decision (user):** gates are relaxed step by step as emulator and car tests pass. CLAUDE.md §1a revised.
- **G2:** the no-op-plugin-first step is replaced by a first car install of the platform shim with only the status app; other apps only after it survives a full boot on the car. P3 (G1 HMI-failure test) is recommended but no longer blocks G2. New prerequisite P4: the exact installer version passed its emulator rehearsal (`car/installer/rehearse.py`, guard report 0 FORBIDDEN). The Plugins backup and the P1 identity check stay, both done by the installer.
- **G2b (new):** the G2 platform shim may start the HDD supervisor once per HmiMain process, under the conditions in CLAUDE.md §1a.
- **Evidence for the relaxation (emulator only, proven in emulator runs):** installer rehearsal 34/34 with one ALLOWED G2 window (~230 ms) and 0 FORBIDDEN; app install/uninstall over ssh with no EFS_RO window; watchdog model tests 5/5 (hung HMI resets after ~63 s, killed HMI after ~1.5 s, a crash in `create()` does not arm the watchdog); shim audit PASS. **Nothing here has run on the car**; P1, P2 and P4 are still open.

## 2026-12-22, car session (user present, read-only; recordings local in `private/captures/car-20261222/`)

- **Class of actions:** two files written to the HDD (`/mnt/hbuser/openssh`: client public key, one-use entropy pool), sshd started by hand (not at boot), `p_mirror` and `naaroute check|status` run from `/tmp` and removed. No flash, no install, no `naaroute set`.
- **Reverse camera (PROVEN-HW, 4 activations):** Root sets VP1 source 0, NTSC, crop 0,6 720x480, WEAVE and capture on; places displayable 28 at 222,0 720x480 each time; then HmiMain shows `{256, 28}`, up to about 1 s after the source change (log resolution 1 s). On leaving, HmiMain shows `{256}` and Root turns the capture off 2 s later. The states naad's camera guard relies on (`src`, `cap`), and the topmost-first list order, are as assumed. AA itself has not run in the car.
- **naaroute `check` accepts this car's dev-videoctrl** (PROVEN-HW); `status` works. **p_mirror runs on the car** (PROVEN-HW: ch4, ch2 and the loopback trace).
- **Phone on USB (PROVEN-HW):** io-usb enumerates it; it leaves the bus and returns once when unlocked. The car's `vdev-medialaunch` is a second client that sees every insertion. High speed or full speed: not determined.
- **Bluetooth audio with the phone on USB (PROVEN-HW, one run):** playback and wheel track change keep working. An earlier attempt in the same session did not change tracks; cause unknown, user suspects an operating error.
- **HUD/cluster lists:** `:7331` carries HmiMain's CA:00 0xC01/0xC02/0xC03 and the wheel's 15:02 0xC30/0xC31 for radio, music, calls and the phone list. Not analysed yet.
- **DSP:** `dvd_dm642.bin` on the car has the size of our copy (2363004 B); content not compared today.
- **Shadow mode live (PROVEN-HW + emulator):** `cic run --shadow car` followed the car. With the synthetic coding the reverse gear did nothing in the emulator; with the car's own `Cod_Master` files (read only, 648 B, local) the emulated HmiMain opens the PDC/camera view on `05:00 0x22C = 02` + `C0:03 0xC22 = 05 01` and moves its sensor bars with `0xC25/0xC26`; it closes on `C0:03 0xC22 = 00 00` (PDC button), not on leaving reverse. No camera picture (analogue path).
- **Coding (PROVEN-HW, B39 answered):** 347 of 630 features differ from our synthetic set, e.g. `MACRO_PDC`, 4+4 PDC sensors, `RVC_CIC`, `HEADUP_DISPLAY`, `MIC_OVER_MOST`, `SVS`; `REMOTE_HMI` is already active on the car. The emulated main menu then matches the car's in 7 of 8 entries (BMW Assist instead of ConnectedDrive; cause open).
- **Open:** the first live session froze the emulated HMI (unit with synthetic coding); cause unknown.
- **Centre panel controls, FBlock `15:0C` (PROVEN-HW; the owner's actions matched message by message):**
  - volume knob: 0xC01 `00 02 06 00 00 DD NN` on `/dev/ipc/ioc/ch4` only (not on `:7331`, HmiMain does not subscribe): DD = 02 up, 01 down, NN = steps; three `.. 00 00` messages follow each detent. Knob press (mute): 0xC04 `00 01 06 00 SS`, SS = 01 pressed, 00 released (framing bytes as read on ch4);
  - favourite buttons 1..8: 0xC02, 8 bytes, one per button: 0 = free, 1 = finger resting, 2 = pressed (on `:7331` too). 0xC03 and 0xC06 `01`/`00` = two further buttons (0xC03: AM/band, inferred from the tuner's reaction).
  - mute makes the car remove the audio connection and pause the Bluetooth player.
- **Emulator freeze, trigger found:** resting fingers on several favourite buttons in quick succession leaves the emulated HmiMain drawing without end (about 100 % CPU, no heartbeat, console shell starved). The session recording holds the inputs; not reproduced offline yet, cause open.
- **Head-up display settings:** see HUD.md, recording of 2026-12-22.
- **Volume, steering wheel (PROVEN-HW, confirmed by the owner):** `15:02` 0x401 on ch4, last byte before the framing's `01`: 01 / 02 while a volume button is pressed, 00 when released; 02 = up, 01 = down as on the panel knob (the owner thinks so; not tested press by press). The panel knob packs up to 4 steps into one 0xC01 message when turned fast (NN = 02..04).
- **Not seen:** next / previous track on the centre panel and the wheel's voice button (not known whether they were pressed).
- **Correction, emulator freeze (2026-12-22, replays of the same session):** the cause of the favourite-button freeze is found and fixed (PROVEN, emulator): full-screen dimming in software in the display driver, `car/tools/mirror/notes/mirror.md` section 6. The "first live session" (15:45, synthetic coding) shows no freeze in its console log: HmiMain answered every heartbeat up to the end (303 s), and a replay of its first 110 s stays idle; what the user saw is most likely the missing reaction to the reverse gear with that coding (inferred).

### HUD drawing, same day (owner present; summary and rules in `docs/hud.md`, tests in `docs/research/HUD.md`)

- **Class of actions:** programs in `/tmp`, a small log in `/mnt/hbuser/tmp`, drawing commands to the HUD terminal (`82:00`, areas 1-6) approved by the owner test by test. No flash, no install.
- **Our own text, icons and an animated gauge on the HUD from a separate process (PROVEN-HW):** four runs with commands; three without a restart.
- **One restart of the CIC (PROVEN-HW, 16:36):** the first sender connected to `mtp00-in` with `name_open`. The later ones attach with `ConnectAttach` and did not cause one. Likely cause: the connect message (inferred).
- **Open:** sleep and wake-up after a sender was connected; the gauge's appearance; the owner's rule for a HUD program that starts by itself (a sender that ends resets the CIC, so the supervisor must never stop it).

## 2026-12-22, rescue over telnet (emulator)

- **`rescue.py` removes the plugin (PROVEN-EMU, `cic test rescue-crash` 7/7, `rescue-freeze` 9/9):** 1.2 to 4.1 s from login to removal, EFS_RO writable for 0.16 to 1.4 s; the HMI is back after a restart.
- **A crash in the shim's boot hook (20 s after loading) cannot be rescued (PROVEN-EMU, 2 restarts seen):** the unit restarts before telnet is up. On the car the same follows from the boot log (HMI registration 10.8 s, telnet 40.9 s; INFERRED). Accepted by the user.
- Untested on the car: `rescue.py --check` across a restart and across a G1 freeze (P2 b, c).

## 2026-12-22, about 21:45, car: telnet login across a restart (P2 b)

- **`cic car rescue --check`, one restart by the owner (PROVEN-HW, one run):** login 43.1 s after the unit went away; the unit's own running time at that login was 36.7 s. The login works before the HMI could be asked anything by our plugin or within seconds of it (shim: 20 s after it is loaded, about 31 to 37 s; INFERRED).
- `cic car install --dry-run` on the car (READ-ONLY): Plugins tree 9 files, nothing of ours on the unit, telnet and FTP answer, the owner's ssh key is accepted. Installer id 2c2b4d6b7aad passed its rehearsal 48/48 (P4 for that id).

## 2026-12-22, 21:47:49, car: HmiMain frozen (gate G1; P2 c, P3)

- Owner present, go-ahead given. `slay -h HmiMain` over telnet; `cic car rescue --check` was logged in meanwhile. Nothing written, nothing else sent.
- **The CIC restarts by itself after an HMI freeze (PROVEN-HW, one run):** the session went away about 103 s after the freeze (Mac clock and the unit's running time; the emulator's model says 60 to 90 s). The owner confirms the restart.
- **Telnet keeps working while the HMI is frozen (PROVEN-HW, one run):** the logged-in shell answered every half second until the restart.
- **Login after that restart (PROVEN-HW):** 41.1 s after the unit went away, at running time 35.2 s.
- P2 (a), (b), (c) are done. The CIC does not answer pings. No `sloginfo` was captured (the command did not run from the tool).

## 2026-12-22, 21:55 to 22:15, car: first install of the app platform (gates G2, G2b)

- **Installed by the owner with `cic car install` (PROVEN-HW):** installer id 2c2b4d6b7aad; P1 and REMOTE_HMI checked on the unit; EFS_RO writable for 358 ms; 3 files byte-identical; VERIFY PASS. Entry in `CIC-CHANGES.md`.
- **The car boots with the plugin, twice (PROVEN-HW):** HMI up, the supervisor started 53 s after the start of the unit (first boot), the status app opens and draws its screen, no new HMI core file.
- **The CIC took another address on the first boot (PROVEN-HW):** 169.254.124.89 instead of 169.254.199.99, so sshd waited and our tools found nothing. A loop on the Mac was calling 169.254.199.99 during that boot; the next boot without it got 169.254.199.99 and ssh came up. The car's `nfm-autoip.so` probes its start address and takes another one on a conflict (strings in the binary); that our calls looked like a conflict to it is INFERRED. Calls to the address during a start must be avoided: `rescue.py` makes them too, and its login worked in both measured restarts.
- The status app fills the system log: each of its show calls (2 per second) logs several lines.

## 2026-12-22, about 22:13 to 22:30, car: first apps, Android Auto runs

- `cic car install example` and `aa` over ssh: both appear in the menu without a restart (PROVEN-HW, owner). CD, MENU and the 1 to 8 buttons take the screen back from our apps (PROVEN-HW, owner; the buttons' preview bar is not visible over an app).
- **Android Auto shows the phone's picture on the car (PROVEN-HW):** `dsp_patch` = on, patched image of variant C1A accepted, DSP restart 1.06 s; Open to first frame 7.2 s; 800x480, 28 to 30 frames per second over 50 s, no frame dropped. Video route and capture state put back on leaving.
- One earlier attempt ended after `version 1.7 OK`, the next two with no answer from the phone. The owner's phone was set to charge only on USB; it worked after Android Auto was chosen on the phone. That this was the cause is INFERRED (Logging was off).
- **Not tested yet: the rear-view camera with Android Auto open and after it, with the patched DSP image.**

## 2026-12-22, about 23:20 to 23:50, car: Android Auto with the newer phone connection

- libcicaa dea2e07 (without its io-usb restart, session thread priority 10): steady 25 pictures per second, no drop in 60 s (PROVEN-HW, log). The knob responds faster than before, not yet as fast as in other cars (owner).
- A loose cable: the phone came back as a plain phone (04e8:6860) after it had been asked once, and libcicaa waited 30 s for nothing (PROVEN-HW, log). Fixed by `usb-reconnect.patch`; in the emulator a new session starts 5 to 8 s after the cable is back.
- Back from MENU: picture after about 1 s, then a pause of 3.8 s in cicaalive ("fresh start", its drain ran into the time limit) (PROVEN-HW, log). Fixed: cicaalive goes on in the background for up to 2 minutes, and the pause is at most 1 s.
- Speech over USB (a read-out message) is silent (owner). Pinned.

## 2026-12-23, 00:17 and 00:19, car: which picture formats the graphics chip copies into our window (`archive/bench/yuvprobe.c`)

Run from RAM, owner present; 1280x480, each figure includes the flip (15 to 16 ms alone).

| Source | Result (PROVEN-HW, one run) |
|---|---|
| 32-bit RGB in graphics memory (zone 2) | **17.4 ms, 57 per second** |
| 32-bit RGB in main memory (Doom's way) | 87 to 97 ms, 10 to 11 per second |
| 16-bit 565 / 1555 in graphics memory | 1.46 / 1.57 s: converted in software, unusable into our 32-bit window |
| UYVY (0x1002110), `gf_surface_create` with flags 0x15 | refused, rc 7 (no 2D functions for it, as upstream notes) |

- Surfaces in graphics memory need `gf_dev_select_zone(dev, 2)` first; without it 32-bit RGB is refused (rc 2).
- For the c64avc decoder this leaves: 32-bit RGB (2.46 MB per picture; at the 35 MB/s upstream gives for the DSP about 14 full pictures per second, INFERRED), or a 16-bit window, if the layermanager can make one (UNTESTED).
- The TI C6000 7.4.24 compiler works here and builds the decoder for image 2363004 (`var/ti-cgt`, not in the repo). The decoder has not run anywhere yet.

## 2026-12-23, 00:24, car: a 16-bit window (`archive/bench/win16probe.c`)

- The 4th argument of `lmgrRegisterDisplayable` is a set of flags. The layermanager's colour format function (0x8054f18) returns ARGB1555 (0x1710) for bit 6 (0x40), 32-bit (0x1420) for bit 7 (0x80), else the chip's default, 32-bit on Carmine (PROVEN, disassembly; the emulator and the car both then hand out surfaces of format 0x1510, 2560 bytes per row).
- **ARGB1555 in graphics memory into that window: 16.8 ms per picture with the flip, 59.5 per second at 1280x480 (PROVEN-HW, one run).** 565 into it: 1.6 s, software.
- So a decoder that writes ARGB1555 over PCI (1.23 MB per picture, half of 32-bit) can be shown in our own window, behind the same camera check as every app. At upstream's 35 MB/s that is about 28 full pictures per second (INFERRED).
- `wdijahah/bmw-cic-mmi` (0c9c3b1) holds the same decoder without CAVLC, which Android Auto's stream uses; the copy in `bmw-cic-androidauto` dea2e07 has it.

## 2026-12-23, 01:23, car: Android Auto in HD mode runs; its colours

- HD mode (1280x480, c64avc on the video DSP, our 16-bit window) runs with a phone: fast, no lag in picture or input (user, on the display). About 25 pictures per second shown, 49 of 6018 late in one session (naad's log). The user reports wrong colours on the display; no photo or description yet.
- The stream is BT.709 limited range (cicaalive's log). One picture buffer the DSP wrote, read from graphics memory (`archive/bench/hdshot.c`, read-only): the colours look right (icons with known colours: red, green, blue, yellow), bit 15 set in every pixel (PROVEN-HW, one picture).
- The same picture copied into the 16-bit window and read back (`archive/bench/win16copy.c`): 0 of 614400 pixels differ. A surface asked for as 0x1710 is reported as 0x1510, the window's format (PROVEN-HW, one run).
- So the fault, if it is one of wrong values, is after the window's memory (how the display reads the layer), or what is seen is the limit of 5 bits per colour with the 2x2 pattern (both UNTESTED).
- Limit of the colour bar test of 00:24: its bars use only full or zero channels, and the last ones on the screen were the 565 ones. It does not show that shades in between are right.

### 2026-12-23, 01:30: cause of the HD colours

- User, on the display: like gamma at its highest, and like Doom once, which was mostly red. The display reads 32-bit words as RGBA (PROVEN-HW, Doom), and the HD picture had the alpha bit first (ARGB1555). Read as RGBA5551, every colour moves by one bit and red is always at least half: a simulation of the captured picture is bright and red (INFERRED that the 16-bit window is read that way; not yet confirmed on the display).
- Blending is not the cause: the layermanager switches it off for a window registered without flag 2 at full opacity (PROVEN, disassembly 0x8052520).
- Changed: the decoder writes RGBA5551 (1600 test pictures on the Mac: fast code equals the definition, error at most 11 of 255). UNTESTED on the car.

### 2026-12-23, later: HD colours confirmed

- With the RGBA5551 decoder installed, the user reports perfect colours and HD quality on the car's display (PROVEN-HW, seen by the user). So the display reads a 16-bit window as R 15..11, G 10..6, B 5..1, A 0, the same order as its 32-bit words, whatever the graphics library calls the format (0x1710 / 0x1510).
- Still open in HD mode: the rear-view camera's priority (UNTESTED).

### 2026-12-23, 01:45: HD and the rear-view camera; slow starts

- Rear-view camera with HD on: it takes the screen and AA comes back after it (PROVEN-HW, user and naad's log, two times). The PDC page without the camera is not a trigger, wanted that way (user).
- Start of AA (logs): apps ready about 52 s after the CIC's start; first picture 7 s after Open in the one logged cold start with HD, 32 s after an update of the app. In the 32 s the phone was stuck in the old session: 8 s after an AOA restart that changed nothing, 12 s of the old session's frames, then the USB reset, picture 9 s later (PROVEN-HW, cicaa.log).
- Changed, UNTESTED on the car: the USB reset after 2 s of old frames (`car/apps/aa/stale-session.patch`); `start=boot` in the app's app.conf, so the user can have it started at boot (off after an install, CLAUDE.md G2b condition 6). With autoconnect = on the phone then connects without an Open.

### 2026-12-23, 02:15: "opens AA and any press exits" (car logs)

- After Exit in Android Auto the phone sends nothing; libcicaa ended the session after 60 s of that without telling the phone. The phone then refused 27 of 27 new sessions (no answer to the TLS hello, or none at all, and no frames of the old session, so the USB reset that waits for such frames never ran). The AOA restart with its 8 s wait: 0 of 28; the USB reset: 1 of 1 (PROVEN-HW, cicaa.log).
- naad counted pictures over all sessions, so the dead one read as "connected", and "the phone wants to leave" was set again at every Open: the next key left the page (PROVEN, log and code).
- Changed, UNTESTED on the car: a ping every 10 s while the phone is quiet, a goodbye when the session ends for silence, a USB reset at once when the phone is still an accessory at the start (`car/apps/aa/session-recovery.patch`, replaces stale-session.patch); naad counts per session and takes Exit once per press.

### 2026-12-23, 02:12: reconnect works; the video chip stuck (car logs)

- The USB reset of a phone left in an old session works: seen at 1.1 s, reset, session active at 9.9 s, first picture from the phone 11.3 s after naad's start (PROVEN-HW, one run). Setting `hd` of the old version reads as Full.
- The picture: the video chip took 5 pictures, then returned no buffer for 10 s; cicaalive restarted it once inside its own process and sent Start 1 ms later; from then on no Start was answered (4 attempts in 60 s), "Audio output underflow" lines only. Why it stopped is unknown. The same state is in upstream's open pull request 167.
- A healthy chip answers Start in 0.03 to 0.14 s (3 of 3), a stuck one never (PROVEN-HW, cicaalive.log).
- Changed, UNTESTED on the car: no answer within 2 s ends cicaalive with status 3; naad restarts the chip after every failed end and before its first use by a new naad (`dspload_hd reboot`, the command upstream's plugin uses for this), at most three failures in a row, then a pause of 30 s.

### 2026-12-23, later: the stuck video chip recovered

- With the chip still stuck and no restart of the CIC, the new version was installed over ssh and Android Auto opened: the picture came back by itself (PROVEN-HW, seen by the user, one time).

### 2026-12-23, 02:35, emulator with the car's coding: the platform 1.1.0 (branch platform-16-apps)

- RHMI property 22 on a plugin page's button makes it storable on a favourite button (PROVEN-EMU: held on "Example", the bar shows "3 Example", a press from the main menu opens the app; two apps change places by their favourites; a press on the open Apps list acts as a normal press).
- WANT_LEAVE without a key press leaves the page within about a second (PROVEN-EMU).
- Favourites are gone after the emulator's reset, the HMI's own ("Telephone") as well: whether ours survives a restart is UNTESTED until the car.
- Two builds of the shim are byte-identical (PROVEN, same Mac, same container).

### 2026-12-23, 02:46, emulator: the short installer test

- `cic test installer` cut to what a flash write can break, two units at the same time: 28 of 28 in 233 s (before: 48 checks, 830 s) for installer id 699484467a14 (platform 1.1.0), recorded in `car/installer/tested.txt` (PROVEN-EMU).

### 2026-12-23, 03:20, emulator: `cic car install` updates the platform in one go

- From the version the car has (716b4f9, shared memory layout 2) with Android Auto and Example to 1.1.0: UPDATE and POWER typed once, two flash windows (257 and about 330 ms, both ALLOWED by the guard), about 100 s, one restart. After it: the supervisor runs, slots kept in etc/slots, Android Auto's changed setting and its "Starts at boot" kept, Android Auto started in the background (PROVEN-EMU, second run).
- First run: the kill switch, deleted over FTP after the last sync, was back after a restart within seconds, and nothing started. Now deleted before install.sh, whose sync writes it; the clean-up of the uploaded apps is followed by a sync of its own.

### 2026-12-23, 03:20, car: platform 1.1.0 runs; the screen mode Normal restarted the unit

- Platform 1.1.0 installed as an update, one restart: supervisor, sshd, three apps declared, Android Auto started at boot and connected in the background; Exit leaves by itself (PROVEN-HW, logs).
- **Android Auto with Screen = Normal and the CIC's split screen on: the HMI crashed and the unit restarted (PROVEN-HW, user).** naad's log: window 840x480 (840 px, stride 1728) opened beside displayable 256; 58 pictures in the next 10 s (about 6 per second, before 15 to 20), a log line 1.6 s late, then nothing. With the split screen on, CicHighEceUsaSecond has 440x480 displayables of its own (513, 544: sloginfo of the next boot); our show of {301, 256} every 500 ms replaced the HMI's set. Which of it was the trigger is not known: the system log of that boot is gone.
- Removed: the mode Normal and every window that is not the whole screen alone. Centred, Left and Right are drawn inside the full-screen window that Full uses (UNTESTED on the car).
- For any later attempt: the visible set of the HMI is not ours to replace while its split screen is on; try nothing beside the HMI's windows on the car before it ran in the emulator with the car's coding and the split screen on.
- Then (user's decision): Android Auto has one picture, the whole screen (what was Full); the Screen setting and the modes Centred, Left and Right are gone.
- The phone's UI and the window now have the size the display reports (at most the decoder's 1280x480), not fixed numbers (UNTESTED on any screen but 1280x480, and that one not run yet with this version). Installer id d1407ee7d9ad: 28 of 28 in 235 s (PROVEN-EMU).

### 2026-12-23, emulator: the head-up display app (`car/apps/hud`, `docs/hud.md`)

- `cic test hud` 35 of 35 (PROVEN-EMU; the gateway is a stand-in, the car's display is not covered): sources appear by themselves, one is shown at a time, BMW's guidance wins, killing, switching off and the kill switch leave the connection up, "Disconnect" restarts the CIC, the camera has priority.
- `naad` died of a SIGBUS when it touched `/cicaa_nav` between its creation and its sizing by libcicaa; now it checks the size first (PROVEN-EMU, the same moment with the old and the new program).
- UNTESTED: a real phone asked for its directions, and everything on the car.

### 2026-12-23, emulator and static: sound, voice button, microphone and calls for native Android Auto (`AA-INTEGRATION.md`)

- An audio connection of the CIC can only be asked for on HmiMain's ProcUnit thread. A shim addition that called the connection master's factory from the shim's tick killed HmiMain at every boot of the emulator (PROVEN-EMU); `create()` and `start()` run on thread 4, the boot hook, the tick and the page handlers on others (PROVEN-EMU). The addition is not in the tree; the shim is byte-identical to `main`.
- The addresses upstream uses for the connection master and the voice button exist in this car's HmiMain as its profile says, and its voice-button pattern matches the handler at `0x08ba10c8` (PROVEN, static).
- Correction to `car/platform/README.md` and `shim.cpp`, which call the thread of the shim's handlers and closures "the HMI thread": it is the plugin framework's dispatcher (several threads), not the thread HmiMain's services belong to.
- Built without a flash write, UNTESTED with a phone: `calls` (the phone reports its calls; AA asks to come back after the HMI's call page), `voice_bt` and `phone_mic` (speech output / microphone left out of what the phone is offered), `assist_hold` (the controller held = the assistant; PROVEN-EMU for the key handling).
- `var/images/mycar-apps.ifs` and `cic-apps.ifs` predate the 16-slot shim; `cic test aa-conf` and `aa-ui` still expect the removed Screen setting.

### 2026-12-23, emulator with the car's coding: the wheel's voice button for an app (branch aa-integration)

- The shim puts its own handler into slot 6 of CPTTButton1's vtable (0x0920d9b0) from its tick, once an app on screen asks for the button, and only when the slot and the three functions are the analysed ones. HmiMain keeps running; `15:02 0x512` pressed three times over the running app: counted three times by the app; pressed in the main menu afterwards: passed to the car's handler, the app's count unchanged; 0 resets (PROVEN-EMU). No ProcUnit call and nothing at boot is needed for this. That BMW's voice control stays quiet is INFERRED (its listeners are not called; the emulator has no speech system).
- Correction to `AA-INTEGRATION.md`: the voice button does not need code on HmiMain's ProcUnit thread or in create()/start(). Issue #144's silent navigation voice is a Korean unit; upstream's source says Asian units have no connection 0x58.
- The voice button is `15:02 0x512` (PTTButton1), 0x513 is the special function button (static names).
- The HMI's call screen on the centre display is run by `CPhoneCallController` (`onCallState` 0x08508000), not by the CIC* controllers, which belong to the instrument cluster (static).
- Emulator: `cic ctl button voice|phone|fav1..fav8`.

### 2026-12-23, emulator with the car's coding and a real phone: HD picture in the window, a whole call inside Android Auto (branch aa-integration)

- HD Android Auto shows in the emulator window, 24 pictures a second, right colours (PROVEN-EMU). It was the emulator, not the decoder patch: the display driver did not list the 16-bit format, and the emulated video chip had no clock block and missed pictures followed by filler (QEMU patch 0038, `devg-qsm501.c`, `fakes/dspipc`).
- Phone status, channel 8 (PROVEN-EMU, one phone): 4 when it rings, 1 when answered, 0 (empty list) at the end; a call that is not answered goes 4 -> 0.
- The call was answered and ended with the controller on Android Auto's own panel; key 23 was sent 0.3 s before state 1 and 4.6 s before state 0. AA kept the screen and the focus. The emulated car has no Bluetooth phone, so the HMI's call screen was not part of this test.
- During the call the phone opened neither the microphone nor a sound channel over USB. INFERRED: the call's sound goes over Bluetooth hands-free, so the car must keep the call itself; only its call screen may be held back.

### 2026-12-23, emulator with the car's coding: BMW's call screens held back while an app is on screen (branch aa-integration)

- The phone module (Combox) is FBlock 0x50, instance 2. Call state = function 0x253: two bytes of position, then per call (4) a state byte (0 none, 1 ringing, 2 active) and a second byte. `50 02 253` status with state 1 opens the HMI's popup "Incoming call", 2 its page "Active calls" (PROVEN-EMU). Other functions, from the class's init code (static): 0x251 hang up, 0x255 accept, 0x254 duration, 0x25a call info, 0x700 connection status.
- Both screens take the focus from the running app, as in the car. Popup: container 19155, opened through the popup manager 0x089622bc; page: 0x201 through 0x0896d09c.
- The shim (HMI_CALLS) holds both back while an app that asks for it is on screen. PROVEN-EMU: Example, four calls in a row, and Android Auto with a real phone connected and a fake call: focus and screen kept, no restart; MENU leaves the app while it rings; without an app on screen the car's popup and page open as before.
- **A first version answered every question about pages during a call and HmiMain died (watchdog reset, emulator).** Another answered every check of the popup's id and kept a part of the HMI in a loop. Now only the two places that open something get the other answer; both have a path for "no".
- UNTESTED: the car; that the wheel's telephone button and the cluster behave as before; a call on a second phone that is not the Android Auto phone (its screens are held back too while AA is on screen).
- fake-mtp dropped queue lines over 1024 characters (one message, the FM station list 40.01 0xC02): fixed.

### 2026-12-23, emulator with the car's coding: both wheel buttons and calls in one test (`cic test wheel`)

- 9 of 9 (PROVEN-EMU): the voice button goes to the app on screen; the phone button (`15:02 0x400`) still reaches the HMI's own `onTelephoneButtonPressed`; calls in states 1 to 6 take the screen from the app in none; without an app BMW's popup opens.
- Correction: the wheel's phone button does not start or, as far as known, answer a call: on the car it opens the contacts or the last calls in the instrument cluster, and the call starts from there with the wheel's knob (user). What it does while a call rings is UNTESTED on the car.
- Not provable here: answering with BMW's own controls. With no app on screen the HMI sends no accept (0x255) either, neither from the phone button nor from the popup's Accept: the emulated phone module is only its call state.
- The microphone and voice connections do not have to be asked for at the start of the HMI. The handler of the voice button already runs our code on the HMI's own thread at the press (INFERRED to be the right thread for the request; to be tried in the emulator).

### 2026-12-23, emulator with the car's coding: the microphone connection from the wheel's voice button (branch aa-integration)

- **The connection 0x2E is asked for, granted and given back by HmiMain for an app, without a crash (PROVEN-EMU, `cic test wheel` 14 of 14).** The handler of the voice button runs on the HMI's own thread: there the shim notes the processing unit (`CurrentPU`; its queue is at +0x3c8, as upstream found) and calls the connection master's proxy at once; later requests go into that queue. Nothing of it runs at the start of the HMI. On the bus: `03.00 0x053 op 6 F0 xx 00 2E`, the format of the car's recording. Given back when the app leaves the screen, no longer wants it, or is killed.
- The queue refuses a job without an owner (second argument 0). A proxy whose device is not available answers 0 and sends nothing.
- The HMI treats a MOST device as available only when the NetworkMaster's central registry (02.00 0xA01) lists it. The emulator's list had neither the ConnectionMaster (03.00) nor the phone module (50.02): added. Corrects the entry above ("the HMI sends no accept here either"): with the phone module listed it does.
- **The wheel's phone button answers a ringing call (0x255) and ends a call (0x251), also while the shim holds BMW's call pages back (PROVEN-EMU).** When there is no call it opens the lists in the cluster (user, car).
- Android Auto (naad) asks for 0x2E while the phone listens and 0x58 while it speaks, from libcicaa's own state; UNTESTED with a phone so far. The emulator has sound devices for it: `fakes/asound` (a microphone that speaks a recorded question while 0x2E is held, a speaker recorded while 0x58 is held).
- UNTESTED on the car: whether the microphone reaches FACBMIC under 0x2E, whether FABNavi is heard under 0x58 (issue #144 is a Korean unit).

### 2026-12-23, emulator and a real phone: Android Auto's microphone and voice over the car's connections (branch aa-integration)

- PROVEN-EMU with one phone: wheel's voice button -> key 84 -> the assistant opens and pauses the music -> the phone opens the car's microphone (channel 7) -> 0x2E granted -> 307 and 319 sound blocks sent in about 10 s, all acknowledged, the recorded question in them at a normal level -> the phone's tones on channel 5 -> 0x58 granted -> 22528 bytes played to FABNavi, no errors -> both connections given back. No restart of the HMI.
- NOT SHOWN: an answer of the assistant. It listened and gave up both times. First recording: over its listening tone. Second: a fast synthetic voice in digital silence (INFERRED as the reason). Runs after that do not count: the Mac was in Low Power Mode and the emulated unit far too slow (14 blocks in 7 s).
- 0x58 was granted 1.7 to 2.3 s after the phone began to speak: the shim looks once a second. The app holds the sound until then.

### 2026-12-23, emulator and a real phone: the assistant answers through the car's microphone and voice output (branch aa-integration)

- PROVEN-EMU, one phone, normal speed: voice button -> microphone granted -> a recorded question with some background noise, 1.8 s after the grant -> the phone closes the microphone by itself 5.1 s after opening it -> 3.5 s of speech -> all of it on FABNavi under 0x58 (135168 bytes, no errors) -> both connections given back, music goes on. The two earlier silences came from the recordings (over the tone; synthetic in digital silence).
- 0x58 granted 2.0 s after the phone's first tone and just before the answer began; nothing of the sound was lost.

### 2026-12-23, car (user present, engine running) and emulator: the engine read over the OBD cable; the Car app (`car/apps/car`, `docs/car-data.md`)

- The CIC's diagnosis service (`*.10200`) answers the Mac on the OBD Ethernet: hello after 10 ms, registry with 06/FA but not 06/F7; requests as tester FA are answered, F7 is silent (PROVEN-HW).
- Engine 12: `22 F1 50` = index 0F1090. The temporary list (`2C 03` / `2C 01` F303, F302) works: 12 rounds of eight values a second, about 40 ms per answer (PROVEN-HW).
- Idle: 745 to 754 rpm, manifold about 310 hPa. Battery: 460A always 0; 586A (battery sensor) 14.0 V, 460C 13.8, 5815 13.8, 58A6 14.3, 583C 13.9, 4A10 13.1 (PROVEN-HW).
- `cic run --shadow car --enable-apps`: the app in the emulator read the real engine for eight minutes, 34653 values, 639 to 4307 rpm, no write service asked for (PROVEN-HW for the reading; the app itself ran in the emulator). The first call was not answered for 8 s, the next one was; why is unknown.
- Android Auto's directions with a real phone, emulator: arrow and text on the stand-in display; gone when navigation is cancelled and 0.1 s after unplugging; the first source in the user's order gets the display (PROVEN-EMU).
- The rev band: a new picture takes about 1.6 s with the pause of 0.12 s between commands (PROVEN-EMU). Colours other than number 4 are UNTESTED: hudlink sends 4 for all.
- UNTESTED: the Car app and the hud app on the CIC itself, the fault reading on the car, the tab and start-up fixes of the app against the car.

### 2026-12-24, car: the hud app and the Car app run on the CIC (user's report)

- Both work (PROVEN-HW, seen by the user). The rev band was far behind the instrument cluster and the Car app's own page, and every shape was white: 120 ms between commands, and colour number 4 for all, as written before.
- Answer on branch hud-speed, UNTESTED on the car: speed and colour numbers set on the dashboard; the number first; growing shapes painted over the picture on show. Whether the display takes a shape added to the picture on show without flicker is unknown (BMW draws only into the hidden one).
- Colour numbers 0 to 255 shown on the car's display with `hudsend`, over a second connection next to `hudlink`: every command accepted, no restart of the CIC. 2, 5, 6, 11 are orange, 3 and 8 red, 13 a dim greyish green, 9 and 10 not visible, all others white; with the headlight switch changed white and orange become amber, 3, 8 and 13 reddish brown, 7 stays white (PROVEN-HW, owner's photos and words; table in `docs/hud.md`). New first values: orange 2, red 3, green 7 (no green exists).
- Full colour: Second's code sends junction views as 32-bit RGBA pictures (0xC05), and this car's dumps have that path on (display kind 3, junction view coded). Static, nothing sent: `HUD.md`, "Full-colour pictures". Then tried on the car the same night: accepted by the gateway, nothing drawn (owner: text only), no restart.
- **BMW's menu on the HUD takes lists from our own program (PROVEN-HW, owner):** three status messages of block CA to the group address 0x03C8, through the gateway, no code in HmiMain, no restart. The kind chooses icon and colour (yellow, blue-green for the phone, grey for voice). The wheel's turn (`15:02 0xC30`) and press (`0xC31`) are readable; HmiMain acts on them too. `HUD.md`, car test about 03:03.
- **Speed (PROVEN-HW, owner):** the Car app's rev band with simulated values at 24 ms between commands: smooth, nothing refused. The hud app now starts at that. The gear read from the engine is still UNTESTED on the car.

### 2026-12-24, car: calls stay in Android Auto and the assistant hears the car's microphone (platform 1.2.0)

- **PROVEN-HW (user, on the car): a call during Android Auto works, and the assistant takes the car's microphone and "works great".** So on this car connection 0x2E, asked for from the voice button's handler, does bring the microphone to FACBMIC, and the HMI runs with the shim's entries in its tables.
- Not reported one by one, so still open for the car: the assistant's answer through FABNavi under 0x58, the wheel's phone button while a call rings, a call on a second phone, navigation prompts before the first press of the voice button.

### 2026-12-24, car, read-only over ssh: the logs of platform 1.2.0, and the cause of the crash of 2026-12-23 03:20

- naad's log (PROVEN-HW): a call ringing, 3.8 s later answered, Android Auto kept the focus for the three minutes until the user left it. The voice button five times in one session: "the phone listens", connection 0x2E granted each time (0.2 s to 0.6 s), given back each time. No line "the phone speaks": the setting "Voice via Bluetooth" is On in the car, so the phone is offered no speech output and speaks over Bluetooth. **0x58 / FABNavi stays UNTESTED on the car.**
- **The crash with the mode Normal and split screen (HmiMain.core, 03:22): HmiMain stopped itself (PROVEN, registers and stack of the core).** Its check `LMGR_ERROR_OK == iRes`, COSQNXGFDraw.cpp line 446, failed while `CPeer::onAnimationTimer` drew: the layermanager refused a drawing call of the HMI. INFERRED: our second window beside the HMI's took what that call needed. Rule for any app: nothing on the screen that can make a layermanager call of the HMI fail; the mode is gone.
- `CicHighEceUsaSecond.ass` of 01:01 (XfcdManager, CHBComponentMux.cpp 338) is BMW's own: the same assertion, thread and program are in the dumps of 2026-12-17, before our first install.

### 2026-12-24, car: the phone's voice through the car's own output (platform 1.2.0)

- **PROVEN-HW (naad's and libcicaa's logs, and heard by the user from the car's speakers): with "Voice via Bluetooth" Off the assistant's two answers and two spoken directions of Google Maps came over USB and were played on FABNavi under connection 0x58**, 133120, 217088, 61440 and 86016 bytes, no write errors, each connection granted and given back. So FABNavi under 0x58 is audible on this car; the silence of upstream's issue #144 is not ours.
- 0x58 came 1.4 s after a direction began and 1.6 to 2.0 s after an answer began; the sound is held until then, nothing is lost. One answer had 9 underruns (a gap of 0.6 s in the writing).
- Still so: before the first press of the voice button after a start, and while Android Auto is not on screen, the voice is silent with this setting Off.
- Correction to the delay above (user: "the answer wasn't late"): the 1.6 to 2.0 s are from the phone's tone after the question, not from the answer. The answers themselves began 0.2 s before and 0.9 s after 0x58 was granted, so they are not late. Only a direction, which comes without a tone before it, starts about 1.4 s late.

### 2026-12-24, car: the first direction after a restart of the CIC is silent (user)

- PROVEN-HW: with "Voice via Bluetooth" Off and the voice button not pressed since the restart, the first spoken direction was not heard. As built: the shim knows the HMI's work queue only from the first press. Switching the car off is not a restart: the CIC went on running for over two hours (boot.log, naad's clock).

### 2026-12-24, emulator: the phone's voice without a press of the button and behind BMW's pages; no wait at the start (platform 1.3.0)

- The HMI calls a container's id function some 300 times a second while an app runs, always on its main unit's thread (PROVEN-EMU, measured). The shim now notes the work queue there, as soon as an app says it needs sound (HMI_SOUND). The type of the thread's object is checked before anything of it is read; on foreign threads the HMI gives none.
- PROVEN-EMU, `cic test wheel` 18 of 18: 0x58 granted without any press since the start, kept and also newly asked for while the app runs behind BMW's pages, given back when done. The microphone stays bound to the screen.
- The wait of 20 s before the supervisor starts is gone (user). Emulator, both side by side: HMI menu after 59 s with and without it, no reset; the supervisor 3.8 s earlier (INFERRED: there the disk is what it waits for). Car: UNTESTED; there it started at about 32 s, 20 of them the wait.
- cicsup starts the apps marked for the start before it asks the others for their settings: on the car that took 1 to 25 s, depending on the disk (cicsup.log).
- Installer test 28 of 28 (id 1cd4cef2ded3).

### 2026-12-24: Android Auto's settings page without the switches of the test phase (user)

- Gone, with their code: "Video chip patch" (always on: no picture without it), "Mic of the phone" and "Hold knob: assistant" (stopgaps; the car's microphone and the wheel's button work), and naad's asking to come back after a call change (BMW's call pages no longer open over it). On from the start: "Stay on in calls", "Wheel voice button".
- PROVEN-EMU, without a phone: six settings on the page; a file with the old keys is read, `dsp_patch` ignored with a line in the log; the chip's program is changed and started at Open. `cic test aa-ui` and `aa-conf` still expect settings that are gone (since 2026-12-23): to be rewritten.

### 2026-12-26: coding read in the CLI; coding lives in EEPROM, not flash (two doc corrections)

- **`cic car coding read`** reads the live `/dev/eeprom/Coding/Cod_Master/*` over FTP (class READ-ONLY) and decodes it by feature name (`emulator/cic/coding.py` + `car.read_coding`); `--vs DIR` diffs, `--save DIR` captures. PROVEN-EMU: `cic test coding` 6/6 against a booted `mycar` unit; byte-exact vs `private/captures/car-20261222/coding`. The decode matches the car's own `remote_hmi()` byte-19 read.
- **Correction (PROVEN):** coding is **not** in any flash partition. A byte search of all eight `flash-20261215` images finds no `Cod_Master` coding in `fs0p1`/`fs0p5` or any other; the store is EEPROM behind the IOC, served by `vdev-eeprom` at `/dev/eeprom` (coding-review §2). CLAUDE.md H3/§4 corrected (revision 2026-12-26). `fs0p1` = EQ presets, `fs0p5` = FSC certs + persistency.
- **Correction (PROVEN):** `codingtool` is a **direct EEPROM writer** (imports `open`/`write`/`devctl`/`ConnectAttach`/`MsgSend`; no `socket`/`connect`; writes `/dev/eeprom/Coding/{Cod_Master/*,Signature}`), not the network client `CIC-VEHICLE-NETWORK-REVIEW.md` §G.3 inferred. Correction appended there.
- **Write path (research, `docs/research/CODING-WRITE-PATH.md`):** HmiMain reads only the six Cod_Master files at boot and never `Signature`/`CPS` (PROVEN-EMU), so bad coding degrades the HMI but does not stop `HMIReady` (telnet stays reachable to write bytes back); the real persistent risk is corrupting the EEPROM store during the write/flush. **Load-bearing OPEN question:** does `vdev-eeprom` re-validate the signature on a direct `Cod_Master` write, or accept raw bytes? Closes with SH4 disassembly (Ghidra) of `codingtool`/`vdev-eeprom`, or a gated emulator/car write-back test.
- **Next (in progress):** teach `emulator/guest/fakes/eeprom/fake-eeprom.c` to apply writes (same length) + model a `devctl` flush that persists to the backing files, so a full `read → set → write → reboot → read` loop can be rehearsed with no car risk before any `cic car coding write` is designed (that write stays gated, user-present; connect.py's guard refuses `/dev/eeprom` writes today).

### 2026-12-27, emulator: coding can be set, saved, and is there after a restart

- **PROVEN-EMU, `cic test coding-set` 22 of 22:** `cic car coding set COUNTRY=ece --target emu:NAME` changes that one feature and saves it; after quitting the emulator and starting the unit again it is still set, the HMI reads it and draws its menu, no reset. A field written without the save is gone after the restart. A changed profile coding replaces what was set on the unit. How: `CODING-WRITE-PATH.md` §6.
- The fake first took every unknown devctl as the save. `isatty()` sends one (`0x318`) on every open, so FTP writes saved themselves by accident; now only the flush command saves.
- Correction to 2026-12-26: an emulator test cannot answer whether the car's `vdev-eeprom` checks the signature, because our fake accepts everything. That needs the disassembly, or one gated write on the car. The car's flush command is UNTESTED too.

### 2026-12-27 (later): the car's `codingtool` cannot write; one writer of ours for emulator and car

- **Correction (PROVEN, disassembly and a run in the emulator):** `codingtool set` always ends in "Writing of Coding Values not allowed" and writes nothing. It only reads. This replaces "direct EEPROM writer" of 2026-12-26.
- **PROVEN (disassembly):** the car's `vdev-eeprom` (in the boot IFS of `fs0p2`) checks no signature and stores a byte before `write()` returns. There is no flush: `0xc0050504` is "Invalidate Cache". This replaces the "save" of the entry above; the fake now behaves like the car's server and `eeprom-flush` is gone.
- **PROVEN-EMU:** `car/coding/codewrite` is the one writer behind `cic car coding set` and the interactive `cic car coding`. `cic test coding-set` 25 of 25 (saved over a restart, 81 features in one run and back, `codingtool get` agrees), `coding-ui` 22 of 22.
- The 402 settings our model names "-" are all `AKTIV` in `codingtool`'s table. 13 features are longer than one byte: shown by their length, not settable.
- **UNTESTED:** any coding write on the car.
- **PROVEN (disassembly):** the main process (`CicHighEceUsaRoot`/`Second`, one program) never reads `Coding/Signature` or `CPS`; a stale signature cannot make it act at a start of the unit.
- Every coding command needs `--target car` or `--target emu:NAME`; there is no default (user).
- **Gate G3 (user, 2026-12-27):** coding may be written on the car with `cic car coding`; the code no longer treats the car differently, except that the user confirms at a terminal and the change is noted in `CIC-CHANGES.md`.
- 14 more features of the six files, known to `codingtool` and not to HmiMain (`firmware/tools/cafd/params-codingtool.json`), are read and set too: 642 in all. With them every bit of the car's six files has a name or is marked unused. Whether changing one shows on the screen is UNTESTED.
- **Other control units (open, later at the car):** their coding is not in the CIC. First step: a read-only scan through the gateway that lists the units and backs up their coding. Names of their options: none yet, the CAFD files of PSdZ are encrypted.

## Wi-Fi and Bluetooth on a USB stick, own drivers (2026-12-30 and 31; branch `wifi`)

- **PROVEN-HW (2026-12-31, gate G4, by hand, user present):** our module `devn-cicnet.so` loads into the car's running `io-net` next to BMW's drivers and `lsm-ipfilter-v4.so`; `io-net`, `io-usb` and HmiMain stay the same processes; after a restart nothing of it is left.
- **PROVEN-HW:** `cicwlan` drives the RTL8821CU stick at the glovebox USB port (the CIC's own port): radio ready after 3.8 s, a phone joined, 3.7 to 5.8 Mbit/s down, 4.9 and 5.1 up, back by itself after unplugging. The processor is the limit; cicwlan takes up to 48 % of it at full speed.
- **PROVEN-EMU with the real stick and a real phone:** the stick's chip encrypts and decrypts the frames instead of the processor: 5700 of 5700 received frames opened by it. With a wrong key in the chip, 191 frames of the phone: none passed as good, all marked forged. Wireless Android Auto runs that way too: 8584 of 8584 frames in 2 minutes. The gain in the car is UNTESTED.
- **PROVEN-EMU with a real phone:** pairing, reconnecting after a restart, wireless Android Auto, a new app with an old pairing (`car/bluetooth/README.md`).
- **PROVEN-HW (2026-12-31, part B, apps installed, user present; `car/wifi/net/CAR-TEST.md`):** Wi-Fi starts with the CIC by itself; Bluetooth on the stick; wireless Android Auto at 20 to 24 pictures a second, as by cable; a call through the Combox goes on while Android Auto ends and comes back wirelessly.
- **PROVEN-HW:** the assistant's voice broke up in a long answer (28 underruns). **PROVEN-EMU with the car's own `io-audio`:** the cause is `SND_PCM_START_DATA` in libcicaa's player, not the Wi-Fi (the sound was at most 0.2 s late, 0.35 s were in reserve). Started by us with a reserve in the device: 0 underruns in 40 s, against 816. **UNTESTED in the car.**
- **UNTESTED in the car:** Bluetooth started with the CIC, a long time with everything on, the stick and a cable phone together (needs a hub).
