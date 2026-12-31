# Documentation index — read this first

23 documents, ~9,000 lines, ~370 KB. **Nobody reads this corpus end to end, and
no agent should try.** This index exists so you read one page and then exactly
one document.

**Session start, in this order:**

1. `LEDGER.md` — what is open, what is next, what is done
2. `FINDINGS.md` — if your question is about hardware-proven behaviour
3. the one domain document this index routes you to

**If a document is over 400 lines**, jump by heading instead of reading it:
`CONTENTS.md` lists every section with its line number.

---

## LIVE — changes every session

| doc | lines | what it is | read it when |
|---|---|---|---|
| `LEDGER.md` | 190 | every open item with an ID, status and pointer. Single source of truth for "what is left" | always, first |
| `REVIEW-PACKET.md` | 155 | claim ledger from the 2026-12-15 pass: 29 claims, status, file, verify command, what breaks if wrong | auditing a claim, or briefing a reviewer |
| `INSTALLER-WORKLOG.md` | 212 | the installer's emulator rehearsal log up to phase 5c (run tags, fault runs, design decisions); the current reference is `car/installer/README.md` | tracing why the installer is the way it is |
| `INSTALLER-PROPOSED-GATE.md` | 71 | the proposal that became gate G2b in CLAUDE.md (2026-12-20) | the reasoning behind G2b |

## PROVEN ON HARDWARE — the authoritative record

| doc | lines | what it is | read it when |
|---|---|---|---|
| `FINDINGS.md` | 297 | what was actually observed on the car: access, dumps, toolchain, display overlay + failure mode, knob/pad decode | you need a fact we measured, not derived |
| `DISPLAY-PERFORMANCE.md` | 173 | measured cost of every display/graphics operation (lmgr + Carmine gf), what is GPU vs software, fps ceilings by region size, guidance for future apps, Doom stress-test record | you plan anything that draws on the screen |

Rule: **static analysis does not belong here.** If it was not run on the unit with
a logged test, it goes in a domain document, labelled.

## REVERSE-ENGINEERING REFERENCE — the unit's own code and data

