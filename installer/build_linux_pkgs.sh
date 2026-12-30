#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="0.2.2"
PKG_NAME="roca"
ARCH="amd64"
BUILD_DIR="/tmp/roca_linux_pkg"
DEB_STAGE="$BUILD_DIR/${PKG_NAME}_${VERSION}_${ARCH}"
DEB_OUT="$ROOT_DIR/build/${PKG_NAME}_${VERSION}_${ARCH}.deb"
STAGE3="$ROOT_DIR/build/roca_v02_stage3"

if [[ ! -x "$STAGE3" ]]; then
    echo "=== Bootstrapping Pure-Roca Stage-3 Compiler (v${VERSION}) ==="
    make -C "$ROOT_DIR" CC=gcc
    "$ROOT_DIR/build/roca" build "$ROOT_DIR/selfhost/src/main.rca" --target linux-x64 -O2 -c -o "$ROOT_DIR/build/roca_v02_s1.o"
    gcc -no-pie "$ROOT_DIR/build/roca_v02_s1.o" -o "$ROOT_DIR/build/roca_v02_stage1"
    "$ROOT_DIR/build/roca_v02_stage1" build "$ROOT_DIR/selfhost/src/main.rca" --legacy-unsafe --target linux-x64 -O2 -o "$ROOT_DIR/build/roca_v02_s2.o"
    gcc -no-pie "$ROOT_DIR/build/roca_v02_s2.o" -o "$ROOT_DIR/build/roca_v02_stage2"
    "$ROOT_DIR/build/roca_v02_stage2" build "$ROOT_DIR/selfhost/src/main.rca" --legacy-unsafe --target linux-x64 -O2 -o "$ROOT_DIR/build/roca_v02_s3.o"
    gcc -no-pie "$ROOT_DIR/build/roca_v02_s3.o" -o "$STAGE3"
fi

echo "=== Building Debian (.deb) Package (v${VERSION}) ==="
rm -rf "$DEB_STAGE"
mkdir -p "$DEB_STAGE/DEBIAN"
mkdir -p "$DEB_STAGE/usr/bin"
mkdir -p "$DEB_STAGE/usr/share/roca/std"
mkdir -p "$DEB_STAGE/usr/share/doc/roca"

cp "$STAGE3" "$DEB_STAGE/usr/bin/roca"
chmod 755 "$DEB_STAGE/usr/bin/roca"
cp -r "$ROOT_DIR/std/"* "$DEB_STAGE/usr/share/roca/std/"
cp "$ROOT_DIR/LICENSE" "$DEB_STAGE/usr/share/doc/roca/copyright"

cat > "$DEB_STAGE/DEBIAN/control" <<EOF
Package: roca
Version: ${VERSION}
Section: devel
Priority: optional
Architecture: ${ARCH}
Maintainer: Bekir Kerem Orki <167612124+withermen@users.noreply.github.com>
Depends: libc6, gcc
Homepage: https://github.com/withermen/roca
Description: Roca systems programming language compiler (v${VERSION})
 Security-first, zero-GC, direct machine-code compiler targeting x86_64
 (Linux SysV & Windows x64) and ARM64 (AArch64), with freestanding std/core,
 compile-time safety & value-range proof engine, and Stage-3 self-hosting.
EOF

chmod 755 "$DEB_STAGE/DEBIAN"
dpkg-deb --build --root-owner-group "$DEB_STAGE" "$DEB_OUT"
rm -rf "$BUILD_DIR"
echo "Built: $DEB_OUT"
