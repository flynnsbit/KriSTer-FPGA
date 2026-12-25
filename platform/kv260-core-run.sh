#!/bin/sh
# kv260-core-run.sh - Crash-safe MiSTer-style core lifecycle runner for KV260.
#
# Responsibilities:
#   1. Single-instance lock (flock on /run/lock/kv260-core.lock)
#   2. Parse .kvcore manifest + resolve /media/fat/MiSTer.ini & /media/fat/config/<core>.cfg
#   3. NVRAM pre-launch restore & post-exit backup hooks
#   4. FPGA overlay management & core launch (Dirt Fox Dual, z86_pc, or generic .kvcore)
#   5. Guaranteed EXIT/INT/TERM recovery: restore PS AXI widths, AV_BUF -> fb0, unblank fb0
#
# Usage: kv260-core-run <manifest.kvcore> [disk_or_rom_path]
# Test hooks: KV260_CORE_DRYRUN=1  KV260_FAT_ROOT=<prefix>

set -u

MANIFEST="${1:-}"
DISK_ARG="${2:-}"
FAT_ROOT="${KV260_FAT_ROOT:-}"
FAT_DIR="${FAT_ROOT}/media/fat"
LOCK_FILE="${FAT_ROOT}/tmp/kv260-core.lock"
[ -z "$FAT_ROOT" ] && [ -d /run/lock ] && LOCK_FILE="/run/lock/kv260-core.lock"
DRYRUN="${KV260_CORE_DRYRUN:-0}"

if [ -z "$MANIFEST" ] || [ ! -r "$MANIFEST" ]; then
    echo "kv260-core-run: manifest not found: $MANIFEST" >&2
    exit 2
fi

