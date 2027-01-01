# CIC emulator and app platform for the BMW CIC head unit

An emulator of the BMW CIC head unit (QNX 6.3.2 on SH-4) and a small app platform
for the real unit. Both run on the car's own firmware: an example car (`f13-us`) ships with the repository, and you can import your own.

- **Emulator** (`emulator/`): boots the car's unmodified HMI in a patched QEMU on macOS or Linux (also WSL2 on Windows), with a window, iDrive keys, a control socket,
  snapshots and an acceptance suite (`cic test`).
- **Telephone and sound**: the car's Combox runs beside it on its own software, with a simulated phone: calls with sound, the phone's contacts and call lists, Bluetooth music, on
  your computer's speakers and microphone ([docs/getting-started.md](docs/getting-started.md), "The Combox").
- **App platform** (`car/`): one small plugin that adds an "Apps" entry to the HMI, one supervisor on the unit's HDD, and apps that are
  plain programs with a manifest: native Android Auto (`aa`), Doom (`doom`, with your own WAD) and a minimal `example`. The installer
  is rehearsed on the emulator first.
- **Wi-Fi and Bluetooth on a USB stick**: the CIC gets a Wi-Fi network and Bluetooth of its own. That enables wireless Android Auto, and any other app
  that needs Wi-Fi or Bluetooth. Runs in a car (F13, 2026-12-31): [docs/wifi-bluetooth.md](docs/wifi-bluetooth.md).
- **Coding** (`cic car coding`): read and change the CIC's coding by feature name, on the car or an emulated unit ([docs/coding.md](docs/coding.md)).
  For a car it needs only Python and the ENET cable.
- **Research** (`docs/research/`): what is known about the firmware, the HMI and the buses, with evidence labels.

## Status

- The emulator boots the HMI to the menu, takes keys and knob input, and is covered by `cic test` (24 test groups). By default
  it is the stock car; `cic run --enable-apps` adds the platform, every app and sshd (native Android Auto runs against an Android phone).
- The app platform and the installer pass their emulator rehearsals.
- One firmware profile ships (`f13-us`, CIC with US coding, personal data replaced by made-up values). To run your own car, bring a dump:
  `cic car dump` over ssh and `cic firmware import DIR` (recommended) or, as a fallback, the USB stick (`cic usb prepare` / `import`; the car's USB mechanism
  writes the stick script to its flash, see `docs/firmware.md`) turns it into a profile.
- Hosts: macOS (Cocoa window) and Linux, also in WSL2 (GTK window).

## Safety

The unit in a car is a running production system and there is no practical reflash path. Read `CLAUDE.md` before touching a car; its
rules are binding for people and agents alike. In short: never write `/dev/fs0*`, never reboot or change ignition state as an experiment,
never create boot persistence outside the one gated installer, and let nothing but you run the installer. `docs/car-setup.md` explains the gates.

## Quick start

A clean clone builds and runs the default profile (`f13-us`), which ships in the repository. You bring the prerequisites
([docs/getting-started.md](docs/getting-started.md)): Docker, and the QNX 6.3.2 SDK at `third_party/downloads/qnx632-sdk` (not
redistributable; the getting-started table has the download link).

```sh
git clone --recurse-submodules https://github.com/isaacrivas10/bmw-cic-emulator && cd bmw-cic-emulator
docker build --platform linux/386 -t bmw-cic-sh4-sdk:qnx632 sdk/     # once: the cross-build container
python3 -m venv .venv && .venv/bin/pip install -e '.[combox]'   # the `cic` command (Python 3.12+, Typer, Rich) and the simulated phone (Bumble)
.venv/bin/cic qemu build                               # patched QEMU 11.1.4 into var/qemu
.venv/bin/cic image build                              # the stock boot image into var/images
.venv/bin/cic run                                      # the stock car, window + keyboard; the first boot is cold and saves a boot snapshot
.venv/bin/cic image build --enable-apps                # the app platform, its apps and the apps image
.venv/bin/cic run --enable-apps                        # the same car with the app platform and its apps
.venv/bin/cic test                                     # the acceptance suite (no phone; some tests use local dumps and captures)
```

