# cicnet: a network interface for the CIC whose "cable" is a program

Step 1 of the in-house Wi-Fi driver. **State (2026-12-30): works in the emulator; never loaded on a car.**
Step 2, the stick's driver, is [cicwlan/](cicwlan/README.md).

    phone or Mac ~ stick - driver process (cicwlan/) - /dev/cicnet - devn-cicnet.so in io-net (BMW's) - en1

`devn-cicnet.so` is a module for `io-net`, the CIC's network process. Loaded, it adds a normal Ethernet interface
(`en1` in the emulator, next to the cable's `en0`): it gets an address with `ifconfig`, and every program uses it through
ordinary sockets. The module has no hardware. Whole Ethernet frames go to and from one other program, the **driver
process**, through the node `/dev/cicnet`. That program is `cicwlan` ([cicwlan/README.md](cicwlan/README.md),
[DESIGN.md](DESIGN.md)): it runs the USB stick and the access point. For the module's own tests `tests/peer.c` stands in for it.

Why two parts: code inside `io-net` can take the cable network down with it, and the starter does not start `io-net`
again. So the module is as small as we could make it (`mod.c`, about 430 lines with its comments), and everything complicated lives in a
process that may crash.

## The rules the module keeps

- It has no thread and no timer; it runs only when `io-net` calls it.
- Its memory is fixed: 128 frames wait for the driver process at most (`CICNET_RING`); the 129th is dropped and counted.
- It never waits for the driver process. No driver process, link down, ring full: the frame is dropped.
- Every packet `io-net` hands down is copied and given back in the same call.
- A frame from the driver process must be 14 to 1514 bytes; the length is checked before a byte is read.
- At most 1024 frames at a time are on their way up (`CICNET_UP_MAX`). The stack keeps a frame until an app has read
  its data, so an app that never reads holds some (seen: 128 for one UDP socket).
- When the driver process ends, however it ends, `io-net` closes the node for it: link down, the interface and its
  address stay. A new driver process opens the node and traffic goes on.
- No logging and no file access from inside `io-net`. Its counters are one line: `cat /dev/cicnet`.

## The node, for the driver process

`cicnet.h` is the whole interface. Open `/dev/cicnet` for reading and writing (root, one process at a time; a second gets
`EBUSY`), then:

| call | meaning |
|---|---|
| `devctl(CICNET_SET_LINK, 1)` | the radio is up; before that frames from the CIC are dropped and `write` gives `ENETDOWN` |
| `write(frame)` | one frame from the air to the CIC |
| `read()` | one frame the CIC sends; `EAGAIN` when there is none, it never blocks |
| `ionotify()` or `select()` | wait for a frame to read |
| `devctl(CICNET_GET_MAC)` | the interface's address (option `mac=` at load, else `02:43:49:43:00:01`) |

## Build and test

    sh car/wifi/net/build.sh        # build/devn-cicnet.so, build/cicnet-peer, build/cnsock (the last two: tests only)
    cc -fsanitize=address,undefined -o /tmp/test_ring car/wifi/net/tests/test_ring.c car/wifi/net/ring.c && /tmp/test_ring

The second line tests on the Mac what needs no `io-net`: the ring, the `mac=` option, and the copying of a frame out of
`io-net`'s pieces (`gather.h`, the same file the module uses).

In a running emulator unit (never a car), with a port of the Mac forwarded to the unit's port 7444:

    sh car/wifi/net/tests/emu.sh 52122 52177        # the unit's ssh port, the forwarded port; about two minutes

It loads the module with `mount -T io-net`, runs the cases below and unloads it with `umount /dev/io-net/en1`.
By hand in the unit:

    mount -T io-net -o mac=02:43:49:43:00:07 /path/devn-cicnet.so
    ifconfig en1 192.168.60.1 netmask 255.255.255.0 up
    ./cicnet-peer reflect &         # plays any number of devices: answers ARP and ping, sends UDP back
    ping 192.168.60.2; cat /dev/cicnet

`tests/clients.py` plays up to four phones from the Mac (each with its own address, ARP, ping and a small TCP), through
`cicnet-peer tcp 7444`.

## What was measured (emulator, 2026-12-29; all from `tests/emu.sh`, PASS on its last run, and from the same cases run by hand before)

The speeds are those of the emulator and of the test path (Python and a TCP connection for the "devices"); they say
that it works, not how fast the car will be.

| case | result |
|---|---|
| load into the running `io-net`, `en1` appears, address set | yes; a second load is refused |
| no driver process | frames dropped and counted, nothing waits |
| UDP round trips inside the unit, 2000 of 1400 bytes and 2000 of 64 bytes | none lost; 490 to 620 round trips a second |
| CIC sends faster than the driver process reads (4000 x 1400 bytes in 3.1 s) | about half dropped at the ring and counted, the rest delivered |
| 4 devices at once: ARP, 5 pings each, one ping of 1400 bytes | all back, 2 to 3 ms |
| TCP from a device to the CIC | FTP greeting and telnet answer (see DESIGN.md: they must not, on the car) |
| TCP up, 2 MiB, one device | 4.8 Mbit/s |
| TCP up, 3 devices at once, 1 MiB each | all bytes arrive, 1.2 to 1.5 Mbit/s each |
| TCP down, 2 MiB, CIC to a device | 3.6 to 4.2 Mbit/s |
| frames of 0, 1, 5, 13, 1515 ... 65535 bytes | refused (`up_bad`) |
| 3000 frames of nonsense (broken IP, TCP, ARP, pieces that never fit) and 2500 more from `peer abuse` | survived, ping works after |
| wrong calls to the node (short `devctl`, unknown `devctl`, bad address, 200 x close and open) | refused, nothing breaks |
| node opened 450 times (`cat /dev/cicnet`) during traffic | nothing locks up (the first version froze `io-net` here, see below) |
| driver process ended with SIGKILL in the middle of traffic, started again | link down at once, `io-net` alive, traffic resumes, address kept |
| unload with a driver process attached, load again | works; the module's memory is gone from `io-net` |
| unload while an app holds unread frames | `umount` waits until the app lets go, `io-net` keeps working meanwhile |
| after everything | the same `io-net` process, HmiMain running, cable network answering, 0 resets, 0 watchdog failures |

## A freeze found in the review (2026-12-29, fixed)

The first version called `iofunc_open_default()` while holding the module's mutex. That call takes the node's own lock,
which `read` and `write` already hold when they want the mutex. `cat /dev/cicnet` during traffic could therefore stop
`io-net` for good: the cable network, telnet and ssh dead, HmiMain still running (proven in the emulator: `pidin` showed
one thread with the mutex waiting for the node's lock, four others waiting for the mutex). `cn_open` now makes the call
without the mutex. **Rule for changes: never call an `iofunc_*` function that can take the node's lock with `cn.mu` held.**

## Not tested, and what could still take io-net down

- A freeze is worse than a crash: nothing notices it, and `io-net` still looks alive.

- **Nothing was run on the car's hardware.** QEMU does not fault on a misaligned memory access as the real SH-4 does.
  The module aligns the IP header and copies with `memcpy` only, but that is untested on the CPU itself.
- A fault in the module's own code ends `io-net`: no cable network, no telnet, no ssh until the unit restarts.
  Whether the unit then resets by itself is untested.
- Every frame a Wi-Fi device sends reaches BMW's TCP/IP stack of 2009. The nonsense test found nothing; that is no proof.
- Not tested together with BMW's `npm-pppmgr.so` or with a firewall module in the same `io-net`.
- `io-net` on the car runs other network drivers than the emulator's `devn-smc9000.so`; the module does not depend on them (inferred).
- A driver process that still has the node open when the module is unloaded is not told: its `select()` waits for ever.
- Up to 1024 frames (about 1.6 MB at worst) can be held in `io-net`'s memory by apps that do not read.

## License

Our own code, PolyForm Noncommercial like the rest of `car/`. No third-party code in this directory.
