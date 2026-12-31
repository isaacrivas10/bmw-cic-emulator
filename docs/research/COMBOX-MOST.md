# How the CIC talks to the Combox over MOST (2026-12-24)

Sources: receive-only recordings of the car's `:7331` trace, and static reading of HmiMain and CicHighEceUsaSecond. Tools and full tables: `archive/analysis/most/`.

## What the tap shows

`:7331` shows the MOST messages HmiMain sends and receives. It does not show the raw ring, traffic that only concerns the main app, the audio samples, or which ring channels a stream occupies. `/dev/mlb/mod*` was not opened: a read there could take packets from the car's own driver (inferred). `MOIPSPY` needs a restart of the main app.

## Function blocks (names proven static; "seen" = in a car recording)

| FBlock.Inst | Role | Seen |
|---|---|---|
| 50.01 | telephone, Combox telematics | yes |
| 50.02 | telephone, Combox hands-free (main phone) | yes, full calls |
| 50.03 | telephone, second hands-free | yes, idle only |
| 51.01 | phone book, in the CIC (corrected below) | yes |
| 54.00 | Bluetooth management (which unit hosts it: unknown) | yes |
| 24.0E | Combox Bluetooth audio | yes |
| 24.0B | "MULF_PLAYER" | yes (2026-12-15) |
| 24.0C / 24.0D | USB 1 / 2, and phone apps (A4A, TUI) | no |
| 03.00 | ConnectionMaster, in the CIC: switches the sound streams | yes |
| DC.01 | DataComIP | only the HMI's subscriptions, no answer |

That these instances are in the Combox is inferred from the source names (`COMBOX_*`, `MULF_*`) and `m_FactoryInstID_COMBOXMAIN*`; no device address was seen.

## Sound connections

Functions of 03.00 (proven): `053` BuildHighSyncConnection, `054` RemoveHighSyncConnection, `C03` HighSyncConnectionTableExt, `C20` SourceOfChannels (never seen in a recording).
Request `053` op 6 = `handle16 connection16`; `C03` = 2 bytes, then `connection16 state8` per connection. State 0 = playing, 1 = held or being built (inferred from the order of events).

| Connection | Source | From | To amplifier 22.01, input |
|---|---|---|---|
| 0x48 / 0x65 | telematics call / ringing | 50.01 | 3 |
| 0x90 / 0x93 | phone call / ringing | 50.02 | 3 |
| 0x160 / 0x163 | second phone call / ringing | 50.03 | 3 |
| 0xC7 | Bluetooth music | 24.0E | 2 |
| 0xBB | MULF_PLAYER | 24.0B | 2 |
| 0xBE / 0xC1 | USB 1 / 2 | 24.0C / 24.0D | 2 |

Amplifier inputs in the table: 2 entertainment, 3 phone and speech, 4 navigation and app prompts, 5 jingles, 6 parking sensors.
Cross-check: the table gives 0x2E = MIC to SDS and 0x58 = NAV_AUTO to speakers, both already proven on the car (LEDGER).

## An incoming call (car recording 2026-12-22, proven)

1. 50.02 `253` CallState = 1, `25A` CallInfo (number); 51.01 looks up the name.
2. 03.00 `C03`: 0xC7 goes to state 1, 0x93 (ringing) appears.
3. HMI sends 50.02 `255` AcceptCallStd; CallState = 2.
4. `C03`: 0x93 gone, 0x90 (call) on; `254` CallDuration each second.
5. HMI sends `251` HangupCallStd; CallState = 0; 0x90 removed, 0xC7 back to state 0.

CallState 3 was seen after `250` DialNumberStd (outgoing). The meaning of the values is inferred from the order of events.

## Corrections to earlier notes

- 2026-12-29, this file, table and "that these instances are in the Combox": not 51.01 and ED.01. The CIC's main program keeps the phone book itself, copied from the Combox
  (`CGFSMPIMPhonebookActionHandler` in `CicHighEceUsaRoot`; HmiMain has both under the instance name `CHAMP2`, the CIC). The Combox's own phone book is 51.00 (PROVEN-EMU, its software).
- `BLUETOOTH-COMBUS-ARCHITECTURE.md` 3.1/3.2, "numeric FBlockID of Telephone unknown": it is 0x50.
- Same document, 6.3, "no eSNK_AMP; sinks are all inside the head unit or rear-seat units": the connection table's SPEAKERS sink is 22.01, the audio amplifier FBlock.
- Same document, 7.6, keys 0x2420, 0x240C, 0x240D, 0xCE02, 0x0300: FBlock and instance: 24.20 (HDD player), 24.0C, 24.0D (USB), CE.02 (speech), 03.00 (ConnectionMaster).

