#!/bin/sh
# tests/host.sh -- the access point's logic on this computer, with the address and undefined-behaviour sanitizers.
# Mbed TLS comes from the Android Auto app's submodule (CIC_AA_SOURCES if it is elsewhere).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd); . "$HERE/../../../../../emulator/paths.sh"
[ -f "$MBEDTLS/library/ccm.c" ] || { echo "Mbed TLS is missing in $MBEDTLS: git submodule update --init --recursive third_party/bmw-cic-androidauto, or set CIC_AA_SOURCES"; exit 1; }
O=${TMPDIR:-/tmp}/cicwlan-host; mkdir -p "$O"
F="-g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -std=gnu99 -I$HERE/.. -I$MBEDTLS/include"
T=""; for f in aes cipher cipher_wrap ccm nist_kw md sha1 sha256 pkcs5 ctr_drbg platform platform_util constant_time; do
    [ "$O/tls_$f.o" -nt "$MBEDTLS/library/$f.c" ] || cc -g -O2 -fsanitize=address,undefined -DMBEDTLS_CONFIG_FILE='"tls_config.h"' -I"$HERE/.." -I"$MBEDTLS/include" -c "$MBEDTLS/library/$f.c" -o "$O/tls_$f.o"
    T="$T $O/tls_$f.o"
done
cd "$HERE/.."
cc $F -DMBEDTLS_CONFIG_FILE='"tls_config.h"' -o "$O/test_wl" tests/test_wl.c wl.c mlme.c wpa.c data.c gate.c gate6.c $T
"$O/test_wl"
cc $F -Wno-unused-parameter -o "$O/test_chip" tests/test_chip.c chip.c
"$O/test_chip" fw/rtw8821c_fw.bin
