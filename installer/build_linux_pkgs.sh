#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="0.1.0"
PKG_NAME="roca"
ARCH="amd64"
BUILD_DIR="/tmp/roca_linux_pkg"
DEB_STAGE="$BUILD_DIR/${PKG_NAME}_${VERSION}_${ARCH}"
DEB_OUT="$ROOT_DIR/build/${PKG_NAME}_${VERSION}_${ARCH}.deb"

echo "=== Roca Linux Derlemesi (v${VERSION}) ==="
make -C "$ROOT_DIR" clean
make -C "$ROOT_DIR" CC=gcc

echo "=== Debian (.deb) Paketi Hazirlaniyor ==="
rm -rf "$DEB_STAGE"
mkdir -p "$DEB_STAGE/DEBIAN"
mkdir -p "$DEB_STAGE/usr/bin"
mkdir -p "$DEB_STAGE/usr/share/roca/std"

cp "$ROOT_DIR/build/roca" "$DEB_STAGE/usr/bin/roca"
chmod 755 "$DEB_STAGE/usr/bin/roca"
cp -r "$ROOT_DIR/std/"* "$DEB_STAGE/usr/share/roca/std/"

cat > "$DEB_STAGE/DEBIAN/control" <<EOF
Package: roca
Version: ${VERSION}
Section: devel
Priority: optional
Architecture: ${ARCH}
Maintainer: Roca Developers
Depends: libc6
Description: Roca system programming language compile
 Direct x86_64 and AArch64 machine code compiler with freestanding
 std/core, std/mobile, compile-time safety checks, and package manager.
EOF

chmod 755 "$DEB_STAGE/DEBIAN"
dpkg-deb --build --root-owner-group "$DEB_STAGE" "$DEB_OUT"
rm -rf "$BUILD_DIR"
echo "Basarili: $DEB_OUT"
