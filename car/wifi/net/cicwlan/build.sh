#!/bin/sh
# car/wifi/net/cicwlan/build.sh -- cicwlan (the stick's driver), cicwlan-test (a TCP connection in place of the
# stick, for the emulator tests; never install it) and six (the smallest program with IPv6, a test too), SH-4 QNX 6.3.2 -> build/
# Mbed TLS comes from the Android Auto app's submodule (CIC_AA_SOURCES if it is elsewhere).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
. "$HERE/../../../../emulator/paths.sh"
[ -f "$MBEDTLS/library/ccm.c" ] || { echo "Mbed TLS is missing in $MBEDTLS: git submodule update --init --recursive third_party/bmw-cic-androidauto, or set CIC_AA_SOURCES"; exit 1; }
B=$HERE/build; rm -rf "$B"; mkdir -p "$B/o" "$B/inc/mbedtls"; cp "$HERE/tls_config.h" "$B/inc/mbedtls/mbedtls_config.h"
cp "$HERE/fw/rtw8821c_fw.bin" "$HERE/fw/LICENCE.rtlwifi_firmware.txt" "$B/"
docker run --rm --platform linux/386 --entrypoint sh -v "$SDK:/sdk:ro" -v "$MBEDTLS:/tls:ro" -v "$HERE/..:/w" -v "$CAR_PLATFORM:/plat:ro" bmw-cic-sh4-sdk:qnx632 -c '
set -eu
sh /usr/local/bin/setup-sdk.sh >/dev/null 2>&1
export PATH="$QNX_HOST/usr/bin:$PATH"
cd /w/cicwlan; X=sh-unknown-nto-qnx6.3.0
F="-m4 -O2 -std=gnu99 -D_QNX_SOURCE -Ibuild/inc -I. -I/plat -I/tls/include -ffunction-sections -fdata-sections"
{ for f in main wl mlme wpa data gate gate6 chip radio_usb tests/radio_tcp; do echo "$X-gcc $F -Wall -Wno-unused-parameter -c $f.c -o build/o/$(basename $f).o"; done
  for f in aes cipher cipher_wrap ccm nist_kw md sha1 sha256 pkcs5 ctr_drbg platform platform_util constant_time; do echo "$X-gcc $F -c /tls/library/$f.c -o build/o/tls_$f.o"; done; } | xargs -P 6 -I% sh -c "%"
C="build/o/main.o build/o/wl.o build/o/mlme.o build/o/wpa.o build/o/data.o build/o/gate.o build/o/gate6.o build/o/tls_*.o"
L="-Wl,--gc-sections -lgcc -L$QNX_TARGET/shle/lib -lc -lsocket"
$X-gcc -o build/cicwlan $C build/o/chip.o build/o/radio_usb.o $L -L$QNX_TARGET/shle/usr/lib -lusbdi
$X-gcc -o build/cicwlan-test $C build/o/radio_tcp.o $L -lsocket
$X-gcc $F -Wall -o build/six tests/six.c $L
$X-strip build/cicwlan build/cicwlan-test build/six; $X-objdump -p build/cicwlan | grep NEEDED; ls -l build/cicwlan build/cicwlan-test build/six; rm -rf build/o build/inc'
