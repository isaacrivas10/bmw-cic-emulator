#!/bin/sh
# tests/host.sh -- the Bluetooth logic on this computer, with the address and undefined-behaviour sanitizers.  A few seconds.
set -eu
cd "$(dirname "$0")/.."; mkdir -p build
F="-g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Wno-format-extra-args -Wno-unused-parameter -std=gnu99"
L="hci.c conn.c l2cap.c sdp.c chan.c services.c clients.c rfcomm.c rtlfw.c"
cc $F -o build/test_bt tests/test_bt.c $L & cc $F -o build/test_link tests/test_link.c $L; wait
build/test_bt fw/rtl8821c_fw.bin fw/rtl8821c_config.bin; build/test_link ../apps/aa/bluetooth.conf
