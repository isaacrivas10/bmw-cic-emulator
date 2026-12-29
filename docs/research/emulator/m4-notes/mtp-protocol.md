# MTP channel protocol (HmiMain <-> CicHighEceUsaSecond), static recovery for `fake-mtp`

Date 2026-12-18. Static reverse engineering only (no emulator run, no car action). Labels follow CLAUDE.md section 8:
**proven** = read directly from disassembly / strings / slog in our dumps; **inferred** = follows from proven facts;
**untested** = believed, never run. Docs under `docs/` were treated as hypotheses.

Scratch (not committed): `$TMPDIR/opencode/m4/` (`hb.dis`/`hb.ann` = annotated HmiMain 0x08d07000-0x08d0be10, `chS.dis` =
annotated Second 0x08260f00-0x08262500, `second.elf` carve, helper scripts `annot.py`, `sann2.py`, `sdis.sh`).
No VIN, passwords or key material appear here.

Binaries and addresses used (all static):
- HmiMain: `analysis/hmimain/HmiMain.elf` (VA = file offset + 0x08040000, PIC, GOT base r12 = 0x09260d94). Classes in
  `misc/CGMTPQNXChannelClient.cpp` (`GMTP::CGMTPQNXChannelClient`) and `CSvcPlatformHB.cpp` (`CSvcPlatformHB`,
  nested `CSvcMTPHandler`).
- Second: `$TMPDIR/opencode/m4/second.elf` (= `CicHighEceUsaSecond`, 34.5 MB, ELF EXEC, **non-PIC**, absolute literals,
  no exported symbols, 826 PLT imports; PLT stub i at 0x08053f74 + 28*i, names via JMPREL 0x08051838).
  Source files seen as strings: `CGMTPQNXChannel.cpp`, `CGMTPManager.cpp`, `CGMTPMOSTDispatchDatabase.cpp`, `GMTP.cpp`,
  `CGMTPStub.cpp`, `CGMTPSocket.cpp`, `CGMTPShutdownStub.cpp`.

---------------------------------------------------------------------------------------------------------------------

## 1. Transport

**Primitives (proven).**
- Only QNX Neutrino message passing on named channels. No pulses sent by HmiMain, no shared memory, no `/dev` resmgr
  for MTP. HmiMain imports (per `docs/IPC-PROTOCOL.md` section 6 and re-checked in code): `name_open`, `MsgSend_r`,
  `TimerTimeout`, `name_close`; nothing for ChannelCreate/MsgReceive. HmiMain is **client only**.
- Second is the **server**: `CGMTPQNXChannel::bind` @0x08261368 does, per name, `ChannelCreate(0xA)` (flags
  _NTO_CHF_DISCONNECT|_NTO_CHF_UNBLOCK = 8|2) -> `_dispatch_create(chid)` -> `name_attach(dpp, name, 0)` (calls at
  0x082613b8/0x082613c8 and 0x08261406/0x08261416). Then it uses the raw chid with `MsgReceive_r`/`MsgReply`/`MsgRead`/`MsgReplyv`
  (no dispatch_block loop is visible in this class).

**Names (proven).**
- Second formats `"mtp%02X-in"` and `"mtp%02X-out"` with the port number (ctor @0x08260f64, strings at 0x098c8590/0x098c859c;
  log text `MTP channel for port %d created in thread context %d`). Port 0 -> `mtp00-in`/`mtp00-out` (HmiMain),
  and the car shows `/dev/name/local/mtp03-{in,out}` as well (`private/captures/syspage-20261217/dev-ls.txt:808-811`).
  Second also names MTP clients `MtpHmi`, `MtpJNav`, `MtpTaste` (strings `MtpHmi.GMTP`, `MtpJNav.GMTP`, `MtpTaste.GMTP`,
  one `*Thread` each). Which port belongs to JNav/Taste is **untested** (mtp03 is the other attached pair; HmiMain never
  opens it - only the two names from `-c=` are ever opened, proven by `name_open` x2 only, `CGMTPQNXChannelClient::connect`).
