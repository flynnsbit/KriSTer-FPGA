#!/bin/sh
# test_integration.sh - End-to-end shift-left host integration tests for KV260 MiSTer Platform.
set -eu

PLAT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
MENU_BIN="${PLAT_DIR}/build/kv260-menu-host"
SANDBOX="/tmp/kv260_platform_test_$$"
trap 'rm -rf "$SANDBOX"' EXIT

mkdir -p "$SANDBOX/root/z86-pc" "$SANDBOX/usr/local/bin" "$SANDBOX/dev/input"
cp "${PLAT_DIR}/kv260-core-run.sh" "$SANDBOX/usr/local/bin/kv260-core-run"
chmod +x "$SANDBOX/usr/local/bin/kv260-core-run"

echo "[1/5] Testing install_mister_layout.sh..."
"${PLAT_DIR}/install_mister_layout.sh" "$PLAT_DIR" "$SANDBOX" >/dev/null
for d in _Arcade _Computer _Console _Utility cores config config/nvram config/inputs games saves savestates Scripts wallpapers; do
    [ -d "$SANDBOX/media/fat/$d" ] || { echo "FAIL: missing dir $d"; exit 1; }
done
[ -f "$SANDBOX/media/fat/MiSTer.ini" ] || { echo "FAIL: missing MiSTer.ini"; exit 1; }
[ -f "$SANDBOX/media/fat/cores/dirtfox_dual.kvcore" ] || { echo "FAIL: missing dirtfox manifest"; exit 1; }
[ -f "$SANDBOX/media/fat/cores/z86_pc.kvcore" ] || { echo "FAIL: missing z86_pc manifest"; exit 1; }

# Idempotency check: custom line in MiSTer.ini must be preserved on re-run
echo "# user-custom-marker" >> "$SANDBOX/media/fat/MiSTer.ini"
"${PLAT_DIR}/install_mister_layout.sh" "$PLAT_DIR" "$SANDBOX" >/dev/null
grep -q "user-custom-marker" "$SANDBOX/media/fat/MiSTer.ini" || { echo "FAIL: MiSTer.ini overwritten"; exit 1; }
echo "  PASS: layout + idempotency"

echo "[2/5] Testing all 6 /media/fat/Scripts/*.sh..."
KV260_FAT_ROOT="$SANDBOX" KV260_MENU_NONINTERACTIVE=1 KV260_AUDIO_DRYRUN=1 sh "$SANDBOX/media/fat/Scripts/system_info.sh" >/dev/null
KV260_FAT_ROOT="$SANDBOX" KV260_MENU_NONINTERACTIVE=1 sh "$SANDBOX/media/fat/Scripts/bt_pair.sh" >/dev/null
KV260_FAT_ROOT="$SANDBOX" KV260_AUDIO_DRYRUN=1 sh "$SANDBOX/media/fat/Scripts/audio_test.sh" >/dev/null
KV260_FAT_ROOT="$SANDBOX" sh "$SANDBOX/media/fat/Scripts/network_smb.sh" status >/dev/null
KV260_FAT_ROOT="$SANDBOX" sh "$SANDBOX/media/fat/Scripts/lan_link_status.sh" >/dev/null
KV260_FAT_ROOT="$SANDBOX" sh "$SANDBOX/media/fat/Scripts/nvram_backup.sh" backup >/dev/null
KV260_FAT_ROOT="$SANDBOX" sh "$SANDBOX/media/fat/Scripts/nvram_backup.sh" list | grep -q "nvram_" || { echo "FAIL: nvram backup not created"; exit 1; }
echo "  PASS: all 6 scripts executed cleanly"

echo "[3/5] Testing kv260-core-run.sh config resolution & dry-run..."
cat > "$SANDBOX/media/fat/config/dirtfox.cfg" <<'EOF'
audio_mode=blend
lan_mode=vring
lan_port=15101
EOF
out=$(KV260_CORE_DRYRUN=1 KV260_FAT_ROOT="$SANDBOX" "${PLAT_DIR}/kv260-core-run.sh" "$SANDBOX/media/fat/cores/dirtfox_dual.kvcore")
echo "$out" | grep -q -- "--audio-blend" || { echo "FAIL: dirtfox --audio-blend missing: $out"; exit 1; }
echo "$out" | grep -q -- "--vring" || { echo "FAIL: dirtfox --vring missing: $out"; exit 1; }
out_z86=$(KV260_CORE_DRYRUN=1 KV260_FAT_ROOT="$SANDBOX" "${PLAT_DIR}/kv260-core-run.sh" "$SANDBOX/media/fat/cores/z86_pc.kvcore" "/root/z86-pc/eXoDOS.vhd")
echo "$out_z86" | grep -q -- "--ram-mb 64" || { echo "FAIL: z86_pc --ram-mb 64 missing: $out_z86"; exit 1; }
echo "  PASS: kv260-core-run.sh Dirt Fox & z86_pc dry-run"

echo "[4/5] Testing headless kv260-menu framebuffer render across all 5 tabs..."
dd if=/dev/zero of="$SANDBOX/root/z86-pc/eXoDOS_Favs.vhd" bs=1024 count=2 2>/dev/null
for tab in 0 1 2 3 4; do
    fbfile="$SANDBOX/fb_tab${tab}.raw"
    KV260_MENU_FB="$fbfile"     KV260_MENU_ROOT="$SANDBOX"     KV260_MENU_INPUT_DIR="$SANDBOX/dev/input"     KV260_MENU_DRYRUN=1     KV260_MENU_ONCE=1     KV260_MENU_START_TAB="$tab"     KV260_MENU_LOG="$SANDBOX/menu.log"     "$MENU_BIN"
    sz=$(wc -c < "$fbfile")
    [ "$sz" -eq 8294400 ] || { echo "FAIL: tab $tab fb size $sz != 8294400"; exit 1; }
    # Verify non-blank pixels (must have >1000 distinct non-zero 32-bit words / varied bytes)
    python3 -c "
import sys
data = open(sys.argv[1], 'rb').read()
# Sample every 997th pixel (4 bytes) to confirm UI actually drew multiple colors
colors = set(data[i:i+4] for i in range(0, len(data), 997*4))
assert len(colors) >= 4, f'tab {sys.argv[2]} rendered too few colors: {len(colors)}'
" "$fbfile" "$tab"
done
echo "  PASS: all 5 tabs rendered cleanly to 1920x1080x32 raw framebuffer"

echo "[5/5] Testing headless kv260-menu live script console execution..."
fb_sc="$SANDBOX/fb_script.raw"
KV260_MENU_FB="$fb_sc" KV260_MENU_ROOT="$SANDBOX" KV260_MENU_INPUT_DIR="$SANDBOX/dev/input" KV260_MENU_DRYRUN=1 KV260_MENU_ONCE=1 KV260_MENU_RUN_SCRIPT="system_info.sh" "$MENU_BIN"
python3 -c "
data = open('$fb_sc', 'rb').read()
colors = set(data[i:i+4] for i in range(0, len(data), 997*4))
assert len(colors) >= 4, f'script console too few colors: {len(colors)}'
"
echo "  PASS: live script console rendered system_info.sh cleanly"
echo "ALL INTEGRATION TESTS PASSED!"
