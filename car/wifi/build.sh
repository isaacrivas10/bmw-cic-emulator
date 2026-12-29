#!/bin/sh
# car/wifi/build.sh -- cicwifi (and cicwifi-test, the emulator's: tests/radio_test.c instead of the stick), SH-4 QNX 6.3.2 -> build/
# The radio parts come unchanged from bmw-cic-mmi (GPL-3.0) at REV, Mbed TLS from the Android Auto app's submodule:
#   git clone https://github.com/wdijahah/bmw-cic-mmi third_party/bmw-cic-mmi
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
. "$HERE/../../emulator/paths.sh"
REV=0c9c3b1; MMI=${CIC_MMI_SOURCES:-$THIRD_PARTY/bmw-cic-mmi}; AA=${CIC_AA_SOURCES:-$THIRD_PARTY/bmw-cic-androidauto}; TLS=$AA/third_party/mbedtls
git -C "$MMI" cat-file -e "$REV^{commit}" 2>/dev/null || { echo "bmw-cic-mmi at $REV is missing in $MMI (see the head of this script)"; exit 1; }
[ -f "$TLS/library/sha256.c" ] || { echo "Mbed TLS is missing in $TLS: git submodule update --init --recursive third_party/bmw-cic-androidauto"; exit 1; }
B=$HERE/build; rm -rf "$B"; mkdir -p "$B/mmi" "$B/fw" "$B/inc/mbedtls"; cp "$HERE/wifi_tls_config.h" "$B/inc/mbedtls/mbedtls_config.h"
git -C "$MMI" archive "$REV" cpl/src/wireless cpl/src/cic cpl/src/bt cpl/src/net cpl/src/common cpl/LICENSE com/wireless 2>/dev/null | tar -x -C "$B/mmi" ||
    { echo "bmw-cic-mmi $REV has other paths than this script expects"; exit 1; }
cp "$B/mmi/com/wireless/realtek/rtw8821c_fw.bin" "$B/mmi/com/wireless/realtek/LICENCE.rtlwifi-firmware.txt" "$B/fw/"
docker run --rm --platform linux/386 --entrypoint sh -v "$SDK:/sdk:ro" -v "$TLS:/tls:ro" -v "$HERE:/w" bmw-cic-sh4-sdk:qnx632 -c '
set -eu
sh /usr/local/bin/setup-sdk.sh >/dev/null 2>&1
export PATH="$QNX_HOST/usr/bin:$PATH"
cd /w/build; S=mmi/cpl/src; X=sh-unknown-nto-qnx6.3.0; mkdir -p o
F="-m4 -O2 -std=gnu99 -D_QNX_SOURCE -I$S -I$S/common -I$S/wireless -I/w/build/inc -I/tls/include -I/w -ffunction-sections -fdata-sections"
c() { n=$1; shift; echo "$X-gcc $F $* -o o/$n.o"; }
{ for f in ../cicwifi.c ../link.c ../radio_rtl.c ../tests/radio_test.c; do c $(basename $f .c) -Wall -c $f; done
  for f in $S/wireless/ap_mlme.c $S/wireless/ap_wpa2.c $S/wireless/rtl8821c.c $S/wireless/rtl8821c_tables.c $S/cic/usb_rtl8821cu_qnx.c $S/common/cp_log.c; do c $(basename $f .c) -c $f; done
  for f in aes md sha1 sha256 platform_util constant_time; do c tls_$f -c /tls/library/$f.c; done; } | xargs -P 6 -I% sh -c "%"
L="-Wl,--gc-sections -lgcc -L$QNX_TARGET/shle/lib -lc"
P="o/cicwifi.o o/link.o o/cp_log.o o/tls_*.o"
$X-gcc -o cicwifi $P o/radio_rtl.o o/ap_mlme.o o/ap_wpa2.o o/rtl8821c.o o/rtl8821c_tables.o o/usb_rtl8821cu_qnx.o $L -L$QNX_TARGET/shle/usr/lib -lusbdi
$X-gcc -o cicwifi-test $P o/radio_test.o $L -lsocket
$X-strip cicwifi cicwifi-test; $X-objdump -p cicwifi | grep NEEDED; ls -l cicwifi cicwifi-test'
python3 -I "$CAR_PLATFORM/audit_helpers.py" "$B/cicwifi" "$B/cicwifi-test"
