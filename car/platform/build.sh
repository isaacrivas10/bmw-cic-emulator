#!/bin/sh
# car/platform/build.sh -- the platform's binaries, SH-4 QNX 6.3.2 SDK container (SDK read-only):
#   build/CicApps.so           the shim (shim.cpp): the ONLY file of ours HmiMain loads (goes to flash once, G2); car build
#   build/CicApps-emu.so       the same + the RAM log /dev/shmem/cicapps-shim.log (emulator images and tests only)
#   build/CicAppsCrash.so      NULL write in create() / build/CicAppsCrashHook.so NULL write in the boot hook: fault injection only
#   build/hmi_map.h            the versions of HmiMain the shim knows (hmimap.py, hmi_versions.json)
#   build/cicsup               the supervisor (cicsup.c)
#   build/cicprobe             read-only helper of the installer and app scripts (cicprobe.c)
#   build/CicApps.{imports,exports,dis,strings,relplt,dynamic,sections,sha256}  audit inputs (car/platform/audit_shim.py), from the unstripped car build
# Link-only stub libraries for the car's libs (they have no section headers); afterwards every shim import is checked against the
# car's exported symbols (car/platform/car-symbols/*.syms.txt).  libgcc is linked BEFORE libc: the SH-4 helpers with their own
# register conventions (__movstrSI12_i4, __udivsi3_i4, ...) are then part of the binary, never imported (audit_helpers.py).
# The build ends with the audits (audit_helpers.py, audit_shim.py) and fails if either does.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
. "$HERE/../../emulator/paths.sh"
mkdir -p "$HERE/build"
python3 -I "$HERE/hmimap.py" --header > "$HERE/build/hmi_map.h"
docker run --rm --platform linux/386 --entrypoint sh -v "$SDK:/sdk:ro" -v "$HERE:/w" bmw-cic-sh4-sdk:qnx632 -c '
set -eu
sh /usr/local/bin/setup-sdk.sh >/dev/null 2>&1
export PATH="$QNX_HOST/usr/bin:$PATH"
cd /w/build
X=sh-unknown-nto-qnx6.3.0
mk() { { echo ".text"; echo ".align 2"; for n in $2; do printf ".global %s\n.type %s,@function\n%s:\n .long 0\n" $n $n $n; done; } > stub-$1.s
       $X-as -little -o stub-$1.o stub-$1.s; $X-ld -EL -shared -soname $1 -o $1 stub-$1.o; }
GCCLIB=$($X-gcc -m4 -ml -fPIC -print-libgcc-file-name)
echo "{ global: pluginAppInfo; shim_create; shim_destroy; local: *; };" > exports.map   # the libgcc helpers stay private
shim() {   # $1 output, $2 extra flags
  $X-g++ -m4 -ml -fPIC -Os -fno-exceptions -fno-rtti -fcheck-new -Wall -I/w $2 -c ../shim.cpp -o shim.o
  U=$($X-nm -u shim.o | awk "{print \$NF}")
  echo "$U" > $1.undef.txt
  mk libAppFramework.A.so "$(echo "$U" | grep -E "^_ZN3bmw(9PluginApp|11newRunnable)")"
  mk libCoreFramework.A.so "$(echo "$U" | grep "^_ZNK*3bmw" | grep -v -E "^_ZN3bmw(9PluginApp|11newRunnable)")"
  mk libecpp-ne.so.4 _Znwj
  $X-ld -EL -shared -soname CicApps.so -z defs --version-script exports.map -o $1 shim.o libAppFramework.A.so libCoreFramework.A.so libecpp-ne.so.4 $GCCLIB $QNX_TARGET/shle/lib/libc.so.2
}
shim CicAppsCrash.so "-DSHIM_CRASH"
shim CicAppsCrashHook.so "-DSHIM_CRASH_HOOK"
shim CicApps-emu.so "-DCICAPPS_RAMLOG"
shim CicApps.so ""
b=CicApps                                   # audit inputs, from the unstripped car build
$X-nm -D -u $b.so | awk "{print \$NF}" > $b.imports
$X-objdump -d $b.so > $b.dis
$X-strings -a $b.so > $b.strings
$X-readelf -W -r $b.so > $b.relplt
$X-nm -D --defined-only $b.so > $b.exports
$X-readelf -d $b.so > $b.dynamic
$X-readelf -S $b.so > $b.sections
$X-strip CicApps.so CicApps-emu.so CicAppsCrash.so CicAppsCrashHook.so
sha256sum CicApps.so | cut -d" " -f1 > $b.sha256          # binds the audit inputs to the file that ships
$X-readelf -d CicApps.so | grep -E "NEEDED|SONAME"; $X-readelf -S CicApps.so | grep -E "ctors|init_array" || echo "CicApps: no .ctors"
$X-gcc -m4 -O2 -Wall -I/w -o cicsup ../cicsup.c -lsocket
$X-gcc -m4 -O2 -Wall -I/w -o cicprobe ../cicprobe.c
$X-strip cicsup cicprobe
ls -l CicApps.so CicApps-emu.so cicsup cicprobe
'
# imports vs the car's exported symbols (proven check, no car contact)
for s in $(grep -E '^_Z' "$HERE/build/CicApps.so.undef.txt"); do
  awk -v s="$s" '$NF == s && $3 != "UND" {f=1} END {exit !f}' "$ROOT/car/platform/car-symbols/libAppFramework.A.so.syms.txt" "$ROOT/car/platform/car-symbols/libCoreFramework.A.so.syms.txt" "$ROOT/car/platform/car-symbols/libecpp-ne.so.4.syms.txt" || { echo "IMPORT-NOT-IN-CAR-LIBS $s"; exit 1; }
done
python3 -I "$HERE/audit_helpers.py" "$HERE"/build/CicApps*.so "$HERE/build/cicsup" "$HERE/build/cicprobe" > "$HERE/build/audit_helpers.txt" || { cat "$HERE/build/audit_helpers.txt"; exit 1; }
python3 -I "$HERE/audit_shim.py" > "$HERE/build/audit_shim.txt" || { grep -E "^FAIL|^AUDIT" "$HERE/build/audit_shim.txt"; exit 1; }
echo "platform build ok (audits PASS)"
