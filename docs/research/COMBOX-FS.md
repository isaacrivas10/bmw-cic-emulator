# The Combox filesystem dump — what the module is and what it can do

Source: `combox-fs.zip` (uploaded by a third party, 2026-12-24; extracted to scratch only,
not committed). This documents what the **firmware dump proves** about the Combox; nothing
here has been exercised on the car. Evidence labels per CLAUDE.md §8.

## 1. What the dump is (proven)

- QNX on **Renesas SH-4**, Harman **MoCCA** framework — same CPU, OS and framework family as
  the CIC. Our existing SH-4 toolchain (the `sh4qnx` objdump container, the section-header-less
  ELF reader) works on these binaries unchanged.
- Two mounts captured:
  - `fs0p0` — system/boot: `MoCCA/Executables/Startup.cfg`, `proc/boot/*`, drivers.
  - `fs0pB` — the EFS: `bin/`, `lib/`, and the application set under `MoCCA/`.
- The application set (`fs0pB/MoCCA/`):
  - **`BMW_APPL`** (13 MB, ELF SH-4, no section header) — the application layer. Hosts the BMW
    **FBlocks**. This is the file that answers "what can the Combox do".
  - **`BMW_MAIN`** (2.3 MB, stripped) — MoCCA framework core.
  - **`servicebroker`** (28 KB) — MoCCA's IPC/name broker.
- Boot: `fs0p0/scripts/start.sh` runs from `/HBPersistence`, sets up `/tmp/NadStatus` and
  `/tmp/NadOe` for the NAD (embedded modem) control, and launches `/proc/boot/TestMenu`.
- Service surface: `fs0pB/RemoteScript/RemoteScript.sh` is neutralised in this image (only
  `echo RemoteScript is running`). `Version/access.cfg` shows a password-gated service login
  (lockout after 10 tries, 1 h lock, per-major-version activation dates) — i.e. the module has
  a protected remote/service shell, **but it lives on the Combox's own side (MLB/MOST +
  internal net), not on the OBD-ENET we reach the CIC through.** `CSM/transportKey.bin` is key
  material — not read, not reproduced (CLAUDE §7).

## 2. The interaction surface — FBlocks (proven from BMW_APPL strings)

The Combox is the car's **Bluetooth + telephony + data gateway**. The FBlock IDs its debug
logging references, named from our CIC-side dictionary (`archive/analysis/most/functions.tsv`):

| FBlock | Name (CIC dict) | Role in the Combox |
|---|---|---|
| **0x50** | CPxyTelephone (72 fns) | the telephone function block — calls, multiparty, data-call control |
| **0x54** | CPxyBluetooth (27 fns) | pairing, device list, discoverable mode, per-device service enable |
| **0xED** | CPxyPIM (49 fns) | phonebook / contacts / SMS (Personal Information Manager) |
| **0xDE** | CPxyTelematicAssistECall (66 fns) | emergency call / assist with position |
| **0xCD** | CPxyNavigationInfo (7 fns) | position info (consumed from the registry: "MOST FBlock 0xCD in registry") |
| **0x52** | CPxyNavigation (157 fns) | navigation/position related |
| **0xDD** | CPxyDUMM (55 fns) | **not a "dummy" — Data Upload/Download Manager**: HTTP, NGTP, cookies, provisioning (§2a) |
| **0xDC** | (not in CIC dict) | ComMgr/AccessControl: open/close ports, grant access, vehicle auth level, network status (§2a) |
| **0x51** | CPxyGeneralPhoneBook | phonebook block, provided here (§2a) |

To **act on** the Combox you address MOST Set/Get/StartResult telegrams to these FBlock+FktID
pairs — the function IDs are already in `functions.tsv`, and BMW_APPL lets us confirm, per
function, the OpType and payload offline before any live send.

## 3. What can be done — capabilities (proven from strings)

- **Bluetooth**: Secure Simple Pairing (passkey), discoverable mode, central device-list
  storage, per-device `CustomerEnable` per service. **Two phones at once** — "HFP primary" and
  "HFP secondary".
- **Telephony (HFP)**: dial, hang up, hold, resume, swap, **multiparty / conference**, reject,
  call-waiting handling (the `RespMPY*` / `responseMPY_*` state machine).
