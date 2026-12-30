#!/bin/sh
# emulator/guest/tools/tone/build.sh -- builds tone (a tone on one of the car's sound outputs, cic test sound) with the SH-4 QNX 6.3.2 SDK
# container (SDK read-only).  Output: build/tone
set -eu
HERE=$(cd "$(dirname "$0")" && pwd); . "$HERE/../../../paths.sh"
docker run --rm --platform linux/386 --entrypoint sh -v "$SDK:/sdk:ro" -v "$HERE:/w" bmw-cic-sh4-sdk:qnx632 -c '
set -eu; sh /usr/local/bin/setup-sdk.sh >/dev/null 2>&1; export PATH="$QNX_HOST/usr/bin:$PATH"; X=sh-unknown-nto-qnx6.3.0
mkdir -p /w/build && cd /w/build
{ echo .text; for f in $(grep -oE "\bsnd_[a-z_]+\(" ../tone.c | tr -d "(" | sort -u); do printf ".globl %s\n.type %s,@function\n%s: rts\n nop\n" $f $f $f; done; } > stub.s
$X-as -little -o stub.o stub.s; $X-ld -EL -shared -soname libasound.so.2 -o libasound.so.2 stub.o
$X-gcc -m4 -O2 -std=gnu99 -Wall -o tone ../tone.c ./libasound.so.2 -lm; $X-strip tone; ls -l tone'
