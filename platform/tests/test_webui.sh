#!/bin/sh
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build-host"
TMP="$(mktemp -d)"
PID=""
cleanup() { if [ -n "$PID" ]; then kill "$PID" 2>/dev/null || true; wait "$PID" 2>/dev/null || true; fi; rm -rf "$TMP"; }
trap cleanup EXIT

mkdir -p "$TMP/root/media/fat/cores" "$TMP/root/media/fat/Scripts" "$TMP/root/run" "$TMP/sys/sys/class/hwmon/hwmon1" "$TMP/sys/proc"
printf "[MiSTer]\nvideo_mode=1080p60\nboot_debug=0\nscanlines=50\nshadow_mask=grille\n" > "$TMP/root/media/fat/MiSTer.ini"
printf "id=dirtfox_dual\nname=Dirt Fox Dual\ncategory=Arcade\nlauncher=/bin/true\n" > "$TMP/root/media/fat/cores/dirtfox_dual.kvcore"
printf "#!/bin/sh\necho HELLO_FROM_SCRIPT\n" > "$TMP/root/media/fat/Scripts/hello.sh"
chmod +x "$TMP/root/media/fat/Scripts/hello.sh"
printf '{"proto":"kv260_mister_v1","udp_port":31390,"count":1,"peers":[{"host":"z86-kv260","ip":"10.0.0.10","core":"kv260-menu","cabs":2,"link_port":15101,"age_s":0,"self":true}]}\n' > "$TMP/root/run/kv260_lan_peers.json"
printf "ina260\n" > "$TMP/sys/sys/class/hwmon/hwmon1/name"
printf "4190000\n" > "$TMP/sys/sys/class/hwmon/hwmon1/power1_input"
printf "5050\n" > "$TMP/sys/sys/class/hwmon/hwmon1/in1_input"
printf "763\n" > "$TMP/sys/sys/class/hwmon/hwmon1/curr1_input"
printf "0.55 0.40 0.30 1/50 10\n" > "$TMP/sys/proc/loadavg"
printf "1234.0 4000.0\n" > "$TMP/sys/proc/uptime"
printf "MemTotal: 4096000 kB\nMemAvailable: 3072000 kB\n" > "$TMP/sys/proc/meminfo"

PORT=$((18100 + ($$ % 800)))
"$BUILD/kv260-webui" --port "$PORT" --root "$TMP/root" --sysfs "$TMP/sys" >"$TMP/webui.log" 2>&1 &
PID=$!
for _i in 1 2 3 4 5 6 7 8 9 10; do curl -sf "http://127.0.0.1:$PORT/" >/dev/null 2>&1 && break; sleep 0.2; done