- **Bluetooth audio**: A2DP streaming (capability-gated), with AuxIn/deck shadow status.
- **PIM**: phonebook/contacts and **SMS** (availability events, `SMSCoded`/`PIMCoded`).
- **Data / internet backhaul**: DUN/PAN, **CSD and GPRS data calls**, either through a paired
  phone (`EstablishDataCallGPRS_Blue` / `_BlueSecondary`) or through the **embedded modem (NAD)**
  with its own SIM (`EstablishDataCallGPRS_NAD`, `EstablishDataCallCSD_NAD`). This is the
  ConnectedDrive / BMW Assist path.
- **TelematicAssist / eCall**: emergency calling with position (FBlock 0xDE).

### Coding gates (proven)
Most features are switched by vehicle coding, checked at runtime: **A2DP**, **HFP secondary**,
**SMS**, **DUN/PAN**, and **NAD** are each individually "enabled by coding" or not
(`...is NOT enabled by coding`, `no HFPSecondary is coded`, `PAN/DUN (coded) = %d/%d`,
`SMSCoded`/`PIMCoded`). SIM provisioning appears too (`P-SIM expired, K-SIM not coded`).
So "what can be done" on a given car is the intersection of the firmware's abilities (above)
and that car's coding.

### Audio role — can Combox firmware improve audio quality? No (proven)

The Combox is a MOST **source**, not the DSP/DAC, and it carries only **two** signals into the
amplifier: **A2DP Bluetooth music** and **HFP phone-call voice**. Tuner, CD, USB/media, aux, nav
prompts and chimes reach the amp by other paths and never pass through the Combox — so its
firmware cannot affect their quality at all. Three findings fix the ceiling:

- **The BT codec is not in this firmware.** `BMW_APPL`, `BMW_MAIN`, `bin/io-audio` and the libs
  contain **no** SBC/AAC/aptX/mSBC/bitpool/AVDTP codec code; the application layer only manages
  profile/connection state (`A2DP connected`, capability, device search, `CodingParameter.A2DP`).
  The actual A2DP decode runs in the **Bluetooth controller chip's own firmware** (not in this
  dump). So AAC/aptX cannot be "added" by editing the app firmware; the BT-music ceiling is the
  chip — SBC on this generation. *(proven absence; chip-side decode inferred.)*
  **Correction 2026-12-29: wrong.** The search did not cover the phone partition (`HBPhone`), which was not in the dump. The SBC decoder is
  software there: `scp` with `libbssservice` (`UseInternalSbcDecoder = YES`), which decodes the stream and plays it through the Combox's own
  `io-audio`. PROVEN-EMU: a song from the simulated phone comes out of it, with no decoder in our chip (`COMBOX-EMULATION.md`). SBC is still the only
  codec found. The conclusions below about sound quality do not depend on where it is decoded, except that this codec *is* in the Combox's software.
- **There is no DSP/EQ engine in the Combox.** `io-audio` is a stock QNX software PCM mixer;
  `lib/deva-ctrl-hb_fpga.so` and `lib/deva-ctrl-hb_siof.so` are hardware I/O drivers (FPGA + SH-4
  SIOF serial-audio port). The only "equalizer" present is a **media-player SQLite table**
  (`CREATE TABLE equalizers … bass … treble`, `settingEqualizerOn/Off`) storing iPod-style EQ
  *preset metadata* — settings data, not signal processing. *(proven.)*
- **Real tone/DSP/DAC is in the amplifier**, downstream on MOST — outside the Combox entirely.

Implication: changing Combox firmware for audio would mean reflashing a second ECU (outside the
safety rules, no rollback) for zero fidelity gain, since neither the codec nor the DSP lives in
the part being edited. The real levers on this car are elsewhere — a wired source (USB/media)
bypasses BT/SBC compression; EQ, speaker config and any Top-HiFi/DSP processing live in the
amplifier's coding/variant, not here.

### Internet for the head unit, and wireless Android Auto — feasibility (2026-12-28)

Two questions that the dump settles.

**Can the Combox be an internet connection for the CIC? In practice, no.** The plumbing exists —
the Combox is a real QNX NAT router (`io-pkt-v4`, `npm-tcpip-v4.so`, `lsm-pf-v4.so`, `pppd`;
`etc/ipnat.conf` `map ppp0 192.168.0.0/8 -> 0/32`; `etc/pf.conf` `carip="160.48.199.0/24"` with
anchors `nat_NAD` / `nat_BT1` / `nat_BT2`), and the CIC shares the 160.48/16 IP-over-MOST net. But:

- the uplink is **2G** (CSD + GPRS; UMTS/WLAN/Ethernet appear only as status-enum values, no
  drivers) — ConnectedDrive telemetry speed, not a usable data link; *(proven config; 2G inferred.)*
