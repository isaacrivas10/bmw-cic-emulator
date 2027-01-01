#!/bin/sh
# car/bluetooth/build.sh -- cicbt, SH-4 QNX 6.3.2 -> build/
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
. "$HERE/../../emulator/paths.sh"
mkdir -p "$HERE/build"
docker run --rm --platform linux/386 --entrypoint sh -v "$SDK:/sdk:ro" -v "$CAR_PLATFORM:/plat:ro" -v "$HERE:/w" bmw-cic-sh4-sdk:qnx632 -c '
set -eu
sh /usr/local/bin/setup-sdk.sh >/dev/null 2>&1
export PATH="$QNX_HOST/usr/bin:$PATH"; X=sh-unknown-nto-qnx6.3.0; cd /w
$X-gcc -m4 -O2 -std=gnu99 -D_QNX_SOURCE -Wall -Wno-unused-parameter -I/plat -o build/cicbt main.c hci.c conn.c l2cap.c sdp.c chan.c services.c clients.c rfcomm.c rtlfw.c sound.c -lgcc -L$QNX_TARGET/shle/lib -lc -lsocket -L$QNX_TARGET/shle/usr/lib -lusbdi
$X-strip build/cicbt; $X-objdump -p build/cicbt | grep NEEDED; ls -l build/cicbt'
cp "$HERE/fw/rtl8821c_fw.bin" "$HERE/build/rtl8821c_bt.bin"; cp "$HERE/fw/rtl8821c_config.bin" "$HERE/build/rtl8821c_bt.cfg"
python3 -I "$CAR_PLATFORM/audit_helpers.py" "$HERE/build/cicbt"