# Parse key=value from a file (case-insensitive key, optional [section])
ini_get() {
    local file="$1" sec="$2" key="$3" def="$4"
    [ -r "$file" ] || { printf '%s' "$def"; return; }
    awk -v target_sec="$sec" -v target_key="$key" -v def="$def" '
        BEGIN { cur = "MiSTer"; found = 0 }
        {
            line = $0
            sub(/^[ \t\r]+/, "", line)
            sub(/[ \t\r]+$/, "", line)
            if (line == "" || substr(line, 1, 1) == "#" || substr(line, 1, 1) == ";") next
            if (substr(line, 1, 1) == "[") {
                rb = index(line, "]")
                if (rb > 1) {
                    s = substr(line, 2, rb - 2)
                    sub(/^[ \t]+/, "", s); sub(/[ \t]+$/, "", s)
                    cur = s
                }
                next
            }
            eq = index(line, "=")
            if (eq > 1) {
                k = substr(line, 1, eq - 1)
                v = substr(line, eq + 1)
                sub(/^[ \t]+/, "", k); sub(/[ \t]+$/, "", k)
                sub(/^[ \t]+/, "", v); sub(/[ \t]+$/, "", v)
                sub(/[ \t]+[;#].*$/, "", v)
                if (substr(v, 1, 1) == "\"" && substr(v, length(v), 1) == "\"") {
                    v = substr(v, 2, length(v) - 2)
                }
                if ((target_sec == "" || tolower(cur) == tolower(target_sec)) && tolower(k) == tolower(target_key)) {
                    val = v; found = 1
                }
            }
        }
        END { print (found ? val : def) }
    ' "$file"
}

CORE_ID=$(ini_get "$MANIFEST" "" "id" "")
CORE_NAME=$(ini_get "$MANIFEST" "" "name" "$CORE_ID")
CORE_CFG_SEC=$(ini_get "$MANIFEST" "" "config_section" "$CORE_ID")
CORE_DTBO=$(ini_get "$MANIFEST" "" "dtbo" "")
CORE_OVERLAY=$(ini_get "$MANIFEST" "" "overlay" "")
CORE_LAUNCHER=$(ini_get "$MANIFEST" "" "launcher" "")
CORE_ARGS=$(ini_get "$MANIFEST" "" "args" "")
CORE_ROM=$(ini_get "$MANIFEST" "" "rom" "")
CORE_NVRAM=$(ini_get "$MANIFEST" "" "nvram_dir" "")
CORE_HPS_DAEMON=$(ini_get "$MANIFEST" "" "hps_daemon" "0")
CORE_HPS_BASE=$(ini_get "$MANIFEST" "" "hps_base" "0x80000000")
CORE_HPS_ARGS=$(ini_get "$MANIFEST" "" "hps_args" "")
HPS_DAEMON_PID=""

if [ -z "$CORE_ID" ] || [ -z "$CORE_LAUNCHER" ]; then
    echo "kv260-core-run: invalid manifest (missing id or launcher): $MANIFEST" >&2
    exit 2
fi

INI_FILE="${FAT_DIR}/MiSTer.ini"
CFG_FILE="${FAT_DIR}/config/${CORE_CFG_SEC}.cfg"

resolve_opt() {
    local key="$1" def="$2" v=""
    v=$(ini_get "$CFG_FILE" "" "$key" "")
    [ -z "$v" ] && v=$(ini_get "$INI_FILE" "$CORE_CFG_SEC" "$key" "")
    [ -z "$v" ] && v=$(ini_get "$INI_FILE" "MiSTer" "$key" "$def")
    printf '%s' "$v"
}

configure_ps_axi_64bit() {
    [ "$DRYRUN" = "1" ] && return 0
    command -v devmem >/dev/null 2>&1 || return 0
    # Pause HP0..HP3 before changing PS-PL AXI widths to avoid wedging AFIFM AW/W FIFOs
    for a in 0xFD380000 0xFD380014 0xFD390000 0xFD390014 0xFD3A0000 0xFD3A0014 0xFD3B0000 0xFD3B0014; do
        devmem "$a" 32 0x3b8 2>/dev/null || true
    done
    # M_AXI_HPM0_LPD = 32-bit (LPD_SLCR.AFI_FS = 0x0), S_AXI_HP0..3 = 64-bit (AFIFM2..5 = 0x3b1)
    devmem 0xFF419000 32 0x0 2>/dev/null || true
    for a in 0xFD380000 0xFD380014 0xFD390000 0xFD390014 0xFD3A0000 0xFD3A0014 0xFD3B0000 0xFD3B0014; do
        devmem "$a" 32 0x3b1 2>/dev/null || true
    done
}

restore_ps_axi() {
    [ "$DRYRUN" = "1" ] && return 0
    command -v devmem >/dev/null 2>&1 || return 0
    # Pause HP0..HP3 before restoring default KV260 PS AXI port widths (128-bit)
    for a in 0xFD380000 0xFD380014 0xFD390000 0xFD390014 0xFD3A0000 0xFD3A0014 0xFD3B0000 0xFD3B0014; do
        devmem "$a" 32 0x3b9 2>/dev/null || true
    done
    devmem 0xFF419000 32 0x200 2>/dev/null || true
    for a in 0xFD380000 0xFD380014 0xFD390000 0xFD390014 0xFD3A0000 0xFD3A0014 0xFD3B0000 0xFD3B0014; do
        devmem "$a" 32 0x3b0 2>/dev/null || true
    done
}

restore_fb0() {
    [ "$DRYRUN" = "1" ] && return 0
    # Unblank fb0 so kv260-menu is always visible on return
    if [ -w /sys/class/graphics/fb0/blank ]; then
        printf '0' > /sys/class/graphics/fb0/blank 2>/dev/null || true
    fi
    # If AV_BUF_OUTPUT was left in PL live-video mode (0x10 / 0x00) after a crash, restore PS memory video (0x54)
    if command -v devmem >/dev/null 2>&1; then
        cur_av=$(devmem 0xFD4AB070 32 2>/dev/null || echo "")
        case "$cur_av" in
            0x00000000|0x00000010)
                devmem 0xFD4AB124 32 0x2 2>/dev/null || true
                devmem 0xFD4AB120 32 0x0 2>/dev/null || true
                devmem 0xFD4AB070 32 0x11 2>/dev/null || true
                devmem 0xFD4AB124 32 0x0 2>/dev/null || true
                ;;
        esac
    fi
}

nvram_hook() {
    local phase="$1"
    [ -n "$CORE_NVRAM" ] || return 0
    local ndir="${FAT_ROOT}${CORE_NVRAM}"
    mkdir -p "$ndir" 2>/dev/null || true
    if [ "$phase" = "post" ]; then
        date '+%Y-%m-%d %H:%M:%S' > "${ndir}/.last_exit" 2>/dev/null || true
    fi
}

stop_hps_daemon() {
    if [ -n "$HPS_DAEMON_PID" ]; then
        kill -TERM "$HPS_DAEMON_PID" 2>/dev/null || true
        wait "$HPS_DAEMON_PID" 2>/dev/null || true
        HPS_DAEMON_PID=""
    fi
    [ "$DRYRUN" = "1" ] || rm -f /run/kv260-core-telemetry.json 2>/dev/null || true
}

start_hps_daemon_bg() {
    [ "$CORE_HPS_DAEMON" = "1" ] || return 0
    # If launcher itself IS kv260-hps-daemon, it runs in foreground
    case "$CORE_LAUNCHER" in
        *kv260-hps-daemon) return 0 ;;
    esac
    local bin="/usr/local/bin/kv260-hps-daemon"
    [ -x "$bin" ] || bin="kv260-hps-daemon"
    if [ "$DRYRUN" = "1" ]; then
        echo "[dryrun] spawn_bg: $bin --base $CORE_HPS_BASE --core $CORE_ID $CORE_HPS_ARGS"
        return 0
    fi
    "$bin" --base "$CORE_HPS_BASE" --core "$CORE_ID" $CORE_HPS_ARGS &
    HPS_DAEMON_PID="$!"
}

cleanup() {
    stop_hps_daemon
    nvram_hook post
    restore_ps_axi
    restore_fb0
}
trap cleanup EXIT INT TERM