- HmiMain gets the names from `-c=MTP,mtp00-out,mtp00-in`: config object holds type at +4 (4 = QNX channel, 2 = socket),
  strings at +12 and +16 (`open` @0x08d080d0..0x08d08320, getters @0x08d083b8 (+12) and 0x08d08388 (+16); ctor call
  `CGMTPQNXChannelClient(this, name1=cfg+12, name2=cfg+16, 5000, 0)` @0x08d08244). **Inferred** (token order, consistent
  with Second's naming below): name1 = `mtp00-out`, name2 = `mtp00-in`.

**Direction and roles (proven in code; token-to-slot mapping inferred as above).**

| name | Second does | HmiMain does | purpose |
|---|---|---|---|
| `mtp00-in`  (Second chid `this+28`, `receiveMsg` @0x08261968) | `MsgReceive_r` -> `MsgRead` -> `MsgReply` (4-byte int = length) | `MsgSend_r(coid_in, telegram, len, &int, 4)` in `sendMsg` @0x08d0c1e4, coid at `this+24` | **HmiMain -> Second** (telegram upstream). No `TimerTimeout`: **HmiMain blocks until Second replies** |
| `mtp00-out` (Second chid `this+32`, `sendMsg` @0x082614e8) | `MsgReceive_r` (with TimerTimeout, flag 32 = receive timeout) -> `MsgReply(rcvid, 0, telegram, len)` | `MsgSend_r(coid_out, &int maxlen, 4, buf, maxlen)` in `receiveMsg` @0x08d0c2fc, coid at `this+20`, with `TimerTimeout(CLOCK_MONOTONIC, REPLY-block, ..., 5 s)` | **Second -> HmiMain**: HmiMain **polls**; the reply to the poll *is* the downstream telegram |

So the "out" channel is a **long-poll**: HmiMain's thread named `Poll` (created in `init` @0x08d098e0..: stack 0x8000,
`0x08d6e1e4(.., "Poll", 0x8000, prio 11)`) sits REPLY-blocked on Second; Second answers when it has something to send.
HmiMain's own receive buffer is 64 KiB (`_Znaj(0x10000)` @0x08d08704, `receiveMsg(buf, 0x10000)`).

**Connect flags / behaviour (proven).** `name_open(name, 0)` (flags 0 = local node, `/dev/name/local/<name>`), coids kept at
`this+20` (out) and `this+24` (in), `-1` = not connected. libc `name_open` (car libc 0x3af60) builds `/dev/name/local/<name>` and
does a `_connect`-style open with `_NTO_SIDE_CHANNEL` (0x40000000) - i.e. an `_IO_CONNECT` message is delivered to the
server channel. That matches the car: HmiMain holds side-channel fds `1s`,`2s` to pid 29 (`runtime/fds/28716.txt`).
**Consequence for the fake (inferred from the QNX name_attach contract; untested here):** the server must reply `EOK`
to the `_IO_CONNECT` (LE16 type 0x0100, bytes `00 01 ...`) that precedes the first real message on each connection.
A real MTP telegram can never start with bytes `00 01` (its BE16 length is >= 4), so the two cannot be confused.
How Second itself answers `_IO_CONNECT` is not visible in `receiveMsg` (a 0x0100 message would have BE16 length 1 and
hit the "Msg too small"/assertion path); not resolved - do not copy Second's behaviour here, just reply EOK.

**Timing on the real car (proven, `runtime/sloginfo.txt`).** Second spawned at 21:44:52 (boot+3.9 s); `MtpHmi::Channel
available` at boot+4.7 s (names are attached **before** HmiMain starts, ~boot+8.3 s); `MtpHmi::Registration complete` at
boot+10.76 s, i.e. **about 2.4 s after HmiMain started**; `HMIReady` at boot+17.0 s. A second `MtpTaste::Channel available`
appears at +35.8 s (Taste is a separate client).

---------------------------------------------------------------------------------------------------------------------

## 2. Message framing

All proven from both sides' code unless marked.

**Transport framing (QNX level).**
- Upstream (`mtp00-in`): one `MsgSend` = one telegram. Message bytes = the telegram (below). Reply = 4 bytes, **host-endian
  (LE) int32 equal to the telegram length**; `MsgReply` status 0. HmiMain `sendMsg` (@0x08d0c1e4): `MsgSend_r` result < 0
  -> `strerror` + log; else compares the 4-byte reply with the length: mismatch -> `CGMTPQNXChannelClient::sendMsg(): Size
  mismatch: %d != %d.`, returns 0. Server side error replies use `MsgReply(rcvid, -1, &0, 4)` (@0x08261b60..0x08261b70 with
  status -1 and reply int 0).
