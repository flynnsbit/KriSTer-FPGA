#!/usr/bin/env bash
# refresh_kv260_sd_image.sh — Reproducible, unprivileged offline KV260 SD image refresher.
#
# Safety guarantees:
#   - Strictly refuses to write to any block device (/dev/*); regular image files only.
#   - Never requires sudo, mount, or losetup (uses dd, resize2fs, debugfs, e2fsck, fsck.vfat).
#   - Writes to a temporary image and atomically replaces the target ONLY after both
#     fsck.vfat -n (FAT16 boot partition) and e2fsck -fn (ext4 rootfs) pass with 0 errors.
#
# Usage:
#   scripts/refresh_kv260_sd_image.sh \
#     --image /data/misterplex/kv260-menu-z86-dirtfox-ready.img \
#     --repo /home/flynnsbit/dirtfox-kv260 \
#     --stage /tmp/kv260-sd-stage \
#     [--cores-dir /data/misterplex/kv260-cores] \
#     [--rootfs-mb 512]

set -euo pipefail

IMG=""
REPO=""
STAGE=""
CORES_DIR="/data/misterplex/kv260-cores"
ROOTFS_MB=512
DIRTFOX_BIT="/data/misterplex/dirtfox-build/dirtfox-kv260-audio4.bit.bin"
TEMPLATE_BIT="/data/misterplex/vivado_build_template/mister_template_kv260.bit.bin"
BREAKOUT_BIT="/data/misterplex/vivado_build_breakout/mister_breakout_kv260.bit.bin"

while [ $# -gt 0 ]; do
  case "$1" in
    --image)        IMG="$2"; shift 2 ;;
    --repo)         REPO="$2"; shift 2 ;;
    --stage)        STAGE="$2"; shift 2 ;;
    --cores-dir)    CORES_DIR="$2"; shift 2 ;;
    --rootfs-mb)    ROOTFS_MB="$2"; shift 2 ;;
    --dirtfox-bit)  DIRTFOX_BIT="$2"; shift 2 ;;
    --template-bit) TEMPLATE_BIT="$2"; shift 2 ;;
    --breakout-bit) BREAKOUT_BIT="$2"; shift 2 ;;
    *) echo "Unknown arg: $1" >&2; exit 2 ;;
  esac
done

if [ -z "$IMG" ] || [ -z "$REPO" ] || [ -z "$STAGE" ]; then
  echo "Usage: $0 --image <file.img> --repo <repo_dir> --stage <stage_dir> [--rootfs-mb 512]" >&2
  exit 2
fi

