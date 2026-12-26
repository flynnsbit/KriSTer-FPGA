#!/usr/bin/env python3
"""
sync_krister_core_repo.py — Stage, security-audit, commit, and push KV260 MiSTer
core sources to https://github.com/KriSTer-devel/<Core>_KriSTer.

Strictly source-only: ZERO ROMs, BIOSes, bitstreams, screenshots, compiled
binaries, secrets, or hardcoded LAN IPs.
"""

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ORG_DEFAULT = "KriSTer-devel"
BT = chr(96)
FENCE = BT * 3

FORBIDDEN_EXTS = {
    ".bit", ".bin", ".rbf", ".rom", ".nes", ".sfc", ".smc", ".smd", ".gen",
    ".pce", ".gb", ".gbc", ".gba", ".sms", ".gg", ".a78", ".neo", ".dsk",
    ".tap", ".tzx", ".z80", ".sna", ".d64", ".prg", ".crt", ".zip", ".7z",
    ".rar", ".tar", ".gz", ".chd", ".cue", ".iso", ".img", ".png", ".jpg",
    ".jpeg", ".gif", ".bmp", ".webp", ".vcd", ".fst", ".dtbo", ".dtb",
    ".o", ".a", ".so", ".xsa", ".dcp", ".log", ".jou", ".pb", ".rpt",
}

ALLOWED_RTL_EXTS = {
    ".v", ".sv", ".vhd", ".vhdl", ".vh", ".svh", ".qip", ".mif", ".hex", ".mem", ".inc", ".pkg",
}

MAX_FILE_BYTES = 2 * 1024 * 1024  # 2 MB

SECRET_PATTERNS = [
    (re.compile(r"\b192\.168\.\d{1,3}\.\d{1,3}\b"), "hardcoded LAN IP (192.168.x.x)"),
    (re.compile(r"-----BEGIN [A-Z0-9 ]*PRIVATE KEY-----"), "private key block"),
    (re.compile(r"\b(?:ghp|gho|ghu|ghs|ghr)_[A-Za-z0-9]{20,}\b"), "GitHub token"),
    (re.compile(r"\bgithub_pat_[A-Za-z0-9_]{20,}\b"), "GitHub fine-grained token"),
    (re.compile(r"\bAKIA[0-9A-Z]{16}\b"), "AWS access key"),
]

STANDARD_GITIGNORE = """# Bitstreams, firmware, and compiled outputs
*.bit
*.bin
*.bit.bin
*.rbf
*.dtbo
*.xsa
*.dcp
*.elf
*.o
*.a
*.so

# ROMs, BIOSes, and disk/cartridge images (NEVER commit copyrighted media)
*.rom
*.nes
*.sfc
*.smc
*.smd
roms/*.md
games/*.md
*.gen
*.pce
*.gb
*.gbc
*.gba
*.sms
*.gg
*.a78
*.neo
*.dsk
*.tap
*.tzx
*.d64
*.prg
*.zip
*.7z
*.chd
*.cue
*.iso
*.img

# Screenshots and captures
*.png
*.jpg
*.jpeg
*.bmp

# Vivado & simulation build outputs
vivado/
*.log
*.jou
*.vcd
*.fst
.Xil/
obj_dir/
__pycache__/
"""