| doc | lines | what it is | read it when |
|---|---|---|---|
| `HUD.md` | 1000 | head-up display: widget terminal 0x82, cluster lists 0xCA, settings, all car tests. **Start with `../hud.md`** (rules, commands, how to draw) | the record behind `../hud.md` |
| `CIC-VEHICLE-NETWORK-REVIEW.md` | 1390 | MOST/FBlock, CAN-via-IOC, cluster/HUD, coding layer | working with the vehicle bus |
| `CODING-WRITE-PATH.md` | 237 | where coding lives (EEPROM behind the IOC, not flash), why `codingtool` cannot write it and how `cic car coding` does, whether a bad coding state is recoverable, the safe write primitive, the fake-eeprom rehearsal plan | writing coding, or judging a coding-change risk |
| `NATIVE-API-RECOVERY.md` | 1031 | the native service-client map: what replaces each HmiMain address; everything refuted | asking "can we do X without HmiMain" |
| `GF-API-PROTOTYPES.md` | 1027 | 40 recovered `gf_vcap`/`gf_layer` prototypes, `lmgrSetOpacity`, the blacklist, 24+4 verified live declarations | calling `libgf` / the layermanager client correctly |
| `VCAP-STRUCT-VALIDATION.md` | 603 | video-capture object layout, source-value mapping, driver analysis | touching video input select |
| `CH4-WIRE-FORMAT.md` | 599 | `/dev/ipc/ioc/ch4` binary framing, three-way confirmed | parsing input |
| `INPUT-OWNERSHIP.md` | 188 | `dev-ipc` carved: 7-code devctl surface, per-client OCB slots, the fan-out loop; whether the HMI can be locked out of input (it cannot) | fighting the HMI for keys (B28) |
| `CIC-DUMP-FORENSIC-REVIEW.md` | 583 | ELF/SONAME inventory, boot chain, build provenance | firmware, partitions, what ships what |
| `BOOT-CHAIN.md` | 239 | power-on to HMI: the boot IFS `.script`, `srv-starter-QNX` + `starter.cfg`'s 50-package table, the app's on-off executor, and what each `/mnt/HBpersistence` boot flag actually does (`NO_HMI_WATCHDOG`, `START_L6ROOT`, `DEVHMI`) | changing a boot-path flag, or asking whether a broken-HMI unit is still reachable |
| `MODEL-NAMESPACE.md` | 492 | vehicle data API: 14 `raDataRequestModel` names, CDS 94 | reading/writing vehicle data |
| `SDL-INTO-LAYERMANAGER.md` | 391 | why SDL's video driver cannot target our surface, and the GLES path that can | rendering decisions |
| `HMIMAIN-VIDEO-PATH.md` | 347 | HmiMain carved and reconstructed: 396 imports, 38,255 call sites | "same mechanism as us, or different" |
| `DSP-PATCH-ANALYSIS.md` | 194 | the three `dvd_dm642.bin` word patches: sites, bit-diffs, codec vs ceiling verdict | deciding whether our video path must reboot the DSP |
| `DSP-WRITER-PLAN.md` | 596 | the `/dev/dspipc/dm642.0/` writer contract: call sequence, command/stream message grammar, the 0x8400 `"MPEG"` packet, 0x840c shared memory, the ≤720 px clip plan, and the offline skeleton `out/dsp/p_dsp` | writing, fixing or judging the DSP video path (B23/B24/A14) |
| `SCREENSHOT-FEASIBILITY.md` | 400 | why `lmgrScreenshot` **cannot** capture the video plane; the devctl family it belongs to; the silent-failure trap | deciding whether a screenshot can prove anything about the plane |
| `SSH-ON-CIC.md` | 378 | whether we can run `sshd` instead of telnet: payload, entropy without `/dev/random`, config traps, risk and rollback | planning the transport for the test bench |
| `BLUETOOTH-COMBUS-ARCHITECTURE.md` | 1004 | BT is external (Combox/MOST); the unwired CSR chip path; Combox detection; what the bus unlocks | Bluetooth, A2DP, telephony, audio routing |
| `COMBOX-MOST.md` | 127 | The Combox on MOST, the MOST over IP port (10200): function blocks, sound connections (which source to which amplifier input), a call step by step, what `:7331` cannot show | Combox, phone, Bluetooth music, MOST names |
| `COMBOX-EMULATION.md` | 215 | the Combox's own programs in our emulator: what runs, how it runs beside the CIC, the MOST driver and network chip we fake, its phone, Bluetooth and speech subsystems, the simulated phone, the MOST messages of pairing and calls, the sound of a call, where the partitions come from | running or faking the Combox |
| `SOUND.md` | 42 | the CIC's sound in the emulator: BMW's own `io-audio` on faked FPGA and DMA hardware, who is heard when, the volume knob and BMW's volume table; what is missing | sound and volume |
| `SYMBOL-USAGE-AUDIT.md` | 120 | who imports what across 453 ELFs — proven-in-production vs available-but-unused | "is this API actually used?" |
| `LIBRARY-INVENTORY.md` | 138 | what the unit already provides; what is worth compiling; header gaps | "do we vendor this?" |

## EXTERNAL SYSTEMS — other people's code, assessed by us