The sources of Android Auto, Doom and the unit's sshd are git submodules; after a plain `git clone`, `image build --enable-apps` fetches
them (GitHub's "Download ZIP" has none). Doom also needs your own `doom2.wad` in `third_party/BMWDoom_0.2/`; an app without its inputs is left out with a warning.

ssh into the emulated unit is off until you build its sshd once; telnet and FTP work without it. The next `cic run --enable-apps` picks it up:

```sh
sh car/installer/build-sshd.sh                         # OpenSSH for QNX 6.3.2 into var/sshd-bundle (needs Docker and the SDK)
```

To run your own car's firmware, import it as a profile and add `--profile mycar` to `image build` and `run`
([docs/firmware.md](docs/firmware.md), which also lists the open items of an import on another machine):

```sh
.venv/bin/cic car dump                                 # reads your car over ssh, writes nothing on it (or the USB fallback: cic usb ...)
.venv/bin/cic firmware import private/car-dumps/<date> --name mycar
```

## Documents

| document | for |
|---|---|
| [docs/getting-started.md](docs/getting-started.md) | prerequisites, builds, first boot, keys |
| [docs/emulator.md](docs/emulator.md) | `cic run/ctl/unit/snapshot/test`, units, snapshots, what is emulated and what is faked |
| [docs/car-setup.md](docs/car-setup.md) | `cic car`: install the platform and apps on a car, uninstall, ssh, dump, rescue; the safety gates, rehearsing it first |
| [docs/coding.md](docs/coding.md) | `cic car coding`: read, change and restore the CIC's coding |
| [docs/native-apps.md](docs/native-apps.md) | the platform, installing and writing apps, native Android Auto |
| [docs/wifi-bluetooth.md](docs/wifi-bluetooth.md) | Wi-Fi and Bluetooth on a USB stick: wireless Android Auto, the stick to buy, installing, limits, using it in your own app |
| [docs/car-data.md](docs/car-data.md) | the Car app: live engine values, faults, recording |
| [docs/hud.md](docs/hud.md) | drawing our own text, icons and gauges on the head-up display: how it works, the rules, the tools |
| [docs/firmware.md](docs/firmware.md) | getting your firmware in (ssh, the USB fallback, the default profile), what the emulator needs, what each path writes |
| [docs/development.md](docs/development.md) | repository layout, tests, QEMU patches, conventions |
| [docs/research/](docs/research/INDEX.md) | research notes |
| [CLAUDE.md](CLAUDE.md) | the binding safety rules |
| [archive/](archive/README.md) | prototypes and build-process notes |

## Layout

```
emulator/   Mac side: the `cic` package, QEMU patches, guest code (drivers, fakes, boot script), image builder
car/        everything installed on or talking to a car: installer, platform, apps, guarded tools, usb/ (the dump stick)
firmware/   profiles and the tools that turn firmware into emulator inputs; firmware/local is yours and gitignored
sdk/        the cross-build container definition
docs/       user documents; docs/research holds the research notes
archive/    kept, not shipped
private/ third_party/ var/    gitignored: your car's data, external sources, generated state
```

## License

Our own code and documents: [PolyForm Noncommercial 1.0.0](LICENSE.md), Copyright (c) 2026 isaacrivas10. No commercial use.

Third-party parts are not ours and keep their owners' licenses, also where we patch or extend them: the QEMU patches and the Doom app are
GPL-2.0-or-later, the QNX startup files Apache-2.0. The head unit's firmware files belong to BMW, Harman, QNX and their suppliers and are not covered
by any license of ours. [NOTICE.md](NOTICE.md) lists every part. Not affiliated with BMW, Harman, QNX or Google.
