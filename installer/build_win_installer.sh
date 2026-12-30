#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="0.2.2"
MINGW_CC="${MINGW_CC:-x86_64-w64-mingw32-gcc}"
STAGE3="${ROOT_DIR}/build/roca_v02_stage3"
WIN_OBJ="${ROOT_DIR}/build/roca_v02_win64.obj"
WIN_EXE="${ROOT_DIR}/build/roca.exe"
PAYLOAD_H="${ROOT_DIR}/build/win_payload.h"
SETUP_OUT="${ROOT_DIR}/build/roca-${VERSION}-win64-setup.exe"

if ! command -v "$MINGW_CC" >/dev/null 2>&1; then
    echo "Error: $MINGW_CC not found. Install gcc-mingw-w64-x86-64 first." >&2
    exit 1
fi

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

echo "=== Cross-Compiling Pure-Roca v${VERSION} -> Win64 PE/COFF ==="
"$STAGE3" build "$ROOT_DIR/selfhost/src/main.rca" --legacy-unsafe --target win-x64 -O2 -o "$WIN_OBJ"
"$MINGW_CC" -s "$WIN_OBJ" -o "$WIN_EXE"

echo "=== Generating Embedded Windows Installer Payload ==="
python3 - "$ROOT_DIR" "$WIN_EXE" "$PAYLOAD_H" <<'PYEOF'
import os, sys

root_dir, exe_path, out_h = sys.argv[1], sys.argv[2], sys.argv[3]

def emit_bytes(f, sym, data):
    f.write(f"static const unsigned char {sym}[] = {{\n")
    for i in range(0, len(data), 20):
        chunk = data[i:i+20]
        f.write("    " + ",".join(str(b) for b in chunk) + ",\n")
    f.write("};\n")
    f.write(f"static const size_t {sym}_LEN = {len(data)}u;\n\n")

exe_data = open(exe_path, "rb").read()
std_files = []
for base, _, files in os.walk(os.path.join(root_dir, "std")):
    for fn in sorted(files):
        if fn.endswith(".rca"):
            full = os.path.join(base, fn)
            rel = os.path.relpath(full, root_dir).replace("/", "\\")
            std_files.append((rel, open(full, "rb").read()))
std_files.sort(key=lambda x: x[0])

with open(out_h, "w", encoding="utf-8") as f:
    f.write("/* Auto-generated standalone payload for roca-setup-win64.exe */\n")
    f.write("#ifndef ROCA_WIN_PAYLOAD_H\n#define ROCA_WIN_PAYLOAD_H\n#include <stddef.h>\n\n")
    emit_bytes(f, "ROCA_EXE_BYTES", exe_data)
    f.write("#define ROCA_EXE_LEN ROCA_EXE_BYTES_LEN\n\n")
    for idx, (rel, data) in enumerate(std_files):
        emit_bytes(f, f"ROCA_STD_BLOB_{idx}", data)
    f.write("typedef struct { const char *rel_path; const unsigned char *data; size_t len; } RocaEmbeddedFile;\n")
    f.write("static const RocaEmbeddedFile ROCA_STD_FILES[] = {\n")
    for idx, (rel, _) in enumerate(std_files):
        esc = rel.replace("\\", "\\\\")
        f.write(f'    {{ "{esc}", ROCA_STD_BLOB_{idx}, ROCA_STD_BLOB_{idx}_LEN }},\n')
    f.write("};\n")
    f.write(f"static const size_t ROCA_STD_FILE_COUNT = {len(std_files)}u;\n")
    f.write("#endif\n")
print(f"Embedded roca.exe ({len(exe_data)} bytes) + {len(std_files)} std/ files.")
PYEOF

echo "=== Building Standalone Windows GUI Installer ==="
"$MINGW_CC" -std=c11 -Wall -Wextra -O2 -s -mwindows \
    -DROCA_EMBED_PAYLOAD -I"$ROOT_DIR/build" \
    "$ROOT_DIR/installer/win_installer.c" \
    -lgdi32 -luser32 -ladvapi32 -lshell32 \
    -o "$SETUP_OUT"

cp -f "$SETUP_OUT" "$ROOT_DIR/build/roca-setup-win64.exe"
echo "Built: $SETUP_OUT"
