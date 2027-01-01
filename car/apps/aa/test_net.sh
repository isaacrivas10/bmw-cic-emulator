#!/bin/sh
# test_net.sh -- aa_net.c on this computer, with the sanitizers; about 40 s (it waits out the real time limits).  Needs a build of the app.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; cd "$T"
printf '#define AAP_DIR "%s"\n' "$T" > aap_paths.h; : > wireless.on
cc -g -fsanitize=address,undefined -DAA_NET_ADDR='"127.0.0.1"' -DNOTE='"note"' -I. -I"$HERE/build/lib/src/libcicaa" -I"$HERE" -o t "$HERE/test_net.c" "$HERE/aa_net.c"
./t | tee out; ! grep -q FAIL out