- Downstream (`mtp00-out`): HmiMain sends 4 bytes = its max buffer size (0x10000, little-endian int, content ignored by
  Second's `sendMsg`, which only checks `rcvid > 0`), Second replies with the telegram, `MsgReply(rcvid, 0, telegram, len)`.
  HmiMain treats status >= 0 as success; **the return value it uses as "length" is BE16(first two reply bytes), not the
  reply byte count** (@0x08d0c3a6..0x08d0c3b0), so the BE16 length field must be correct. Timeout (`ETIMEDOUT`, -0x104) returns 0
  and logs `receiveMsg(): Got timeout.`; other errors return -1.

**Telegram header (4 bytes, big-endian).**

| off | size | field |
|---|---|---|
| 0 | u16 BE | total telegram length **including these 4 header bytes** (min 4; assert `0 < n <= HB_MTP_MAX_MSG_LEN`, max 0xFFFF; receive buffer 64 KiB) |
| 2 | u8 | `msg_type` |
| 3 | u8 | `msg_subtype` |

Builder `hdr(buf, lenHi, lenLo, type, subtype)` = 0x08d07bd0 (byte stores at +0,+1,+2,+3). HmiMain's receive loop reads
`BE16(buf[0..1])` as length (@0x08d085a2..0x08d085b0, 0x08d07cb0), so the field is BE for sure.

**Message types (proven from the dispatch table at 0x08d09018, switch on `buf[2]-2` in `onHBPlatformEvent` @0x08d08f64):**

| type | name (HmiMain log string) | handler | direction | notes |
|---|---|---|---|---|
| 1 | Configuration (`GMTPTypes::Configuration`, device/instance registration) | - (HmiMain only sends) | Hmi -> Second | see section 3 |
| 2 | MOST telegram (`MOSTMessage`, `handleMostMessage` @0x08d0a08c) | 0x08d090bc | both | FBlock/Inst/FktID/OpType payload |
| 3 | `MT_SHUTDOWN_MESSAGE` (0x08d09f88) | 0x08d090c8 | Second -> Hmi, Hmi replies | subtype 0/2 query-style, replies `hdr(len5,type3,sub 1 or buf[3])` + 1 byte; **untested** semantics |
| 4 | `MT_DEVICE_ID` (0x08d09e10) | 0x08d0905c | Second -> Hmi | `buf[4..5]` BE16 device id; len 6 |
| 5 | `MT_HEARTBEAT` (0x08d099e4) | 0x08d0902c | Second -> Hmi (sub 0 = `MST_HEARTBEAT_REQ`), Hmi -> Second (sub 1) | req `00 04 05 00`, HmiMain's reply is `00 04 05 01` (hdr(len 4,type 5,sub 1) @0x08d09a30..0x08d09a4a, sent via `m_MTPhandler.sendMsg`); reply requires `buf[3]==0` in request (assert otherwise) |
| 7 | `MT_REGISTRY_CHANGED` (0x08d09ac4, subtype 0xDB=219; subtype 1 = "EXTENDED" variant) | 0x08d090f8 | Second -> Hmi | see below |
| 10 | `MT_COMMUNICATION_STATE` | 0x08d0921a | Second -> Hmi | subtype 0 = NOTOK, 1 = OK; other subtype -> assert `false` @line 0x30b; len 4 is enough |
| 11 | `MT_REAL_DEVICE_ID` (0x08d09ea8) | 0x08d0908c | Second -> Hmi | `buf[4..5]` BE16; sets flag `this+0x8ec = 1` |
| other (6,8,9,<2,>11) | | 0x08d093c8 | | `***** Unknown MTP Message *****` + assert `false` (line 0x312) |

**MOST telegram (type 2) layout (proven: builder in `sendMessageToPlatform` @0x08d09510..0x08d09840 and the receive filter at
0x08d08790..0x08d087c6 read the same offsets).**

| off | field |
|---|---|
| 0..1 | BE16 total length = 12 + payload length |
| 2 | 2 |
| 3 | `msg_subtype`: 0 normally; 1 for the special cases `FBlock==0x42 && Inst==1 && (FktID-0x0403)<=1`-style and `FBlock==0xE7 && FktID==0x0C50` (@0x08d09760..0x08d09798) |
| 4..5 | BE16 MOST device id (HmiMain: its own id for requests, set from MT_DEVICE_ID/REAL_DEVICE_ID; for op types > 8 the source/target id comes from the caller) |
| 6 | FBlockID |
| 7 | InstID |
| 8..9 | FktID (BE16) |
| 10 | OpType (standard MOST: 0 Set, 1 Get, 2 SetGet, 3 Increment, 4 Decrement, 5 GetInterface, 0xC Status ... - standard MOST numbering **inferred**; code only shows `op&0xf`) |
| 11 | `most.flags` (log: `most.flags = %02X`): 1 when OpType == 0 (Set), else 0 |
| 12.. | payload, `len-12` bytes (MOST function data, big-endian per MOST) |

Inbound filter (proven shape): for type 2, if `buf[10]` is 10 or 11 the telegram is not passed to the filter; otherwise
`0x08d2aee4(this, len, FBlock=buf[6], Inst=buf[7], FktID=BE(buf[8..9]), Op=buf[10])` is consulted before an event is queued
(drops if non-zero). Meaning of that filter: **untested** (probably the "MOST filter fBlockKey" described in
`docs/BLUETOOTH-COMBUS-ARCHITECTURE.md` section 7.2).

**Registry changed (type 7, subtype 0xDB) layout (proven, 0x08d09ac4 and checks at 0x08d09b2e..0x08d09b66):**
```
0..1 BE16 len     2 = 7     3 = 0xDB
4..5 BE16 nNew    6..7 BE16 nInvalid
8.. entries of 4 bytes, nNew "new" entries first then nInvalid "invalid" ones:
    new:     BE16 key (log `%03X`, so a <= 12 bit value), FBlockID, InstID
    invalid: (first two bytes ignored), FBlockID at +2, InstID at +3
assert: (len-8)/4 == nNew + nInvalid
```
2026-12-29 (PROVEN-EMU): told that an FBlock is invalid and later new again, HmiMain subscribes again to its functions (`fake-mtp.c` `cbx_changed`), if NetworkMaster's registry (02.00 `A01`) also left it out in between.
Key semantics are **unknown** (printed as 3 hex digits; used as the registry key by `0x08d198a4`).

**Endianness summary:** telegram header and all multi-byte fields BE; the QNX-level 4-byte values (poll request = max size,
upstream reply = length) are native LE ints on SH4 (HmiMain compares them as host ints). Max size 0xFFFF per telegram
(`HB_MTP_MAX_MSG_LEN`, asserts at lines 0x360 and 0x1f9: `(0U < nMessageSize) && (HB_MTP_MAX_MSG_LEN >= nMessageSize)`).

---------------------------------------------------------------------------------------------------------------------

## 3. Handshake / session setup HmiMain performs

**HmiMain-side startup (proven unless marked).**
1. `CSvcPlatformHB::open` (@0x08d080d0): `m_nMOSTCCOKTimeOut = 2000` ms (log `MOST OK delay set to = %d ms`), then loop up to
   **100 times**: construct `CGMTPQNXChannelClient`, `connect()`; on failure log `Retrying connect to <name>` (+ errno
   string via `OTF_trace` inside connect), sleep (arg 100, a 100 ms sleep - **inferred**), retry. On success prints
   `MTP:Channel connect succeeded` (printf, @0x08d0827c), sets `m_eHBMOSTStatus = 1`, starts the `Poll` thread.
   Server must therefore be attached before/within ~10 s of HmiMain's start (the car's Second attaches ~3.6 s earlier).