- it is **not a general gateway**: the NAT anchors are opened/torn down per session by the
  ComMgr + NGTP state machines, the APN is VIN/coding-provisioned to BMW's backend, and
  `ppp/options` ships with `defaultroute` commented out — no standing route to the open internet;
- the CIC consumes **framed NGTP messages** (via 0xDD/0xDC over MOST), not a raw default route.

Forcing a NAT path would mean rewriting the Combox's `ipnat`/`pf`/`pppd` or commandeering
ComMgr — a reflash of a second ECU — for a 2G provisioned pipe. Not worth it, outside the rules.

**Can it be repurposed for wireless Android Auto? No — physically impossible.** Wireless AA needs
Bluetooth for the handshake **plus a Wi-Fi link** (Wi-Fi Direct / AP) to carry the projection
video. The Combox has Bluetooth but **no Wi-Fi radio at all**: no `wlan`/`wifi`/`wpa_supplicant`/
`hostapd`/`802.11` driver anywhere in the firmware. The `WLAN`/`802.11` strings are red herrings
— from an embedded libpcap/tcpdump (DLT descriptions) and the NGTP bearer-status enum. *(proven.)*
The Combox could only do the BT-discovery half; it has no radio for the data half. Wireless AA on
this car would mean a **Wi-Fi radio on the CIC side** (e.g. a USB Wi-Fi adapter the CIC hosts),
not the Combox.

## 2a. Proven provider interface (from BMW_APPL disassembly, 2026-12-25)

Confirmed by disassembly (ELF PT_LOAD vaddr 0x8040000; dispatch tables located), not just
strings. These are the FBlocks BMW_APPL **provides** (acts as server for), with the FktID
dispatch found for each. Full per-function tables and addresses:
`archive/analysis/most/combox-fblocks.md`.