CORE_REGISTRY = {
    "digdug": {"repo": "Arcade-DigDug_KriSTer", "name": "Dig Dug", "category": "Arcade", "status": "VERIFIED LIVE HDMI PASS", "hdmi": "288x224 @ 60.61 Hz, AXI_ERR=0", "rom_tested": "Dig Dug arcade ROM set (MRA-packed)"},
    "pacman": {"repo": "Arcade-Pacman_KriSTer", "name": "Pac-Man", "category": "Arcade", "status": "VERIFIED LIVE HDMI PASS", "hdmi": "288x224 @ 60.61 Hz, AXI_ERR=0", "rom_tested": "Pac-Man arcade ROM set (MRA-packed)"},
    "defender": {"repo": "Arcade-Defender_KriSTer", "name": "Defender", "category": "Arcade", "status": "VERIFIED LIVE HDMI PASS", "hdmi": "292x240 @ 60.09 Hz, AXI_ERR=0", "rom_tested": "Defender arcade ROM set (MRA-packed)"},
    "centipede": {"repo": "Arcade-Centipede_KriSTer", "name": "Centipede", "category": "Arcade", "status": "VERIFIED LIVE HDMI PASS", "hdmi": "256x240 @ 60.00 Hz, AXI_ERR=0", "rom_tested": "Centipede arcade ROM set (MRA-packed)"},
    "dkong": {"repo": "Arcade-DonkeyKong_KriSTer", "name": "Donkey Kong", "category": "Arcade", "status": "VERIFIED LIVE HDMI PASS", "hdmi": "256x224 @ 60.61 Hz, AXI_ERR=0", "rom_tested": "Donkey Kong arcade ROM set (MRA-packed)"},
    "robotron": {"repo": "Arcade-Robotron_KriSTer", "name": "Robotron: 2084", "category": "Arcade", "status": "VERIFIED LIVE HDMI PASS", "hdmi": "292x240 @ 60.09 Hz, AXI_ERR=0", "rom_tested": "Robotron: 2084 arcade ROM set (MRA-packed)"},
    "spaceinvaders": {"repo": "Arcade-SpaceInvaders_KriSTer", "name": "Space Invaders", "category": "Arcade", "status": "VERIFIED LIVE HDMI PASS", "hdmi": "256x224 @ 59.54 Hz, AXI_ERR=0", "rom_tested": "Space Invaders arcade ROM set (MRA-packed)"},
    "frogger": {"repo": "Arcade-Frogger_KriSTer", "name": "Frogger", "category": "Arcade", "status": "VERIFIED LIVE HDMI PASS", "hdmi": "256x224 @ 60.61 Hz, AXI_ERR=0", "rom_tested": "Frogger arcade ROM set (MRA-packed)"},
    "galaga": {"repo": "Arcade-Galaga_KriSTer", "name": "Galaga", "category": "Arcade", "status": "VERIFIED LIVE HDMI PASS", "hdmi": "288x224 @ 60.61 Hz, AXI_ERR=0", "rom_tested": "Galaga arcade ROM set (MRA-packed)"},
    "gng": {"repo": "Arcade-1942_KriSTer", "name": "1942", "category": "Arcade", "status": "VERIFIED LIVE HDMI PASS", "hdmi": "256x224 @ 59.64 Hz (upright --rotate 3), AXI_ERR=0", "rom_tested": "1942 arcade ROM set (2019 MRA layout)"},
    "sms": {"repo": "SMS_KriSTer", "name": "Sega Master System / Game Gear", "category": "Console", "status": "VERIFIED LIVE HDMI PASS", "hdmi": "256x192 @ 59.92 Hz, AXI_ERR=0", "rom_tested": "Sega Master System cartridge ROM (.sms)"},
    "nes": {"repo": "NES_KriSTer", "name": "Nintendo Entertainment System (NES)", "category": "Console", "status": "VERIFIED LIVE HDMI PASS", "hdmi": "256x240 @ 60.10 Hz, AXI_ERR=0", "rom_tested": "iNES cartridge ROM (.nes)"},
    "gameboy": {"repo": "Gameboy_KriSTer", "name": "Game Boy / Game Boy Color", "category": "Console", "status": "VERIFIED LIVE HDMI PASS", "hdmi": "160x144 @ 59.73 Hz, AXI_ERR=0", "rom_tested": "Game Boy / GBC cartridge ROM (.gb/.gbc)"},
    "tg16": {"repo": "TurboGrafx16_KriSTer", "name": "TurboGrafx-16 / PC Engine", "category": "Console", "status": "VERIFIED LIVE HDMI PASS", "hdmi": "256x224 @ 59.82 Hz, AXI_ERR=0", "rom_tested": "PC Engine HuCard ROM (.pce)"},
    "snes": {"repo": "SNES_KriSTer", "name": "Super Nintendo Entertainment System (SNES)", "category": "Console", "status": "VERIFIED LIVE HDMI PASS", "hdmi": "512x224 @ 60.10 Hz, AXI_ERR=0", "rom_tested": "SNES cartridge ROM (.sfc with auto-synthesized 512B MiSTer header)"},
    "genesis": {"repo": "Genesis_KriSTer", "name": "Sega Genesis / Mega Drive", "category": "Console", "status": "VERIFIED LIVE HDMI PASS", "hdmi": "320x225 @ 59.92 Hz, AXI_ERR=0", "rom_tested": "Sega Genesis cartridge ROM (.md)"},
    "neogeo": {"repo": "NeoGeo_KriSTer", "name": "SNK Neo Geo AES/MVS", "category": "Console", "status": "BUILT — VIDEO TIMING LOCKED (AWAITING .neo CART TEST)", "hdmi": "320x224 @ 59.60 Hz, AXI_ERR=0 (BIOS loaded, awaiting .neo cart ROM)", "rom_tested": "System BIOS (000-lo.lo + sfix.sfix + sp-s2.sp1); game cart pending"},
    "apple2": {"repo": "Apple-II_KriSTer", "name": "Apple II+", "category": "Computer", "status": "VERIFIED LIVE HDMI PASS", "hdmi": "560x192 @ 59.94 Hz, AXI_ERR=0", "rom_tested": "Apple II+ system ROM & disk image"},
    "amstrad": {"repo": "Amstrad_KriSTer", "name": "Amstrad CPC", "category": "Computer", "status": "BUILT — VERILATOR VIDEO VERIFIED (REBUILDING WITH df0926b SYS_TOP)", "hdmi": "Verilator UM6845R+kv260_video_mixer verified (976 HS, 3 VS, 409k nonblack px); queued for df0926b sys_top rebuild", "rom_tested": "Pending live KV260 HDMI verification"},
    "zxspectrum": {"repo": "ZX-Spectrum_KriSTer", "name": "Sinclair ZX Spectrum", "category": "Computer", "status": "BUILT — BITSTREAM READY + VERILATOR VIDEO VERIFIED", "hdmi": "Rebuilt with df0926b sys_top (0x50000000 SDRAM base); Verilator ULA+video_mixer verified (628 HS, 2 VS, 3.14M nonblack px)", "rom_tested": "Pending live KV260 HDMI verification"},
    "c64": {"repo": "C64_KriSTer", "name": "Commodore 64", "category": "Computer", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "iecdrv_bitmem + opl3_mem xpm_memory_tdpram BRAM fixes applied; pending live HDMI capture", "rom_tested": "Pending live KV260 HDMI verification"},
    "gba": {"repo": "GBA_KriSTer", "name": "Game Boy Advance", "category": "Console", "status": "VERIFIED LIVE HDMI PASS", "hdmi": "240x160 @ 59.73 Hz, AXI_ERR=0", "rom_tested": "GBA BIOS (boot.rom) + 160p Test Suite (240pee_mb.gba) via PL DDR4 (0x400C0000)"},
    "atari7800": {"repo": "Atari7800_KriSTer", "name": "Atari 7800", "category": "Console", "status": "VERIFIED LIVE HDMI PASS", "hdmi": "372x224 @ 59.98 Hz, AXI_ERR=0", "rom_tested": "Side Bounce (sideBounce.a78) via SDRAM (--index 1 --wide 0)"},
    "psx": {"repo": "PSX_KriSTer", "name": "Sony PlayStation (PSX)", "category": "Console", "status": "BUILT — BITSTREAM v4 READY (AWAITING LIVE HDMI TEST)", "hdmi": "SDRAM_BASE_ADDR=0x50000000 + 64MB DDRAM aperture + linear cache burst; pending live HDMI capture", "rom_tested": "Pending live KV260 BIOS/game verification"},
    "coco3": {"repo": "CoCo3_KriSTer", "name": "TRS-80 Color Computer 3", "category": "Computer", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "26,266 LUTs (22.4%), 51 BRAMs, 61 URAMs; pending live HDMI capture", "rom_tested": "Pending live KV260 HDMI verification"},
    "atarilynx": {"repo": "AtariLynx_KriSTer", "name": "Atari Lynx", "category": "Console", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "odyssey2": {"repo": "Odyssey2_KriSTer", "name": "Magnavox Odyssey 2 / Videopac", "category": "Console", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "vectrex": {"repo": "Vectrex_KriSTer", "name": "GCE Vectrex", "category": "Console", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "channelf": {"repo": "ChannelF_KriSTer", "name": "Fairchild Channel F", "category": "Console", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "astrocade": {"repo": "Astrocade_KriSTer", "name": "Bally Astrocade", "category": "Console", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "pokemonmini": {"repo": "PokemonMini_KriSTer", "name": "Pokemon Mini", "category": "Console", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "supervision": {"repo": "SuperVision_KriSTer", "name": "Watara Supervision", "category": "Console", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "arcadia": {"repo": "Arcadia_KriSTer", "name": "Emerson Arcadia 2001", "category": "Console", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "gamate": {"repo": "Gamate_KriSTer", "name": "Bit Corp Gamate", "category": "Console", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "s32x": {"repo": "S32X_KriSTer", "name": "Sega 32X", "category": "Console", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "arkanoid": {"repo": "Arcade-Arkanoid_KriSTer", "name": "Arkanoid", "category": "Arcade", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "qbert": {"repo": "Arcade-Qbert_KriSTer", "name": "Q*bert", "category": "Arcade", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "asteroids": {"repo": "Arcade-Asteroids_KriSTer", "name": "Asteroids", "category": "Arcade", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "missilecommand": {"repo": "Arcade-MissileCommand_KriSTer", "name": "Missile Command", "category": "Arcade", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "tempest": {"repo": "Arcade-Tempest_KriSTer", "name": "Tempest", "category": "Arcade", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "1943": {"repo": "Arcade-1943_KriSTer", "name": "1943: The Battle of Midway", "category": "Arcade", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "xevious": {"repo": "Arcade-Xevious_KriSTer", "name": "Xevious", "category": "Arcade", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "rallyx": {"repo": "Arcade-RallyX_KriSTer", "name": "Rally-X", "category": "Arcade", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "timepilot": {"repo": "Arcade-TimePilot_KriSTer", "name": "Time Pilot", "category": "Arcade", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "pengo": {"repo": "Arcade-Pengo_KriSTer", "name": "Pengo", "category": "Arcade", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "vic20": {"repo": "VIC20_KriSTer", "name": "Commodore VIC-20", "category": "Computer", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "atari800": {"repo": "Atari800_KriSTer", "name": "Atari 800 / XL / XE", "category": "Computer", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "trs80": {"repo": "TRS-80_KriSTer", "name": "TRS-80 Model I", "category": "Computer", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "oric": {"repo": "Oric_KriSTer", "name": "Oric-1 / Atmos", "category": "Computer", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "ti994a": {"repo": "TI-99_4A_KriSTer", "name": "TI-99/4A", "category": "Computer", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "pet2001": {"repo": "PET2001_KriSTer", "name": "Commodore PET 2001", "category": "Computer", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "acornatom": {"repo": "AcornAtom_KriSTer", "name": "Acorn Atom", "category": "Computer", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "macplus": {"repo": "MacPlus_KriSTer", "name": "Macintosh Plus", "category": "Computer", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "ql": {"repo": "QL_KriSTer", "name": "Sinclair QL", "category": "Computer", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "jupiter": {"repo": "Jupiter_KriSTer", "name": "Jupiter Ace", "category": "Computer", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "c16": {"repo": "C16_KriSTer", "name": "Commodore 16 / Plus/4", "category": "Computer", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "zx81": {"repo": "ZX81_KriSTer", "name": "Sinclair ZX81", "category": "Computer", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "aquarius": {"repo": "Aquarius_KriSTer", "name": "Mattel Aquarius", "category": "Computer", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
    "electron": {"repo": "AcornElectron_KriSTer", "name": "Acorn Electron", "category": "Computer", "status": "BUILT — BITSTREAM READY (AWAITING LIVE HDMI TEST)", "hdmi": "Pending live KV260 HDMI verification", "rom_tested": "Pending live KV260 ROM verification"},
}

def run_cmd(cmd, cwd=None, check=True, capture=True):
    res = subprocess.run(
        cmd, cwd=cwd, check=False,
        stdout=subprocess.PIPE if capture else None,
        stderr=subprocess.PIPE if capture else None,
        text=True,
    )
    if check and res.returncode != 0:
        raise RuntimeError(
            f"Command failed ({res.returncode}): {' '.join(cmd)}\n"
            f"STDOUT: {(res.stdout or '')[:1000]}\n"
            f"STDERR: {(res.stderr or '')[:1000]}"
        )
    return res

def audit_repo_dir(repo_dir: Path) -> list:
    violations = []
    for root, dirs, files in os.walk(repo_dir):
        if ".git" in dirs:
            dirs.remove(".git")
        for fname in files:
            fpath = Path(root) / fname
            rel = fpath.relative_to(repo_dir).as_posix()
            lower = fname.lower()
            if lower.endswith(".bit.bin") or lower.endswith(".bak") or ".bak-" in lower:
                violations.append(f"forbidden file extension: {rel}")
                continue
            ext = fpath.suffix.lower()
            if ext in FORBIDDEN_EXTS:
                violations.append(f"forbidden extension ({ext}): {rel}")
                continue
            size = fpath.stat().st_size
            if size > MAX_FILE_BYTES:
                violations.append(f"file exceeds 2 MB ({size} bytes): {rel}")
                continue
            raw = fpath.read_bytes()
            if raw.startswith(b"\x7fELF"):
                violations.append(f"ELF binary executable detected: {rel}")
                continue
            if raw.startswith(b"\xd0\x0d\xfe\xed"):
                violations.append(f"compiled DTB/DTBO blob detected: {rel}")
                continue
            if ext == ".md" and (b"\x00" in raw or size > 262144):
                violations.append(f"binary Sega Mega Drive ROM (.md) detected: {rel}")
                continue
            text = raw.decode("utf-8", errors="ignore")
            for pat, desc in SECRET_PATTERNS:
                m = pat.search(text)
                if m:
                    violations.append(f"{desc} in {rel}: {m.group(0)[:40]}")
    return violations

def sanitize_tcl(tcl_text: str, core_id: str) -> str:
    header = (
        "# Portable KV260 KriSTer build script\n"
        "# Set KRISTER_TEMPLATE_DIR (Template_KriSTer checkout) and UPSTREAM_CORE_DIR (upstream MiSTer repo)\n"
        "set script_dir [file dirname [file normalize [info script]]]\n"
        "set repo_root  [file normalize [file join $script_dir ..]]\n"
        "set krister_template_dir [expr {[info exists ::env(KRISTER_TEMPLATE_DIR)] ? $::env(KRISTER_TEMPLATE_DIR) : [file normalize [file join $repo_root .. Template_KriSTer]]}]\n"
        "set upstream_core_dir    [expr {[info exists ::env(UPSTREAM_CORE_DIR)] ? $::env(UPSTREAM_CORE_DIR) : [file normalize [file join $repo_root upstream]]}]\n\n"
    )
    out = tcl_text
    out = out.replace("/home/flynnsbit/dirtfox-kv260", "$krister_template_dir")
    out = out.replace(f"/data/misterplex/kv260-cores/builds/{core_id}/src", "$repo_root/rtl")
    out = out.replace(f"/data/misterplex/kv260-cores/builds/{core_id}/vivado", "$repo_root/vivado")
    out = out.replace(f"/data/misterplex/kv260-cores/repos/{core_id}", "$upstream_core_dir")
    return header + out

def parse_pll_info(pll_path: Path) -> dict:
    info = {}
    if not pll_path.exists():
        return info
    txt = pll_path.read_text(errors="ignore")
    m = re.search(r"VCO=([0-9.]+)MHz\s+err=([0-9.]+)%", txt)
    if m:
        info["vco_mhz"] = float(m.group(1))
        info["err_pct"] = float(m.group(2))
    for k in ("MULT_F", "DIVCLK_DIVIDE", "CLK0_DIVIDE_F", "CLK1_DIVIDE", "CLK2_DIVIDE"):
        mk = re.search(rf"\.{k}\s*\(([0-9.]+)\)", txt)
        if mk:
            info[k.lower()] = float(mk.group(1)) if "." in mk.group(1) else int(mk.group(1))
    return info

def fetch_core_from_host(source_host: str, builds_dir: str, repos_dir: str, core_id: str, dest_tmp: Path) -> dict:
    meta = {"upstream_repo": "", "upstream_commit": ""}
    if source_host == "local":
        bdir = Path(builds_dir) / core_id
        rdir = Path(repos_dir) / core_id
        if not (bdir / "src").is_dir():
            raise FileNotFoundError(f"Missing {bdir / 'src'}")
        shutil.copytree(bdir / "src", dest_tmp / "src")
        xdc = bdir / "vivado" / "core_async_clks.xdc"
        if xdc.is_file():
            shutil.copy2(xdc, dest_tmp / "core_async_clks.xdc")
        kvcore = bdir / f"{core_id}.kvcore"
        if kvcore.is_file():
            shutil.copy2(kvcore, dest_tmp / f"{core_id}.kvcore")
        if rdir.is_dir():
            u = run_cmd(["git", "-C", str(rdir), "remote", "get-url", "origin"], check=False)
            s = run_cmd(["git", "-C", str(rdir), "rev-parse", "HEAD"], check=False)
            meta["upstream_repo"] = (u.stdout or "").strip()
            meta["upstream_commit"] = (s.stdout or "").strip()
    else:
        mcmd = (
            f"git -C {repos_dir}/{core_id} remote get-url origin 2>/dev/null || true; "
            "echo '---SHA---'; "
            f"git -C {repos_dir}/{core_id} rev-parse HEAD 2>/dev/null || true"
        )
        mres = run_cmd(["ssh", "-o", "ConnectTimeout=15", "-o", "BatchMode=yes", source_host, mcmd])
        parts = mres.stdout.split("---SHA---")
        if len(parts) == 2:
            meta["upstream_repo"] = parts[0].strip()
            meta["upstream_commit"] = parts[1].strip()
        tcmd = (
            f"cd {builds_dir}/{core_id} && "
            "files='src'; "
            "[ -f vivado/core_async_clks.xdc ] && files=\"$files vivado/core_async_clks.xdc\"; "
            f"[ -f {core_id}.kvcore ] && files=\"$files {core_id}.kvcore\"; "
            "tar cf - $files"
        )
        p1 = subprocess.Popen(
            ["ssh", "-o", "ConnectTimeout=15", "-o", "BatchMode=yes", source_host, tcmd],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        p2 = subprocess.Popen(
            ["tar", "xf", "-", "-C", str(dest_tmp)],
            stdin=p1.stdout, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        p1.stdout.close()
        _, err2 = p2.communicate()
        _, err1 = p1.communicate()
        if p1.returncode != 0 or p2.returncode != 0:
            raise RuntimeError(f"Failed fetching {core_id}: ssh={err1.decode(errors='ignore')} tar={err2.decode(errors='ignore')}")
        xdc = dest_tmp / "vivado" / "core_async_clks.xdc"
        if xdc.is_file():
            shutil.move(str(xdc), str(dest_tmp / "core_async_clks.xdc"))
    return meta

def render_core_readme(core_id: str, info: dict, meta: dict, pll: dict) -> str:
    repo_name = info["repo"]
    upstream_url = meta.get("upstream_repo", "").replace(".git", "")
    upstream_sha = meta.get("upstream_commit", "")[:12] or "unknown"
    if "vco_mhz" in pll:
        pll_line = f"VCO {BT}{pll['vco_mhz']:.3f} MHz{BT} (err {BT}{pll['err_pct']:.4f}%{BT})"
    else:
        pll_line = f"See {BT}rtl/pll.sv{BT}"
    return "\n".join([
        f"# {info['name']} for KriSTer (AMD Kria KV260)",
        "",
        f"KV260 port of **{info['name']}** ({BT}{core_id}{BT}) built on the [{BT}KriSTer-devel{BT}](https://github.com/KriSTer-devel) FPGA framework.",
        "",
        "## Verification Status",
        "",
        f"- **Category:** {info['category']}",
        f"- **Status:** **{info['status']}**",
        f"- **Live HDMI Output:** {info['hdmi']}",
        f"- **Test Media:** {info['rom_tested']} *(no ROMs or BIOS files are included in this repository)*",
        f"- **PLL:** {pll_line}",
        "",
        "## Upstream Attribution",
        "",
        f"- **Upstream MiSTer Core:** [{upstream_url}]({upstream_url})",
        f"- **Upstream Commit:** {BT}{upstream_sha}{BT}",
        "",
        "## Repository Layout",
        "",
        f"- {BT}rtl/{BT} — KV260-ported HDL sources ({BT}pll.sv{BT}, {BT}emu_patched.sv{BT}, {BT}kv260_core_emu_adapter.sv{BT}, and Vivado-patched upstream RTL)",
        f"- {BT}kv260/{BT} — Portable Vivado 2024.1 build Tcl ({BT}build_{core_id}_kv260.tcl{BT}), clock-domain constraints ({BT}core_async_clks.xdc{BT}), drop-in core manifest ({BT}{core_id}.kvcore{BT}), and {BT}manifest.json{BT}",
        "",
        "## Building & Deploying",
        "",
        "1. Clone the shared KriSTer base repositories alongside this core:",
        f"   {FENCE}bash",
        "   git clone https://github.com/KriSTer-devel/Template_KriSTer.git",
        "   git clone https://github.com/KriSTer-devel/Main_KriSTer.git",
        f"   git clone https://github.com/KriSTer-devel/{repo_name}.git",
        f"   {FENCE}",
        f"2. Clone the upstream MiSTer core at commit {BT}{upstream_sha}{BT}:",
        f"   {FENCE}bash",
        f"   git clone {meta.get('upstream_repo', upstream_url)} {repo_name}/upstream",
        f"   git -C {repo_name}/upstream checkout {upstream_sha}",
        f"   {FENCE}",
        "3. Run Vivado 2024.1 in batch mode:",
        f"   {FENCE}bash",
        "   export KRISTER_TEMPLATE_DIR=\"$(pwd)/Template_KriSTer\"",
        f"   export UPSTREAM_CORE_DIR=\"$(pwd)/{repo_name}/upstream\"",
        f"   vivado -mode batch -source {repo_name}/kv260/build_{core_id}_kv260.tcl",
        f"   {FENCE}",
        f"4. Deploy the generated {BT}.bit.bin{BT} and {BT}kv260/{core_id}.kvcore{BT} using {BT}Main_KriSTer{BT} ({BT}kv260-hps-daemon{BT} / {BT}kv260-menu{BT}), providing your own legally obtained ROMs on {BT}/media/fat/games{BT}.",
        "",
        "## License & Media Policy",
        "",
        f"This repository contains **source code only**. No copyrighted ROMs, BIOSes, bitstreams, or screenshots are distributed here. Upstream RTL retains its original open-source license from {BT}{upstream_url}{BT}.",
        "",
    ])

def ensure_github_repo(org: str, repo_name: str, description: str):
    chk = run_cmd(["gh", "repo", "view", f"{org}/{repo_name}", "--json", "name"], check=False)
    if chk.returncode == 0:
        return False
    run_cmd(["gh", "repo", "create", f"{org}/{repo_name}", "--public", "--description", description[:250]])
    time.sleep(0.6)
    return True

def sync_one_core(core_id: str, args) -> dict:
    info = CORE_REGISTRY.get(core_id, {
        "repo": f"{core_id}_KriSTer", "name": core_id, "category": "Core",
        "status": "WIP", "hdmi": "WIP", "rom_tested": "Pending",
    })
    repo_name = info["repo"]
    org = args.org
    with tempfile.TemporaryDirectory(prefix=f"krister-fetch-{core_id}-") as tmp_s:
        tmp = Path(tmp_s)
        meta = fetch_core_from_host(args.source_host, args.builds_dir, args.repos_dir, core_id, tmp)
        stage_dir = Path(args.stage_root) / repo_name
        if stage_dir.exists():
            shutil.rmtree(stage_dir)
        stage_dir.mkdir(parents=True, exist_ok=True)
        (stage_dir / "rtl").mkdir()
        (stage_dir / "kv260").mkdir()
        src_dir = tmp / "src"
        tcl_found = None
        rtl_count = 0
        for item in sorted(src_dir.iterdir()):
            if not item.is_file():
                continue
            ext = item.suffix.lower()
            if ext == ".tcl" and item.name.startswith("build_"):
                tcl_text = sanitize_tcl(item.read_text(errors="ignore"), core_id)
                (stage_dir / "kv260" / item.name).write_text(tcl_text)
                tcl_found = item.name
            elif ext in ALLOWED_RTL_EXTS:
                shutil.copy2(item, stage_dir / "rtl" / item.name)
                rtl_count += 1
        if (tmp / "core_async_clks.xdc").is_file():
            shutil.copy2(tmp / "core_async_clks.xdc", stage_dir / "kv260" / "core_async_clks.xdc")
        if (tmp / f"{core_id}.kvcore").is_file():
            shutil.copy2(tmp / f"{core_id}.kvcore", stage_dir / "kv260" / f"{core_id}.kvcore")
        pll_info = parse_pll_info(stage_dir / "rtl" / "pll.sv")
        manifest = {
            "core_id": core_id,
            "krister_repo": f"https://github.com/{org}/{repo_name}",
            "name": info["name"],
            "category": info["category"],
            "upstream_repo": meta["upstream_repo"],
            "upstream_commit": meta["upstream_commit"],
            "template_repo": f"https://github.com/{org}/Template_KriSTer",
            "main_repo": f"https://github.com/{org}/Main_KriSTer",
            "vivado_tcl": f"kv260/{tcl_found}" if tcl_found else None,
            "rtl_file_count": rtl_count,
            "pll": pll_info,
            "verification_status": info["status"],
            "hdmi_status": info["hdmi"],
        }
        (stage_dir / "kv260" / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
        (stage_dir / ".gitignore").write_text(STANDARD_GITIGNORE)
        (stage_dir / "README.md").write_text(render_core_readme(core_id, info, meta, pll_info))
        violations = audit_repo_dir(stage_dir)
        if violations:
            raise RuntimeError(f"SECURITY/HYGIENE AUDIT FAILED for {repo_name}:\n  - " + "\n  - ".join(violations))
        if args.dry_run:
            return {"core": core_id, "repo": repo_name, "url": f"https://github.com/{org}/{repo_name}", "sha": "DRY_RUN", "rtl_files": rtl_count}
        desc = f"{info['name']} MiSTer core ported to AMD Kria KV260 ({info['category']})"
        ensure_github_repo(org, repo_name, desc)
        remote_url = f"https://github.com/{org}/{repo_name}.git"
        git_dir = Path(args.stage_root) / f".gitwork-{repo_name}"
        if git_dir.exists():
            shutil.rmtree(git_dir)
        cl = run_cmd(["git", "clone", "--depth", "1", remote_url, str(git_dir)], check=False)
        if cl.returncode != 0 or not (git_dir / ".git").exists():
            git_dir.mkdir(parents=True, exist_ok=True)
            run_cmd(["git", "init", "-b", "main"], cwd=git_dir)
            run_cmd(["git", "remote", "add", "origin", remote_url], cwd=git_dir)
        else:
            run_cmd(["git", "checkout", "-B", "main"], cwd=git_dir)
            for child in list(git_dir.iterdir()):
                if child.name == ".git":
                    continue
                if child.is_dir():
                    shutil.rmtree(child)
                else:
                    child.unlink()
        for child in stage_dir.iterdir():
            dst = git_dir / child.name
            if child.is_dir():
                shutil.copytree(child, dst)
            else:
                shutil.copy2(child, dst)
        run_cmd(["git", "config", "user.name", "flynnsbit"], cwd=git_dir)
        run_cmd(["git", "config", "user.email", "flynnsbit@users.noreply.github.com"], cwd=git_dir)
        run_cmd(["git", "add", "-A"], cwd=git_dir)
        status = run_cmd(["git", "status", "--porcelain"], cwd=git_dir).stdout.strip()
        if status:
            msg = args.message or f"Sync {info['name']} ({core_id}) KV260 KriSTer source files"
            run_cmd(["git", "commit", "-m", msg], cwd=git_dir)
            run_cmd(["git", "push", "-u", "origin", "main"], cwd=git_dir)
        sha = run_cmd(["git", "rev-parse", "--short", "HEAD"], cwd=git_dir).stdout.strip()
        return {"core": core_id, "repo": repo_name, "url": f"https://github.com/{org}/{repo_name}", "sha": sha, "rtl_files": rtl_count}

def main():
    p = argparse.ArgumentParser(description="Sync KV260 KriSTer core sources to GitHub KriSTer-devel org.")
    p.add_argument("--core", action="append", help="Core ID to sync (repeatable)")
    p.add_argument("--all", action="store_true", help="Sync all registered cores")
    p.add_argument("--source-host", default="flynnsbit@node-worker1", help="SSH host or 'local'")
    p.add_argument("--builds-dir", default="/data/misterplex/kv260-cores/builds")
    p.add_argument("--repos-dir", default="/data/misterplex/kv260-cores/repos")
    p.add_argument("--org", default=ORG_DEFAULT)
    p.add_argument("--stage-root", default="/tmp/krister-stage")
    p.add_argument("--message", default="")
    p.add_argument("--dry-run", action="store_true")
    args = p.parse_args()
    cores = list(CORE_REGISTRY.keys()) if args.all else (args.core or [])
    if not cores:
        p.error("Specify --core <id> or --all")
    results = []
    for cid in cores:
        try:
            r = sync_one_core(cid, args)
            results.append(r)
            print(f"[OK] {r['repo']} ({r['rtl_files']} RTL files) -> {r['url']} @ {r['sha']}", flush=True)
        except Exception as exc:
            print(f"[FAIL] {cid}: {exc}", file=sys.stderr, flush=True)
            sys.exit(1)
    print(json.dumps(results, indent=2))

if __name__ == "__main__":
    main()
