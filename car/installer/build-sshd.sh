#!/bin/sh
# car/installer/build-sshd.sh -- rebuilds the installer's sshd bundle (OpenSSH 10.6p1 for QNX 6.3.2 SH-4) from sources, in the SDK container.
# Output: $SSHD_BUNDLE (default var/sshd-bundle; override with CIC_SSHD_BUNDLE):
#   sbin/sshd  libexec/sshd-session  libexec/sshd-auth  bin/entropy-pool  etc/sshd_config  MANIFEST.txt
# Host keys, authorized_keys and entropy pools are NOT part of it (`cic car install` / `cic car ssh` make them per unit).
# Inputs: third_party/qnx632-openssh (patches/qnx632.patch, src/entropy-pool.c), the QNX 6.3.2 SDK (third_party/downloads/qnx632-sdk),
# the OpenSSH 10.6p1 tarball (downloaded once into var/build/sshd/downloads, SHA-256 checked), car/installer/sshd_config.
# Build recipe = third_party/qnx632-openssh/build.sh with the prefix /mnt/hbuser/openssh and --with-privsep-user=nobody
# (docs/research/SSH-ON-CIC.md section 7, variant B).  Needs docker and the image bmw-cic-sh4-sdk:qnx632; it never touches a car.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
. "$HERE/../../emulator/paths.sh"
W=$VAR/build/sshd
SRCDIR=$THIRD_PARTY/qnx632-openssh
TARBALL=$W/downloads/openssh-10.6p1.tar.gz
SHA=a9dc9565dffe8640f64d863cd29a32bc4a3dbdec0566a7fc44c5d6ee767d5f39
[ -f "$SRCDIR/patches/qnx632.patch" ] || { echo "missing $SRCDIR (git submodule update --init third_party/qnx632-openssh)"; exit 2; }
[ -d "$SDK/host/linux/x86" ] || { echo "missing the QNX 6.3.2 SDK at $SDK"; exit 2; }
mkdir -p "$W/downloads" "$W/logs"
if [ ! -f "$TARBALL" ]; then
    curl -fsSLo "$TARBALL" https://cdn.openbsd.org/pub/OpenBSD/OpenSSH/portable/openssh-10.6p1.tar.gz
fi
if command -v shasum >/dev/null 2>&1; then SHA256_TOOL="shasum -a 256"; else SHA256_TOOL="sha256sum"; fi
[ "$($SHA256_TOOL "$TARBALL" | cut -d' ' -f1)" = "$SHA" ] || { echo "openssh-10.6p1.tar.gz: SHA-256 mismatch"; exit 2; }
# fresh tree every time: the patch is applied exactly once.  (extracted on your computer: the container's python/tar lack filter=data)
rm -rf "$W/src" "$W/package"; mkdir -p "$W/src"
python3 -I -c "import tarfile,sys;tarfile.open(sys.argv[1]).extractall(sys.argv[2], filter='data')" "$TARBALL" "$W/src"
# the container needs make and patch on top of the SDK image
if ! docker image inspect bmw-cic-sh4-sdk:ssh >/dev/null 2>&1; then
    printf 'FROM bmw-cic-sh4-sdk:qnx632\nRUN apt-get update && apt-get install -y --no-install-recommends make patch && rm -rf /var/lib/apt/lists/*\n' \
        | docker build --platform linux/386 -t bmw-cic-sh4-sdk:ssh -
fi
docker run --rm --platform linux/386 --entrypoint sh \
    -v "$SDK:/sdk:ro" -v "$SRCDIR:/p:ro" -v "$W:/w" bmw-cic-sh4-sdk:ssh -c '
set -eu
sh /usr/local/bin/setup-sdk.sh >/dev/null 2>&1
QNX_HOST=/opt/QNXsdk/host/linux/x86; QNX_TARGET=/opt/QNXsdk/target/qnx6; export QNX_HOST QNX_TARGET
T=sh-unknown-nto-qnx6.3.0
CC="$QNX_HOST/usr/bin/$T-gcc -ml -m4"; AR="$QNX_HOST/usr/bin/$T-ar"; RANLIB="$QNX_HOST/usr/bin/$T-ranlib"; STRIP="$QNX_HOST/usr/bin/$T-strip"
COMPILER_PATH="$QNX_HOST/usr/$T/bin"; PATH="$COMPILER_PATH:$PATH"; CFLAGS=-O2
export CC AR RANLIB COMPILER_PATH PATH CFLAGS
cd /w/src/openssh-10.6p1
patch -p1 < /p/patches/qnx632.patch
./configure --host=$T --build=x86_64-pc-linux-gnu \
    --prefix=/mnt/hbuser/openssh --sysconfdir=/mnt/hbuser/openssh/etc \
    --with-privsep-path=/mnt/hbuser/openssh/empty --with-pid-dir=/dev/shmem --with-privsep-user=nobody \
    --with-prngd-port=708 --with-default-path=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin \
    --without-openssl --without-zlib --without-pam --without-selinux --without-kerberos5 --without-libedit --disable-pkcs11 \
    --disable-security-key --without-security-key-builtin --without-hardening --without-stackprotect --without-retpoline \
    --without-pie --with-sandbox=no > /w/logs/configure.log 2>&1
grep -q "^#define DISABLE_FD_PASSING 1" config.h      # config.sub kept the QNX 6 version (patch item 1)
make -j4 sshd sshd-session sshd-auth > /w/logs/make.log 2>&1
P=/w/package; mkdir -p $P/sbin $P/libexec $P/bin
install -m 755 sshd $P/sbin/sshd; install -m 755 sshd-session sshd-auth $P/libexec/
$CC /p/src/entropy-pool.c -lsocket -o $P/bin/entropy-pool
for f in $P/sbin/sshd $P/libexec/sshd-session $P/libexec/sshd-auth $P/bin/entropy-pool; do $STRIP $f; done
ls -l $P/sbin/sshd $P/libexec/sshd-session $P/libexec/sshd-auth $P/bin/entropy-pool'
# assemble the bundle
rm -rf "$SSHD_BUNDLE"; mkdir -p "$SSHD_BUNDLE/etc"
cp -R "$W/package/sbin" "$W/package/libexec" "$W/package/bin" "$SSHD_BUNDLE/"
cp "$HERE/sshd_config" "$SSHD_BUNDLE/etc/sshd_config"; chmod 600 "$SSHD_BUNDLE/etc/sshd_config"
( cd "$SSHD_BUNDLE" && { echo "CIC OpenSSH 10.6p1 (QNX 6.3.2 / SH7785), built by car/installer/build-sshd.sh; layout: bundle/<rel> -> /mnt/hbuser/openssh/<rel>"
  find sbin libexec bin etc -type f | sort | while read f; do printf '%s  %s\n' "$($SHA256_TOOL "$f" | cut -d' ' -f1)" "$f"; done; } > MANIFEST.txt )
echo "sshd bundle: $SSHD_BUNDLE"; cat "$SSHD_BUNDLE/MANIFEST.txt"
