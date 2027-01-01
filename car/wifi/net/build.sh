#!/bin/sh
# car/wifi/net/build.sh -- devn-cicnet.so (the io-net module) and the two test programs, SH-4 QNX 6.3.2 -> build/
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
. "$HERE/../../../emulator/paths.sh"
rm -rf "$HERE/build"; mkdir -p "$HERE/build"
docker run --rm --platform linux/386 --entrypoint sh -v "$SDK:/sdk:ro" -v "$HERE:/w" bmw-cic-sh4-sdk:qnx632 -c '
set -eu
sh /usr/local/bin/setup-sdk.sh >/dev/null 2>&1
export PATH="$QNX_HOST/usr/bin:$PATH"
cd /w; X=sh-unknown-nto-qnx6.3.0; F="-m4 -O2 -std=gnu99 -D_QNX_SOURCE -Wall"
$X-gcc $F -fPIC -shared -Wl,-soname,devn-cicnet.so -o build/devn-cicnet.so mod.c ring.c
$X-gcc $F -o build/cicnet-peer tests/peer.c -L$QNX_TARGET/shle/lib -lsocket
$X-gcc $F -o build/cnsock tests/sock.c -L$QNX_TARGET/shle/lib -lsocket
$X-strip build/cicnet-peer build/cnsock; $X-strip --strip-unneeded build/devn-cicnet.so
$X-objdump -p build/devn-cicnet.so | grep -E "NEEDED|SONAME"
echo "what the module takes from io-net and libc:"; $X-nm -D build/devn-cicnet.so | grep " U " | cut -c12- | tr "\n" " "; echo
ls -l build'
