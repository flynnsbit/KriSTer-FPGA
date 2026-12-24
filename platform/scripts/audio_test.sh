#!/bin/sh
# audio_test.sh - 48 kHz HDMI/DisplayPort Left/Right split channel test + ALSA check.
set -u

echo "================================================================"
echo "  KV260 MiSTer Platform - 48 kHz HDMI/DP Audio L/R Split Test"
echo "================================================================"

echo "--- ALSA Sound Devices ---"
if [ -d /dev/snd ]; then
    ls -la /dev/snd/
else
    echo "  (no /dev/snd devices found)"
fi

if [ -r /proc/asound/cards ]; then
    echo ""
    echo "--- ALSA Cards ---"
    cat /proc/asound/cards
fi

echo ""
if [ "${KV260_AUDIO_DRYRUN:-0}" = "1" ]; then
    echo "[dryrun] Skipping live playback test."
    exit 0
fi

TONE_BIN=""
for cand in /usr/local/bin/kv260-tone /opt/kv260-menu/kv260-tone ./kv260-tone; do
    if [ -x "$cand" ]; then TONE_BIN="$cand"; break; fi
done

if [ -n "$TONE_BIN" ] && [ -c /dev/snd/pcmC0D0p ]; then
    echo "Playing 1 kHz tone on LEFT channel only (2s)..."
    "$TONE_BIN" left 2
    echo "Playing 500 Hz tone on RIGHT channel only (2s)..."
    "$TONE_BIN" right 2
    echo "Playing BOTH channels (L=1 kHz, R=500 Hz, 2s)..."
    "$TONE_BIN" both 2
    echo "Audio L/R split test complete."
elif command -v speaker-test >/dev/null 2>&1; then
    speaker-test -c 2 -r 48000 -t sine -f 1000 -l 1
else
    echo "kv260-tone and speaker-test not available (or /dev/snd/pcmC0D0p absent)."
fi