apply_overlay() {
    local ov="$1" dtbo="$2"
    [ -n "$ov" ] && [ -n "$dtbo" ] || return 0
    if [ "$DRYRUN" = "1" ]; then
        echo "[dryrun] overlay_apply $ov $dtbo"
        return 0
    fi
    local dir="/sys/kernel/config/device-tree/overlays/$ov"
    local rel="${dtbo#/lib/firmware/}"
    if [ -r /sys/kernel/config/device-tree/overlays/full/path ]; then
        cur_p=$(cat /sys/kernel/config/device-tree/overlays/full/path 2>/dev/null || echo "")
        if [ "$cur_p" = "$rel" ]; then
            return 0
        fi
        rmdir /sys/kernel/config/device-tree/overlays/full 2>/dev/null || true
    fi
    if [ -r "$dir/path" ]; then
        cur_p=$(cat "$dir/path" 2>/dev/null || echo "")
        [ "$cur_p" = "$rel" ] && return 0
    fi
    [ -d "$dir" ] && rmdir "$dir" 2>/dev/null || true
    mkdir -p "$dir" || return 1
    local rel="${dtbo#/lib/firmware/}"
    if [ -w "$dir/path" ]; then
        printf '%s' "$rel" > "$dir/path" || return 1
    elif [ -w "$dir/dtbo" ] && [ -r "$dtbo" ]; then
        cat "$dtbo" > "$dir/dtbo" || return 1
    fi
    return 0
}

remove_overlay() {
    local ov="$1"
    [ -n "$ov" ] || return 0
    if [ "$DRYRUN" = "1" ]; then
        echo "[dryrun] overlay_remove $ov"
        return 0
    fi
    local dir="/sys/kernel/config/device-tree/overlays/$ov"
    [ -d "$dir" ] && rmdir "$dir" 2>/dev/null || true
}

run_core() {
    nvram_hook pre
    case "$CORE_ID" in
        dirtfox*)
            if [ "$DRYRUN" != "1" ] && [ -x /usr/bin/z86-run ]; then
                /usr/bin/z86-run --unload 2>/dev/null || true
            fi
            apply_overlay "$CORE_OVERLAY" "$CORE_DTBO" || {
                echo "kv260-core-run: failed to apply overlay $CORE_OVERLAY" >&2
                return 1
            }
            local rom="${DISK_ARG:-$CORE_ROM}"
            local audio_mode=$(resolve_opt "audio_mode" "split")
            local lan_mode=$(resolve_opt "lan_mode" "local2p")
            local lan_peers=$(resolve_opt "lan_peers" "")
            local lan_port=$(resolve_opt "lan_port" "15101")
            local lan_room=$(resolve_opt "lan_room" "dirtfox")
            local reconfig=$(resolve_opt "reconfig_cab1" "0")

            set -- "$CORE_LAUNCHER" "$rom"
            case "$audio_mode" in
                blend)     set -- "$@" --audio-blend ;;
                mute)      set -- "$@" --audio-mute ;;
                mute_cab0) set -- "$@" --mute-cab0 ;;
                mute_cab1) set -- "$@" --mute-cab1 ;;
            esac
            case "$lan_mode" in
                ring)  set -- "$@" --ring ;;
                vring) set -- "$@" --vring ;;
            esac
            [ -n "$lan_peers" ] && set -- "$@" --peers "$lan_peers"
            [ -n "$lan_port" ]  && set -- "$@" --listen-port "$lan_port"
            [ -n "$lan_room" ]  && set -- "$@" --room "$lan_room"
            [ "$reconfig" = "1" ] && set -- "$@" --reconfig-cab1

            if [ "$DRYRUN" = "1" ]; then
                echo "[dryrun] exec: $*"
                return 0
            fi
            "$@"
            return $?
            ;;
        z86_pc*)
            remove_overlay "dirtfox-kv260"
            restore_ps_axi
            local ram_mb=$(resolve_opt "ram_mb" "64")
            local disk="${DISK_ARG:-$CORE_ROM}"
            if [ -n "$disk" ]; then
                set -- "$CORE_LAUNCHER" "$disk" --ram-mb "$ram_mb"
            else
                set -- "$CORE_LAUNCHER" --ram-mb "$ram_mb"
            fi
            if [ "$DRYRUN" = "1" ]; then
                echo "[dryrun] exec: $*"
                return 0
            fi
            "$@"
            return $?
            ;;
        *)
            configure_ps_axi_64bit
            [ -n "$CORE_OVERLAY" ] && apply_overlay "$CORE_OVERLAY" "$CORE_DTBO"
            start_hps_daemon_bg
            set -- "$CORE_LAUNCHER"
            [ -n "$DISK_ARG" ] && set -- "$@" "$DISK_ARG"
            if [ "$DRYRUN" = "1" ]; then
                echo "[dryrun] exec: $* $CORE_ARGS"
                return 0
            fi
            "$@" $CORE_ARGS
            return $?
            ;;
    esac
}

mkdir -p "$(dirname "$LOCK_FILE")" 2>/dev/null || true
if command -v flock >/dev/null 2>&1; then
    exec 9>"$LOCK_FILE"
    flock -n 9 || { echo "kv260-core-run: another core is already running" >&2; exit 16; }
fi

run_core
exit $?