2. Poll thread: loop { `receiveMsg(buf, 0x10000)` ; if `buf[2]==2` apply filter ; wrap in a `CSvcHBPlatformEvent` and post
   to the HB event queue }. Timeouts (5 s) are harmless and simply re-poll.
3. `onHBPlatformEvent` state machine `m_eHBMOSTStatus` (0x08d07cf0, table at 0x08d07d1c; events 2 = COMM NOTOK, 3 = COMM OK,
   4 = registry changed), transitions: `{0,1}: status=e`, `2: e3->6, e4->8`, `3: e2->5, e4->7`, `4: status=e`,
   `5: e3->6, e4->8`, `6: e2->5, e4->7`, `7: e2->5`, `8: e3->6`. So **COMM_STATE OK (e3) then REGISTRY (e4) -> status 7**
   (proven table; naming "7 = operational" is **inferred**: it is the only state reached by OK+registry in the quick order).
4. On COMM OK (type 10 sub 1): flag `this+0xacc = 1`, `0x08d0a70c(1)` runs - it walks the registered proxy/stub table and
   (re)sends registrations/requests; COMM NOTOK sets the flag 0 and calls the same with 0 (@0x08d0921a..0x08d092ae).
5. MT_DEVICE_ID / MT_REAL_DEVICE_ID store the MOST device id (BE16 at `buf[4..5]`, `this+0x8e8`) and notify ServiceBroker
   (0x08d26b4c / 0x08d23e44). Value semantics: **untested** (any 16-bit; the tests below use 0x0100).

