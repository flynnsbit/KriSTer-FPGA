#!/bin/sh
# Rebuild the freestanding C MiniGL-over-Voodoo-FIFO GL_SAGE.DXE (DJGPP DXE3).
# Needs: gcc with -m32 support (tested gcc 16.2.1), python3.
# Expected output: GL_SAGE.DXE 341188 bytes
#   sha256 6c4254010a893ae8367e78e45e8bb690336f9294e3b89682c0b378f8e0152d40
set -eu
cd "$(dirname "$0")"
OUT=${1:-build}
mkdir -p "$OUT"
gcc -m32 -march=i486 -mtune=i486 -ffreestanding -O2 -fno-pic -fno-pie \
    -fno-stack-protector -fno-builtin -mno-sse -mno-mmx -c mgl_sage.c -o "$OUT/mgl_sage.o"
python3 elf2dxe3.py --pad-size 341188 "$OUT/mgl_sage.o" "$OUT/GL_SAGE.DXE"
sha256sum "$OUT/GL_SAGE.DXE"
