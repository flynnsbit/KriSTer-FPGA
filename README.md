# dirtfox-kv260

Dual-cabinet Namco System 2 **Dirt Fox** (1989) running side-by-side on the AMD Kria KV260,
with 1080p60 output over the PS DisplayPort Live Video path (mirrored to HDMI).

* Two Dirt Fox cabinets are instantiated in one FPGA design (`NUM_CABS=2`) and shown
  left/right on one 1920x1080 screen.
* The two local cabinets link through the Namco C139 serial link hardware inside the FPGA
  (in-FPGA ring), so both players can race head-to-head.
* `dirtfox-kv260-netd` bridges the C139 link over UDP, so the KV260 pair can join a
  3-player (or more) LAN ring with MiSTer FPGA systems running Dirt Fox with `dirtfox-netd`
  (Internet Mesh / virtual ring, or HW token ring mode).
* USB gamepads/joysticks: `js0` drives cabinet 0 (left), `js1` drives cabinet 1 (right).

> **ROMs are not included.** You must supply your own legally owned Dirt Fox ROMs.
> Build a flat ROM image (for example with `tools/mra_pack.py` from your own ROM set and MRA)
> and place it on the KV260 as `/opt/dirtfox-kv260/dirtfox.bin`.

> **Audio:** the YM2151 + C140 sound cores run in the FPGA, but audio output is not yet
> routed to DisplayPort/HDMI on the KV260. Video only for now.

## Repository layout

| Path | Contents |
| --- | --- |
| `rtl/` | KV260 top level: clocks/reset (MMCM), AXI DDR4 memory bridge, control registers, 1080p video output / side-by-side compositor, C139 link FIFOs to PS |
| `ns2_rtl/` | Namco System 2 core RTL (from MiSTer), including the C139 link (`ns2_c139.sv`) |
| `vivado/` | `build_kv260.tcl` (Vivado 2024.1 project + block design) and `kv260_dirtfox.xdc` constraints |
| `linux/` | `dirtfox_kv260_loader.c` (ROM load, DP live video, gamepad bridge, starts netd), `dirtfox-kv260-netd.c` (UDP C139 bridge), `pl.dtsi` device-tree overlay source, `shell.json` |
| `sim/` | Verilator testbenches (single/dual cabinet, link, C139 3-cabinet LAN, RX-slot regression) |
| `tools/` | ROM packing (`mra_pack.py`), input helpers, debug scripts |
| `sd/` | `build_kv260_sdcard.sh` to assemble a bootable KV260 SD image |
| `z86/menu/` | Optional KV260 boot menu (`kv260-menu.c`) that picks between Dirt Fox and z86_pc, plus `z86-kv260-launch` wrapper |
| `deploy-3p-lan.sh` | Copies bitstream, loader and netd to a KV260 over SSH |

## Build the bitstream (Vivado 2024.1)

From the repository root:

```sh
vivado -mode batch -source vivado/build_kv260.tcl -tclargs 2      # dual cabinet (default)
vivado -mode batch -source vivado/build_kv260.tcl -tclargs 1      # single cabinet
```

The build directory defaults to `./vivado_build_c<NUM_CABS>` (override with a second
`-tclargs` argument). Convert the generated `.bit` to `.bit.bin` for `xmutil`/`fpgautil`
(for example with `bootgen -image` and a `bitstream` BIF) and install it as
`/lib/firmware/dirtfox-kv260/dirtfox-kv260.bit.bin` (or `/lib/firmware/xilinx/dirtfox-kv260/`).

Device-tree overlay:

```sh
dtc -@ -I dts -O dtb -o dirtfox-kv260.dtbo linux/pl.dtsi
```

## Build the Linux programs

On the KV260 itself:

```sh
gcc -O2 linux/dirtfox_kv260_loader.c -o dirtfox_kv260_loader
gcc -O2 linux/dirtfox-kv260-netd.c -o dirtfox-kv260-netd
```

Or cross-compile on a PC:

```sh
aarch64-linux-gnu-gcc -O2 -static linux/dirtfox_kv260_loader.c -o dirtfox_kv260_loader
aarch64-linux-gnu-gcc -O2 -static linux/dirtfox-kv260-netd.c -o dirtfox-kv260-netd
aarch64-linux-gnu-gcc -O2 -static z86/menu/kv260-menu.c -o kv260-menu
```

## Run

```sh
xmutil unloadapp; xmutil loadapp dirtfox-kv260
# Local dual-cabinet linked play (loader starts netd in local mode):
/opt/dirtfox-kv260/dirtfox_kv260_loader /opt/dirtfox-kv260/dirtfox.bin
# 3+ player LAN with a MiSTer peer:
/opt/dirtfox-kv260/dirtfox_kv260_loader /opt/dirtfox-kv260/dirtfox.bin --peer <mister-ip>:15103
```

`dirtfox-kv260-netd --help` lists the UDP options (`--peers`, `--listen-port`, `--vring`,
`--ring`, `--tx-rate`, ...). `deploy-3p-lan.sh <kv260-ip>` copies the bitstream, loader and
netd to a KV260 and prints the matching MiSTer `dirtfox-netd` command.

## Simulation (Verilator)

```sh
cd sim
make -f Makefile          # single cabinet
make -f Makefile.dual     # dual cabinet
```

The Makefiles run Verilator through the `hdlc/sim:osvb` Docker image and link with the host
g++. Put your ROM image at `roms/dirtfoxj.bin` (or pass a path to the testbench).

## Credits

* Namco System 2 core: [kuzearcade/Arcade-NamcoSystem2_MiSTer](https://github.com/kuzearcade/Arcade-NamcoSystem2_MiSTer) (`ns2_rtl/`), including its third-party CPU and sound cores (fx68k, jt51, mc6809, jt680x, ...), whose licenses are kept in `ns2_rtl/third_party/`.
* z86_pc boot-menu integration: [nand2mario/z86_pc](https://github.com/nand2mario/z86_pc).
* Dirt Fox is a trademark of its respective rights holder. No game ROMs are distributed here.

## License

GPL-3.0, following the upstream Namco System 2 MiSTer core. See `LICENSE`.