**HmiMain -> Second type 1 (Configuration) messages (proven, builders at 0x08d0a264, 0x08d0a3dc, 0x08d0a530, 0x08d0a682):**

| function (log string) | bytes |
|---|---|
| `sendRegisterProxy` (`Registered PROXY %02X.%02X.`) @0x08d0a264 | `00 08 01 00 05 FB IN DB`  (len 8, type 1, sub 0, `[4]=5`, FBlock, Inst, `[7]=0xDB`) |
| `sendRegisterStub` (`Registered STUB %02X.%02X.`) @0x08d0a3dc | `00 08 01 00 02 FB IN DB` |
| `sendDeregisterStub` (`Deregistered STUB`) @0x08d0a530 | `00 08 01 01 02 FB IN DB` |
| `0x08d0a678` (unnamed, len 4) | `00 04 01 09` (type 1 subtype 9; meaning **untested**, likely "ready / all registered") |

Second's matching handlers log `Client tried to register FBlock with INST_ANY`, `Creating new Device for FBlock 0x%02X %02X`,
`Creating new LogDev ...`, and has message classes `DevDeviceRegReady`, `DevNewInstance`, `DevRemoveInstance` (strings in
`second.elf`) - the type-1 subtypes map onto those (**inferred**, subtype numbering only observed on the HmiMain side).

**What HmiMain needs from Second before it proceeds (inferred from the above, not tested):**
- Names attached and `_IO_CONNECT` answered, upstream sends answered with `int32 == length`.
- Optionally, nothing else: HmiMain does not block waiting for DEVICE_ID/COMM OK before sending registrations
  (`sendMessageToPlatform` only checks `isOpen()`, not the state machine). But subsystems (MOST proxies) will not
  consider the bus up (state 7) until COMM OK + REGISTRY arrive.
- On the car, `MtpHmi::Registration complete` is logged by Root/Second ~2.4 s after HmiMain starts, i.e. after HmiMain's type-1
  registrations were processed (proven timing, causal link inferred).

