#!/bin/sh
# car/apps/wifi/build.sh -- the module and the driver from car/wifi/net, the firmware, and for the first install a network
# name with a password of its own (build/wifi.conf, made once: it is what a phone needs to join) and a seed
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
. "$HERE/../../../emulator/paths.sh"
rm -f "$HERE/build/.ok"
mkdir -p "$HERE/build"
sh "$CAR/wifi/net/build.sh"
sh "$CAR/wifi/net/cicwlan/build.sh"
cp "$CAR/wifi/net/build/devn-cicnet.so" "$CAR/wifi/net/cicwlan/build/cicwlan" "$CAR/wifi/net/cicwlan/build/rtw8821c_fw.bin" "$CAR/wifi/net/cicwlan/build/LICENCE.rtlwifi_firmware.txt" "$HERE/build/"
python3 -I - "$HERE/build" <<'P'
import os, secrets, string, sys
b = sys.argv[1]
def put(name, data):
    with open(os.open(os.path.join(b, name), os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), 'wb') as f: f.write(data)
letters = 'abcdefghjkmnpqrstuvwxyz23456789'                 # none that look alike
if not os.path.exists(os.path.join(b, 'wifi.conf')):
    put('wifi.conf', ('# the CIC\'s Wi-Fi: 12 to 63 characters of password; channel 36 40 44 48 149 153 157 161; one port= per port of the CIC a device may reach (ssh always; 5288: wireless Android Auto)\n'
        'name=CIC-%s\npassword=%s\nchannel=36\nport=5288\n' % (secrets.token_hex(2), ''.join(secrets.choice(letters) for _ in range(16)))).encode())
put('seed', secrets.token_bytes(32))
P
python3 -I "$CAR_PLATFORM/audit_helpers.py" "$HERE/build/cicwlan" "$HERE/build/devn-cicnet.so"
: > "$HERE/build/.ok"
