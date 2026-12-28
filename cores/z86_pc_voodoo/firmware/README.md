# `z86_pc` System & VGA BIOS Firmware

`z86_pc` loads two ROM images into the upper UMA window (`0xF0000–0xFFFFF` for `boot0.rom` and `0xC0000–0xC7FFF` for `boot1.rom`). Checksums and metadata are tracked in [`manifest.json`](manifest.json).

## 1. `boot0.rom` — System BIOS (`64 KiB`, `0xF0000–0xFFFFF`)

- **Upstream source:** Open-source **Bochs ROM BIOS** (`$Revision: 13073 $`, 2017-02-16) as configured for `ao486_MiSTer` (`BIOS-bochs-legacy`).
- **License:** **GNU Lesser General Public License v2.1 or later (LGPL-2.1-or-later)**.
- **Y2K / `SPEEDSYS` date fix:** Legacy `SPEEDSYS.EXE` scans `F000:0000..FFFA` for `"198"` or `"199"` to extract a BIOS copyright string and loops indefinitely on Bochs BIOS's `"(c) 2001-2017"` string at `0xCC04`. `boot0.rom` updates `0xCC04..CC07` (`2001 -> 1996`) and `0xFFF5..FFFC` (`06/02/26 -> 06/02/96`) and adjusts the 8-bit checksum byte at `0xFFFF` so the 64 KiB byte sum remains `0x00`.
- **PCI BIOS installation-check stub (Windows NT 4.0 `ATAPI.SYS`):** Windows NT 4.0 `NTDETECT.COM` queries `INT 1Ah AX=B101h` to advertise a PCI bus to `HAL.DLL`; without it, `ATAPI.SYS` receives `0` instead of `2` (`PCI_INVALID_VENDORID`) from `ScsiPortGetBusData(PCIConfiguration)` and falls back to `AtapiOnly=1` (`STOP 0x7B INACCESSIBLE_BOOT_DEVICE`). `boot0.rom` redirects the `INT 1Ah` entry at `0xFE6E` to a 35-byte stub in zero-padding at `0xC800..0xC822` that answers `AX=B101h` (`AH=0x00`, `AL=0x01` mechanism 1, `BX=0x0210` rev 2.1, `CX=0x0000` last bus 0, `EDX="PCI "`, `CF=0`) and chains all other `INT 1Ah` calls back to the original Bochs BIOS handler at `0xFE72` (checksum updated at `0xFFFF`).
- **Reset `CR0.CD|NW` cache-enable stub (IA-32 reset parity):** Per IA-32 SDM Vol. 3 §9.1.4, x86 CPUs reset with `CR0 = 0x6000_0010` (`CD=1, NW=1`). Upstream `BIOS-bochs-legacy` never clears `CR0.CD`, leaving L1/L2 caches bypassed for DOS/bootloader/BIOS workloads on real hardware. `boot0.rom` redirects the reset vector at `0xFFF0` (`ea 30 c8 00 f0`) to a 17-byte stub at `0xC830..0xC840` (`mov eax, cr0; and eax, 0x9fffffff; mov cr0, eax; jmp 0xf000:0xe05b`) that clears `CR0.CD|NW` before entering POST (checksum updated at `0xFFFF`).
- **Reproducing the patches from an unmodified Bochs/ao486 `boot0.rom`:**
  ```sh
  python3 -c '
  from pathlib import Path
  b = bytearray(Path("boot0.rom").read_bytes())
  b[0xcc04:0xcc08] = b"1996"
  b[0xfff5:0xfffd] = b"06/02/96"
  # 35-byte INT 1Ah AX=B101h stub at 0xC800 (chains non-B101h to original 0xFE72)
  stub = bytes.fromhex(
      "3d01b174071e6031c0e96636b80100bb100231c966ba504349205589e5836606fe5dcf"
  )
  b[0xc800:0xc800 + len(stub)] = stub
  b[0xfe6e:0xfe72] = bytes.fromhex("e98fc990")  # jmp near 0xC800; nop
  # 17-byte CR0.CD|NW clear stub at 0xC830 (chains to original POST entry 0xF000:0xE05B)
  cd0 = bytes.fromhex("0f20c06625ffffff9f0f22c0ea5be000f0")
  b[0xc830:0xc830 + len(cd0)] = cd0
  b[0xfff0:0xfff5] = bytes.fromhex("ea30c800f0")  # jmp far 0xf000:0xc830
  b[0xffff] = (b[0xffff] - (sum(b) & 0xff)) & 0xff
  assert (sum(b) & 0xff) == 0
  Path("boot0.rom").write_bytes(b)
  '
  ```

## 2. `boot1.rom` — VGA / SVGA Option ROM (`32 KiB`, `0xC0000–0xC7FFF`)

- **Upstream source:** Tseng Laboratories **ET4000 V8.00N** (`05/15/95`) VGA BIOS, matching the ET4000-compatible SVGA register set implemented in `rtl/pc/soc/vga.v` (as used by `ao486_MiSTer` and `z486_MiSTer`).
- **Licensing note:** Unlike the open-source `z86` CPU RTL, `z86` clean-room microcode (`z86/microcode/`, Apache-2.0), `z86_pc` platform RTL, and `boot0.rom` (LGPL-2.1), `boot1.rom` is a third-party legacy Tseng Labs option ROM. For purely open-source standard-VGA (`320×200`, `640×480`, `720×400` text) deployments without ET4000 SVGA modes, replace `boot1.rom` with an LGPL **Plex86/Bochs VGABIOS** (`VGABIOS-lgpl-latest.bin`, padded to 32 KiB) at runtime via `--vgabios` / `z86-run`.