# 1. GET /
curl -sf "http://127.0.0.1:$PORT/" | grep -q "KV260 MiSTer Platform"
# 2. GET /api/status
ST=$(curl -sf "http://127.0.0.1:$PORT/api/status")
echo "$ST" | grep -q '"power_w":4.190'
echo "$ST" | grep -q '"scanlines":"50"'
# 3. GET /api/cores
curl -sf "http://127.0.0.1:$PORT/api/cores" | grep -q '"id":"dirtfox_dual"'
# 4. POST /api/ini + readback
curl -sf -X POST -d '{"key":"video_mode","value":"4k30"}' "http://127.0.0.1:$PORT/api/ini" | grep -q '"ok":true'
curl -sf "http://127.0.0.1:$PORT/api/ini" | grep -q '"video_mode":"4k30"'
# 5. GET /api/screenshot.png
curl -sf "http://127.0.0.1:$PORT/api/screenshot.png" -o "$TMP/shot.png"
python3 -c "import sys; d=open(sys.argv[1],'rb').read(); assert d[:8]==b'\x89PNG\r\n\x1a\n'" "$TMP/shot.png"
# 6. POST /api/scripts/run
curl -sf -X POST -d '{"script":"hello.sh"}' "http://127.0.0.1:$PORT/api/scripts/run" | grep -q "HELLO_FROM_SCRIPT"
# 7. Security: reject traversal & injection
CODE=$(curl -s -o /dev/null -w "%{http_code}" -X POST -d '{"script":"../../etc/passwd"}' "http://127.0.0.1:$PORT/api/scripts/run")
[ "$CODE" = "400" ] || { echo "FAIL security code=$CODE"; exit 1; }
CODE2=$(curl -s -o /dev/null -w "%{http_code}" -X POST -d '{"key":"a;id","value":"1"}' "http://127.0.0.1:$PORT/api/ini")
[ "$CODE2" = "400" ] || { echo "FAIL security ini code=$CODE2"; exit 1; }
# 8. Iteration 2 endpoints: /api/inputs, /api/direct_video, /api/upload
curl -sf "http://127.0.0.1:$PORT/api/inputs" | grep -q '"devices":'
curl -sf -X POST -d '{"direct_video":"1","direct_video_mode":"1920x240p60"}' "http://127.0.0.1:$PORT/api/direct_video" | grep -q '"edid_guard":"dry_run_safe"'
curl -sf -X POST -d 'Infinite Time=0010A4:99' "http://127.0.0.1:$PORT/api/upload?dir=cheats&name=dirtfox.cht" | grep -q '"ok":true'
grep -q "0010A4:99" "$TMP/root/media/fat/cheats/dirtfox.cht"
CODE3=$(curl -s -o /dev/null -w "%{http_code}" -X POST -d 'bad' "http://127.0.0.1:$PORT/api/upload?dir=cheats&name=../evil.cht")
[ "$CODE3" = "400" ] || { echo "FAIL upload traversal code=$CODE3"; exit 1; }
CODE4=$(curl -s -o /dev/null -w "%{http_code}" -X POST -d 'bad' "http://127.0.0.1:$PORT/api/upload?dir=cheats&name=evil.exe")
[ "$CODE4" = "400" ] || { echo "FAIL upload ext code=$CODE4"; exit 1; }
# 9. Iteration 3 endpoints: /api/stream (multipart PNG), /api/record/start|stop, /api/recordings, /api/peers
curl -sf "http://127.0.0.1:$PORT/api/stream?max_frames=2" -o "$TMP/stream.bin"
python3 -c "import sys; d=open(sys.argv[1],'rb').read(); assert d.count(b'--frame\r\n')==2 and d.count(b'\x89PNG\r\n\x1a\n')==2" "$TMP/stream.bin"
curl -sf -X POST "http://127.0.0.1:$PORT/api/record/start" | grep -q '"recording":true'
sleep 0.6
curl -sf -X POST "http://127.0.0.1:$PORT/api/record/stop" | grep -q '"recording":false'
RECS=$(curl -sf "http://127.0.0.1:$PORT/api/recordings")
echo "$RECS" | grep -q '"recordings":\[{"session":"rec_'
curl -sf "http://127.0.0.1:$PORT/api/peers" | grep -q '"host":"z86-kv260"'
# 10. Iteration 4 endpoints: /api/media (VD slots + .cue TOC) & /api/saves
mkdir -p "$TMP/root/media/fat/games" "$TMP/root/media/fat/saves/snes"
dd if=/dev/zero of="$TMP/root/media/fat/games/disk0.vhd" bs=512 count=4 2>/dev/null
dd if=/dev/zero of="$TMP/root/media/fat/games/disc.bin" bs=2352 count=10 2>/dev/null
printf 'FILE "disc.bin" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n  TRACK 02 AUDIO\n    INDEX 01 00:00:05\n' > "$TMP/root/media/fat/games/disc.cue"
printf 'SRAM_SAVE_DATA_1234' > "$TMP/root/media/fat/saves/snes/zelda.sav"

curl -sf -X POST -d '{"action":"mount","slot":"0","path":"games/disk0.vhd","readonly":"0"}' "http://127.0.0.1:$PORT/api/media" | grep -q '"size_bytes":2048'
curl -sf -X POST -d '{"action":"mount_cue","path":"games/disc.cue"}' "http://127.0.0.1:$PORT/api/media" | grep -q '"num_tracks":2'
MEDIA=$(curl -sf "http://127.0.0.1:$PORT/api/media")
echo "$MEDIA" | grep -q '"mounted":true'
echo "$MEDIA" | grep -q '"type":"MODE1/2352"'
echo "$MEDIA" | grep -q '"type":"AUDIO"'
curl -sf -X POST -d '{"action":"unmount","slot":"0"}' "http://127.0.0.1:$PORT/api/media" | grep -q '"mounted":false'
curl -sf -X POST -d '{"action":"unmount_cue"}' "http://127.0.0.1:$PORT/api/media" | grep -q '"mounted":false'
CODE5=$(curl -s -o /dev/null -w "%{http_code}" -X POST -d '{"action":"mount","slot":"0","path":"../../etc/passwd"}' "http://127.0.0.1:$PORT/api/media")
[ "$CODE5" = "400" ] || { echo "FAIL media traversal code=$CODE5"; exit 1; }
SAVES=$(curl -sf "http://127.0.0.1:$PORT/api/saves")
echo "$SAVES" | grep -q '"core":"snes"'
echo "$SAVES" | grep -q '"file":"zelda.sav"'
# v5: /api/scaler GET + POST + invalid rejection
SC=$(curl -sf "http://127.0.0.1:${PORT}/api/scaler")
echo "$SC" | grep -q '"filter":"sharp_bilinear"'
echo "$SC" | grep -q '"latency_us":'
curl -sf "http://127.0.0.1:${PORT}/api/status" | grep -q '"latency_us":'
curl -sf -X POST -H 'Content-Type: application/json' -d '{"filter":"sharp_bilinear","rotate":"90","scanlines":"50"}' "http://127.0.0.1:${PORT}/api/scaler" | grep -q '"ascal_ctrl":"0x15"'
curl -sf "http://127.0.0.1:${PORT}/api/scaler" | grep -q '"rotate":"90"'
BAD_SC=$(curl -s -o /dev/null -w '%{http_code}' -X POST -H 'Content-Type: application/json' -d '{"filter":"bogus"}' "http://127.0.0.1:${PORT}/api/scaler")
[ "$BAD_SC" = "400" ] || { echo "FAIL: expected 400 on bad scaler filter, got $BAD_SC"; exit 1; }
# v6: /api/cheats, /api/savestate (slots 1..4), /api/rewind + path-traversal guards
mkdir -p "$TMP/root/media/fat/cheats"
printf 'Infinite Lives=00001000:09
Max Score=00001004:99:00:FF
' > "$TMP/root/media/fat/cheats/mister_breakout.cht"
curl -sf "http://127.0.0.1:${PORT}/api/cheats?core=mister_breakout" | grep -q '"count":2'
curl -sf -X POST -H 'Content-Type: application/json' -d '{"action":"toggle","core":"mister_breakout","index":"0"}' "http://127.0.0.1:${PORT}/api/cheats" | grep -q '"enabled":true'
curl -sf "http://127.0.0.1:${PORT}/api/cheats?core=mister_breakout" | grep -q '"enabled":true'
BAD_CH=$(curl -s -o /dev/null -w '%{http_code}' "http://127.0.0.1:${PORT}/api/cheats?core=../../etc")
[ "$BAD_CH" = "400" ] || { echo "FAIL: expected 400 on cheat traversal, got $BAD_CH"; exit 1; }

