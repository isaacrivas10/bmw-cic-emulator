#!/bin/sh
# car/apps/car/build.sh -- the Car app, SH-4 QNX 6.3.2 SDK container -> build/car, build/catalog.tar.gz
#   sources   third_party/cic-bmw-diagnostics (github.com/josemalm32/cic-bmw-diagnostics, v0.3.3): prepare.sh
#   catalog   third_party/cic-komplett/catalog (from the owner's CIC-KOMPLETT stick; private, holds BMW's fault texts), English only;
#             without it the smaller one of the sources
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
. "$HERE/../../../emulator/paths.sh"
B=$HERE/build; SRC=$THIRD_PARTY/cic-bmw-diagnostics; rm -f "$B/.ok"; mkdir -p "$B"
[ -d "$SRC/.git" ] || { echo "sources missing: git clone https://github.com/josemalm32/cic-bmw-diagnostics $SRC"; exit 2; }
sh "$HERE/prepare.sh" "$SRC" "$B"
CAT=$THIRD_PARTY/cic-komplett/catalog; [ -f "$CAT/ecus.tsv" ] || CAT=$SRC/catalog
python3 -I "$HERE/catalog.py" "$CAT" "$B/catalog.tar.gz"
docker run --rm --platform linux/386 --entrypoint sh -v "$SDK:/sdk:ro" -v "$CAR_PLATFORM:/plat:ro" -v "$CAR_APPS/doom:/doom:ro" -v "$HERE:/w" bmw-cic-sh4-sdk:qnx632 -c '
set -eu
sh /usr/local/bin/setup-sdk.sh >/dev/null 2>&1
cd /w/build
X=sh-unknown-nto-qnx6.3.0
mk() { { echo ".text"; echo ".align 2"; for n in $2; do printf ".global %s\n.type %s,@function\n%s:\n .long 0\n" $n $n $n; done; } > stub-$1.s
       $X-as -little -o stub-$1.o stub-$1.s; $X-ld -EL -shared -soname $1 -o $1 stub-$1.o; }
SYMS=$(grep -ohE "\b(gf_[a-z0-9_]+|lmgr[A-Za-z0-9_]+)\b" /doom/qnx_backend.c /doom/lmgr.c | sort -u)
mk libgf.so.1 "$(echo "$SYMS" | grep "^gf_")"
mk libproject_qnxapp_collect_srvlayermanager_client.so "$(echo "$SYMS" | grep "^lmgr")"
S=src/src
$X-gcc -m4 -O2 -Wall -std=gnu99 -D_QNX_SOURCE -I/w -I/plat -I/doom -I$S -Isrc/third_party/cfw-diag -o car ../car.c ../live.c ../engines.c ../units.c ../pages.c ../draw.c ../revband.c \
    $S/app.c $S/catalog.c $S/proto.c $S/transport_moip.c src/third_party/cfw-diag/moip.c /doom/lmgr.c /doom/qnx_backend.c /doom/pixels.c \
    -lgcc ./libgf.so.1 ./libproject_qnxapp_collect_srvlayermanager_client.so -L$QNX_TARGET/shle/lib -lsocket -lm -lc
$X-strip car; $X-readelf -d car | grep NEEDED; ls -l car catalog.tar.gz'
python3 -I "$CAR_PLATFORM/audit_helpers.py" "$B/car"
: > "$B/.ok"
