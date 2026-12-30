# BMW CIC / Harman "BMW L6" — Forensic Dump Review

> **Provenance:** verbatim output of a read-only analysis subagent (`ses_d848491e5ffepE9i3SVDVcvQMt`), dispatched 2026-12-15, over `/Users/isaacrivas10/Personal/bmw/private/dumps/`.
> **Scope:** read-only; nothing modified, mounted, or executed. No files were written into `private/dumps/`.
> **Note:** Section numbering is the subagent's own. A follow-up section on inter-ECU connectivity (MOST / K-CAN / KOMBI / HUD) was requested but is **not** part of this output.

---

## Addendum — verified corrections (added 2026-12-15, after later probes)

The report below is preserved verbatim. The following points were later **proven wrong or superseded** by independent verification. Read these first; they override the body.

| # | Report said | Verified reality | Evidence |
|---|---|---|---|
| 1 | `fs0p2.img` is one IFS with 172 ELFs | **Two imagefs regions.** LZO boot IFS at `0x0` (4.86 MB stored → 10.9 MB, 135 dir entries); **uncompressed** imagefs at **`0x4c0000`** (73.4 MB, 368 entries). 503 dir entries total; 172 ELF magics, of which 67 are `ET_EXEC` | `dd skip=0x4c0000` → ASCII `imagefs`; `readelf` on both regions |
| 2 | `libm.so.2` / `libsocket.so.2` are **absent** — "the #1 gap" | **Never missing.** Both are in the boot IFS, mounted at `/lib` on the running unit, and **byte-identical** to the `private/dumps/lib-20261215/` FTP copy (`cmp` clean). `libsocket` exports 132 symbols (`socket`/`connect`/`gethostbyname`); `libm` exports 383 (`sin`/`sqrt`/`pow`) | `ifs.tsv` dir table; `cmp` |
| 3 | `bin/ln` listed in a `NEEDED` table | **Does not exist** anywhere in the firmware (0 hits) | `grep -a -o 'bin/ln' fs0p2.img` → 0 |
| 4 | §7 gap 1: `/lib` never captured | **Captured** — `private/dumps/lib-20261215/` (62 files, 4.9 MB) via FTP, plus it was always present inside the boot IFS | `lib_listing.txt` |
| 5 | §7 gap 3: `srv-starter-QNX` missing | **Still missing, and confirmed absent from `fs0p2`** (0 hits) — it must come from `fs0p0` or an unimaged fs. Re-scanning `fs0p2` will not find it | `grep -a -o 'srv-starter' fs0p2.img` → 0 |
| 6 | §6.3: "headers: none exist in the dump — you must supply an SDP" | SUPERSEDED. The real QNX 6.3.2 SDP was sourced, verified and extracted: headers, `shle` sysroot, GCC 3.3.5 | see `third_party/downloads/qnx632-sdk`, `third_party/qnx632-openssh` |
| 7 | §6.1: `e_flags` compatibility is a live concern | **Not a loader requirement.** The unit itself ships ten distinct values (`0x1`×4, `0x2`×21, `0x3`×4, `0x8`×27, `0x9`×87, `0xb`×3, `0xc`×6, `0x16`×4, `0x17`×6, `0x18`×10) | per-file `readelf -h` across the carve |
| 8 | iOS "Bottom line": `/lib` never captured blocks stub work | Superseded by #4 | — |
| 9 | Implicit: SDK libs are a drop-in for the unit's | **They are different builds.** Unit `libm.so.2` = `630SP2-1200` (2008-09-02), `libsocket.so.2` = `6.3.0SP1` (2004-10-28), `libc.so.2` = `632-1539`. The userland is a **mixture** of 6.3.0-SPx and 6.3.2 components | `QNX_info` strings per lib |
| 10 | #5 above, §5.4 bullet 1, §7 gap 3, Bottom line (c): `srv-starter-QNX` absent from every artefact / "confirmed absent from `fs0p2`" | **Wrong (correction added 2026-12-18).** It **is** in `fs0p2`, inside the LZO-compressed boot IFS: offset `0x4ac000`, 180,224 B, carved to `analysis/boot/`. The "0 hits" came from `grep` on the *compressed* image, which cannot match. Its restart semantics are now documented from code: `HmiMain` is `OnTerminate=IGNORE_ALL` (never restarted by the starter); `CicHighEceUsaRoot` is `RESTART_ALWAYS` + `FinalAction=SHUTDOWN_SYSTEM` | `docs/BOOT-CHAIN.md` §0, §4; `docs/DECOMPILATION-CAMPAIGN.md` T14 |
| 11 | §7 gap 4, Bottom line (c): `/usr/HBproject/CicHighEceUsaRoot` absent | **Wrong (correction added 2026-12-18).** Carved from the same `fs0p2` boot IFS: 4,946,792 B, sha256 `a3eb30d3…1360c7d4a` | `analysis/cicroot/README.md`, `analysis/cicroot/carve.py` |
| 12 | §5.4 conclusion: a filesystem backing the live `/usr` was never captured | **Still open** (checked 2026-12-18). `private/dumps/hdd-20261217/` holds `EFS_RO` and `hbdata` but no boot image: both `.boot` directories are empty | `docs/BOOT-CHAIN.md` §1, §8 |
| 13 | Row 12 above, and §5.4's evidence ("IFS has `inetd, multicored, ndr, …`; the live copy has `flashctl, dev-spi-hbfpga, dev-ssi-hbfpga, devc-ser8250hb, nice, on, pidin` and lacks those") | **§5.4's evidence is wrong; row 12 is withdrawn (correction added 2026-12-18).** Every file §5.4 lists as live-only is in the `fs0p2` boot IFS `usr/bin`: `pidin` (`0x74000`), `flashctl` (`0x336000`), `nice` (`0x354000`), `dev-spi-hbfpga` (`0x3ff000`), and `inetd` is there too (`0x4c6000`). The "live copy" is `files/usr_bin/bin/`: 25 files from `copie_scr.sh`'s `cp -R /usr/bin` to the USB stick, a copy that hit symlink errors on the way (`_LOG.txt:39`). A **partial copy** explains the missing names (INFERRED). Nothing here shows a second filesystem behind `/usr` (PROVEN: the listed files are in the IFS). `CicHighEceUsaRoot` is byte-identical live vs carve over 681,028 B (`CICROOT-LIVE.md`, PROVEN). Whether the running HmiMain matches the carve is still open: it is strongly indicated, and a read-only `/proc/<pid>/as` compare would settle it | `analysis/boot/ifs-directory-listing.txt:216,289,292,305,347`; `private/dumps/CICDUMP-20261215-1321/_LOG.txt:38-39` |
| 14 | §1.2: `fs0p4.img` is all `0xFF`, blank/unused | **Wrong (correction added 2026-12-30).** Only its first `0x40000` bytes are `0xFF`. At `+0x40000` (chip `0x6dc0000`) it holds BMW's recovery (programming) system: a boot image of 5,151,884 bytes, both checksums good (PROVEN) | `private/dumps/flash-20261215/fs0p4.img`, magic `eb 7e ff 00` at `0x40000`; `docs/research/BOOT-CHAIN.md`, addition of 2026-12-30 |

**Not superseded, and still load-bearing:** the ELF/SONAME inventory (§2), the `QNX_info` build provenance (§4), the boot chain and `LD_LIBRARY_PATH` (§5.1), the absent-signature-check finding, and the conclusion that the framework libraries export a usable mangled C++ `bmw`-namespace API.

---

# FORENSIC REVIEW — BMW CIC / Harman "BMW L6" head-unit dump set

**Scope:** read-only analysis of `private/dumps/CICDUMP-20261215-1321`, `private/dumps/flash-20261215`, `private/dumps/live-ftp-20261215`. Nothing was modified, mounted, or executed. Scratch output went to `$TMPDIR/opencode/carve/` only.