curl -sf -X POST -H 'Content-Type: application/json' -d '{"action":"save","core":"mister_breakout","slot":"1"}' "http://127.0.0.1:${PORT}/api/savestate" | grep -q '"size":4096'
curl -sf "http://127.0.0.1:${PORT}/api/savestate?core=mister_breakout" | grep -q '"valid":true'
curl -sf -X POST -H 'Content-Type: application/json' -d '{"action":"load","core":"mister_breakout","slot":"1"}' "http://127.0.0.1:${PORT}/api/savestate" | grep -q '"crc_ok":true'
BAD_SS=$(curl -s -o /dev/null -w '%{http_code}' -X POST -H 'Content-Type: application/json' -d '{"action":"save","core":"../evil","slot":"1"}' "http://127.0.0.1:${PORT}/api/savestate")
[ "$BAD_SS" = "400" ] || { echo "FAIL: expected 400 on savestate traversal, got $BAD_SS"; exit 1; }

curl -sf -X POST -H 'Content-Type: application/json' -d '{"action":"push","core":"mister_breakout"}' "http://127.0.0.1:${PORT}/api/rewind" | grep -q '"frames_buffered":2'
curl -sf "http://127.0.0.1:${PORT}/api/rewind" | grep -q '"compression_ratio":'
curl -sf -X POST -H 'Content-Type: application/json' -d '{"action":"step","steps":"1"}' "http://127.0.0.1:${PORT}/api/rewind" | grep -q '"restored_bytes":4096'
curl -sf -X POST -H 'Content-Type: application/json' -d '{"action":"reset"}' "http://127.0.0.1:${PORT}/api/rewind" | grep -q '"frames_buffered":0'
# v6A: /api/media native .chd v5 auto-detection + input_hud in /api/scaler
python3 - "$TMP/root/media/fat/games/test_disc.chd" << 'PYEOF'
import struct, sys
p = sys.argv[1]
hunk_bytes = 4 * 2448
meta = b"TRACK:1 TYPE:MODE1_RAW SUBTYPE:NONE FRAMES:4 PAD:0 PREGAP:0 PGTYPE:MODE1 PGSUB:NONE POSTGAP:0"
map_off = 2 * hunk_bytes
meta_off = map_off + 4
hdr = bytearray(124)
hdr[0:8] = b"MComprHD"
struct.pack_into(">II", hdr, 8, 124, 5)
struct.pack_into(">QQQII", hdr, 32, hunk_bytes, map_off, meta_off, hunk_bytes, 2448)
with open(p, "wb") as f:
    f.write(hdr)
    f.seek(hunk_bytes)
    f.write(bytes(hunk_bytes))
    f.write(struct.pack(">I", 1))
    mhdr = bytearray(16)
    mhdr[0:4] = b"CHT2"
    mhdr[5:8] = len(meta).to_bytes(3, "big")
    f.write(mhdr + meta)
PYEOF
curl -sf -X POST -d '{"action":"mount_cd","path":"games/test_disc.chd"}' "http://127.0.0.1:$PORT/api/media" | grep -q '"format":"chd"'
curl -sf "http://127.0.0.1:$PORT/api/media" | grep -q '"format":"chd"'
curl -sf -X POST -d '{"action":"unmount_cd"}' "http://127.0.0.1:$PORT/api/media" | grep -q '"mounted":false'
curl -sf -X POST -H 'Content-Type: application/json' -d '{"input_hud":"1"}' "http://127.0.0.1:$PORT/api/scaler" | grep -q '"ok":true'
curl -sf "http://127.0.0.1:$PORT/api/scaler" | grep -q '"input_hud":"1"'
echo "PASS: test_webui v6A (all v1..v6 + native .chd v5 /api/media + input_hud /api/scaler + traversal guards)"
