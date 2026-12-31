#!/bin/sh
# emulator/guest/fakes/mtp/build.sh -- build fake-mtp + mtp-client for QNX 6.3.2 SH4 (SDK container, as fakes/ch4/build.sh).
# Output: build/fake-mtp build/mtp-client
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
. "$HERE/../../../paths.sh"
docker run --rm --platform linux/386 --entrypoint sh \
    -v "$SDK:/sdk:ro" -v "$HERE/..:/fakes" bmw-cic-sh4-sdk:qnx632 -c '
set -eu
sh /usr/local/bin/setup-sdk.sh >/dev/null 2>&1
export PATH="$QNX_HOST/usr/bin:$PATH"
mkdir -p /fakes/mtp/build && cd /fakes/mtp/build
for p in fake-mtp mtp-client; do
  sh-unknown-nto-qnx6.3.0-gcc -m4 -O2 -Wall -o $p ../$p.c
  sh-unknown-nto-qnx6.3.0-readelf -d $p | grep NEEDED
  ls -l $p
done
'