| doc | lines | what it is | read it when |
|---|---|---|---|
| `AA-INTEGRATION.md` | 174 | native AA: sound, voice button, microphone, calls: what upstream does, what this build has, why it needs HmiMain's own thread, what was built instead, the car tests | before any audio or telephone work on native AA |
| `AA-INTEGRATION-BLUEPRINT.md` | 1112 | the AA plugin's load ABI, private surface, transports, build model. **§3 addresses are wrong for our build** | studying the plugin without adopting it |
| `CFW-ASSESSMENT.md` | 502 | third-party plugin framework: what it wraps, flash footprint, honest triage | considering CFW, or "did anyone solve this" |
| `PLUGINAPP-CONNECTOR.md` | 331 | `IPluginAppConnector` dead end, documented so nobody re-treads it | you are about to try the connector |
| `CIC-THIRD-PARTY-ARTIFACTS.md` | 172 | SpoolStreet finds: `cicinput.c`, BMWDoom, `ipc-test`, the HMI watchdog | input codes, SDL/GLES proof, watchdog mechanics |

## TOOLING AND PROCEDURE

| doc | lines | what it is | read it when |
|---|---|---|---|
| `CIC-CONNECT-RUNBOOK.md` | 225 | verified connect/shell/FTP procedure and its gotchas | before touching the car |
| `PROBE-BINARIES.md` | 621 | each probe binary (`p_layers`, `p_vcap`, `p_ch4`, `p_plane`) + `p_guard --state`: invocation, what it proves, what it refuses to do, pass/fail | running a probe |
| `EMULATION-AND-DEV-LOOP.md` | 750 | the QEMU emulator that boots the car's own QNX (`emu/`), plus the host fake harnesses | testing without the car |

## META

| doc | lines | what it is |
|---|---|---|
| `PLAN-VISION.md` | 171 | the original plan/vision document |
| `CONVENTIONS.md` | — | how we document (the rules this index enforces) |
| `CONTENTS.md` | — | generated section index for every document |

---

## Where a fact lives — the ownership table

Before writing anything, find the owner. **Never create a new document for a
fact an existing one already owns.**

| question | owner |
|---|---|
| "Did we observe this on the car?" | `FINDINGS.md` |
| "Can we do X without HmiMain?" | `NATIVE-API-RECOVERY.md` |
| "What is `gf_vcap_set_input_source`'s signature?" | `GF-API-PROTOTYPES.md` |
| "Which source value is DSP642?" | `VCAP-STRUCT-VALIDATION.md` |
| "How do I feed the DSP our own video?" | `DSP-WRITER-PLAN.md` |
| "What does HmiMain actually call?" | `HMIMAIN-VIDEO-PATH.md` |
| "How fast can we draw on the screen? GPU or software?" | `DISPLAY-PERFORMANCE.md` |
| "How do I parse an input frame?" | `CH4-WIRE-FORMAT.md` |
| "Can I stop the HMI acting on input?" | `INPUT-OWNERSHIP.md` |
| "How does Bluetooth work here?" | `BLUETOOTH-COMBUS-ARCHITECTURE.md` |
| "Is this library worth using?" | `LIBRARY-INVENTORY.md` + `SYMBOL-USAGE-AUDIT.md` |
| "What ships on this unit?" | `CIC-DUMP-FORENSIC-REVIEW.md` |
| "MOST / CAN / coding" | `CIC-VEHICLE-NETWORK-REVIEW.md` |
| "How is coding written, and is a bad coding state recoverable?" | `CODING-WRITE-PATH.md` |
| "CAN frames as a third party saw them" | `CIC-THIRD-PARTY-ARTIFACTS.md` §6 |
| "Vehicle data fields" | `MODEL-NAMESPACE.md` |
| "What is left to do?" | `LEDGER.md` |
| "How do I test without the car?" | `EMULATION-AND-DEV-LOOP.md` |
| "How do I run a probe?" | `PROBE-BINARIES.md` |
| "How does the video-plane takeover work (and its guard)?" | `PROBE-BINARIES.md` §6 |

## Machine-readable data (deliberately not in `docs/`)

These sit next to the code that consumes them, so they are not moved:

| file | consumed by |
|---|---|
| `prototypes-recovered.json` | `probes/decl-check.py` |
| `symbol-usage.json` | (evidence for `SYMBOL-USAGE-AUDIT.md`) |
