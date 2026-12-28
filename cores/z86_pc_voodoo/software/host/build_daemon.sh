#!/bin/sh
# Cross-build the KV260 Mali-400 MP2 GLES2 Voodoo/MiniGL daemon.
# Needs: Arm GNU Toolchain 13.2.rel1 aarch64-none-linux-gnu-gcc, EGL/GLESv2/libdrm headers,
#        and aarch64 libEGL.so.1, libGLESv2.so.2, libdrm.so.2 (e.g. from voodoo-lima-pkg.tgz lib/).
# Usage: LIBDIR=/path/to/voodoo-lima/lib [TC=/path/to/aarch64-none-linux-gnu-gcc] ./build_daemon.sh [outdir]
# The live-verified binary voodoo_daemon_live.8 (sha256 b9063097...e72, 367200 bytes) is the release asset.
set -eu
cd "$(dirname "$0")"
OUT=${1:-build}
TC=${TC:-aarch64-none-linux-gnu-gcc}
: "${LIBDIR:?set LIBDIR to a directory holding aarch64 libEGL.so.1, libGLESv2.so.2, libdrm.so.2}"
mkdir -p "$OUT"
$TC -O2 -g -I/usr/include -I/usr/include/libdrm daemon/voodoo_daemon_live.c daemon/drm_scanout.c \
    -o "$OUT/voodoo_daemon" -L"$LIBDIR" -l:libEGL.so.1 -l:libGLESv2.so.2 -l:libdrm.so.2 -lm -lpthread \
    -Wl,--allow-shlib-undefined
file "$OUT/voodoo_daemon"
sha256sum "$OUT/voodoo_daemon"
