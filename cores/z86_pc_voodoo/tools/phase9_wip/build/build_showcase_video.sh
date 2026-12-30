#!/usr/bin/env bash
# Build the 7-game 3dfx Voodoo1 KV260 showcase video from verified timing-closed captures.
# Usage: build_showcase_video.sh <PREFIX> <CLOCK_LABEL> <WNS_LABEL> <OUT_MP4>
set -euo pipefail
PREFIX="${1:?run prefix e.g. ship107}"
CLOCK_LABEL="${2:?clock label e.g. 107.143 MHz}"
WNS_LABEL="${3:?WNS label e.g. WNS +0.42 ns}"
OUT_MP4="${4:?output mp4 path}"

W=/data/misterplex/voodoo-phase9-work
TMP="$W/tmp/showcase_${PREFIX}"
mkdir -p "$TMP"

# Auto-read eff_fps / p50 from each run's daemon.log
fps_of() {
  local run="$1"
  local f="$W/runs/${PREFIX}_${run}/daemon.log"
  local eff p50
  eff=$(grep -oE 'eff_fps=[0-9.]+' "$f" | tail -n 1 | cut -d= -f2 || echo "?")
  p50=$(grep -oE 'p50=[0-9.]+' "$f" | tail -n 1 | cut -d= -f2 || echo "?")
  if [ "$p50" != "?" ]; then
    awk -v e="$eff" -v p="$p50" 'BEGIN{printf "%.1f FPS (p50 %.1f FPS)", e, (p>0?1000.0/p:0)}'
  else
    echo "${eff} FPS"
  fi
}

make_clip() {
  local idx="$1"
  local run="$2"
  local ss="$3"
  local dur="$4"
  local title="$5"
  local extra="$6"
  local in_mkv="$W/runs/${PREFIX}_${run}/raw.mkv"
  local out_mp4="$TMP/clip_${idx}_${run}.mp4"
  local metric
  metric=$(fps_of "$run")
  local label="${title}  |  ${metric}${extra}  |  z86 @ ${CLOCK_LABEL} (${WNS_LABEL})"
  # Escape colons/quotes for drawtext
  local esc
  esc=$(printf '%s' "$label" | sed 's/:/\\:/g; s/'"'"'/\\'"'"'/g')
  echo "Encoding clip $idx: $run ($ss +${dur}s) -> $label"
  ffmpeg -y -loglevel warning -ss "$ss" -t "$dur" -i "$in_mkv" \
    -vf "scale=1920:1080:force_original_aspect_ratio=decrease,pad=1920:1080:(ow-iw)/2:(oh-ih)/2,fps=30,format=yuv420p,drawbox=x=0:y=ih-58:w=iw:h=58:color=black@0.65:t=fill,drawtext=text='${esc}':fontcolor=white:fontsize=24:x=24:y=h-42" \
    -c:v libx264 -preset fast -crf 19 -pix_fmt yuv420p \
    -c:a aac -b:a 192k -ar 48000 -ac 2 \
    -movflags +faststart "$out_mp4"
}

# Start times tuned to peak 3D gameplay (caller can inspect & override via env if desired)
make_clip 01 quaketd "${SS_QUAKE:-72}"  20 "1/7 Quake (Stock Glide GL_3DFX)" " | 969f demo1"
make_clip 02 d2      "${SS_D2:-165}"    18 "2/7 Descent II 3dfx" " | VSync 60"
make_clip 03 tomb    "${SS_TOMB:-155}"  18 "3/7 Tomb Raider 3dfx" " | Engine Cap 30"
make_clip 04 carma   "${SS_CARMA:-155}" 18 "4/7 Carmageddon 3dfx" " | CD-DA"
make_clip 05 sw      "${SS_SW:-165}"    18 "5/7 Shadow Warrior 3dfx" " | CD-DA"
make_clip 06 furcol  "${SS_FURCOL:-212}" 18 "6/7 Furcol 3dfx" " | 3D Pitch"
make_clip 07 blood   "${SS_BLOOD:-118}" 18 "7/7 Blood 3dfx" " | Build Engine"

printf "file '%s'\n" "$TMP"/clip_*.mp4 > "$TMP/concat.txt"
ffmpeg -y -loglevel warning -f concat -safe 0 -i "$TMP/concat.txt" -c copy -movflags +faststart "$OUT_MP4"
ls -lh "$OUT_MP4"
ffprobe -v error -show_entries format=duration,bit_rate -of default=nw=1 "$OUT_MP4"
