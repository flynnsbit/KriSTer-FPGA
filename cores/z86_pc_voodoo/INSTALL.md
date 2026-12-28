# Install and run: z86_pc + 3dfx Voodoo MiniGL, 33.1 FPS (KV260)

This bundle is the live-verified 33.1 FPS stack. It does not contain DOS, Quake, or any disk image.

## Files

| File | Purpose |
| --- | --- |
| `z86_pc.bit.bin` | `voodoo6_tier2` KV260 bitstream |
| `z86_pc.dtbo` | Device-tree overlay for the z86_pc PL design |
| `boot0.rom`, `boot1.rom` | System BIOS and VGA BIOS used by `z86-run --rom-dir` |
| `z86-run` | z86_pc host launcher (`z86-run.6`) |
| `voodoo_daemon` | Mali-400 MP2 GLES2 Voodoo/MiniGL daemon (`voodoo_daemon_live.8`) |
| `GL_SAGE.DXE` | Guest MiniGL DXE3 driver, 341,188 bytes |
| `voodoo-lima-pkg.tgz` | Lima modules + Mesa EGL/GLESv2/libdrm for the Mali-400 |
| `nbd_server_cow_multi.py` | Read-only NBD server with in-RAM copy-on-write patches (COW preload of `GL_SAGE.DXE`) |
| `SHA256SUMS.txt` | Checksums |

Also needed on the KV260, from the z86_pc Linux image / earlier staging: `z86_uio_plddr.ko` (UIO driver for the PL DDR window), `nbd_client`, and optionally `fstat_blk.so` (LD_PRELOAD used by the lab run).

## 1. Verify

```sh
sha256sum -c SHA256SUMS.txt
```

## 2. Board safety

- Take the board lock first: `flock -w 60 /tmp/kv260-board.lock`.
- Before mapping or DMA, confirm the PL DDR window: `grep reserved /proc/iomem` must show `40000000-5fffffff : reserved`.
- Keep `/dev/watchdog` serviced while the core runs.

## 3. Load the FPGA

```sh
mkdir -p /tmp/v5n/lima
tar -xzf voodoo-lima-pkg.tgz -C /tmp/v5n/lima
lsmod | grep -q '^gpu_sched ' || insmod /tmp/v5n/lima/voodoo-lima/modules/gpu-sched.ko
lsmod | grep -q '^lima '      || insmod /tmp/v5n/lima/voodoo-lima/modules/lima.ko
cp z86_pc.bit.bin z86_pc.dtbo boot0.rom boot1.rom /tmp/v5n/
echo /tmp/v5n > /sys/module/firmware_class/parameters/path   # overlay loads z86_pc.bit.bin from here
mkdir -p /sys/kernel/config/device-tree/overlays/z86-pc
cat /tmp/v5n/z86_pc.dtbo > /sys/kernel/config/device-tree/overlays/z86-pc/dtbo
sleep 2
rmmod z86_uio 2>/dev/null || true
insmod z86_uio_plddr.ko
```

## 4. Guest disk with GL_SAGE.DXE (COW, no FAT edits)

The verified run served the Quake 3dfx VHD over NBD and overlaid the new `GL_SAGE.DXE` in RAM at the file's contiguous VHD offset `0x14fac3c00`. The VHD itself is never written.

On the NBD host (lab host was 192.168.1.13):

```sh
python3 nbd_server_cow_multi.py /path/to/Quake_3dfx.vhd 10809 <host-ip> /tmp/cow_text.txt \
    0x14fac3c00 /path/to/GL_SAGE.DXE
```

On the KV260:

```sh
modprobe nbd || insmod nbd.ko
nbd_client <host-ip> 10809 /dev/nbd0
```

The offset `0x14fac3c00` is specific to the Quake 3dfx VHD used for the benchmark. For another image, either find the contiguous offset of its `GL_SAGE.DXE` or copy the file into the image with a FAT tool. The replacement must be exactly 341,188 bytes, which this build is.

## 5. Clocks

100 MHz (33.1 FPS):

```sh
devmem 0xFF5E00C0 32 0x01010F00      # PL0_REF_CTRL -> 100 MHz
```

Start the guest, then program the audio clock wizard at `0xA0050000` so audio stays at 48 kHz:

```sh
devmem 0xA0050208 32 0x0000FA2C      # CLKOUT0 divider
devmem 0xA0050200 32 0x036B0A01      # CLKOUT0 / feedback config
devmem 0xA005020C 32 0
devmem 0xA005025C 32 3               # load + sen
```

88.23 MHz (29.7 FPS): `PL0_REF_CTRL = 0x01011100`, audio wizard `reg0=0x02717309`, `reg2=0x00007D2E`.

## 6. Start the guest and the daemon

```sh
./z86-run --disk /dev/nbd0 --ram-mb 128 --audio-boost 1 --rom-dir . --keyboard /dev/input/event1 --headless --no-fpga --clock-hz 99999000 &

LIMA=/tmp/v5n/lima/voodoo-lima
MESA_SHADER_CACHE_DIR=/tmp/v5n/mesa_cache LD_LIBRARY_PATH=$LIMA/lib \
  ./voodoo_daemon --phys 0x5F000000 --drm --no-vsync --follow &
```

Then start Quake in MiniGL mode inside DOS and run `timedemo demo1`.

## 7. Shut down

Stop `voodoo_daemon`, `z86-run` and `nbd_client`, remove the `z86-pc` overlay, restore `PL0_REF_CTRL` to `0x01010F00`, and release the board lock.

## Expected result

`timedemo demo1`: 969 frames / 29.2 s / 33.1 FPS at 100 MHz; 969 frames / 32.7 s / 29.7 FPS at 88.23 MHz. Stock Glide on the same bitstream: 11.4 FPS at 100 MHz.
