#!/bin/sh
# car/apps/bt/build.sh -- bt (the page), and cicbt with its firmware from car/bluetooth, SH-4 QNX 6.3.2 SDK container -> build/
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
. "$HERE/../../../emulator/paths.sh"
rm -f "$HERE/build/.ok"
mkdir -p "$HERE/build"
docker run --rm --platform linux/386 --entrypoint sh -v "$SDK:/sdk:ro" -v "$CAR_PLATFORM:/plat:ro" -v "$CAR_APPS/doom:/doom:ro" -v "$CAR_APPS/status:/status:ro" -v "$CAR/bluetooth:/bt:ro" -v "$HERE:/w" bmw-cic-sh4-sdk:qnx632 -c '
set -eu
sh /usr/local/bin/setup-sdk.sh >/dev/null 2>&1
cd /w/build
X=sh-unknown-nto-qnx6.3.0
F="-m4 -O2 -Wall -I/w -I/bt -I/plat -I/doom -I/status"
mk() { { echo ".text"; echo ".align 2"; for n in $2; do printf ".global %s\n.type %s,@function\n%s:\n .long 0\n" $n $n $n; done; } > stub-$1.s
       $X-as -little -o stub-$1.o stub-$1.s; $X-ld -EL -shared -soname $1 -o $1 stub-$1.o; }
SYMS=$(grep -ohE "\b(gf_[a-z0-9_]+|lmgr[A-Za-z0-9_]+)\b" /doom/qnx_backend.c /doom/lmgr.c | sort -u)
mk libgf.so.1 "$(echo "$SYMS" | grep "^gf_")"
mk libproject_qnxapp_collect_srvlayermanager_client.so "$(echo "$SYMS" | grep "^lmgr")"
$X-gcc $F -std=gnu99 -D_QNX_SOURCE -o bt ../bt.c /doom/lmgr.c /doom/qnx_backend.c /doom/pixels.c -lgcc ./libgf.so.1 ./libproject_qnxapp_collect_srvlayermanager_client.so -L$QNX_TARGET/shle/lib -lc
$X-strip bt
ls -l bt'
sh "$CAR/bluetooth/build.sh"
for f in cicbt rtl8821c_bt.bin rtl8821c_bt.cfg; do cp "$CAR/bluetooth/build/$f" "$HERE/build/"; done; cp "$CAR/bluetooth/fw/LICENCE.rtlwifi_firmware.txt" "$HERE/build/"
python3 -I "$CAR_PLATFORM/audit_helpers.py" "$HERE/build/bt" "$HERE/build/cicbt"
: > "$HERE/build/.ok"
