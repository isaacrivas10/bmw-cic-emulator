# The CIC's sound in the emulator (2026-12-29)

Goal: the CIC's volume and its sound output, heard on the default output of whatever system runs the emulator. As with the Combox: BMW's own programs run, only
the hardware is faked.

## What runs

`cic test sound` checks this.

- **PROVEN-EMU: the car's own sound system runs unchanged:** `/sbin/io-audio` with `deva-ctrl-hb_fpga.so` and the arguments of its `starter.cfg`, and `libasound.so.2` for the
  programs. All outputs are there by name: `FABNavi`, `FABSDS`, `FABSys1`, `FABSys2`, `FABDMB`, and the microphone `FACBMIC`.
- **PROVEN-EMU: a tone played on `FABNavi` comes out** at its pitch and level, without clicks, in real time.
- **The hardware under it** is in QEMU (patch 0043): the SH7785's DMA controller and the sound channels of the Harman FPGA. The driver finds the FPGA over `/dev/pci`, which
  `fake-dspipc` serves. The meaning of the registers is read from the driver's code; they are listed at the top of `hw/sh4/cic-sound.c`.
- It needed a fix of the interrupt controller too (patch 0044): without it a sound could stop for good.

## Who hears what

- **An output is heard while the ConnectionMaster (03.00) holds its connection to the speakers**, as on the car: 0x58 for `FABNavi`; 0x30, 0x31 and 0x33 for `FABSDS`
  (sources: `COMBOX-MOST.md`, `archive/analysis/most/connections.txt`). `amp()` in `fake-mtp.c` is the amplifier, as far as it is there.
- **The volume** is `CAudioMixer` in `CicHighEceUsaRoot`, which does not run here; `volume()` in `fake-mtp.c` stands for it. One volume each for entertainment, navigation,
  speech and the telephone; the knob changes the one that is heard. Mute is for entertainment only.
- **Bluetooth music** comes from the Combox's own sound hardware (output Aux2Out, connection C7); `fake-mtp` starts and stops it as a source, as the ConnectionMaster does in the car,
  and it follows the entertainment volume (`COMBOX-EMULATION.md`).
- **A call** comes from the Combox too (output MicOut; connections 0x93 ringing, 0x90 talking). The HMI does not ask for these connections: in the car recording of 2026-12-22 they appear by
  themselves when the state of the call changes, and the music goes to state 1, held (PROVEN). So the CIC's main program makes them, and `tel_state()` in `fake-mtp.c` stands for it.
- **The knob's message** is the car's (15:0C 0xC01 and 0xC04, `LEDGER.md` 2026-12-22), on `/dev/ipc/ioc/ch4`. Keys: `+`, `-`, `M`; `cic ctl key vol+ vol- mute`.
- **How loud a step is** comes from BMW's tuning file for this car, `F13_Hifi.bin` in the car's equalizer partition (fs0p1, `/mnt/equalizing`): a table of 80 bytes at 0x152, one
  per step, in dB. The first steps are up to 6 dB, from step 12 on each is 1 dB, and it ends at step 62 (87 dB). The built-in amplifier in `CicHighEceUsaRoot` looks a step up in
  it and multiplies by 10 (`CVolumeTable`, 0x80d9484), and its message names the unit, 1/10 dB (0x80d7230). PROVEN from file and code, not measured on the car.
  Without a file the program has a table of its own (0x842099c, 53 steps).
- **OURS:** the knob's top is step 62. In the car it is coded; without that the program takes 55 for Hifi and 63 for Top Hifi (0x80a949c). It starts at step 50, 12 dB below the
  top, not at `VOL_MAX_ON` (25 in BMW's default coding, by its name the highest volume at switching on): 37 dB below the top is too quiet on a computer.
- The partition has such a file for each of 129 combinations of model and speakers. Those for Top Hifi have no volume table, so that curve is in the separate amplifier (INFERRED).
- Correction: until 2026-12-29 this file had 35 steps of 1.25 dB, an assumption, and named `SetVolume` (0x81cde98) as the place to look.

## Not there yet

- Media (USB, disc): their sound goes through the DSPs (`dm642`, `dra300`), not through `io-audio`.
- `FABSys1`, `FABSys2`, `FABDMB`: which connections they belong to is not known, so they are silent. Their rate and voices are ASSUMED (44100 Hz, stereo).
- The CIC's own microphone: `FACBMIC` records, in time, but only silence. The computer's microphone goes to the Combox, for calls ([COMBOX-EMULATION.md](COMBOX-EMULATION.md)).
- Heard on a Mac's loudspeakers (the tones, 2026-12-29); on Linux not tried (UNTESTED).