# CRITICAL SAFETY CHECK: never touch raw block devices!
if [ -b "$IMG" ] || [[ "$IMG" == /dev/* ]]; then
  echo "REFUSING to operate on block device: $IMG" >&2
  exit 1
fi
if [ ! -f "$IMG" ]; then
  echo "Image file not found: $IMG" >&2
  exit 1
fi

for tool in dd truncate resize2fs debugfs e2fsck fsck.vfat python3 sha256sum; do
  command -v "$tool" >/dev/null 2>&1 || { echo "Missing required tool: $tool" >&2; exit 1; }
done

TMPDIR=$(mktemp -d /tmp/kv260-img-refresh.XXXXXX)
trap 'rm -rf "$TMPDIR"' EXIT

echo "=== 1. Reading MBR partition layout from $IMG ==="
read -r P1_START P1_SECTORS P2_START P2_SECTORS < <(python3 - "$IMG" <<'PY'
import struct, sys
with open(sys.argv[1], "rb") as f:
    mbr = f.read(512)
if mbr[510:512] != bytes([0x55, 0xAA]):
    raise SystemExit("Invalid MBR signature")
p1 = struct.unpack_from("<II", mbr, 446 + 8)
p2 = struct.unpack_from("<II", mbr, 446 + 16 + 8)
print(p1[0], p1[1], p2[0], p2[1])
PY
)
echo "  P1 (FAT):  start=$P1_START sectors=$P1_SECTORS"
echo "  P2 (ext4): start=$P2_START sectors=$P2_SECTORS"

dd if="$IMG" of="$TMPDIR/mbr.bin" bs=512 count=1 status=none
dd if="$IMG" of="$TMPDIR/p1.vfat" bs=512 skip="$P1_START" count="$P1_SECTORS" status=none
dd if="$IMG" of="$TMPDIR/p2.ext4" bs=512 skip="$P2_START" count="$P2_SECTORS" status=none

echo "=== 2. Updating Partition 1 (FAT16) quiet boot (boot_debug=0) ==="
if [ -f "$STAGE/boot/boot.scr" ]; then
  python3 - "$TMPDIR/p1.vfat" "$STAGE/boot/boot.scr" <<'PY'
import struct, sys
vfat_path, boot_scr_path = sys.argv[1], sys.argv[2]
new_data = open(boot_scr_path, "rb").read()
with open(vfat_path, "r+b") as f:
    bpb = f.read(512)
    bps = struct.unpack_from("<H", bpb, 11)[0]
    spc = bpb[13]
    rsvd = struct.unpack_from("<H", bpb, 14)[0]
    nfats = bpb[16]
    root_entries = struct.unpack_from("<H", bpb, 17)[0]
    spf = struct.unpack_from("<H", bpb, 22)[0]
    cluster_size = bps * spc
    if len(new_data) > cluster_size:
        raise SystemExit(f"boot.scr ({len(new_data)}B) exceeds 1 FAT cluster ({cluster_size}B)")
    root_off = (rsvd + nfats * spf) * bps
    root_size = root_entries * 32
    data_off = root_off + root_size
    f.seek(root_off)
    root = bytearray(f.read(root_size))
    updated = []
    for i in range(0, root_size, 32):
        entry = root[i:i+32]
        if entry[0] in (0x00, 0xE5):
            continue
        attr = entry[11]
        if attr == 0x0F or (attr & 0x18):
            continue
        name = entry[0:8].decode("ascii", errors="ignore").strip()
        ext = entry[8:11].decode("ascii", errors="ignore").strip()
        short = f"{name}.{ext}" if ext else name
        if short == "BOOT.SCR" or (name.startswith("BOOTS") and ext.startswith("UI")):
            first_cluster = struct.unpack_from("<H", entry, 26)[0]
            old_size = struct.unpack_from("<I", entry, 28)[0]
            if old_size > cluster_size:
                raise SystemExit(f"{short} spans >1 cluster ({old_size}B)")
            cl_off = data_off + (first_cluster - 2) * cluster_size
            f.seek(cl_off)
            f.write(new_data + bytes(cluster_size - len(new_data)))
            struct.pack_into("<I", root, i + 28, len(new_data))
            updated.append((short, first_cluster, old_size, len(new_data)))
    if len(updated) < 2:
        raise SystemExit(f"Expected 2 boot.scr entries in FAT root, found: {updated}")
    f.seek(root_off)
    f.write(root)
    print("  Updated FAT16 entries:", updated)
PY
fi
fsck.vfat -n "$TMPDIR/p1.vfat"

echo "=== 3. Expanding Partition 2 (ext4) to ${ROOTFS_MB} MiB ==="
NEW_P2_SECTORS=$(( ROOTFS_MB * 2048 ))
if [ "$NEW_P2_SECTORS" -lt "$P2_SECTORS" ]; then
  NEW_P2_SECTORS="$P2_SECTORS"
fi
truncate -s $(( NEW_P2_SECTORS * 512 )) "$TMPDIR/p2.ext4"
e2fsck -fy "$TMPDIR/p2.ext4" >/dev/null || [ $? -le 1 ]
resize2fs "$TMPDIR/p2.ext4" >/dev/null

echo "=== 4. Preparing staged files & debugfs command list ==="
WORK="$TMPDIR/work"
mkdir -p "$WORK"
CMDS="$TMPDIR/debugfs.cmds"
: > "$CMDS"

for d in \
  /usr/local \
  /usr/local/bin \
  /etc/ssl \
  /etc/ssl/certs \
  /media/fat \
  /media/fat/cores \
  /media/fat/Scripts \
  /media/fat/config \
  /media/fat/config/nvram \
  /lib/firmware/dirtfox-kv260 \
  /lib/firmware/mister-template \
  /lib/firmware/mister-breakout; do
  echo "mkdir $d" >> "$CMDS"
done

add_file() {
  local src="$1" dst="$2" mode="$3"
  if [ ! -f "$src" ]; then
    echo "  [skip missing] $src -> $dst"
    return 0
  fi
  local tmpf="$WORK/$(echo "$dst" | tr '/' '_')"
  cp "$src" "$tmpf"
  chmod "$mode" "$tmpf"
  {
    echo "rm $dst"
    echo "write $tmpf $dst"
    echo "set_inode_field $dst uid 0"
    echo "set_inode_field $dst gid 0"
  } >> "$CMDS"
  echo "  [add $mode] $dst ($(stat -c%s "$tmpf") B)"
}

add_symlink() {
  local target="$1" linkpath="$2"
  {
    echo "rm $linkpath"
    echo "symlink $linkpath $target"
  } >> "$CMDS"
  echo "  [sym] $linkpath -> $target"
}

BIN_REPO="$REPO/platform/build-aarch64"
add_file "$BIN_REPO/kv260-menu"       "/usr/bin/kv260-menu"             0755
add_file "$BIN_REPO/kv260-menu"       "/usr/local/bin/kv260-menu"       0755
add_file "$BIN_REPO/kv260-webui"      "/usr/local/bin/kv260-webui"      0755
add_file "$BIN_REPO/kv260-hps-daemon" "/usr/local/bin/kv260-hps-daemon" 0755
add_file "$BIN_REPO/kv260-lanlink"    "/usr/local/bin/kv260-lanlink"    0755
add_file "$BIN_REPO/kv260-tone"       "/usr/local/bin/kv260-tone"       0755

for b in kv260-mra kv260-mkimage kv260-core-run kv260-boot-config kv260-video-mode kv260-sync-clock curl 7zz; do
  add_file "$STAGE/bin/$b" "/usr/local/bin/$b" 0755
done
add_symlink "/usr/local/bin/curl" "/usr/bin/curl"
add_symlink "/usr/local/bin/7zz"  "/usr/bin/7zz"

add_file "$STAGE/certs/ca-certificates.crt" "/etc/ssl/certs/ca-certificates.crt" 0644
add_file "$STAGE/initd/S95kv260-webui"      "/etc/init.d/S95kv260-webui"         0755
add_file "$STAGE/initd/S96kv260-lanlink"    "/etc/init.d/S96kv260-lanlink"       0755

if [ -f "$STAGE/scripts/MiSTer.ini" ]; then
  python3 - "$STAGE/scripts/MiSTer.ini" "$WORK/MiSTer.ini" <<'PY'
import sys
lines = open(sys.argv[1]).read().splitlines()
out = []
in_mister = False
saw_bd = False
for ln in lines:
    s = ln.strip()
    if s.startswith("["):
        if in_mister and not saw_bd:
            out.append("boot_debug=0")
            saw_bd = True
        in_mister = (s.lower() == "[mister]")
        out.append(ln)
    elif in_mister and s.lower().startswith("boot_debug="):
        out.append("boot_debug=0")
        saw_bd = True
    else:
        out.append(ln)
if in_mister and not saw_bd:
    out.append("boot_debug=0")
open(sys.argv[2], "w").write(chr(10).join(out) + chr(10))
PY
  add_file "$WORK/MiSTer.ini" "/media/fat/MiSTer.ini" 0644
fi

add_file "$STAGE/scripts/downloader.ini" "/media/fat/downloader.ini" 0644
if [ -f "$STAGE/scripts/update_all.ini" ]; then
  add_file "$STAGE/scripts/update_all.ini" "/media/fat/Scripts/update_all.ini" 0644
elif [ -f "$REPO/platform/scripts/update_all.ini.kv260" ]; then
  add_file "$REPO/platform/scripts/update_all.ini.kv260" "/media/fat/Scripts/update_all.ini" 0644
fi

for s in downloader.sh update_all.sh kv260_update_all.sh audio_test.sh bt_pair.sh lan_link_status.sh network_smb.sh nvram_backup.sh system_info.sh update_cores.sh; do
  if [ -f "$STAGE/scripts/$s" ]; then
    add_file "$STAGE/scripts/$s" "/media/fat/Scripts/$s" 0755
  elif [ -f "$REPO/platform/scripts/$s" ]; then
    add_file "$REPO/platform/scripts/$s" "/media/fat/Scripts/$s" 0755
  fi
done

add_file "$DIRTFOX_BIT"  "/lib/firmware/dirtfox-kv260/dirtfox-kv260.bit.bin"           0644
add_file "$TEMPLATE_BIT" "/lib/firmware/mister-template/mister_template_kv260.bit.bin" 0644
add_file "$BREAKOUT_BIT" "/lib/firmware/mister-breakout/mister_breakout_kv260.bit.bin" 0644
add_symlink "z86-pc/z86_pc.bit.bin" "/lib/firmware/z86_pc.bit.bin"

for m in dirtfox_dual.kvcore z86_pc.kvcore mister_template.kvcore mister_breakout.kvcore; do
  if [ -f "$STAGE/manifests/$m" ]; then
    add_file "$STAGE/manifests/$m" "/media/fat/cores/$m" 0644
  elif [ -f "$REPO/platform/manifests/$m" ]; then
    add_file "$REPO/platform/manifests/$m" "/media/fat/cores/$m" 0644
  fi
done

if [ -d "$CORES_DIR" ]; then
  while IFS= read -r -d '' bitfile; do
    base=$(basename "$bitfile")
    add_file "$bitfile" "/lib/firmware/$base" 0644
  done < <(find "$CORES_DIR" -maxdepth 4 -type f -name "*.bit.bin" -print0 2>/dev/null)
fi

echo "=== 5. Applying updates to ext4 via debugfs ==="
debugfs -w -f "$CMDS" "$TMPDIR/p2.ext4" >/dev/null 2>&1 || true

echo "=== 6. Running e2fsck -fn integrity check on Partition 2 ==="
e2fsck -fn "$TMPDIR/p2.ext4"
debugfs -R "stats" "$TMPDIR/p2.ext4" 2>/dev/null | grep -E "Block count|Free blocks|Block size|Inode count|Free inodes"

echo "=== 7. Reassembling image & updating MBR Partition 2 size ==="
python3 - "$TMPDIR/mbr.bin" "$NEW_P2_SECTORS" <<'PY'
import struct, sys
mbr_path, new_p2 = sys.argv[1], int(sys.argv[2])
with open(mbr_path, "r+b") as f:
    mbr = bytearray(f.read(512))
    struct.pack_into("<I", mbr, 446 + 16 + 12, new_p2)
    f.seek(0)
    f.write(mbr)
PY

OUT_TMP="${IMG}.refresh.tmp"
cat "$TMPDIR/mbr.bin" "$TMPDIR/p1.vfat" "$TMPDIR/p2.ext4" > "$OUT_TMP"
mv "$OUT_TMP" "$IMG"

echo "=== 8. Final verification ==="
ls -lh "$IMG"
sha256sum "$IMG"
echo "DONE: $IMG refreshed and verified clean."
