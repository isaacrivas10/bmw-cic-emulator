#!/bin/sh
# tests/emu.sh SSHPORT RADIOPORT [ipv6] -- cicwlan end to end in a running emulator unit (never a car), without a stick:
# cicwlan-test (a TCP connection in place of the radio) behind the real module, the CIC's real network stack, and
# tests/stations.py as the phones.  About three minutes; with "ipv6" only that part, about one.  The last line says PASS or FAIL.
#   SSHPORT    the unit's ssh on this computer;  key: var/emu-keys/client_ed25519 or CIC_EMU_KEY
#   RADIOPORT  a port of this computer forwarded to the unit's 7446 (QMP: hostfwd_add tcp:127.0.0.1:52178-169.254.199.99:7446)
# Needs: sh ../build.sh and sh build.sh done (CIC_AA_SOURCES for Mbed TLS), python3 with the `cryptography` package.
set -u
HERE=$(cd "$(dirname "$0")" && pwd); . "$HERE/../../../../../emulator/paths.sh"
SP=$1; RP=$2; ONLY=${3:-}; B=$HERE/../build; NB=$HERE/../../build; DD=/mnt/hbuser/cicwlan-test; D=$DD/wifi; KEY=${CIC_EMU_KEY:-$VAR/emu-keys/client_ed25519}
T=$(mktemp -d "${TMPDIR:-/tmp}/cicwlan-emu.XXXXXX"); trap 'rm -rf "$T"' EXIT
O="-i $KEY -o IdentitiesOnly=yes -o BatchMode=yes -o ConnectTimeout=8 -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR"
PRE="export LD_LIBRARY_PATH=/lib:/usr/lib:/proc/boot; export PATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/mnt/EFS_RO/bin:/mnt/EFS_RO/opt/bin; cd $D 2>/dev/null
pid() { set -- \$(pidin -p \$1 | grep ' 1 '); echo \${1:-0}; }
stop_wl() { p=\$(pid cicwlan-test); [ \$p != 0 ] && kill -\${1:-9} \$p; sleep 1; }
start_wl() { (./cicwlan-test $D > /dev/shmem/cicwlan-test.log 2>&1 &); sleep 2; }
alive() { set -- \$(pidin -p io-net | grep ' 1 sbin'); echo \"ALIVE io-net=\$1 hmi=\$(pidin -p HmiMain | grep -c HmiMain) cable=\$(ping -c 1 169.254.199.2 | grep -c ' 0% packet loss')\"; }"
u() { ssh -p "$SP" $O root@127.0.0.1 "$PRE
$*"; }
put() { scp -q -P "$SP" $O "$@" root@127.0.0.1:$D/; }
FAIL=0; t() { if eval "$2"; then echo "ok    $1"; else echo "FAIL  $1"; FAIL=1; fi; }
has() { printf '%s' "$OUT" | grep -q -- "$1"; }

python3 -c "
import os, secrets, string
open('$T/wifi.conf','w').write('name=cicwlan-emu-%s\npassword=%s\nchannel=36\n' % (secrets.token_hex(2), ''.join(secrets.choice(string.ascii_letters + string.digits) for _ in range(16))))
open('$T/seed','wb').write(os.urandom(32))"
ssh -p "$SP" $O root@127.0.0.1 "mkdir $DD; mkdir $D; mkdir $DD/anapp; echo port=20080 > $DD/anapp/network.conf" 2>/dev/null
put "$NB/devn-cicnet.so" "$NB/cnsock" "$B/cicwlan-test" "$B/six" "$T/wifi.conf" "$T/seed" || { echo "no ssh to the unit on port $SP"; exit 1; }
scp -q -P "$SP" $O "$B/rtw8821c_fw.bin" root@127.0.0.1:$D/ || exit 1
BEFORE=$(u "stop_wl; alive"); echo "$BEFORE"
OUT=$(u "[ -e /dev/cicnet ] || mount -T io-net $D/devn-cicnet.so; cat /dev/cicnet")
IF=$(printf '%s' "$OUT" | grep -o '^en[0-9]*'); echo "interface: $IF"
t "the module is loaded" '[ -n "$IF" ]'
u "ifconfig $IF 192.168.50.1 netmask 255.255.255.0 up" >/dev/null

if [ "$ONLY" != ipv6 ]; then
echo "== settings and files it refuses to start with"
OUT=$(u "mv seed seed.away; ./cicwlan-test $D; echo rc=\$?; mv seed.away seed" 2>&1); t "no seed file: does not start" 'has "rc=1" && has "not starting"'
OUT=$(u "echo short > seed.s; mv seed seed.away; mv seed.s seed; ./cicwlan-test $D; echo rc=\$?; mv seed.away seed" 2>&1); t "a seed shorter than 32 bytes: does not start" 'has "rc=1"'
for bad in "port=20080" "channel=52" "channel=100" "channel=6" "width=40" "nonsense=1"; do
    OUT=$(u "cp wifi.conf wifi.keep; echo $bad >> wifi.conf; ./cicwlan-test $D; echo rc=\$?; mv wifi.keep wifi.conf" 2>&1); t "wifi.conf with $bad: does not start" 'has "rc=1"'
done
OUT=$(u "cp wifi.conf wifi.keep; echo name=x > wifi.conf; echo password=elevenchars >> wifi.conf; ./cicwlan-test $D; echo rc=\$?; mv wifi.keep wifi.conf" 2>&1); t "a password of 11 characters: does not start" 'has "rc=1" && has "12 characters"'

echo "== joined together: phones, handshake, encryption, the gate, the CIC's stack"
u "start_wl; (./cnsock tcpsink 20080 > /dev/shmem/cicwlan-sink.log 2>&1 &); cat /dev/shmem/cicwlan-test.log"
scp -q -P "$SP" $O root@127.0.0.1:$D/seed "$T/seed.1"
t "the seed file was replaced at the start" '! cmp -s "$T/seed" "$T/seed.1" && [ $(wc -c < "$T/seed.1") = 32 ]'
OUT=$(u "cat /dev/shmem/cicwlan-test.log"); t "an app's port is open, from its own file" 'has "port 22 (ssh), 20080 (anapp)$"'
OUT=$(u "echo port=23 > $DD/anapp/network.conf; echo port=81 >> $DD/anapp/network.conf; sleep 6; cat /dev/shmem/cicwlan-test.log"); t "changed while it runs; telnet is said and stays closed" 'has "anapp: network.conf line 1" && has "port 22 (ssh), 81 (anapp)$"'
OUT=$(u "echo port=20080 > $DD/anapp/network.conf; : > $DD/anapp/DISABLE; sleep 6; cat /dev/shmem/cicwlan-test.log" | tail -1); t "an app that is switched off opens nothing" 'has "port 22 (ssh)$"'
OUT=$(u "rm $DD/anapp/DISABLE; sleep 6; cat /dev/shmem/cicwlan-test.log" | tail -1); t "switched on again: open again" 'has "20080 (anapp)$"'
OUT=$(u "(./cnsock wifi 'open 8123' > w1 2>&1 &); sleep 1; cat w1; cat /dev/shmem/cicwlan-test.log; ./cnsock wifi 'open 23'; ./cnsock wifi hello; ./cnsock wifi 'open 70000'"); t "a program opens a port without any file; telnet and nonsense are refused" 'has "^ok" && has "8123 (a program)$" && has "never open on Wi-Fi" && has "not understood"'
u "for p in \$(pidin -p cnsock | grep ' 1 ' | while read a b; do echo \$a; done); do kill \$p; done" > /dev/null; u "(./cnsock tcpsink 20080 > /dev/shmem/cicwlan-sink.log 2>&1 &)"
OUT=$(u "sleep 1; rm -f w1; cat /dev/shmem/cicwlan-test.log" | tail -1); t "the program ends: closed again" 'has "20080 (anapp)$"'
# while the phones work: the counters are read 150 times (reading during traffic froze io-net once)
u "i=0; while [ \$i -lt 150 ]; do cat /dev/cicnet /dev/shmem/cicwlan.status > /dev/null; i=\$((i+1)); done; echo readers-done" > "$T/readers" 2>&1 &
RD=$!
python3 -B "$HERE/stations.py" "$RP" "$T/wifi.conf" check 12 > "$T/st" 2>&1 &
ST=$!
i=0; while [ $i -lt 240 ] && kill -0 $ST 2>/dev/null && ! grep -q READY-FOR-FLOOD "$T/st"; do sleep 0.5; i=$((i+1)); done
IP=$(grep READY-FOR-FLOOD "$T/st" | cut -d' ' -f2)
[ -n "$IP" ] && u "./cnsock udpsend $IP 9 3000 1400"
wait $ST; STRC=$?; wait $RD
grep -v READY-FOR-FLOOD "$T/st"
t "every case of stations.py" '[ $STRC = 0 ]'
t "150 reads of the counters during it came back" 'grep -q readers-done "$T/readers"'
OUT=$(u "cat /dev/shmem/cicwlan.status; cat /dev/cicnet; alive"); printf '%s\n' "$OUT" | grep "^radio"
t "io-net and the cable network alive after it" 'has "cable=1"'

u "stop_wl"
fi

echo "== IPv6: a program that has asked for it, and two phones"
u "start_wl; (./cnsock tcpsink 20080 > /dev/shmem/cicwlan-sink.log 2>&1 &)"
OUT=$(u "ls -l $D | grep -c six; cat /dev/shmem/cicwlan-test.log")
N6=${FLOOD6:-2000}; python3 -B "$HERE/stations.py" "$RP" "$T/wifi.conf" ipv6 $N6 > "$T/six" 2>&1 &
ST=$!
when() { i=0; while [ $i -lt 240 ] && kill -0 $ST 2>/dev/null && ! grep -q "$1" "$T/six"; do sleep 0.25; i=$((i+1)); done; grep -q "$1" "$T/six"; }
when PROGRAM-NOW && u "(./six 7000 7002 5353 22 23 0 -7002 > s1 2>&1 &); sleep 3; ./six 1 > s2 2>&1; cat s1 s2" > "$T/six.1"
when PROGRAM-ENDS && u "cat s1; kill -9 \$(pid six)" > "$T/six.2"
when FLOOD-NOW && u "(./six flood $N6 7000 > s1 2>&1 &)" 
when SEND-NOW && u "echo load; pidin -p cicwlan-test times 2>/dev/null | grep cicwlan" > "$T/load"
when STOP-NOW && u "kill -STOP \$(pid six)"
wait $ST; STRC=$?
grep -v -- "-NOW$\|-ENDS$\|^SENT$" "$T/six"
t "every IPv6 case of stations.py" '[ $STRC = 0 ]'
OUT=$(cat "$T/six.1"); t "ports: 7000, 7002 and mDNS open; ssh, telnet and 0 refused; a second program is refused" 'has "^ok .* fe80::" && has "port 7000: open" && has "port 5353: open" && has "port 22: refused" && has "port 23: refused" && has "port 0: refused" && has "failed another program has IPv6"'
OUT=$(cat "$T/six.2"); heard() { echo $(printf '%s\n' "$OUT" | grep -E "^(here|gone) 02:bb:00:00:00:0$1" | cut -c1-4); }
t "device 2 joined again: the program is told that it left and joined; nothing about device 1, for which somebody else spoke ($(heard 1) / $(heard 2))" '[ "$(heard 1)" = "here" ] && [ "$(heard 2)" = "here gone here" ]'
OUT=$(cat "$T/six.2"); [ -n "${SHOW:-}" ] && cat "$T/six.1" "$T/six.2"; t "the program hears who joined, finds a device's hardware address and its ping is answered" 'has "^here 02:bb:00:00:00:01" && has "who has fe80:.*: answered, 02:bb:00:00:00:01" && has "ping to fe80:.*: answered"'
t "it never saw a question for an address, a closed port or another group" '! has "another kind" && ! has "bad frame" && ! has "to 7001" && ! has "to 7002" && ! has "to 22," && ! has "7000 of the group"'
OUT=$(u "cat s1; kill -9 \$(pid six); sleep 1; ./six bad; ./six 7000 > s2 & sleep 2; cat s2; kill \$(pid six); sleep 2; cat /dev/shmem/cicwlan-test.log; cat /dev/shmem/cicwlan.status; alive; rm -f s1 s2"); printf '%s\n' "$OUT" | grep "flood:\|received:\|IPv6\|ipv6="
t "what a device sends as fast as it can arrives; the log says what is open and that the program is gone; io-net and the cable network alive" 'has "IPv6: a program has it; open to devices: nothing" && has "open to devices: 7000, 5353$" && has "IPv6: the program is gone: off" && has "ipv6=0" && has "received: $N6 packets" && has "off; [1-9][0-9]* frames were too many" && has "cable=1"'
t "a program that writes nonsense is let go, and the next one is welcome" 'has "^the driver has closed it" && has "IPv6: a record that is not understood" && [ "$(printf "%s" "$OUT" | grep -c "^port 7000: open")" = 2 ]'
u "stop_wl" > /dev/null

if [ "$ONLY" != ipv6 ]; then
echo "== the driver process dies in the middle, and ends cleanly"
u "start_wl" > /dev/null
python3 -B "$HERE/stations.py" "$RP" "$T/wifi.conf" hold 3 8 > "$T/hold" 2>&1 &
ST=$!
i=0; while [ $i -lt 60 ] && kill -0 $ST 2>/dev/null && ! grep -q joined "$T/hold"; do sleep 0.5; i=$((i+1)); done
OUT=$(u "sleep 2; cat /dev/cicnet; stop_wl 9; cat /dev/cicnet; alive; ping -c 1 -w 1 192.168.50.3 | grep transmitted; cat /dev/cicnet"); wait $ST
cat "$T/hold"
t "killed with SIGKILL during traffic: link down at once, io-net alive, the interface keeps its address" 'has "driver=1 link=1" && has "driver=0 link=0" && has "cable=1" && grep -q "connection to cicwlan-test lost" "$T/hold"'
OUT=$(u "ifconfig $IF | grep inet; start_wl"); t "address kept" 'has "192.168.50.1"'
scp -q -P "$SP" $O root@127.0.0.1:$D/seed "$T/seed.2"; t "started again: another new seed" '! cmp -s "$T/seed.1" "$T/seed.2"'
OUT=$(python3 -B "$HERE/stations.py" "$RP" "$T/wifi.conf" hold 3 3 2>&1); echo "$OUT"
t "after the restart the devices join again and ping" 'has "joined" && ! has "back 0,"'
OUT=$(u "p=\$(pid cicwlan-test); kill -TERM \$p; sleep 2; echo left=\$(pid cicwlan-test); cat /dev/shmem/cicwlan-test.log; cat /dev/shmem/cicwlan.status; cat /dev/cicnet")
t "SIGTERM: ends by itself, radio off, link down" 'has "left=0" && has "ending: radio off" && has "radio=0" && has "driver=0 link=0"'
fi
AFTER=$(u "p=\$(pid cnsock); [ \$p != 0 ] && kill \$p; umount /dev/io-net/$IF; echo umount=\$?; alive; rm -f cicwlan-test cnsock six devn-cicnet.so wifi.conf seed rtw8821c_fw.bin"); echo "$AFTER"
t "module unloaded; the same io-net process, HmiMain running, cable network answering" 'printf %s "$AFTER" | grep -q "umount=0" && [ "$(printf %s "$AFTER" | grep -o "io-net=[0-9]*")" = "$(printf %s "$BEFORE" | grep -o "io-net=[0-9]*")" ] && printf %s "$AFTER" | grep -q "cable=1" && ! printf %s "$AFTER" | grep -q "hmi=0"'
[ $FAIL = 0 ] && echo "PASS" || echo "FAIL"
exit $FAIL