**Minimal reply sequence for the fake** (all single-telegram replies to HmiMain's `Poll`):
1. `00 06 0B 00 01 00` (REAL_DEVICE_ID 0x0100)
2. `00 06 04 00 01 00` (DEVICE_ID 0x0100)
3. `00 04 0A 01` (COMM_STATE OK)
4. `00 08 07 DB 00 00 00 00` (REGISTRY, zero entries) - or with entries (see v0.1)
5. every 2 s, if the queue is empty: `00 04 05 00` (heartbeat request); expect HmiMain's `00 04 05 01` on `mtp00-in`.
Upstream: reply to every telegram with its length as LE int32.

---------------------------------------------------------------------------------------------------------------------

## 4. Payload layer

- Type 2 telegrams carry **MOST function calls**: (deviceId, FBlockID, InstID, FktID, OpType, payload) - proven layout; this
  is exactly the tuple logged by Second (`[dia] SendMostTelegram:: deviceID:0x%04X, FBlockID: 0x%02X, InstID: 0x%02X, FuncID:
  0x%04X` and `CMConnectionIdTable: MOST Event: FBlockID...`, `docs/BLUETOOTH-COMBUS-ARCHITECTURE.md` section 7.2).
- Inside HmiMain the telegram is consumed by `CSvcPlatformHB::handleMostMessage` (`__OTFServices_CSvcPlatformHB_handleMostMessage`,
  0x08d0a08c) which extracts devId (`buf[4..5]`), FBlock (`buf[6]`), Inst (`buf[7]`), FktID (`buf[8..9]`), OpType (`buf[10]`),
  and dispatches into the ServiceBroker -> `CSvcFunctionProxy` / `CPxy*` objects (e.g. `CPxyBase.cpp`: `Trying to set/clr
  notification(s): Ctrl=%d, DevID=%04X, FktIDs=`, i.e. the MOST Notification service FktID 0x001 - **inferred** from MOST
  standard). So the "services" are MOST FBlocks, not a BMW-specific component protocol. `bmw::Parcel` / component transport
  (`docs/PXY-VIDEO-SERVICE.md`) is a layer inside HmiMain/libCoreFramework **above** this and is not on this wire (HmiMain's
  only IPC import is this channel, proven by `docs/IPC-PROTOCOL.md` section 6 and my re-check).
- Second side: `CGMTPManager` (state, device/logdev creation per registered FBlock/Inst, MOST dispatch via
  `CGMTPMOSTDispatchDatabase`), `MTPMgr::processEvent(): Message was dispatched to context 0x%04X`, `No targets found, message was discarded!`.
  "Stubs" = FBlocks HmiMain **serves** (register type 1 `[4]=2`), "proxies" = FBlocks HmiMain **consumes** (`[4]=5`).
- **Catalogue of the first messages HmiMain sends at startup: not statically determinable** beyond the type-1 register
  messages above, because FBlock/Inst ids come from runtime proxy construction (called through vtable slots of
  `CSvcPlatformHB`; `xref.py` shows 0 direct callers of the four builders). The fake therefore has to **log them**; that log
  is the catalogue. Known FBlock/Fkt special cases in the builder: FBlock 0x42 Inst 1 (Fkt 0x0403/0x0404 -> subtype 1) and FBlock
  0xE7 Fkt 0x0C50 (subtype 1).

---------------------------------------------------------------------------------------------------------------------

## 5. No reply / error behaviour (what is safe)

| situation | HmiMain behaviour | label |
|---|---|---|
| server absent (`name_open` -> -1) | `connect()` returns 0 (+ `OTF_trace` with strerror), `open` retries 100x (~10 s) with `Retrying connect to`; afterwards `isOpen()` is false and later sends hit the assert `isOpen()` (log only) | proven (retry/assert), 10 s inferred |
| poll gets no data for 5 s | `receiveMsg(): Got timeout.`, returns 0, re-polls immediately. **Safe**: the fake may idle | proven |
| poll error (e.g. server dies) | return -1 -> assert `false` (log) + 10 ms sleep + loop | proven |
| upstream send, reply != length | `Size mismatch` log, assert `nRet == nMessageSize` (log), 10 ms sleep; the send is lost (A4A retry logic exists: `A4AWrite msg resend to Platform retry %d`) | proven |
| upstream send, **no reply** | `MsgSend_r` has no timeout -> that sender thread blocks forever. **The fake must always reply** | proven (no `TimerTimeout` in `sendMsg`) |
| unknown/short telegram type | `***** Unknown MTP Message *****` + assert `false` | proven |
| COMM_STATE sub other than 0/1 | assert `false` line 0x30b | proven |
| assertion handler `0x08d76490` | logs `%d:%s:%d %s -- assertion failed`; **only crashes (null write 0x1badd00d after 2 s) when its r7 argument is non-zero**. All `CSvcPlatformHB.cpp` calls pass `r7 = 0` (verified at each site, e.g. @0x08d08262, 0x08d08716, 0x08d0a350), so these asserts are non-fatal. The `CHmiIntegrator` "No CommAdapter provided" assert was not individually checked (pending) | proven for CSvcPlatformHB; **untested** for the rest |
| Second heartbeat missing | HmiMain `-h` / "HeartBeat surveillance" is an option on HmiMain itself (watchdog counter event towards Root, `docs/BOOT-CHAIN.md`), not a reply timeout toward Second; no code path found that kills HmiMain when requests go unanswered | inferred |

`No CommAdapter provided` (`CHmiIntegrator.cpp`) belongs to the **remote-HMI/app integration** (`CMOSTHmiCommAdapter`, `IHmiCommAdapter`),
a layer above the bus: it is hit when an external application is integrated without an adapter. It is not caused by the absence of
the MTP server and not part of this protocol (corrects an implied link in `emu/m4-notes/hmimain-requirements.md` section 4 item 4).

---------------------------------------------------------------------------------------------------------------------

## 6. `fake-mtp` v0 spec

**Build/run:** QNX 6.3.2 SH4 binary (SDK image `bmw-cic-sh4-sdk:qnx632`), started from the emulator boot script **before**
`HmiMain`. No dependencies beyond libc. Log to stdout/`/dev/ser1` (or slog) with `[mtp] <dir> <len> <hex...>`.

**Attach:**
```
a_in  = name_attach(NULL, "mtp00-in",  0);   // chid_in  : Hmi -> fake
a_out = name_attach(NULL, "mtp00-out", 0);   // chid_out : fake -> Hmi (long-poll)
(optional, v0.2) same for "mtp03-in"/"mtp03-out" - HmiMain does not open them
```
If `name_attach(NULL,...)` is unsuitable under `procnto` 6.3.2 in the emulator, fall back to the way Second does it:
`chid=ChannelCreate(_NTO_CHF_DISCONNECT|_NTO_CHF_UNBLOCK); dpp=dispatch_create_channel(chid,0); name_attach(dpp,name,0)` and use
the raw `chid` (`attach->chid`) for `MsgReceive` (**untested**).

**Thread "in"** (one thread, buffer >= 65536 B):
```
for (;;) {
  rcvid = MsgReceive(chid_in, buf, sizeof buf, &info);
  if (rcvid == 0) { handle pulse: ignore (COIDDEATH/DISCONNECT/UNBLOCK); continue; }
  if (info.msglen >= 2 && buf[0]==0x00 && buf[1]==0x01) { MsgReply(rcvid, EOK, NULL, 0); continue; } // _IO_CONNECT (0x0100 LE) and similar _IO_* (<0x200 LE)
  len = (buf[0]<<8)|buf[1];                    // BE16
  if (len < 4 || len != info.msglen) { int32 z=0; MsgReply(rcvid,-1,&z,4); log; continue; }
  log_decoded(buf,len);                        // see decoder below
  note_registration(buf,len);                  // v0.1
  int32 r = len;  MsgReply(rcvid, 0, &r, 4);   // LE host int, status 0
}
```
**Thread "out"**:
```
for (;;) {
  rcvid = MsgReceive(chid_out, &req, sizeof req /*>=4*/, &info);
  if (rcvid == 0) continue;
  if (_IO_CONNECT) { MsgReply(rcvid, EOK, NULL, 0); continue; }
  // req = int32 max length (0x10000); ignore its value except as a cap
  pkt = queue_pop_wait(timeout = 2 s);         // never hold a poll longer than ~4 s (HmiMain times out at 5 s)
  if (!pkt) pkt = HEARTBEAT_REQ;               // 00 04 05 00
  log("out", pkt); MsgReply(rcvid, 0, pkt.data, pkt.len);
}
```
**Startup queue** (enqueued when the first poll or first `_IO_CONNECT` on `out` is seen, in this order):
`0B REAL_DEVICE_ID`, `04 DEVICE_ID`, `0A COMM OK`, `07 REGISTRY (empty)` (bytes in section 3).

**Decoder / log format** (hex of the whole telegram, then):
- `hdr len=%d type=%d sub=%d`
- type 1: `CFG sub=%d b4=%02X FB=%02X INST=%02X b7=%02X` and name (`REG_PROXY` when `sub==0&&b4==5`, `REG_STUB` `sub==0&&b4==2`,
  `DEREG_STUB` `sub==1&&b4==2`, `type1/sub9` for `00 04 01 09`)
- type 2: `MOST dev=%04X fb=%02X inst=%02X fkt=%04X op=%X flags=%02X payload[..]`
- type 5 sub 1: `HEARTBEAT_RSP`; type 3: dump raw.

**Expected v0 behaviour on the emulator (untested predictions):** `MTP:Channel connect succeeded` on HmiMain stdout within the first
second after launch; a burst of `CFG REG_PROXY/REG_STUB` messages from HmiMain; after COMM OK + registry, status 7 and MOST requests
(Notification SetGet, FktID 0x001 per FBlock) show up in the log. HmiMain keeps running even if no MOST answers are produced
(no blocking dependency found), so the display path (M3/M4) is not held up.

**v0.1 (still no external data):** after HmiMain's type-1 registrations arrive, send a REGISTRY with **new** entries mirroring the
proxies it registered (key = running index 1..n, FB/Inst from `[5]/[6]`), then COMM OK again; answers to Notification requests with an
empty Status. This tests the ServiceBroker path (`0x08d198a4` registry add) without inventing vehicle data.

**v1 (feeding recorded/synthetic state):**
1. Table-driven responder keyed by (FBlock, Inst, FktID, OpType): answer `Get`/`SetGet` with `Status` (OpType 0xC) and push `Status` on
   notification subscriptions. Seed values from the HmiMain function proxies (`CPxy*`/`CSvcFunctionProxy` classes name each FktID; vehicle
   state e.g. ignition, clock, language, units) and from `private/captures/`/car sessions if the user later provides a read-only capture of
   the real traffic (the car side is `CicHighEceUsaSecond`'s `traceMTPMessages` / `[dia] SendMostTelegram` tracing - a user-run read-only task).
2. Record/replay: persist the logged HmiMain->fake telegrams (JSONL) and a script of fake->HmiMain telegrams with relative timing.
3. Support `MtpTaste`-style key input telegrams only after they are identified (separate client on a different port; **untested** which).
4. Shutdown/keep-alive: periodic heartbeat (period of the real one unknown, 2 s is a safe stand-in), answer type 3 shutdown queries.

---------------------------------------------------------------------------------------------------------------------

## Confidence summary

| Q | confidence | why |
|---|---|---|
| 1 transport/names | high (names, roles, long-poll model proven in both binaries); medium for `_IO_CONNECT` handling and the name1/name2 token order | code read on both sides + car `dev-ls` + slog timeline |
| 2 framing | high (4-byte BE header, MOST layout, registry layout, QNX-level reply ints) | same offsets seen on send and receive paths |
| 3 handshake | medium: reply sequence derived from the HmiMain state machine and handlers; HmiMain's registrations proven; real Second's exact order/timing not observed | state table decoded, no run |
| 4 payload layer | medium for layout (MOST tuple), **low** for the actual startup message catalogue (FBlock list needs a run of the fake) | callers are vtable-only |
| 5 failure behaviour | medium-high (assert handler decoded; timeouts proven) | assert flag semantics inferred from the r7 arg |
| 6 fake spec | actionable; every untested item is marked | - |

## Corrections / additions to earlier claims (append-only per CLAUDE.md section 8; docs/ not edited)
- `docs/IPC-PROTOCOL.md` section 6 / D4 ("which process serves the GMTP name is UNKNOWN"): resolved statically - the names are
  `mtp00-in`/`mtp00-out` (from `-c=`), served by `CicHighEceUsaSecond` (`CGMTPQNXChannel::bind`, `name_attach`); HmiMain is the QNX
  message client on both.
- `docs/BLUETOOTH-COMBUS-ARCHITECTURE.md` section 7.1 ("MOST dispatch bus over a named channel pair ... `MST_HEARTBEAT_REQ`"):
  confirmed; additionally the pair is **asymmetric** (`in` = upstream send/reply-with-length, `out` = downstream long-poll). Section
  7.1's "a third process can open the pair" is **not** supported: `mtp00-out` serves one poller; a second poller would just
  steal telegrams (inferred).
- `emu/m4-notes/hmimain-requirements.md` section 4 item 4: the `No CommAdapter provided` assert is unrelated to the bus (see section 5).
