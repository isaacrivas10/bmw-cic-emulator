#!/bin/sh
# tests/host.sh -- the Bluetooth logic on this computer, with the address and undefined-behaviour sanitizers.  A few seconds.
set -eu
cd "$(dirname "$0")/.."; mkdir -p build
cc -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Wno-format-extra-args -std=gnu99 -o build/test_bt tests/test_bt.c hci.c rtlfw.c
build/test_bt fw/rtl8821c_fw.bin fw/rtl8821c_config.bin
