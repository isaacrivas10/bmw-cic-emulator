#!/bin/sh
# emulator/qemu/build.sh -- build the patched qemu-system-sh4 from the pinned upstream release.
#   1. download qemu-$VERSION.tar.xz into var/qemu/ (once) and verify its pinned sha256
#   2. extract to var/qemu/src and apply emulator/qemu/patches/0001..NNNN in order (patch -p1, no fuzz; any reject aborts)
#   3. configure into var/qemu/build with the options below, then ninja qemu-system-sh4
# Result: var/qemu/build/qemu-system-sh4 (override the binary the runners use with CIC_QEMU; the output root with CIC_VAR).
# Re-running is cheap: the source is re-extracted only when the patch set or version changes, ninja only rebuilds what changed.
# Needs: curl, tar, patch, and QEMU's own build deps (ninja, pkg-config, glib, pixman, libpng; Homebrew on macOS;
# on Debian/Ubuntu: build-essential ninja-build pkg-config libglib2.0-dev libpixman-1-dev libpng-dev libslirp-dev libgtk-3-dev flex bison).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd); . "$HERE/../paths.sh"

VERSION=11.1.4
SHA256=2ec793f6eb71425797906837e05f7539df2ba580810d5bcfcbb06f2dc9b07458
URL=https://download.qemu.org/qemu-$VERSION.tar.xz
# window backend: cocoa on macOS; elsewhere (Linux, WSL) gtk, and slirp for the guest network
case $(uname -s) in
  Darwin) UI_ARGS="--enable-cocoa --disable-gtk" ;;
  *)      UI_ARGS="--disable-cocoa --enable-gtk --enable-slirp" ;;
esac
CONFIGURE_ARGS="--target-list=sh4-softmmu --disable-docs --disable-werror --enable-debug-info $UI_ARGS --enable-vnc --enable-png \
--disable-sdl --disable-curses --disable-opengl --disable-libssh --disable-vde --disable-usb-redir \
--disable-gnutls --disable-nettle --disable-gcrypt"

TARBALL=$QEMU_DIR/qemu-$VERSION.tar.xz
mkdir -p "$QEMU_DIR"

command -v shasum >/dev/null 2>&1 || shasum() { shift 2; sha256sum "$@"; }     # called as: shasum -a 256 [FILE]
sha256() { shasum -a 256 "$1" | cut -d' ' -f1; }

# ---- 1. download + verify ----
if [ ! -f "$TARBALL" ]; then
    echo "downloading $URL"
    curl -fL --progress-bar -o "$TARBALL.part" "$URL"
    mv "$TARBALL.part" "$TARBALL"
fi
[ "$(sha256 "$TARBALL")" = "$SHA256" ] || { echo "ABORT: $TARBALL does not match the pinned sha256 $SHA256 (delete it to download again)" >&2; exit 1; }

# ---- 2. source tree = pristine release + patches ----
set -- "$QEMU_PATCHES"/[0-9][0-9][0-9][0-9]-*.patch   # not a string list: the path may contain spaces
STAMP=$( { echo "$VERSION $SHA256"; for p; do sha256 "$p"; done; } | shasum -a 256 | cut -d' ' -f1)
if [ "$(cat "$QEMU_SRC/.cic-patched" 2>/dev/null || true)" != "$STAMP" ]; then
    echo "extracting qemu-$VERSION to $QEMU_SRC and applying patches"
    rm -rf "$QEMU_SRC"; mkdir -p "$QEMU_SRC"
    tar -xJf "$TARBALL" -C "$QEMU_SRC" --strip-components=1
    for p; do
        echo "  $(basename "$p")"
        (cd "$QEMU_SRC" && patch -p1 -N -F0 -s --no-backup-if-mismatch < "$p") || { echo "ABORT: $(basename "$p") does not apply to pristine qemu-$VERSION plus the earlier patches" >&2; exit 1; }
    done
    if [ -n "$(find "$QEMU_SRC" -name '*.rej' -o -name '*.orig' | head -1)" ]; then echo "ABORT: patch left reject files in $QEMU_SRC" >&2; exit 1; fi
    echo "$STAMP" > "$QEMU_SRC/.cic-patched"
fi

# ---- 3. configure + build ----
mkdir -p "$QEMU_BUILD"
if [ "$(cat "$QEMU_BUILD/.cic-configured" 2>/dev/null || true)" != "$STAMP $CONFIGURE_ARGS" ] || [ ! -f "$QEMU_BUILD/build.ninja" ]; then
    (cd "$QEMU_BUILD" && "$QEMU_SRC/configure" $CONFIGURE_ARGS)
    echo "$STAMP $CONFIGURE_ARGS" > "$QEMU_BUILD/.cic-configured"
fi
ninja -C "$QEMU_BUILD" qemu-system-sh4
echo "built $QEMU_BUILD/qemu-system-sh4: $("$QEMU_BUILD/qemu-system-sh4" --version | head -1)"
