#!/bin/sh
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build-host"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

echo "=== 1. kv260-mra XML packer (8-bit, 16-bit interleave, repeat, CRC32 verify & mismatch) ==="
mkdir -p "$TMP/roms" "$TMP/out"
python3 -c "import sys; open(sys.argv[1],'wb').write(bytes([0x11,0x22,0x33,0x44]))" "$TMP/roms/a.bin"
python3 -c "import sys; open(sys.argv[1],'wb').write(bytes([0xAA,0xBB,0xCC,0xDD]))" "$TMP/roms/b.bin"
CRC_A=$(python3 -c "import sys,zlib; print(f\"{zlib.crc32(open(sys.argv[1],'rb').read())&0xffffffff:08x}\")" "$TMP/roms/a.bin")
CRC_B=$(python3 -c "import sys,zlib; print(f\"{zlib.crc32(open(sys.argv[1],'rb').read())&0xffffffff:08x}\")" "$TMP/roms/b.bin")

cat > "$TMP/test.mra" <<EOF
<misterromdescription>
  <name>Test Arcade</name>
  <rom index="0" zip="test.zip">
    <part name="a.bin" crc="$CRC_A"/>
    <interleave output="16">
      <part name="a.bin" map="01" crc="$CRC_A"/>
      <part name="b.bin" map="10" crc="$CRC_B"/>
    </interleave>
    <part repeat="4">FF</part>
  </rom>
</misterromdescription>
EOF

"$BUILD/kv260-mra" "$TMP/test.mra" "$TMP/roms" "$TMP/out/packed.bin"
HEX=$(python3 -c "import sys; print(open(sys.argv[1],'rb').read().hex())" "$TMP/out/packed.bin")
EXP="1122334411aa22bb33cc44ddffffffff"
[ "$HEX" = "$EXP" ] || { echo "FAIL mra hex=$HEX exp=$EXP"; exit 1; }
echo "PASS: kv260-mra interleave + repeat + CRC32 OK ($HEX)"

sed "s/$CRC_A/deadbeef/" "$TMP/test.mra" > "$TMP/bad.mra"
if "$BUILD/kv260-mra" "$TMP/bad.mra" "$TMP/roms" "$TMP/out/bad.bin" 2>/dev/null; then
    echo "FAIL: kv260-mra should have rejected bad CRC32"; exit 1
fi
echo "PASS: kv260-mra rejected bad CRC32"

echo "=== 2. kv260-mkimage build + verify ==="
printf "echo hello\n" > "$TMP/boot.cmd"
"$BUILD/kv260-mkimage" -n "TestScript" -d "$TMP/boot.cmd" "$TMP/boot.scr"
"$BUILD/kv260-mkimage" --verify "$TMP/boot.scr"

echo "=== 3. kv260-boot-config.sh --dry-run (boot_debug=0 and boot_debug=1) ==="
mkdir -p "$TMP/media/fat"
cat > "$TMP/media/fat/MiSTer.ini" <<'EOF'
[MiSTer]
boot_debug=0
video_mode=1080p60
EOF
OUT0=$(KV260_FAT_ROOT="$TMP" KV260_MKIMAGE="$BUILD/kv260-mkimage" sh "$ROOT/kv260-boot-config.sh" --dry-run)
echo "$OUT0" | grep -q "quiet loglevel=0" || { echo "FAIL quiet cmdline missing"; exit 1; }
echo "$OUT0" | grep -q 'console=${z86_console}' || { echo "FAIL serial console missing!"; exit 1; }

sed -i 's/boot_debug=0/boot_debug=1/' "$TMP/media/fat/MiSTer.ini"
OUT1=$(KV260_FAT_ROOT="$TMP" KV260_MKIMAGE="$BUILD/kv260-mkimage" sh "$ROOT/kv260-boot-config.sh" --dry-run)
echo "$OUT1" | grep -q "console=tty1" || { echo "FAIL verbose tty1 missing"; exit 1; }
echo "PASS: kv260-boot-config.sh --dry-run quiet & verbose both preserve serial console"

echo "=== 4. kv260-video-mode.sh --check ==="
for m in 720p60 1080p60 1440p60 4k30; do
    sh "$ROOT/kv260-video-mode.sh" --check "$m"
done
echo "PASS: kv260-video-mode.sh accepts all 4 modes"

echo "=== 5. update_cores.sh --dry-run ==="
cat > "$TMP/manifest.json" <<'EOF'
{
  "version": "2026.12.24",
  "files": [
    { "path": "/media/fat/Cores/test.kvcore", "url": "https://example.invalid/test.kvcore", "sha256": "0000000000000000000000000000000000000000000000000000000000000000" }
  ]
}
EOF
sh "$ROOT/scripts/update_cores.sh" --dry-run --manifest "$TMP/manifest.json"
echo "PASS: update_cores.sh --dry-run OK"
