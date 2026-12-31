# Who owns what

Required Notice: Copyright (c) 2026 isaacrivas10 (https://github.com/isaacrivas10)

The code and documents of this project that isaacrivas10 wrote are licensed under the **PolyForm Noncommercial License 1.0.0**
([LICENSE.md](LICENSE.md)): use, study, change and share them for any noncommercial purpose. That license covers **only** our own work.

Everything listed below belongs to others. **We do not own it and we do not license it to you**; each part keeps its owner's terms. Where
we extend or patch such a part, our changes are under that part's license, not under ours.

This is a private, noncommercial project. It is not affiliated with, endorsed by or supported by BMW, Harman, QNX / BlackBerry, Google or
any project named here. Product names and trademarks belong to their owners and are used only to say what the software works with.

## Parts with an open license

| Part | Owner | License | What is ours |
|---|---|---|---|
| `emulator/qemu/patches/` (changes to QEMU, which `cic qemu build` downloads) | the QEMU project and its contributors | QEMU as a whole: GPL-2.0; every patched file keeps the license in its header ([text](LICENSES/GPL-2.0.txt)) | the patches: GPL-2.0-or-later |
| `third_party/doomgeneric` (submodule, not copied here) | ozkl and contributors; Doom source: id Software | GPL-2.0 | nothing |
| `car/apps/doom/` (platform layer, built into one program with doomgeneric) | isaacrivas10, except the files named under "Without a license" | GPL-2.0-or-later | our files there; our parts of the display files that other apps also use (`lmgr.*`, `qnx_backend.*`) are also under PolyForm Noncommercial 1.0.0 |
| `emulator/guest/startup/vendor-qnx650/` | QNX Software Systems | Apache-2.0, notices in the files ([text](LICENSES/Apache-2.0.txt)) | any change to them: Apache-2.0 |
| `car/apps/aa/hd/c64avc-argb1555.patch` (a change to the c64avc video decoder, which `hd/build-decoder.sh` takes from the bmw-cic-androidauto submodule) | wdijahah (bmw-cic-mmi) and josemalm32 | GPL-3.0 ([text](LICENSES/GPL-3.0.txt)) | the patch: GPL-3.0 |
| `car/wifi/` (built into one program with the USB, radio and WPA2 parts of bmw-cic-mmi, which `build.sh` takes from a clone; Mbed TLS: Apache-2.0 or GPL-2.0-or-later; the stick's firmware: Realtek's license, not copied here) | wdijahah (bmw-cic-mmi) and isaacrivas10 | GPL-3.0 ([text](LICENSES/GPL-3.0.txt)) | our files there: GPL-3.0-only |
| `car/wifi/net/cicwlan/rtw8821c_data.h` (the RTL8821C's register names, start-up tables and power sequences, taken as data from Linux rtw88 v6.12 by `tools/gen_rtw88.py`) | Realtek Corporation | BSD-3-Clause (rtw88 is offered as "GPL-2.0 OR BSD-3-Clause"; copyright notice and license text are in the file) | the generator, and all other files of `car/wifi/net/`: PolyForm Noncommercial 1.0.0 |
| `car/wifi/net/cicwlan/fw/rtw8821c_fw.bin` (the stick's firmware, unmodified, from linux-firmware tag 20241210; cicwlan loads it into the stick's RAM) | Realtek Semiconductor Corporation | Realtek's firmware license ([text](car/wifi/net/cicwlan/fw/LICENCE.rtlwifi_firmware.txt)): redistribution in binary form without modification, with the notice; no reverse engineering; its patent license names open-source operating systems only | nothing |
| `car/bluetooth/fw/rtl8821c_fw.bin`, `rtl8821c_config.bin` (the firmware of the stick's Bluetooth, unmodified, `rtl_bt/` of linux-firmware as of 2026-12-30; cicbt loads it into the stick's RAM) | Realtek Semiconductor Corporation | Realtek's firmware license ([text](car/bluetooth/fw/LICENCE.rtlwifi_firmware.txt)): redistribution in binary form without modification, with the notice; no reverse engineering; its patent license names open-source operating systems only | nothing |
| Mbed TLS, linked into `cicwlan` (taken by `car/wifi/net/cicwlan/build.sh` from the bmw-cic-androidauto submodule's own submodule, not copied here) | The Mbed TLS Contributors | Apache-2.0 or GPL-2.0-or-later | nothing |
| `third_party/qnx632-openssh` (submodule, not copied here) | chundla; OpenSSH: the OpenBSD project and others | BSD-2-Clause; OpenSSH's own licenses | the build recipe `car/installer/build-sshd.sh` |
| [Bumble](https://github.com/google/bumble) (installed with pip, not copied here), used by `emulator/combox_bt.py` for the simulated Bluetooth chip and phone | Google LLC | Apache-2.0 ([text](LICENSES/Apache-2.0.txt)) | `combox_bt.py` |
| [sounddevice](https://github.com/spatialaudio/python-sounddevice) with [PortAudio](https://www.portaudio.com) (installed with pip, not copied here), used by `emulator/combox_bt.py` for the computer's microphone | Matthias Geier; Ross Bencina, Phil Burk | MIT | nothing |
| `car/apps/car/font.h` (letters drawn from the font Barlow) | The Barlow Project Authors | SIL Open Font License 1.1 ([text](car/apps/car/font/OFL.txt)) | the conversion `font/make.swift` |

## Parts with a noncommercial license

| Part | Owner | License | What is ours |
|---|---|---|---|
| `third_party/bmw-cic-androidauto` (submodule, not copied here): libcicaa, cicaalive, dspload; its own submodule Mbed TLS is Apache-2.0 or GPL-2.0-or-later | josemalm32 | PolyForm Noncommercial 1.0.0. Required Notice: Copyright (c) 2026 josemalm32 (https://github.com/josemalm32) | the programs around it in `car/apps/aa/`, which use its interface headers and settings |
| `car/apps/aa/nav-guidance.patch` (a change to libcicaa: the phone's navigation in shared memory), from [bmw-cic-hud-carplay](https://github.com/Pedro98XX/bmw-cic-hud-carplay) V1.2 | Pedro98XX; what Google Maps and Waze send was found by seriyodessit | the same license and notice as libcicaa | nothing: unchanged |
| `car/apps/car/komplett-1.6.2.patch` (a change to [cic-bmw-diagnostics](https://github.com/josemalm32/cic-bmw-diagnostics) v0.3.3, which the build takes from `third_party/`, not copied here; the patch is the difference to the copy in a CIC-KOMPLETT 1.6.2 test stick) | josemalm32 and the maker of that stick | cic-bmw-diagnostics: the same license and notice; the stick's changes: ask before passing on | nothing: unchanged. `prepare.sh`, which makes it read only, is ours |
| `car/usb/encode.py` (the update script encoding, transcribed from that repository's `tools/encdec_sh.py`) | josemalm32 | the same license and notice | our rewrite of it, under the same license |
| Linux and WSL2 support, from the fork [klappstuhlpy/bmw-cic-emulator](https://github.com/klappstuhlpy/bmw-cic-emulator) (commits `f9ee6be` and `edaae9d`): the GTK window and `front()` in `emulator/cic/qemu.py`, the window and network options in `emulator/qemu/build.sh`, how `emulator/aahost/vidsink.py` and `carvideo.py` find ffmpeg | klappstuhlpy | PolyForm Noncommercial 1.0.0, the license of the fork | the rest of these files |
| Linux and WSL2 support, from the fork [DotRhAM/bmw-cic-emulator](https://github.com/DotRhAM/bmw-cic-emulator) (commit `4461d4f`): the disk copies in `emulator/cic/unit.py` and `snapshot.py`, the checksum tool in `car/installer/build-sshd.sh`, the Debian/Ubuntu package list; also the finding that some cars need a 64 MiB window for `EFS_RO`, and the first version of it | DotRhAM | PolyForm Noncommercial 1.0.0, the license of the fork | the rest of these files; the window in `emulator/qemu/patches/0039-*` is ours, at another address |

The head-unit certificate in that repository is not ours, is not in this repository and is not licensed by us.

## Without a license

These files are here without a license from their owners. We claim no rights to them and cannot grant any. If you own one of them and want it
removed, open an issue.

| Part | Owner |
|---|---|
| `firmware/profiles/*/data/`: programs, libraries, images and data of the head unit and of the Combox | BMW, Harman, QNX and their suppliers |
| `emulator/guest/startup/callouts_sh7785.S` (copied bytes of the head unit's startup code) and the excerpts of configuration files, strings and disassembly in `archive/` and `docs/research/`, the symbol lists in `car/platform/car-symbols/`, and what screenshots show of the HMI | the same |
| the startup code (`crt1.o`, `crti.o`, `crtn.o` and the like) that the QNX 6.3.2 compiler links into `car/coding/codewrite`; the rest of that program is ours (`codewrite.c`) | QNX |
| `car/apps/doom/pixels.c`, `pixels.h`, and parts of `qnx_backend.c`, `qnx_backend.h`, `lmgr.c` (also built into the example and status apps) | josemalm32, from `cic-plugin-framework`, which has no license |

## Not included, you bring them

The QNX 6.3.2 SDK (QNX's license), a Doom WAD (id Software's), and your own car's firmware.
