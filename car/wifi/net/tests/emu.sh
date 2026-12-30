#!/bin/sh
# tests/emu.sh SSHPORT FRAMEPORT -- the whole test in a running emulator unit (never a car), about two minutes.
#   (the ssh key: var/emu-keys/client_ed25519 of the checkout that started the unit, or CIC_EMU_KEY)
#   SSHPORT    the unit's ssh on this computer (the "ssh 127.0.0.1:..." of `cic run`)
#   FRAMEPORT  a port of this computer forwarded to the unit's port 7444, e.g. over QMP:
#              hostfwd_add tcp:127.0.0.1:52177-169.254.199.99:7444
# Loads build/devn-cicnet.so into the unit's io-net, runs every case, unloads it again.  The last line says PASS or FAIL.
set -u
HERE=$(cd "$(dirname "$0")" && pwd); . "$HERE/../../../../emulator/paths.sh"
SP=$1; FP=$2; B=$HERE/../build; D=/mnt/hbuser/cicnet-test; KEY=${CIC_EMU_KEY:-$VAR/emu-keys/client_ed25519}
O="-i $KEY -o IdentitiesOnly=yes -o BatchMode=yes -o ConnectTimeout=8 -o ServerAliveInterval=5 -o ServerAliveCountMax=3 -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR"
PRE="export PATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/mnt/EFS_RO/bin:/mnt/EFS_RO/opt/bin; cd $D;
stats() { cat /dev/cicnet; }
stop_peer() { set -- \$(pidin -p cicnet-peer | grep ' 1 '); [ \$# -gt 0 ] && kill -9 \$1; sleep 1; }
alive() { set -- \$(pidin -p io-net | grep ' 1 sbin'); echo \"ALIVE io-net=\$1 hmi=\$(pidin -p HmiMain | grep -c HmiMain) cable=\$(ping -c 1 169.254.199.2 | grep -c ' 0% packet loss')\"; }"
u() { ssh -p "$SP" $O root@127.0.0.1 "$PRE
$*"; }
c() { python3 -B "$HERE/clients.py" "$FP" "$@"; }
FAIL=0; t() { if eval "$2"; then echo "ok    $1"; else echo "FAIL  $1"; FAIL=1; fi; }
has() { printf '%s' "$OUT" | grep -q -- "$1"; }

ssh -p "$SP" $O root@127.0.0.1 "mkdir -p $D" || { echo "no ssh to the unit on port $SP"; exit 1; }
scp -q -P "$SP" $O "$B/devn-cicnet.so" "$B/cicnet-peer" "$B/cnsock" root@127.0.0.1:$D/ || exit 1
BEFORE=$(u alive); echo "$BEFORE"
t "the unit is healthy before the test" 'printf %s "$BEFORE" | grep -q "cable=1" && ! printf %s "$BEFORE" | grep -q "hmi=0"'

OUT=$(u "stop_peer; mount -T io-net -o mac=02:43:49:43:00:07 $D/devn-cicnet.so; echo mount=\$?; mount -T io-net $D/devn-cicnet.so 2>/dev/null; echo second=\$?; stats")
IF=$(printf '%s' "$OUT" | grep -o '^en[0-9]*'); echo "interface: $IF"
t "module loads, interface appears with the address asked for" 'has "mount=0" && has "mac=024349430007" && [ -n "$IF" ]'
t "a second load is refused" 'has "second=1"'
OUT=$(u "ifconfig $IF 192.168.60.1 netmask 255.255.255.0 up; ifconfig $IF; ping -c 2 -w 1 192.168.60.9 | grep transmitted; stats")
t "address set; without a driver process frames are dropped, nothing waits" 'has "inet 192.168.60.1" && has "driver=0" && ! has "down_drop_nolink=0 "'

OUT=$(u "./cicnet-peer abuse; stats")
printf '%s\n' "$OUT" | grep -v '^en'
t "wrong calls to the node are refused" 'has "write 13 .*rc -1" && has "write 1515 .*rc -1" && has "write 70000 .*rc -1" && has "second open for writing .*rc -1 Resource busy" && has "write 1514 .*rc 1514" && has "abuse done"'

OUT=$(u "(./cicnet-peer reflect > /dev/shmem/cn-peer.log 2>&1 &); sleep 1; ping -c 3 192.168.60.2 | grep transmitted; ./cnsock udpecho 192.168.60.3 9000 2000 1400; ./cnsock udpecho 192.168.60.4 9000 2000 64; ./cnsock udpsend 192.168.60.5 9000 4000 1400; sleep 1; stats; stop_peer")
printf '%s\n' "$OUT" | grep -E "udp|transmitted"
t "ping and 2 x 2000 UDP round trips inside the unit, none lost" 'has "3 packets received" && [ $(printf "%s" "$OUT" | grep -c "back 2000") = 2 ]'
t "a sender faster than the driver process: frames dropped, counted" '! has "down_drop_full=0 "'

# opening the node takes its lock, so does every frame: a wrong order of locks froze io-net here (see cn_open)
OUT=$(u "(./cicnet-peer reflect > /dev/shmem/cn-peer.log 2>&1 &); sleep 1; for i in 3 4; do ./cnsock udpecho 192.168.60.\$i 9000 3000 1400 & done; for j in 1 2 3; do (n=0; while [ \$n -lt 150 ]; do cat /dev/cicnet > /dev/null; n=\$((n+1)); done; echo opens done) & done; wait; stop_peer")
t "node opened 450 times during traffic: nothing locks up" '[ $(printf "%s" "$OUT" | grep -c "opens done") = 3 ] && [ $(printf "%s" "$OUT" | grep -c "sent 3000") = 2 ] && u alive | grep -q "cable=1"'
[ $FAIL = 0 ] || { echo "FAIL (stopped here)"; exit 1; }

u "(./cicnet-peer tcp 7444 > /dev/shmem/cn-peer.log 2>&1 &); for p in 7445 7446 7447; do (./cnsock tcpsink \$p > /dev/shmem/cn-sink\$p.log 2>&1 &); done; sleep 1"
OUT=$(c ping 4); echo "$OUT"; t "4 devices at once: ARP and ping from each" '[ $(printf "%s" "$OUT" | grep -c "5/5 back") = 4 ] && has "1400 bytes: back"'
OUT=$(c banner 21); echo "$OUT"; t "TCP from a device to the CIC (FTP greeting)" 'has "220 "'
OUT=$(c tcpup 7445 1048576 3; u "cat /dev/shmem/cn-sink744*.log"); echo "$OUT"
t "TCP up, 3 devices at once, 1 MiB each, all bytes arrive" '[ $(printf "%s" "$OUT" | grep -c "tcpsink: 1048576 bytes") = 3 ]'
c tcpdown 7000 1 40 > "${TMPDIR:-/tmp}/cicnet-down.$$" 2>&1 & W=$!
sleep 2; u "./cnsock tcpsend 192.168.60.11 7000 2097152"; wait $W; OUT=$(cat "${TMPDIR:-/tmp}/cicnet-down.$$"); rm -f "${TMPDIR:-/tmp}/cicnet-down.$$"; echo "$OUT"
t "TCP down, from the CIC to a device, 2 MiB" 'has "2097152 bytes down"'
OUT=$(c junk; u stats); echo "$OUT"; t "frames of wrong sizes refused, 3000 frames of nonsense survived" 'has "ping after them: back" && has "up_bad=1[0-9] "'

c flood 8 > /dev/null 2>&1 & W=$!
sleep 3; OUT=$(u "stats; stop_peer; stats; alive; (./cicnet-peer tcp 7444 > /dev/shmem/cn-peer.log 2>&1 &); sleep 1"); wait $W
t "driver process killed (SIGKILL) in the middle of traffic: link down, io-net alive" 'has "driver=1 link=1" && has "driver=0 link=0" && has "cable=1"'
OUT=$(c ping 3); t "driver process started again: the devices ping again, address still set" '[ $(printf "%s" "$OUT" | grep -c "5/5 back") = 3 ]'

OUT=$(u "stop_peer; (./cicnet-peer reflect > /dev/shmem/cn-peer.log 2>&1 &); sleep 1; ./cnsock udpsend 192.168.60.3 9000 200000 100 > /dev/null & S=\$!; sleep 1; kill -STOP \$S; sleep 1; stats; kill -9 \$S; sleep 2; stats")
HELD=$(printf '%s' "$OUT" | grep -o 'up_out=[0-9]*' | sed -n '1s/.*=//p'); LEFT=$(printf '%s' "$OUT" | grep -o 'up_out=[0-9]*' | sed -n '2s/.*=//p')
echo "frames kept by the stack for the app that does not read: $HELD, after the app ended: $LEFT (pieces of packets from the nonsense test wait about a minute)"
t "an app that does not read: the stack keeps our frames, gives them back when the app ends" '[ $((HELD - LEFT)) -ge 100 ]'

OUT=$(u "umount /dev/io-net/$IF; echo umount=\$?; sleep 1; ls /dev/io-net; ls /dev/cicnet 2>&1; stop_peer; echo mem=\$(pidin -p io-net mem | grep -c cicnet); mount -T io-net $D/devn-cicnet.so; echo again=\$?; cat /dev/cicnet; umount /dev/io-net/$IF; echo umount2=\$?")
t "unloaded with a driver process attached, loaded again, unloaded" 'has "umount=0" && has "mem=0" && has "again=0" && has "umount2=0" && has "driver=0"'
AFTER=$(u "alive; rm -f devn-cicnet.so cicnet-peer cnsock"); echo "$AFTER"
t "same io-net process, HmiMain running, cable network answering after it all" '[ "$(printf %s "$AFTER" | grep -o "io-net=[0-9]*")" = "$(printf %s "$BEFORE" | grep -o "io-net=[0-9]*")" ] && printf %s "$AFTER" | grep -q "cable=1" && ! printf %s "$AFTER" | grep -q "hmi=0"'
[ $FAIL = 0 ] && echo "PASS" || echo "FAIL"
exit $FAIL