**Tooling caveat up front:** this macOS box has **no `readelf`** and **no GNU objdump**. `/usr/bin/objdump` is Apple LLVM 21 (`llvm-objdump`), which *does* parse SH4 ELF headers, program headers, `PT_DYNAMIC` (`-p` → SONAME/NEEDED) and section tables. It **cannot** read `.dynsym` on these files because the Harman libraries ship **without a `.dynsym` section header** (only the dynamic-segment `DT_SYMTAB`/`DT_HASH`). For dynamic-symbol counts I walked the hash table with a Python ELF reader (snippets given). No `eu-readelf`/`binutils` was installed.

---

## 0. Headline findings (read this first)

1. **`flash-20261215/fs0p2.img` is the single most valuable artefact and it is not a plain ELF directory** — it is a QNX **IFS boot image** (starts with startup-header signature `0x00FF7EBB`). I carved it: **172 SH4 ELFs**, all 4 KiB-aligned, and recovered the **complete filename/size/offset table** from its IFS directory structure. Every library table in §2 comes from that carve, not guesswork.
2. **The two application binaries exist only inside `fs0p2.img`.** `CicHighEceUsaRoot` and `HmiMain` are absent from both file-level dumps. I recovered them:
   - `HmiMain` = **19,611,648 B**, EXEC, 10 `DT_NEEDED`, **20,133** dynamic symbols.
   - The IFS contains only `/usr/HBproject/CicHighEceUsaSecond` (**34,553,856 B**, 24 `DT_NEEDED`, 1,599 dynsyms) — **the `CicHighEceUsaRoot` that `starter.cfg` actually launches is not present anywhere in this dump.** (The strings `CicHighEceUsaRoot` *and* `CicHighEceUsaSecond` both appear inside the 34 MB binary at `0x1d82e84`, and `START_L6ROOT`/`config_start_l6root.sh` confirm a Root-vs-Second boot-mode switch.)
3. **The Harman framework libraries are real shared objects and they export a mangled C++ API**: `/lib/dll/libCoreFramework.A.so` (**735** exports, **662** mangled `_Z…`, namespace `bmw`), `/lib/dll/libAppFramework.A.so` (**425** exports, 404 mangled), `/lib/dll/libhmibidi.so` (**76**). They have **no SONAME**, so they are `dlopen`-by-path objects, not link-time objects.
4. **Six libraries that nearly every app-layer binary needs are absent from every artefact**: `libm.so.2`, `libsocket.so.2`, `libasound.so.2`, `libGLES_CM.so.1`, `libcam.so.2`, and `libecpp-ne.so.4` (only `.3` exists). Root cause is provable: the dump script copies `/usr/lib` but **never `/lib`** (`copie_scr.sh:70  grab /usr/lib usr_lib`), and the IFS image's `/lib` only carries the *boot-minimal* set. **This is the number-one gap for your goal.**
5. **`libc.so.2` is the dynamic loader as well as the C library** (`/usr/lib/ldqnx.so.2` is a symlink → `/proc/boot/libc.so.2`, per the dump log). Everything that matters for linking C code against it works: **1,736 dynamic symbols, 1,717 named**, exporting `printf`, `memcpy`, `malloc`, `open`, `dlopen`, `pthread_create`, `longjmp`, `__stackavail` — but **not** `socket`/`recv`/`sin`/`cos` (those live in the missing `libsocket.so.2`/`libm.so.2`).
6. **No binary carries `DT_RPATH`/`DT_RUNPATH`** (verified across all 176 file-level ELFs + all 172 carved ones). Library resolution is *entirely* via `LD_LIBRARY_PATH`, whose canonical value is in `/proc/boot/.script`.
7. **There are zero headers, zero `.use`/`usemsg` files, zero `Makefile`/`*.mk`/`qconfig`/`.build`/`buildfile` artefacts anywhere in the dump** — confirmed by `find`. No `-l` link-time symlinks exist either (**0 symlinks** in either file-level dump; `cp` couldn't create them and FTP wouldn't preserve them).

---

## 1. INVENTORY

```
$ for d in CICDUMP-20261215-1321 flash-20261215 live-ftp-20261215; do
    printf "%-24s files=%-5s dirs=%-4s size=%s\n" "$d" \
      "$(find $d -type f|wc -l|tr -d ' ')" "$(find $d -type d|wc -l|tr -d ' ')" "$(du -sh $d|cut -f1)"; done
CICDUMP-20261215-1321    files=537   dirs=69   size= 19M
flash-20261215           files=10    dirs=1    size=128M
live-ftp-20261215        files=328   dirs=42   size= 35M
```

### 1.1 `CICDUMP-20261215-1321/` — **live filesystem pull over USB, produced by a script on the unit**

- Trigger: `/HBpersistence/copie_scr.sh` (present in the dump at `files/HBpersistence/HBpersistence/copie_scr.sh`). Its own log header: `CICDUMP start trigger=copie_scr`, `uname=QNX front 6.3.2 2009/10/30-15:33:18EDT HB_SH7785 shle`.
- Structure: `info/` (recon text: `system.txt`, `pidin.txt`, `mount.txt`, `root.txt`, `dev.txt`, `df.txt`, `ifconfig.txt`, `netstat.txt`, `starter.cfg`, `passwd.txt`, `shadow.txt`, `inetd.conf`), `files/` (a `cp -R` of `/etc`, `/proc/boot`, `/bin`, `/sbin`, `/usr/bin`, `/usr/sbin`, `/usr/lib`, `/usr/Hmi`, `/mnt/EFS_RO`, `/mnt/HBpersistence`, `/mnt/persistency`), `flash/` (empty).
- **It is a partial pull.** `/lib` is never copied. `cp -R` could not create any symlink (`Invalid argument` on FAT32), so 40+ symlink targets are missing (the log lists them all). 10 zero-byte files are legitimate empties (`*.swt` tokens, `START_L6ROOT`).

### 1.2 `flash-20261215/` — **raw per-partition flash images (the whole point)**

`_FLASHLOG.txt` documents exactly what each image is (`dd` of `/dev/fs0pN` to USB):

| image | size | header witness | what it is |
|---|---|---|---|
| `fs0p0.img` | 1,835,008 | `12 df 32 4f …` + **6×** `eb 7e ff 00` | boot partition; contains ≥1 **compressed** QNX startup/IFS image(s) (no plaintext `procnto`, high-entropy → compressed) |
| `fs0p1.img` | 786,432 | `10 00 4c ff … "QSSL_F3S"` … `/mnt/equalizing` | QNX **flash (F3S)** fs, mounted `/mnt/equalizing` |
| `fs0p2.img` | 78,643,200 | `eb 7e ff 00` (startup sig) + SH4 startup code | **the root IFS image** — 172 ELFs, full `/bin /sbin /lib /usr /etc` tree |
| `fs0p3.img` | 33,554,432 | `QSSL_F3S` … `/mnt/EFS_RO` | F3S fs, `/mnt/EFS_RO` (read-only), 44 ELFs (tools, DSP blobs, ResDB images) |
| `fs0p4.img` | 5,505,024 | all `0xFF` | blank/unused |
| `fs0p5.img` | 12,582,912 | `QSSL_F3S`, `SREC_1` | F3S fs, `/mnt/HBpersistence` |
| `fs0p6.img` | 786,432 | `QSSL_F3S` … `/mnt/logistics` | F3S fs, `/mnt/logistics` |
| `fs0p7.img` | 524,288 | `BIOSCTRL` … `PL_BiosGroup_sh7785_7534-4020-23…` | bootloader/platform config block |

Partition-to-mount mapping is confirmed by `info/mount.txt`:

```
/dev/fs0p6 on /mnt/logistics type flash
/dev/fs0p5 on /mnt/HBpersistence type flash
/dev/fs0p3 on /mnt/EFS_RO type flash
/dev/fs0p1 on /mnt/equalizing type flash
```

### 1.3 `live-ftp-20261215/` — **live FTP pull of a running system (same unit family, different day)**