## The MOST over IP server: TCP port 10200 (2026-12-24)

- Proven static (CicHighEceUsaSecond): the config object `moip` at 0x9fb1b6c is built at 0x8109f36 with port 0x27d8 = 10200 (literal at 0x8109f66); the same object is passed to the server (0x8109e3a), whose start code logs "listening on TCP Port %5u" from it.
- Proven on the car: `*.10200 LISTEN`, all interfaces (netstat of the 2026-12-15 dump). That this listener is the MOST server follows from the matching number; nobody has connected to it.
- Not a passive tap (inferred from its messages): a client states its protocol version, registers devices or logical devices, and the server passes on messages for what is registered. It can also send messages and ask for stream channels (`AllocateRequest`). What a client that only connects and stays silent receives: untested.
- This closes the open port question in `CIC-VEHICLE-NETWORK-REVIEW.md` B.6.

## What a silent client gets on port 10200 (static read, 2026-12-24)

Read of the server (`CHBMOSTOverIPManager`), the deserializer (`CHBMostOverIPEventDeserializerBase`) and the serializer (`CHBMostOverIPEventSerializer`) in CicHighEceUsaSecond.

- **The server reads first, and blocks.** On connect it starts a deserializer thread whose loop reads a 4-byte header from the socket (`Socket/IPC read header failed` path at 0x90f0fb4). It sends nothing down this path until the client sends a packet. Proven.
- **The server never opens the version handshake.** The send side (serializer) has packet builders for MOST messages, DeviceID, Shutdown and Allocate/Deallocate results, and `Send NetStatusPacket MOSTNetOn/Off/VirtualZero/COMMUNICATION_OK/NOTOK` — but no ProtocolVersion builder. `Client speaks MOIP Protocol V%d.%d` is logged only after the client's ProtocolVersion packet is read. So the client is expected to speak first. Proven (by presence/absence of builders).
- **Forwarding is registration-gated.** A MOST message is delivered to a client only through a proxy device/logdev the client created (`DevNewInstance` → `REG_DEVICE`/`REG_MODEL`); otherwise `no receiver for MOST msg ... found` and it is dropped. A client that registers nothing receives no forwarded bus traffic. Proven (the "no receiver" path).
- **Open:** whether network-status / device-activation packets are broadcast to a just-connected, unregistered client (a connect-time state sync) — untested. This is the one thing a passive connect could reveal.
- **Merely connecting and reading cannot** register a device or allocate a MOST channel: both need the client to send a packet. Inferred from the above.
- In the 2026-12-15 dump the port was `*.10200 LISTEN` with no ESTABLISHED peer (nobody connected).

**Consequence for a test:** a connect-and-read-only client is passive at the protocol layer — it registers nothing and allocates nothing. The residual risk is the general one for this unit (messaging a Harman server), not channel/stream disruption.

## Car test: silent connect to 10200 (PROVEN-HW, 2026-12-24, user present)

`sleep 12 | nc -w 10 169.254.199.99 10200` → **0 bytes in 12 s.** Port confirmed accepting immediately before and after (`nc -z` succeeded). Across the connect: telnet still up, `:7331` HMI traffic unbroken, no reboot. File: `private/captures/car-20261224/moip-silent.bin` (empty).

So the open question above is answered: **no connect-time broadcast.** The server accepts, waits for the client to send its ProtocolVersion first, and sends nothing to a client that stays silent and registers nothing. Matches the static read. To receive anything a client must (1) send a ProtocolVersion packet, then (2) register a proxy device/logdev to have matching MOST messages forwarded — both are sends, i.e. active participation, not a passive tap.

## MOIP wire format (static, CicHighEceUsaSecond, 2026-12-24)

Packet reader at 0x90f0fa0; type jump table at 0x90f10ac (base 0x90f107c).

**Header: 4 bytes.** `[0..1]` = total length incl. header, big-endian (max 0xFFFF); `[2]` = packet type; `[3]` = subtype. Body = length − 4, read in a second socket read. Length ≤ 4 means no body.

**Types (byte [2]):** 1 Configuration (device/logdev register: subtypes DevDeviceRegReady, DevNewInstance/REG_DEVICE/REG_MODEL, DevRemoveInstance), 2 MOSTMessage, 3 NetworkStatus, 4 DeviceID, 5 SynchChannel (Allocate/Deallocate channels), 6 ProtocolVersion, 7 (unknown/last). Statistics counters confirm the set.