| FBlock | Provider class(es) | FktIDs | Dispatch (addr) |
|---|---|---|---|
| 0x50 Telephone | `CNADTelephoneMostDeviceCtrl` (NAD) + `CTelephoneMostDeviceCtrl` (BT) | 37 (union) | FktID switch @ 0x817c574 / 0x819df74 |
| 0x51 GeneralPhoneBook | `CPhonebookMostDeviceCtrl` | 11 | FktID switch @ 0x80da3bc |
| 0x54 Bluetooth | `CBluetoothMostDeviceCtrl` | 17 | 12-byte PMF table @ 0x8c7307c (cmp #0x54) |
| 0xED PIM | `CPIMMostDeviceCtrl` | 36 | descriptor @ 0x8a58c94 |
| 0xDE TelematicAssist | `CTelematicAssistDeviceImpl` | 46 | FktID→property switch @ 0x85492cc |
| 0xDD DUMM (data) | DummAdapter class (ctor 0x857bb68) | 34 | descriptor @ 0x8c339e0 |
| 0xDD DUMM (provisioning) | `ProvDUMMDevImpl` | 13 | descriptor @ 0x8ad0670 |
| 0xDC ComMgr | `ComMgrAdapterDevImpl` | 20 | descriptor @ 0x8acfd98 |

Component→FBlock bind table @ 0x8ca73ac also names: Diagnose, Microphone, AuxIn1-4 (0x24),
SVS (0x11), SWUpdate (0xD4), TeleX (0xDF). **Corrections to §2:** 0xDD is the data manager, not
a dummy; 0x51 and 0xDC are provided too; **0xCD and 0x52 are client/proxy only** (the Combox
*consumes* position, does not serve navigation).

### The telephony/BT functions (0x50/0x51/0x54) — proven FktIDs
Calls: `CDialNumberStd` 0x250, `CHangupCallStd` 0x251, `CConnect`/`CDisConnect` 0x111/0x112,
`CCallHold`/`CResumeCall` 0x260/0x261, `CSendDTMFStd` 0x443; multiparty: `CMPMultiPartyCall`
0x550, `CMPSwap` 0x553, `CCCConferenceCall` 0x558, `CCCJoin` 0x55A. SMS: `CSMSShowDetails`
0x499, `CSMSShowListExt` 0xC80, `CSMSAvailability` 0xC60. BT: `CBluetoothEnable` 0x200,
`CBTInquiry` 0x220, `CDeviceList` 0x221, `CSetPasskey` 0x224, `CDiscoverableMode` 0x420,
`CRemoveTrustedDevice` 0x223. Mic: `CMicrophoneMute` 0xD00.

### The online stack (0xDD / 0xDC) — the interesting part
This is how the car reaches BMW's backend over the embedded modem (NAD), authenticated:

- **0xDD data manager**: `CStartDownload` 0xC09, `CStartUpload` 0xC19, **`CSendHTTPRequest`
  0xC29**, queue management (`CCreateQueue` 0xC20, `CSendMessage` 0xC22, `CReceiveMessage`
  0xC23), **NGTP** messaging (`CSendNGTPMessage` 0xC43, `CReceiveNGTPMessage` 0xC44 — BMW's
  Next Generation Telematics Protocol), **certificates** (`CUpdateCertificates` 0xC70), and
  **cookies** (`CGetCookies` 0xC81, `CSetCookie` 0xC82, `CDeleteAllCookies` 0xC84). Class
  strings include `CookieMgr`, `CertMgr`, `onUpdateRootCertificate`.
- **0xDD provisioning** (`ProvDUMMDevImpl`, `[DC_DD3]`): `CGetPortalAccessData` 0xC50,
  `CProvisioningControl` 0xC51, `CAccessData` 0xC53, `CGetACL`/`CGetBCL` 0xC54/0xC55,
  `CProvisioningVehicleProfile` 0xC56 — ConnectedDrive account/portal provisioning.
- **0xDC ComMgr** (`[DC_DC2]`, `AccessControlMgr`): open/close ports, grant/close access,
  **vehicle auth level**, connection availability, current network status (FktIDs 0xC30–0xC5E;
  not in the CIC dict, so these are the private connection-manager interface).

Implication (inferred, untested): a MOST client that can address 0xDD could ask the Combox to
issue HTTP/NGTP requests over the car's own cellular link, subject to ComMgr (0xDC) access
control and the certificate/provisioning state. That is a real capability, and also why it is
access-controlled — treat it as sensitive, not a toy.

### OpType / payload
Dispatch is **FktID-only**; OpType (Set/Get/StartResult/Status) and payload are decided inside
each handler (branch on the MoCCA reason at `[event+20]`), not in a static table. The per-FktID
recovery has been done for **Bluetooth 0x54** and is proven by disassembly in
`archive/analysis/most/combox-fblocks.md`:

- the full 17-FktID OpType classification (Property / Method / Notification), from the 12-byte
  PMF table @ 0x8c7307c and the `onCommand` dispatcher @ 0x811a90c (reason = `event[0]`);
- **`BTDConnectAs`** (0x54 / FktID 0xC11) payload: `BD_ADDR[6] ‖ whichService[1]` (whichService
  1 = HFP primary, 2 = HFP secondary, 3 = A2DP, 4 = DUN/PAN), 64-bit SessionHandle; ACK =
  address(6) + errorcode;
- the `BTDConnectAs` **errorcode** is **numeric, not symbolic** (computed `exts.w` value, no
  compiled name table); the full error-condition semantics are recovered instead, and the only
  way to pin the numeric code↔meaning map is a live `:7331` capture of real connect attempts.

Other FBlocks' per-FktID OpType/payload remain the follow-up, done the same way when needed.

## 4. How to interact from where we sit (plan — untested)

The Combox is **not** on the OBD-ENET; it sits on the MOST ring. So interaction = MOST
telegrams, and our transports are:

1. **Observe** — `:7331` on the CIC (already have; 13.5k-line capture). Read-only.
2. **Drive it** — send MOST messages **addressed to 0x50 / 0x54 / 0xED** etc. Via MOIP (10200)
   this means registering as a participant and emitting `MOSTMessage` packets to those FBlocks;
   the server forwards a message to its addressed receiver, and the Combox is a real receiver on
   the ring, so addressed commands reach it. **This is command injection into the live phone
   module — a car action (user present, explicit go-ahead, written test plan).** The dump lets
   us build and validate every telegram offline first.
3. The Combox's own protected service shell (access.cfg) is a separate, internal-side surface;
   not reachable over our current link and out of scope until/unless a path to it exists.

## 5. Caveats

- Everything here is **static** (from the dump). No Combox behaviour has been confirmed on the
  car. The CIC-dict FBlock *names* are proven for the CIC; that the Combox hosts the same IDs is
  proven from its strings. Per-function OpType/payload has been recovered by disassembly for
  Bluetooth 0x54 (see §2a and `archive/analysis/most/combox-fblocks.md`); other FBlocks are done
  the same way when a live telegram to them is actually needed.
- The uploaded zip is third-party firmware of unknown provenance — treat as a hypothesis about
  "a" Combox, confirmed against our own car only where it matches `:7331` traffic.