`proc/boot`, `usr/HBproject`, `usr/Hmi/otf`, `mnt/EFS_RO`, `mnt/logistics`. **16 of 328 files are zero-byte**, including *the entire* `proc/boot/*` and *all* of `usr/Hmi/otf/*.so*`:

```
$ shasum -a256 live-ftp-20261215/proc/boot/libc.so.2
e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855   # = empty file
```

So for binaries, **trust CICDUMP, not live-ftp**.

### 1.4 Overlap / duplication

- `CICDUMP/files/EFS_RO/EFS_RO/*` ⊂ `live-ftp/mnt/EFS_RO/*` (same namespace, both from fs0p3). **But not identical**: `SHUP_L6_DRI350.bin` is `786432` B in CICDUMP and `1450792` B in live-ftp, different sha256 → **the CICDUMP copy is truncated** (768 KiB exactly). Treat the FTP copy as authoritative for large EFS blobs.
- `CICDUMP/files/proc_boot/boot/*` = the only usable copy of `/proc/boot` (FTP got 0 bytes).
- `CICDUMP/files/usr_lib/lib/*` = the only copy of `/usr/lib` (FTP didn't fetch it).
- `flash/fs0p2.img` **overlaps but does not equal** the live `/usr` — see §5.4. It is the *fallback* root (cf. `START_L6ROOT`), not necessarily the tree the unit booted.

---

## 2. ELF INVENTORY

### 2.1 Method (reproducible)

`file` census first, then a hash-table walk, because `objdump -T` cannot see the symbols:

```
$ file files/usr_lib/lib/*.so* | sed 's/.*: //' | sort | uniq -c
  … ELF 32-bit LSB shared object, Renesas SH, version 1 (SYSV), dynamically linked, stripped
  … ELF 32-bit LSB shared object, Renesas SH, version 1 (SYSV), dynamically linked, no section header
  … ELF 32-bit LSB executable,  Renesas SH, version 1 (SYSV), dynamically linked, interpreter /usr/lib/ldqnx.so.2, stripped
```

Exact dynamic-symbol count comes from the SYSV hash chain length:

```python
ho = v2o(DT_HASH); nb, nc = struct.unpack_from('<II', d, ho)   # nc == number of .dynsym entries
```

All are **ELF32, LSB (little-endian), machine 42 = EM_SH, SH-4A**. Types are cleanly `ET_EXEC` (has `PT_INTERP=/usr/lib/ldqnx.so.2`) or `ET_DYN` (SONAME-bearing, no interp).

**Header hygiene across the 176 file-level ELFs:**

| property | count |
|---|---|
| `ET_DYN` shared objects | 63 |
| `ET_EXEC` | 113 |
| **zero section headers** (program headers + `PT_DYNAMIC` only) | **46** |
| has `.symtab` | **0** ← all stripped of static symbols |
| has `.comment` | 28 (all QNX/EFS-supplied tools — see §4) |
| has `.GCC.command.line` | 0 |
| has `DT_RPATH`/`DT_RUNPATH` | **0** |

The 46 section-header-less objects include `libpal_core.so`, `libscfservice.so`, `libdsr.so`, `libtool`-family, and **`libCoreFramework.A.so`/`libAppFramework.A.so`/`libhmibidi.so`**. That is exactly the "stripped of `.symtab`, still exports `.dynsym`" case you asked about: **the `.dynsym` is intact and usable; only the section-header index is gone.**

### 2.2 The libraries you specifically asked about

| asked-for | present? | exact path in dump | SONAME | size (B) | dyn. exports | notes |
|---|---|---|---|---|---|---|
| **`libc.so.2`** | **YES** | `files/proc_boot/boot/libc.so.2` | `libc.so.2` | 421,888 | **1,736 entries / 1,717 named** | also *is* `ldqnx.so.2`; no `.symtab`; has `QNX_info` |
| `libm` | **NO** | — | (`libm.so.2` referenced **40×** in fs0p2) | — | — | **gap** — see §7 |
| `libsocket` | **NO** | — | (`libsocket.so.2` referenced **59×**) | — | — | **gap** |
| `libAppFramework` | **YES (as `lib/dll/libAppFramework.A.so`)** | fs0p2 `0x4927000` | **none** | 69,632 | **425 (404 mangled)** | `dlopen`-only |
| `libCoreFramework` | **YES (`lib/dll/libCoreFramework.A.so`)** | fs0p2 `0x4938000` | **none** | 122,880 | **735 (662 mangled)** | `dlopen`-only |
| `libHmiFramework` | **NO** | — | — | — | — | string `libHmiFramework` **0 hits** in any artefact. Harman's HMI layer here is `AppFramework`+`CoreFramework`+`hmibidi` |
| `libdspipc` | **YES** | `usr_lib/lib/libdspipc.so` + `lib/libdspipc.so` | `libdspipc.so` | 17,876 / 24,576 | 89 | |
| `libgf` | **YES** | `usr_lib/lib/libgf.so.1` | `libgf.so.1` | 103,677 | **360** | "Graphics Framework", `VERSION=632-1862` |
| `libcpp` / `libstdc++` / Dinkum | **`libcpp.so.3` + `libcpp.so.4`** (QNX Dinkum C++) | `lib/libcpp.so.3`, `lib/dll/libcpp.so.4` | `libcpp.so.3` / `.4` | 434,176 / 466,944 | 1,545 / 1,262 | **no `libstdc++`** anywhere (`libstdc++` = 0 hits); Dinkumware/Pljauer copyright present in both `libc.so.2` and `libcpp` |
| `libz` | **YES** | `usr_lib/lib/libz.so.2` | `libz.so.2` | 69,915 | 128 | |
| `libmbedtls` | **NO** | — | — | — | — | 0 hits. TLS/SSL is OpenSSL-ish: `HmiMain` contains `/usr/local/ssl/cert.pem`, `.../certs`, `.../private` |

### 2.3 Full shared-object table (SONAME → size / exports), root filesystem as carved from `fs0p2.img`

Reproduce with the two scripts given in §8. Condensed (path, SONAME, size, dynamic exports):

| path | SONAME | size | exports |
|---|---|---|---|
| `lib/libcpp.so.3` | `libcpp.so.3` | 434,176 | 1,545 |
| `lib/dll/libcpp.so.4` | `libcpp.so.4` | 466,944 | 1,262 |
| `lib/libecpp-ne.so.3` | `libecpp-ne.so.3` | 86,016 | 538 |
| `lib/libdspipc.so` | `libdspipc.so` | 24,576 | 89 |
| `lib/libusbdi.so.2` | `libusbdi.so.2` | 48,079 | 249 |
| `lib/dll/libfont.so.1` | `libfont.so.1` | 53,248 | 149 |
| `lib/dll/libhiddi.so.1` | `libhiddi.so.1` | 40,960 | 135 |
| `lib/dll/libCoreFramework.A.so` | **(none)** | 122,880 | 735 |
| `lib/dll/libAppFramework.A.so` | **(none)** | 69,632 | 425 |
| `lib/dll/libhmibidi.so` | **(none)** | 77,824 | 76 |
| `lib/dll/libbmwqkcp.so.1` | `libbmwqkcp.so.1` | 8,192 | 51 |
| `lib/dll/dspipc-dm642.so` | `dspipc-dm642.so` | 69,632 | 171 |
| `lib/dll/{devu-ehci,devu-ohci,devn-asix,devn-micrel8841,devn-mlb,npm-*}.so` | same | 29k–355k | 148–1,058 |
| `lib/dll/mmedia/*.so` (25 codecs/filters) | own name | 12k–274k | 49–498 |
| `usr/lib/libtools.so` | `libtools.so` | 626,688 | 651 |
| `usr/lib/libscp_core.so` | `libscp_core.so` | 176,128 | 338 |
| `usr/lib/libpal_core.so` | `libpal_core.so` | 57,344 | 317 |
| `usr/lib/libdsr.so` | `libdsr.so` | 405,504 | 211 |
| `usr/lib/libsqlite3.so.1` | `libsqlite3.so.1` | 471,040 | 837 |
| `usr/lib/libxml2.so.1` | `libxml2.so.1` | 602,112 | 1,478 |
| `usr/lib/libthirdparty_icu_3_5_bmw.so` | `…_bmw.so` | 1,191,936 | 2,858 |
| `usr/lib/libsvox.so` | `libsvox.so` | 741,376 | 191 |
| `usr/lib/libFF-T2K{,-cache,-fm}.so.*` | own | 9.7k/14k/263k | 44/60/249 |
| `usr/Hmi/otf/libBMWOTF{api,drvMCD,drvSerial,drvSocket}.so.n` | own | 6k–33k | 63–167 |
| `usr/lib/{fs-nt,libz.2,libexpat.2,libimg.1,libffb.2,libgf.1,libqdb.1,libmme.1,libmmedia.1,libaoi.1,libmmfilter.1,libsac,libsss_config,libhbsystime…}` | own | 8k–108k | 8–430 |
| `usr/lib/lib{audio,pal,sc,sa,rmss,monitor,prompter,recognition,spellmatcher,tn,unidb…}.so` | own | 16k–278k | 33–234 |

**Every one of these has a usable `.dynsym`** (the table above is *entirely* derived from `DT_HASH`/`DT_SYMTAB`, so a zero here would have been visible).

`/usr/lib` also contains 8 QNX **filesystem/resource-manager DLLs** (`fs-qnx6.so` 182 exports, `io-blk.so` 430, `fs-dos` 178, `fs-udf` 165, `cam-disk` 69 …). They are loaded with `io-blk`-style "module" semantics, not linked against.

---

## 3. DEPENDENCY GRAPH

### 3.1 The application (`/usr/HBproject/CicHighEceUsaSecond`, 34,553,856 B)

```
$ objdump -p 013_0x56d000.elf | sed -n '/Dynamic Section/,$p'
NEEDED libm.so.2           NEEDED libsqlite3.so.1
NEEDED libsocket.so.2      NEEDED libmme.so.1
NEEDED libasound.so.2      NEEDED libqdb.so.1
NEEDED libgf.so.1          NEEDED libusbdi.so.2
NEEDED libimg.so.1         NEEDED libxml2.so.1
NEEDED libGLES_CM.so.1     NEEDED libsac.so
NEEDED libhiddi.so.1       NEEDED libpal_core.so
NEEDED libfont.so.1        NEEDED libparsercreator.so
NEEDED libexpat.so.2       NEEDED libpdiparser.so
NEEDED libFF-T2K.so.2      NEEDED libdspipc.so
NEEDED libFF-T2K-cache.so.2  NEEDED libthirdparty_icu_3_5.so
NEEDED libFF-T2K-fm.so.1     NEEDED libecpp-ne.so.4
                           NEEDED libc.so.2
```

24 dependencies — this is the "everything" binary: eeprom/coding (`/dev/eeprom/Coding/Cod_Master/*`), DAB, camera, DSP, persistence.

### 3.2 The HMI (`/usr/Hmi/bin/HmiMain`, 19,611,648 B)

```
NEEDED libBMWOTFapi.so.2
NEEDED libproject_qnxapp_collect_srvlayermanager_client.so
NEEDED libCoreFramework.A.so
NEEDED libAppFramework.A.so
NEEDED libhmibidi.so
NEEDED libsocket.so.2
NEEDED libm.so.2
NEEDED libgf.so.1
NEEDED libecpp-ne.so.4
NEEDED libc.so.2
```

**This is the key architectural fact:** HmiMain does *not* get its HMI framework by injection — it **links directly against `libCoreFramework.A.so` + `libAppFramework.A.so` + `libhmibidi.so`** (which live in `/lib/dll/`, which *is* on the default `LD_LIBRARY_PATH`).

### 3.3 Boot / system binaries

| binary | type | interp | NEEDED |
|---|---|---|---|
| `procnto-instr` | EXEC | **none** | **none — fully static kernel+proc** |
| `devc-sersci` | EXEC | `/usr/lib/ldqnx.so.2` | *none resolvable* (`PT_DYNAMIC` has no `DT_STRTAB`/`DT_SYMTAB`; `objdump` warns "dynamic string table not found", 0 dynsyms) → effectively self-contained |
| `bin/{cat,cp,echo,gzip,inflator,login,mount,umount,mv,sync,hostname,uue,flashit,qconn,ksh}` | EXEC | ldqnx.so.2 | `libc.so.2` only (except `qconn`: `+libsocket.so.2`) |
| `sbin/{io-usb,io-net,pipe,mcd,devb-umass,ifconfig,route,sysctl,chkfsys,chkqnx6fs,devc-pty,devc-serusb_prolific}` | EXEC | ldqnx.so.2 | `libc.so.2` (+`libusbdi.so.2`+`libcam.so.2` for `devb-umass`) |
| `usr/bin/{pidin,pidinbt,multicored,ndr,dumper,srv-hddmgr,srv_drivehandler,vdev-*,dhcp.client,fs-nfs3,HBSerDev,qdblauncher,mme-update,proc_scriptlauncher,dev-nvram,usbPowerMonitor,inetd,scp}` | EXEC | ldqnx.so.2 | `libc.so.2` + (`libsocket.so.2`, `libecpp-ne.so.4`, `libusbdi.so.2`, `libpal_core.so`…) |
| `usr/sbin/{mme,qdb,qdbc,mmecli,io-media-margi,srv-dvdplayer,gracenote_srvr,srv-mmelauncher,ftpd,telnetd,pppd,ipf,ipnat,io-fs,fileset,sqlite_console}` | EXEC | ldqnx.so.2 | `mme`→`libm.so.2,libxml2.so.1,libc.so.2`; `qdb`→`libsqlite3.so.1,libz.so.2,libc.so.2`; `srv-dvdplayer`→`libmmedia.1,libaoi.1,libm.2,libdspipc,libecpp-ne.3,libc.2` |

### 3.4 SONAME version drift — **flag this**

| referenced SONAME | times referenced (fs0p2) | present in dump? |
|---|---|---|
| `libc.so.2` | 178 | ✅ (only `/proc/boot/libc.so.2`) |
| `libsocket.so.2` | 59 | ❌ |
| `libm.so.2` | 40 | ❌ |
| `libasound.so.2` | 29 | ❌ |
| `libecpp-ne.so.3` | 5 | ✅ `lib/libecpp-ne.so.3` |
| **`libecpp-ne.so.4`** | **19** | ❌ → **drift: `libCoreFramework.A.so`, `libAppFramework.A.so`, `libhmibidi.so`, `HmiMain`, `ndr`, `srv_drivehandler`, `HBSerDev`, `srv-hddmgr`, `qdblauncher` are all built against `.so.4`, but only `.so.3` ships in the root image** |
| `libcpp.so.3` / `libcpp.so.4` | 3 / 3 | ✅ both |
| `libthirdparty_icu_3_5.so` | 5 | ✅ as a **symlink** to `…_bmw.so` (proved by `_LOG.txt`) |
| `libGLES_CM.so.1` | (HmiMain/app) | ❌ |
| `libcam.so.2` | (`cam-*.so`, `devb-umass`) | ❌ |

There is **no `.so.N` → `.so` link-time name anywhere** (0 symlinks in the dumps), so `-lfoo` is impossible from these files as-is.

---

## 4. BUILD PROVENANCE (highest-value section)

### 4.1 The metadata carrier is a QNX section called **`QNX_info`**, not `PINFO` in the text sense

Every QNX `mk*`-produced binary embeds a `NAME=`/`DESCRIPTION=`/`DATE=`/`STATE=`/`HOST=`/`USER=`/`VERSION=`/`TAGID=` block. It is *not* found by `strings` grep for `NAME=` in the app binaries because it is a **section**, and the dump-level tools strip it. Extract with:

```
$ objdump -s -j QNX_info files/proc_boot/boot/libc.so.2
0000 4e414d45 3d6c6962 632e736f 0a444553  NAME=libc.so.DES
0010 43524950 54494f4e 3d432072 756e7469  CRIPTION=C runti
0020 6d65206c 69627261 72790a44 4154453d  me library.DATE=
0030 32303039 2f30372f 32372d30 393a3431  2009/07/27-09:41
0040 3a33362d 4544540a 53544154 453d7374  :36-EDT.STATE=st
0050 61626c65 0a484f53 543d636f 6d706275  able.HOST=compbu
0060 696c6432 0a555345 523d7073 70627569  ild2.USER=pspbui
0070 6c640a56 45525349 4f4e3d36 33322d31  ld.VERSION=632-1
0080 3533390a 54414749 443d3238 36340a    539.TAGID=2864.
```

→ `libc.so` · "C runtime library" · `2009/07/27-09:41:36-EDT` · `HOST=compbuild2` · `USER=pspbuild` · `VERSION=632-1539` · `TAGID=2864`.

**121 of 176** file-level ELFs carry `QNX_info`. Selected, verbatim:

| binary | DESCRIPTION | DATE | HOST | USER | VERSION | TAGID |
|---|---|---|---|---|---|---|
| `libc.so.2` | C runtime library | 2009/07/27-09:41:36-EDT | compbuild2 | pspbuild | **632-1539** | 2864 |
| `libgf.so.1` | Graphics Framework | 2010/03/16-11:02:37-EDT | compbuild2 | pspbuild | **632-1862** | 3264 |
| `libffb.so.2` | Software drawing routines used by graphics driver dlls | 2009/07/24-14:27:10-EDT | compbuild2 | pspbuild | 632-1537 | 2862 |
| `libimg.so.1` | Image library for the Graphics Framework | 2009/07/24-14:27:43-EDT | compbuild2 | pspbuild | 632-1537 | 2862 |
| `libz.so.2` | Compression/decompression library | 2009/08/05-14:30:50-EDT | compbuild2 | pspbuild | 632-1550 | 2875 |
| `libexpat.so.2` | XML parser expat library | 2009/05/27-11:01:58-EDT | compbuild | pspbuild | **630SP2-1473** | 2762 |
| `libsqlite3.so.1` | SQLite Library | 2010/09/16-20:09:11-EDT | dhcp-108-3 | builder | **20.10.23.1** | 3514@364127 |
| `libqdb.so.1` | QNX SQL Database Client Library | 2010/09/16-20:18:47-EDT | dhcp-108-3 | builder | 20.10.23.1 | 3514@364127 |
| `libmme.so.1` | MME Client library | 2010/09/16-20:21:59-EDT | dhcp-108-3 | builder | 20.10.23.1 | 3514@364127 |
| `libxml2.so.1` | libxml2 Library | 2010/09/16-20:10:19-EDT | dhcp-108-3 | builder | 20.10.23.1 | 3514@364127 |
| `mme` | MME Becker build | 2010/09/16-20:22:30-EDT | dhcp-108-3 | builder | 20.10.23.1 | 3514@364127 |
| `pidin` | Display system statistics | 2008/09/05-14:39:38-EDT | compbuild | pspbuild | 632-1205 | 2363 |
| `dumper` | Process crash dump file creation daemon | 2005/12/05-14:53:04-EST | worldbuild | pspbuild | 630SP2-166 | 719 |
| `devc-sersci` | Character device driver for the Serial Commincations Interface chip | 2006/10/04-10:39:07-UTC | sp2bsp | bsp | 1.0.0 | 193 |

`VERSION=` histogram across the 121 (`VERSION=` values are QNX *build IDs*, `632-xxxx` = QNX 6.3.2 build, `630SP2-xxxx` = 6.3.0 SP2): `632-1395`×11, `6.3.0`×29, `20.10.23.1`×12 (the MME/media stack — a *separate* product version), `632-1539`, `632-1862`, `630SP2-*` (many), `6.3.0SP2-234`×3 …

`HOST=` histogram: `compbuild`×25, `uberbuild`×20, `compbuild2`×15, `osbld`×12, `dhcp-108-3`×12, `osbuild.ott.qnx.com`×8, `worldbuild`×5, `OEKAN238`×4, plus `toolsbuild`, `sp2bsp`, `hwbuild`, `localhost`.
`USER=` histogram: `pspbuild`×41, `toolsbuild`×21, `osbuild`×20, `builder`×13, `oscomp`×4, then **named Harman engineers**: `JFelleisen`×5, `MKaya`×2, `TLink`×2, `OBrueggmann`×2, `Aabel`, `BAchauer`, `VSingh`, `WDoczkal`, `IRiesen`, `FOtto`, `HPReichert` (plus `root`, `bsp`, `hwbuild`).

### 4.2 `.comment` — GCC versions, only where not stripped

```
$ objdump -s -j .comment <file>    # 28 files, all QNX/EFS-supplied tools
```

Distinct compiler stamps observed:

- `GCC: (GNU) 2.95.3qnx-nto.20030930 20010315 (release)` — the QNX 6.2-era SH4 compiler, still in `netstat`, `fs-cifs`, `fdisk`, `mkqnx6fs`, `dev-adjmanager`.
- `GCC: (GNU) 3.3.5 (qnx-nto)` — QNX 6.3.x SH4 compiler (`opt/bin/tar`).
- `GCC: (GNU) 2.95.3` — bare 2.95.3 runtime objects.
- `GCC: (GNU) 3.4.4` — the **BMW/Harman-added** EFS binaries (`dev-dabatr2740`, `dev-dabpnp`, `mpegts-*`, `srv-siriustuner`, `thogs`, `codingtool`, `MetricChecker`, `ip-up`, `eject-cd`).

**No `.comment` on any Harman `/usr/lib` library or on `HmiMain`/`CicHighEceUsaSecond`** — their `.comment` (and `.symtab`) were removed at strip time. So the *application/framework* GCC version is **not determinable from `.comment`**; only the QNX `VERSION=632-…` tags and the `libcpp.so.3` ABI give you the toolchain family.

`.GCC.command.line` — **absent from all 176 files and all 172 carved files** (`grep -a -c ".GCC.command.line" fs0p2.img` → 0). No recorded `qcc` command lines.

`QNX_BUILDID` / `TAGID` — `QNX_BUILDID` string: **0 hits**. `TAGID=` exists only inside `QNX_info` (e.g. `TAGID=364127`, `TAGID=2864`).

### 4.3 Leaked build paths (the best evidence of how it was built)

From `strings` on the 34 MB application binary:

```
$Id: //Scalable_Platform/HMIController/Release/P002/Trunk/platform/devctrl/collect/browserEZ/src/BrowserVersionInfo.hbvi#49 $
!14!R:\\platform\common\isdb\gdb\main\private\GdbMainVersion.cpp!gdb_main 51.01!25.03.08!41!
!14!R:\\platform\common\isdb\lit\main\private\ISLitVersion.cpp!lit_main 3.7.11!09.02.09!41!
!14!R:\\platform\common\navigation\src\sysctrl\gnlog\private\ImplVersion.cpp!navigation_systemservice_gnlog 02.009!07.02.2007!41!
!14!R:\\platform\common\navigation\src\sysctrl\mostoverip\server\private\ImplVersion.cpp!navigation_systemservice_mostoverip 02.100!24.02.2009!41!
```

From the HMI binary:

```
../../../../tool/sdk/Frameworks/CoreFramework/Versions/A/include/DataContainer/Variant.h
lib/dll/libCoreFramework.A.so
lib/dll/libAppFramework.A.so
```

And third-party component banners inside the app:

```
Version=hydra_server 1.9.7 Date=20.03.2009
Version=isdb_access 1.13.0 Date=26.02.2008
Version=isdb_gdb 1.10.16 Date=11.06.09
Version=isdb_heap 1.2.19 Date=2010-02-25
Version=lit_main 3.7.11 Date=09.02.09
Version=trail_main 1.0.0 Date=16.05.06
```

**Conclusion with evidence:** the Harman code was authored on **Windows** (`R:\platform\…` drive paths, `$Id:`/Perforce `//Scalable_Platform/HMIController/Release/P002/Trunk/…`) and cross-compiled for **QNX Neutrino 6.3.x / SH4** with **QCC (`GCC 3.3.5 qnx-nto` era, with 3.4.4 and legacy 2.95.3 objects present)**, producing `-shared` objects whose C++ runtime is QNX's Dinkum `libcpp.so` (`.so.3` and `.so.4` coexisting). The Harman SDK is laid out as `<sdkroot>/tool/sdk/Frameworks/{Core,App}Framework/Versions/A/{include,…}` with runtime DLLs in `lib/dll/`.

### 4.4 Build artefacts in the tree — **none**

```
$ find CICDUMP... live-ftp... -type f \( -name '*.h' -o -name '*.mk' -o -name 'Makefile*' \
      -o -name '*.use' -o -name 'buildfile*' -o -name 'qconfig*' -o -name 'common.mk' \
      -o -name '.build' -o -name '*.a' -o -name '*.o' \)
(no output)
$ grep -a -c qconfig flash-20261215/fs0p2.img    → 0
```

No headers, no `usemsg`, no `*.use`, no object archives, no `qconfig.mk`, no `.build`/`buildfile`. `qcc` appears 5× — only as a broken symlink name in the dump log, not a file.

---

## 5. PROCESS / BOOT MODEL

### 5.1 Boot chain

1. **`fs0p0`** (compressed startup image) runs the SH4 IPL/startup, decompresses and starts `procnto-instr`. `/proc/boot` then contains exactly:

```
$ ls files/proc_boot/boot
.script  devc-sersci  libc.so.2  pci-l6_B001.cfg  procnto-instr  server.cfg
```

2. **`/proc/boot/.script`** is the boot script. Decompressed (it is a binary-encoded `mkifs` script), it reads:

```
/proc/boot/devc-sersci -e -F -H -t0,48 -r60 -b57600 -c49500000/16 scif1
/proc/boot/devc-sersci -e -F -H -t0,48 -r60 -b57600 -c49500000/16 scif0
PATH=/proc/boot:/bin:/sbin:/usr/sbin:/usr/bin:/usr/Hmi/bin:/mnt/EFS_RO/bin:/mnt/EFS_RO/sbin:/mnt/EFS_RO/usr/bin:/mnt/EFS_RO/opt/bin:/mnt/EFS_RO/usr/sbin
LD_LIBRARY_PATH=/proc/boot:/lib:/lib/dll:/usr/lib:/usr/Hmi/otf:/mnt/EFS_RO/Hmi/lib:/mnt/EFS_RO/lib/dll:/mnt/EFS_RO/usr/lib
SYSNAME=nto  TERM=vt100  MALLOC_MMAP_NOZERO=1
[2]/dev/ser1 "Welcome QNX6.3 - Harman/Becker BMW L6" "STARTING OptMain BOOT SCRIPT"
/usr/bin/slogger -s128
/usr/bin/srv-starter-QNX -c /etc/starter.cfg -vvv -g -u
/bin/login
/usr/bin/pidin  /usr/bin/pidin syspage  /bin/sloginfo
```

**This is the single most important line for you:** the canonical `LD_LIBRARY_PATH`. Everything the system does to find a `.so` relies on this, since **no binary has RPATH**.

3. **`srv-starter-QNX`** reads `/etc/starter.cfg` (`DynamicConfig version="24"`, `VariantName=CicHighEceUsa`) — 69 processes, 64 interfaces, 6 env overrides, 50 packages. Each `<Process>` has `Name`, `Args`, `Prio`, `Partition=System`, `StartParam` (`BACKGROUND` | `DETACHED_DAEMON` | `BACKGROUND_SILENCE`), `OnTerminate` (`RESTART_ALWAYS` etc.), `MaxProcessRestarts`, `ProvidesInterface`/`RequiresInterface` numbers. `<Package>` groups processes with `RequestState` RUN/STOP and `EntryAction` (`CHANGE_WORKING_DIR /usr/HBproject`, `GOTO_BACKGROUND`, …).

### 5.2 Layer map (from `starter.cfg` + `pidin.txt`)

| layer | processes |
|---|---|
| **kernel/proc** | `procnto-instr` (static) |
| **drivers / resource managers** (all `dev*`/`io-*`/`fs-*`) | `pci-sh7785`, `dev-mlb`, `io-display`, `dev-sysregs`, `dev-ipc`, `vdev-tunnelipc`, `vdev-eeprom`, `dev-videoctrl`, `io-audio`, `dev-dspipc`, `devf-generic`, `dev-mv2trace`, `devb-eide-hbfpga`, `io-media-margi`, `dev-spi/ssi-hbfpga`, `devc-ser8250hb`, `io-usb`, `io-net`, `mcd`, `pipe`, `vdev-fsys-dbc`, `srv-hddmgr`, `dev-adjmanager`, `dev-dab*`, `mpegts-*`, `srv-siriustuner` |
| **infrastructure / services** | `slogger`, `srv-starter-QNX`, `layermanager`, `multicored` (`multicored on /hbsystem/multicore type multicore`), `ndr`, `dumper`, `qdbc`/`qdb`, `mme` (+`mmecli`, `srv-mmelauncher`), `gracenote_srvr`, `srv_drivehandler`, `tracelogger`, `inetd`, `ftpd`, `telnetd`, `dhcp.client`, `if_up`, `netinit.sh` |
| **app layer** | **`/usr/HBproject/CicHighEceUsaRoot --bp`** (Prio 10, `RESTART_ALWAYS`, `FinalAction=SHUTDOWN_SYSTEM` — *if the app dies the car reboots*), and **`/usr/Hmi/bin/HmiMain -c=MTP,mtp00-out,mtp00-in -mp=11 -p1=11 -h -z=2 -p5=9`** (Prio 11, requires interfaces 16/33/40/39) |
| **plugins** | `/usr/Hmi/otf/BMWOTFagent` (dlopens `libBMWOTFapi.so.{1,2,3}` + `libBMWOTFdrv{Socket,Serial,MCD}.so.1`), `mme` codecs in `/lib/dll/mmedia/`, `/mnt/EFS_RO/Hmi/data/ro/Plugins/{PIM,A4AApp,TerminalUIApp}` (`libPIM.so`) |

### 5.3 How a NEW process gets started at boot — concretely

Paths, in order of intrusiveness:

1. **`/etc/starter.cfg`** — add a `<Process>` + a `<Package>` with `HostsProcess`, then restart `srv-starter` (or reboot). Everything is plain XML; `EnvironmentTable` lets you set `LD_LIBRARY_PATH` per process. **Constraint: `/etc` is `dr-xr-xr-x` on a RAM-backed IFS image** (`ls -l /` in `info/root.txt`), so an edit does not survive reboot. To make it stick you must rebuild the `fs0p2` image, or add the process from a script that runs after mount.
2. **`/HBpersistence/copie_scr.sh`** shows the supported "run something at boot from the writable flash" pattern: `/mnt/persistency` = `/mnt/HBpersistence` (flash, `drwxrwxr-x`), and `/bin/if-test -n -f … /bin/createHBpersistence.sh` is the hook mechanism. `/mnt/persistency/START_L6ROOT` is the flag that makes the unit "start the main application from the original files built into the read-only IFS" (verbatim from `config_start_l6root.sh`), and `config_start_nol6root.sh` removes it to make the unit "not start the main application".
3. **`inetd` is enabled** with `ftp stream tcp nowait root /usr/sbin/ftpd in.ftpd -l` and `telnet … telnetd`. `passwd` has `root:x:0:0:…:/bin/ksh` and `shadow` has a DES hash (`root:<REDACTED: the hash is in private/FINDINGS.md>:…`), so **telnet needs the password** (`/etc/shadow` is in the dump; the hash is crackable offline, but I did not attempt it).
4. **`/mnt/hbuser`, `/mnt/hbdata`, `/mnt/hbmedia`, `/mnt/hbdebug`** are HDD `qnx6` mounts with `drwxrwxr-x` — writable and persistent. `/tmp` is `-> /dev/shmem` (RAM).

### 5.4 The `/usr` discrepancy you must know about

`.script` launches `/usr/bin/srv-starter-QNX`, and `pidin.txt` shows `4 1 in/srv-starter-QNX 30r RECEIVE`. But:

- `srv-starter-QNX` exists in **no** artefact (`find` → empty; 0 hits in `fs0p2`).
- The IFS `/usr/bin` set ≠ the live `/usr/bin` set: IFS has `inetd, multicored, ndr, scp, vdev-flexgps, vdev-medialaunch, proc_scriptlauncher, mme-update, dev-nvram, srv_drivehandler`; the live copy has `flashctl, dev-spi-hbfpga, dev-ssi-hbfpga, devc-ser8250hb, nice, on, pidin` and lacks those.

→ **At least one filesystem backing the live `/usr` (and `/lib`) was never captured.** The IFS image is the *fallback* root, not necessarily the one the unit booted. This single fact explains almost every "missing library" below.

---

## 6. "ALONGSIDE" FEASIBILITY

### 6.1 Can an independently built SH4 binary link against the app-layer libraries?

**Yes for the `/usr/lib` and `/lib` SONAME-bearing libraries — with real caveats.**

- Every shared object has a complete, valid `SYSV .hash` + `.dynsym` (§2.3). Nothing is "fixed-address intra-binary only": `HmiMain` itself resolves **10 external `DT_NEEDED` libraries at load time**, which is proof the API surface is dynamically reachable.
- The ABI matches: `ELF32 / LSB / EM_SH / e_flags 0x8 or 0x9` on every library and executable.
- **Caveats (all verified):**
  - **No SONAME on the three framework libs** (`libCoreFramework.A.so`, `libAppFramework.A.so`, `libhmibidi.so`) → you cannot `-l` them; you must `dlopen("/lib/dll/libCoreFramework.A.so")` and resolve mangled names, or link against the `.so` file path directly.
  - **`libCoreFramework`/`libAppFramework` are C++** with Dinkum ABI (`libcpp.so.3`/`.4`), namespace `bmw`, e.g. `_ZN3bmw11BasicStringIcE7releaseEv`, `_ZN3bmw7Message6setMapERKNS_3MapIjNS_7VariantEEE`, `_ZN3bmw9PluginApp8activateEv`, `_ZN3bmw13StringEncoder15writeCharBufferERNS_6ParcelEPKc`. To use them from your own code you must compile with the **same** `libcpp` version/name-mangling (`.so.3` vs `.so.4` — **both exist**, so you must decide which ABI you are on; `HmiMain` wants `.so.4` via `libecpp-ne.so.4`, which is **missing**).
  - `.symtab` is gone everywhere, so no debug names, no types, no C++ demangling help beyond `c++filt`.
  - No `.so` unversioned names → declare the SONAME yourself at link (`-l:libgf.so.1` or `-Wl,-h,libgf.so.1`).

### 6.2 Is `libc.so.2` good enough to link C code?

**Yes — it is the best-provided artefact in the dump.**

```
$ python3 elfinfo.py files/proc_boot/boot/libc.so.2
type=DYN  SONAME=libc.so.2  size=421888  dynsym=1736 (1717 named)  shnum=3
exports: printf ✓ memcpy ✓ malloc ✓ open ✓ dlopen ✓ pthread_create ✓ longjmp ✓ __stackavail ✓ clock_gettime ✓ write? …
exports NOT present: socket, recv, sin, cos, sqrt
```

The dynamic symbol table is intact and dereferenceable; you can build a `.so`-stub or an import library from it and link normal C against it. **But**: `printf` yes, `socket()` no, `sin()` no — those come from `libsocket.so.2`/`libm.so.2`, which are **not in the dump**. Practically this means a C program using only stdio/stdlib/string/pthread is linkable *today*; anything with sockets or math is **not**.

### 6.3 Smallest viable "hello, alongside"

Given what is actually present:

```c
/* hello.c — links and runs with what the dump contains */
#include <stdio.h>
int main(void){ printf("hello, alongside\n"); return 0; }
```

- **Headers: none exist in the dump.** You must supply your own — i.e. a **QNX Neutrino 6.3.x SH4 (`ntoarmv7`-equivalent: `ntoshle`) toolchain/SDP**, which is the only way to get matching `stdio.h`, `sys/neutrino.h`, etc. Nothing in these directories lets you compile without it.
- **Libs:** `libc.so.2` (as `/proc/boot/libc.so.2`, symlinked from `/usr/lib/ldqnx.so.2`). Link with the SONAME recorded explicitly.
- **Loader:** the binary must declare `PT_INTERP=/usr/lib/ldqnx.so.2` (that is what every EXEC here does) and `/usr/lib/ldqnx.so.2` must exist — it does, as a symlink to `/proc/boot/libc.so.2` (proved: `_LOG.txt`, `cp -R: Can't create symbolic link …/usr_lib/lib/ldqnx.so.2 --> /proc/boot/libc.so.2`).
- **Runtime:** set `LD_LIBRARY_PATH=/proc/boot:/lib:/lib/dll:/usr/lib:/usr/Hmi/otf` exactly as `.script` does (no RPATH anywhere), put the binary somewhere writable+executable (`/mnt/hbuser`, `/mnt/HBpersistence`, `/tmp`, `/fs/usb0`), and start it (`telnet` + `ksh`, or a `starter.cfg` entry, or a boot-time hook).
- **ABI caveats:** little-endian SH4; `e_flags` must land in the `0x8/0x9` family to match; **`libcpp` must not be pulled in** unless you commit to `.so.3` or `.so.4`.

### 6.4 What would BLOCK a standalone process today

1. **Missing system libs** (§3.4/§7): `libm.so.2`, `libsocket.so.2`, `libasound.so.2`, `libGLES_CM.so.1`, `libcam.so.2`, `libecpp-ne.so.4`. You literally cannot link sockets/math, and `HmiMain`'s own dependency chain is **incomplete in this dump** (`libecpp-ne.so.4` absent while `libCoreFramework.A.so` requires it).
2. **No headers / no qconfig / no `.so` dev symlinks** → you cannot compile *or* `-l` anything without an external QNX 6.3.2 SDP.
3. **No signature checks observed — but no evidence either way.** The only signed/cert artefacts are `fcert.swt`, `rcert.swt`, `scert.swt` and `/dev/eeprom/Coding/Signature`, which belong to the software-update/coding flow, not to process launch. I found **no** ELF-signature verification, no `fs-verity`-like check, and `starter.cfg` launches by plain path. So I would say "no blocker proven; enforcement not determinable from this dump".
4. **Root is a RAM-backed IFS with `/etc` and `/usr` read-only** (`dr-xr-xr-x` in `info/root.txt`). Writes vanish on reboot. Persistent placement must go to `/mnt/hbuser` / `/mnt/hbdata` / `/mnt/HBpersistence` (all `drwxrwxr-x`).
5. **Interactive access needs the root password** (`/etc/shadow` DES hash present). FTP is open via `inetd` and evidently already used.
6. **`CicHighEceUsaRoot` is not in the dump at all** — only `…Second`. So you cannot inspect the exact binary the starter launches; if you want to hook *that* process's linkage you are missing your subject.
7. **`/lib` was never captured**, so you cannot enumerate the real live `libm`/`libsocket`/`libasound`/`GLES` versions → **SONAME-level compatibility is unverifiable**, which is precisely the thing that breaks stubs.

---

## 7. GAPS (what this dump cannot tell you)

| # | missing | consequence | how I know |
|---|---|---|---|
| 1 | **`/lib`** (entire directory) | no `libm.so.2`, `libsocket.so.2`, `libasound.so.2`, `libGLES_CM.so.1`, `libcam.so.2`, `libecpp-ne.so.4`; cannot link sockets/math; cannot verify ABI drift | `copie_scr.sh:70 grab /usr/lib usr_lib` — no `/lib` line; absent from `ifs_table.txt` (`lib/*` = 58 entries, none of the above) and from `/usr/lib` |
| 2 | **`/lib/dll` live contents** | `libCoreFramework.A.so`/`libAppFramework.A.so`/`libhmibidi.so` recovered only from the *fallback IFS*; live versions unknown | FTP pulled no `/lib`; IFS `/lib/dll` = the 3 framework libs + net/usb/graphics DLLs + `mmedia/*` |
| 3 | **`/usr/bin/srv-starter-QNX`** | the process manager itself is missing → cannot verify how `starter.cfg` is parsed/validated, restart semantics, or per-process env | `find` → none; 0 hits in `fs0p2`; but running per `pidin.txt` |
| 4 | **`/usr/HBproject/CicHighEceUsaRoot`** | the actual app binary (vs `…Second`) | only `…Second` present in IFS dir table |
| 5 | **No headers, no `qconfig.mk`/`.build`/`buildfile`/`*.use`/`*.mk`, no `.a`, no source** | cannot rebuild or even compile; build flags unknown (`e_flags 0x9` vs `0x17` vs `0x18` unexplained) | `find … -name '*.h' -o -name '*.mk' …` → 0 |
| 6 | **No `.so` (unversioned) or dev symlinks** | `-lfoo` impossible; every link must name the SONAME | `find -type l` → **0** in both file-level dumps |
| 7 | **`.comment` stripped from all Harman libs** | exact GCC version for app/framework code unknown (only QNX `VERSION=632-*` and `libcpp` family) | 28/176 have `.comment`, all EFS tools |
| 8 | **HDD partitions `hd0t77[.1-.5]`** (`/mnt/hbnavi`, `hbcddb`, `hbdata`, `hbuser`, `hbmedia`, `hbdebug`) | where the live `/usr` almost certainly lives; also where `SDS.iso`/`MISC.iso` navi content sits | `info/mount.txt` lists them; no image for them in `flash/` |
| 9 | **fs0p0 unpacked** | the compressed boot IFS (would contain `procnto`, `/proc/boot`, and possibly more libs) | 6× `0x00FF7EBB`, no plaintext `procnto`, 0 carvable ELFs |
| 10 | **Truncated/corrupt copies** | `CICDUMP/…/SHUP_L6_DRI350.bin` is 768 KiB vs 1,450,792 B on live FTP (different sha256); **all 16 FTP `proc/boot` + `Hmi/otf` files are 0 bytes** | `shasum -a256`, `find -size 0` |
| 11 | **`libHmiFramework`, `libmbedtls`, `libstdc++`** | **they do not exist on this platform** — don't plan around them | `grep -a -c` → 0 across `fs0p2` and all files |
| 12 | **`inetd.conf`-referenced `/etc/services`** | `services.txt` = `No such file or directory` | recon log |

What I would ask for next, in priority order: (a) `tar` of `/lib` and `/lib/dll` from the unit (or a `ls -lR /lib /lib/dll` + sizes), (b) a byte-exact copy of `/usr/bin/srv-starter-QNX` and `/usr/HBproject/CicHighEceUsaRoot`, (c) `uname -a; ls -lR /lib /usr/lib` captured as text so versions are provable, (d) the QNX 6.3.2 SDP (or at least its SH4 `usr/include` + `qconfig.mk`).

---

## 8. Exact commands used (reproducible)

**Carve ELFs out of the root IFS image** (the single most useful step — no mount needed):

```python
# $TMPDIR/opencode/carve/extract.py  (core loop)
data = open("private/dumps/flash-20261215/fs0p2.img","rb").read()
off = 0
while True:
    i = data.find(b"\x7fELF", off)
    if i < 0: break
    off = i+1
    if data[i+4] != 1 or data[i+5] != 1: continue          # ELF32, LSB
    (et,em,ev,en,pho,sho,fl,eh,pes,phn,ses,shn,shx) = struct.unpack_from("<HHIIIIIHHHHHH", data, i+16)
    if em != 42: continue                                   # EM_SH
    span = 52
    for p in range(phn):
        t,po,pv,pp,pfs,pms,f,a = struct.unpack_from("<IIIIIIII", data, i+pho+p*32)
        span = max(span, po+pfs)
    if shn: span = max(span, sho+shn*ses)
    open(f"{n:03d}_0x{i:x}.elf","wb").write(data[i:i+span])
```

**Recover the IFS filename table** (entry = `[u32 offset][u32 size][NUL-terminated path]`, image offset = `field + 0x4C0000`):

```python
for m in re.finditer(rb'[A-Za-z0-9_+./-]{3,80}\x00', data[0x4b0000:0x520000]):
    name = m.group()[:-1].decode(); i = m.start()+0x4b0000
    off, size = struct.unpack_from('<II', data, i-8)
    if data[off+0x4C0000:off+0x4C0000+4] == b'\x7fELF':
        print(hex(off+0x4C0000), size, name)
```

(Validated independently: `usr/sbin/mme` → size `0x134001` = 1,261,569 B, exactly the `ls -l` size from the live dump; same for `usr/bin/dumper` = 24,103 and `bin/flashit` = 13,707.)

**Headline / dependency data:**

```bash
objdump -p <elf> | sed -n '/Dynamic Section/,$p'      # SONAME + NEEDED (works on SH4)
objdump -S <elf>                                      # section table (fails: 46 files have none)
objdump -s -j QNX_info <elf>                          # ★ QNX build metadata
objdump -s -j .comment <elf>                          # GCC version where not stripped
file <elf>                                            # 32-bit LSB shared object / executable, Renesas SH
```

**Dynamic-symbol count** (because `objdump -T` says "dynamic string table not found" on these):

```python
ho = v2o(DT_HASH); sym = v2o(DT_SYMTAB); st = v2o(DT_STRTAB)
nb, nc = struct.unpack_from('<II', d, ho)             # nc == entry count
names = [cstr(st + struct.unpack_from('<I', d, sym + k*16)[0]) for k in range(1, nc)]
```

**Missing-library proof:**

```bash
grep -a -o -E 'lib[A-Za-z0-9_+.-]+\.so(\.[0-9]+)?' private/dumps/flash-20261215/fs0p2.img | sort | uniq -c | sort -rn
grep -n 'grab ' private/dumps/CICDUMP-20261215-1321/files/HBpersistence/HBpersistence/copie_scr.sh
```

---

### Bottom line

The library layer is **genuinely dynamic, SONAME-based, with intact `.dynsym`** — a separately compiled SH4 process *can* sit alongside BMW's stack, and the HMI framework (`bmw`-namespace C++ in `libCoreFramework.A.so` / `libAppFramework.A.so` / `libhmibidi.so`) is linkable/`dlopen`-able in principle. What stops you today is not a design barrier in the binaries: it is **(a) `/lib` was never captured**, so `libm`/`libsocket`/`libasound`/`GLES`/`libecpp-ne.so.4` are missing and `HmiMain`'s own dependency chain is already broken in the dump; **(b) no headers or toolchain artefacts of any kind**; and **(c) the two binaries you most want to study (`srv-starter-QNX`, `CicHighEceUsaRoot`) are absent**, while the root image you *do* have (`fs0p2`) is the fallback variant, not the live `/usr`.

---

## Correction 2026-12-20 (CLAUDE.md §8, §7)

An earlier version of this document quoted the `root:` line of the car's `/etc/shadow` (section 5, the account files). That line is a
password hash, which CLAUDE.md §7 forbids outside `private/FINDINGS.md`. It has been replaced in place by a pointer to `private/FINDINGS.md`;
nothing else in this document was changed. The hash is still present in the git history before this commit (history rewrite: the user's
decision, see the review of 2026-12-20).
