#!/bin/sh
# emulator/guest/tools/gfxhog/build.sh -- builds gfxhog (takes the graphics memory, cic test gfxmem) with the SH-4 QNX 6.3.2 SDK container
# (SDK read-only); a link-only stub stands for the car's libgf.  Output: build/gfxhog
set -eu
HERE=$(cd "$(dirname "$0")" && pwd); . "$HERE/../../../paths.sh"
docker run --rm --platform linux/386 --entrypoint sh -v "$SDK:/sdk:ro" -v "$HERE:/w" bmw-cic-sh4-sdk:qnx632 -c '
set -eu; sh /usr/local/bin/setup-sdk.sh >/dev/null 2>&1; export PATH="$QNX_HOST/usr/bin:$PATH"; X=sh-unknown-nto-qnx6.3.0
mkdir -p /w/build && cd /w/build
{ echo .text; for f in $(grep -oE "\bgf_[a-z_]+\b" ../gfxhog.c | sort -u); do printf ".globl %s\n.type %s,@function\n%s: rts\n nop\n" $f $f $f; done; } > stub.s
$X-as -little -o stub.o stub.s; $X-ld -EL -shared -soname libgf.so.1 -o libgf.so.1 stub.o
$X-gcc -m4 -O2 -std=gnu99 -Wall -o gfxhog ../gfxhog.c ./libgf.so.1; $X-strip gfxhog; ls -l gfxhog'