**ProtocolVersion (type 6):** handler 0x90f1ed0 requires total length == **8** (else "length error"), so body = 4 bytes: **major (u16 BE) + minor (u16 BE)**. The server stores it, and the manager logs `Client speaks MOIP Protocol V%d.%d. Server Protocol version %d.%d is {compatible|incompatible}` (0x810a65e). Incompatible only sets a flag; it does not close the socket (proven). The server has no ProtocolVersion builder, so it never sends its own version as a packet — the version is only in slog. Receiving the client's version also runs the same manager-notify path as a fresh connect (0x810cbf0), which is the candidate trigger for any state sync.

A client that wants forwarded bus traffic must, after the handshake, register a proxy via a Configuration/DevNewInstance packet (type 1); only then are matching MOST messages forwarded (otherwise "no receiver … found"). Registration and channel allocation are active MOST participation, not observation.

## Car test: MOIP handshake (PROVEN-HW, 2026-12-24, user present)

Sent one ProtocolVersion packet `00 08 06 00 00 02 00 00` (v2.0). Two runs: half-closed → instant server close, 0 bytes; held open 8 s → 0 bytes. Port kept accepting, telnet up, `:7331` unbroken, no reboot. `sloginfo` showed no MOIP line (the `Client speaks MOIP Protocol` trace is a low-level MOIP debug not carried to slog, so this neither confirms nor denies that the packet parsed). Files: `private/captures/car-20261224/moip-hello{,2}.bin` (empty).

Conclusion: the handshake alone yields no pushed data — consistent with registration-gated forwarding. To receive anything the client must next send a Configuration/DevNewInstance (type 1) to register a proxy device. That is injecting a device onto the live MOST ring (registry-conflict risk, §7.5 of BLUETOOTH-COMBUS-ARCHITECTURE.md) and is a real escalation, to be decoded and planned before sending.

## Why MOIP can't passively see Combox data (static, PROVEN, 2026-12-24)

Forwarding function 0x810c4a0 (`CHBMOSTOverIPManager`): for each inbound MOST message it looks up a receiver **by the message's FBlockKey** (target FBlock.Inst); no registered proxy for that key → logs `no receiver for MOST msg with FBlockKey=.. FID=.. found` and drops it. So a client receives only messages **addressed to an FBlock it registered**. Combox/phone traffic targets the Combox's and CIC's FBlocks (50, 54, 24.0E, 03, 20…), never an invented one → a dummy/unused FBlock receives nothing. Receiving that traffic would require registering as one of those real FBlocks (registry conflict + impersonation — unsafe) or `MOIPSPY` (needs an app restart). MOIP is a device bridge, not a tap.

## Registration packet (type 1 Configuration), decoded

Handler 0x90f10ba. Header subtype byte selects: 0 = DevNewInstance, 1 = DevRemoveInstance, 9 = DevDeviceRegReady; else "unknown Configuration subtype".
DevNewInstance / DevRemoveInstance: total length must be 8; body 4 bytes = `kind | FBlockID | InstID | reserved`, kind 2 = REG_DEVICE, 5 = REG_MODEL (other values → "length error"). The 16-bit device/node address is carried separately by a DeviceID packet (type 4, length 6, body = deviceId16 BE); the registry-conflict detector keys on that node address, not the FBlock.

## Ready for next session: the first active register, with a safe ID

Tool: `archive/analysis/most/moip_client.py` (dry-run by default; `--send` is the car action, user present).

Chosen ID: **FBlockID 0x7F, InstID 0x3F, kind REG_DEVICE** — 0x7F is absent from the CIC's 54-entry FBlock catalogue, so HmiMain ignores it and nothing on the ring addresses it. First attempt sends **no** DeviceID packet, so we claim no node address (avoids the only collision the conflict-detector checks).

Planned first live step (needs the user in the car + go-ahead; `:7331` recording in parallel; `sloginfo` before/after):
```
python3 archive/analysis/most/moip_client.py --version 2.0 --register 7F:3F --hold 10 --send --save private/captures/<date>/moip-reg.bin
```
- Expected: either a reply (registry/ack — the thing we want to characterise) or the server needs a prior DeviceID and logs an error for the bogus FBlock (harmless — nothing targets it). Either way we learn the registration contract.
- Abort: close the socket (the tool does, at `--hold`). Deregister = disconnect (server sends DevRemoveInstance; registration is RAM-only, gone on disconnect/reboot, no flash write — proven).
- Open question the live run resolves: whether DevNewInstance is accepted without a preceding DeviceID/device context (handler reads `@(52,r12)` per-connection device pointer).
- Honest note: even success only proves we can cleanly join/leave the ring; it does NOT yield Combox traffic (see routing section). For Combox data the route stays `:7331` or MOIPSPY.
