#!/bin/sh
# emulator/guest/fakes/mlb/build.sh -- build fake-mlb for QNX 6.3.2 SH4 with the SDK container
# (plain gcc driver, no license check, SDK mounted read-only). Output: build/fake-mlb
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
. "$HERE/../../../paths.sh"
docker run --rm --platform linux/386 --entrypoint sh \
    -v "$SDK:/sdk:ro" -v "$HERE/..:/fakes" bmw-cic-sh4-sdk:qnx632 -c '
set -eu
sh /usr/local/bin/setup-sdk.sh >/dev/null 2>&1
export PATH="$QNX_HOST/usr/bin:$PATH"
mkdir -p /fakes/mlb/build && cd /fakes/mlb/build
sh-unknown-nto-qnx6.3.0-gcc -m4 -O2 -std=gnu99 -Wall -o fake-mlb ../fake-mlb.c
sh-unknown-nto-qnx6.3.0-readelf -d fake-mlb | grep NEEDED
ls -l fake-mlb
'
