#!/bin/sh
# tests/phone.sh start|status|stop SSHPORT QMPSOCKET -- the real stick in a running emulator unit, for a test with a phone.
# Never a car.  The stick (0bda:c820) must be plugged into this computer and free.
#   SSHPORT    the unit's ssh port on this computer ("ssh 127.0.0.1:..." of the runner)
#   QMPSOCKET  the unit's QMP socket:  ps ax | grep qemu-system-sh4 | grep -o 'qmp unix:[^,]*'   (the part after "unix:")
# start:  loads the module, gives the interface 192.168.50.1, hands the stick to the unit, starts cicwlan.
#         Network name and password are made new and kept in var/cicwlan-phone/wifi.conf (not in the repository).
# status: the program's log and counters.      stop: radio off, stick back to this computer, module unloaded.
set -u
HERE=$(cd "$(dirname "$0")" && pwd); . "$HERE/../../../../../emulator/paths.sh"
[ $# = 3 ] || { sed -n '2,9p' "$0"; exit 2; }
DO=$1; SP=$2; QMP=$3; B=$HERE/../build; NB=$HERE/../../build; DD=/mnt/hbuser/cicwlan-phone; D=$DD/wifi; L=$VAR/cicwlan-phone; KEY=${CIC_EMU_KEY:-$VAR/emu-keys/client_ed25519}
O="-i $KEY -o IdentitiesOnly=yes -o BatchMode=yes -o ConnectTimeout=8 -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR"
u() { ssh -p "$SP" $O root@127.0.0.1 "export LD_LIBRARY_PATH=/lib:/usr/lib:/proc/boot; export PATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/mnt/EFS_RO/bin:/mnt/EFS_RO/opt/bin; cd $D 2>/dev/null
$*"; }
# the stick by BOTH numbers: this computer's own network adapter has the same vendor number
qmp() { python3 -c '
import json, socket, sys
s = socket.socket(socket.AF_UNIX); s.settimeout(8); s.connect(sys.argv[1]); f = s.makefile("rw"); f.readline()
for c in ({"execute": "qmp_capabilities"}, json.loads(sys.argv[2])):
    f.write(json.dumps(c) + "\n"); f.flush()
    while True:
        r = json.loads(f.readline())
        if "event" not in r: break
print(r.get("error", {}).get("desc", "ok"))' "$QMP" "$1"; }
case $DO in
start)
    [ -f "$B/cicwlan" ] && [ -f "$NB/devn-cicnet.so" ] || { echo "build first: sh car/wifi/net/build.sh; sh car/wifi/net/cicwlan/build.sh"; exit 1; }
    mkdir -p "$L"
    [ -f "$L/wifi.conf" ] || python3 -c "
import secrets, string
open('$L/wifi.conf','w').write('name=CIC-test-%s\npassword=%s\nchannel=36\n' % (secrets.token_hex(2), ''.join(secrets.choice(string.ascii_lowercase + string.digits) for _ in range(14))))"
    python3 -c "import os; open('$L/seed','wb').write(os.urandom(32))"
    ssh -p "$SP" $O root@127.0.0.1 "mkdir $DD; mkdir $D; mkdir $DD/speed; echo port=20080 > $DD/speed/network.conf" 2>/dev/null
    scp -q -P "$SP" $O "$NB/devn-cicnet.so" "$B/cicwlan" "$L/wifi.conf" "$L/seed" root@127.0.0.1:$D/ && scp -q -P "$SP" $O "$B/rtw8821c_fw.bin" root@127.0.0.1:$D/ || { echo "no ssh to the unit on port $SP"; exit 1; }
    u "[ -e /dev/cicnet ] || mount -T io-net $D/devn-cicnet.so; set -- \$(cat /dev/cicnet); ifconfig \$1 192.168.50.1 netmask 255.255.255.0 up; ifconfig \$1 | grep inet
       (./cicwlan $D > /dev/shmem/cicwlan.log 2>&1 &); sleep 2; cat /dev/shmem/cicwlan.log"
    echo "stick to the unit: $(qmp '{"execute":"device_add","arguments":{"driver":"usb-host","id":"cicwlan","vendorid":3034,"productid":51232,"bus":"usb-bus.1"}}')"
    echo "The radio needs 20 to 100 s in the emulator.  Then:  sh $0 status $SP $QMP"
    echo "Network name and password: $L/wifi.conf"
    ;;
status)
    u "cat /dev/shmem/cicwlan.log; echo; cat /dev/shmem/cicwlan.status; cat /dev/cicnet"
    ;;
stop)
    u "set -- \$(pidin -p cicwlan | grep ' 1 '); [ \$# -gt 0 ] && kill -TERM \$1; sleep 3; tail -2 /dev/shmem/cicwlan.log 2>/dev/null || cat /dev/shmem/cicwlan.log"
    echo "stick back to this computer: $(qmp '{"execute":"device_del","arguments":{"id":"cicwlan"}}')"
    u "set -- \$(cat /dev/cicnet); umount /dev/io-net/\$1; echo \"module unloaded: rc \$?\"; rm -f cicwlan devn-cicnet.so wifi.conf seed rtw8821c_fw.bin"
    ;;
*) sed -n '2,9p' "$0"; exit 2;;
esac
