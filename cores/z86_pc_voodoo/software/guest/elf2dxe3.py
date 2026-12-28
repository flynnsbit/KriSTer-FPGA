#!/usr/bin/env python3
"""elf2dxe3.py - Convert 32-bit freestanding i386 ELF (.o) to DJGPP DXE3 (.DXE).

Produces exact 80-byte DXE3 header + export table + contiguous code/rodata/data +
dep table + unresolved table + internal relocation table, padded to target size
(341,188 bytes for in-place GL_SAGE.DXE replacement), and runs a full round-trip
DJGPP dlopen() simulation check.
"""
import argparse
import struct
import sys

ELF_MAGIC = b"\x7fELF"
ET_REL = 1
EM_386 = 3
SHT_PROGBITS = 1
SHT_SYMTAB = 2
SHT_STRTAB = 3
SHT_RELA = 4
SHT_NOBITS = 8
SHT_REL = 9
SHF_ALLOC = 0x2
STB_GLOBAL = 1
SHN_UNDEF = 0
SHN_ABS = 0xFFF1
SHN_COMMON = 0xFFF2

R_386_32 = 1
R_386_PC32 = 2

ALLOWED_EXT_SYMS = {
    "grGlideInit",
    "grSstSelect",
    "grSstWinOpen",
    "grSstWinClose",
    "grGlideShutdown",
}

REQUIRED_EXPORTS = [
    "_sage_init", "_sage_open", "_sage_bind", "_sage_shut", "_sage_fini",
    "_sage_swap", "_sage_GetProcAddress",
    "_glAlphaFunc", "_glBegin", "_glBindTexture", "_glBlendFunc",
    "_glClear", "_glClearColor", "_glClearDepth", "_glClearStencil",
    "_glColor3f", "_glColor3fv", "_glColor3ub", "_glColor3ubv",
    "_glColor4f", "_glColor4fv", "_glColor4ub", "_glColor4ubv",
    "_glColorMask", "_glCullFace", "_glDeleteTextures", "_glDepthFunc",
    "_glDepthMask", "_glDepthRange", "_glDisable", "_glDrawBuffer",
    "_glEnable", "_glEnd", "_glFinish", "_glFlush", "_glFrustum",
    "_glGenTextures", "_glGetError", "_glGetFloatv", "_glGetIntegerv",
    "_glGetString", "_glHint", "_glIsEnabled", "_glLoadIdentity",
    "_glLoadMatrixf", "_glMatrixMode", "_glMultMatrixf", "_glOrtho",
    "_glPixelStorei", "_glPolygonMode", "_glPopMatrix", "_glPushMatrix",
    "_glReadBuffer", "_glReadPixels", "_glRotatef", "_glScalef",
    "_glScissor", "_glShadeModel", "_glStencilFunc", "_glStencilOp",
    "_glTexCoord2f", "_glTexCoord2fv", "_glTexEnvf", "_glTexEnvi",
    "_glTexImage2D", "_glTexParameterf", "_glTexParameteri",
    "_glTexSubImage2D", "_glTranslatef", "_glVertex2f", "_glVertex2fv",
    "_glVertex2i", "_glVertex3f", "_glVertex3fv", "_glViewport",
    "_glActiveTextureARB", "_glMultiTexCoord2fARB", "_glMultiTexCoord2fvARB",
]


def align_up(val, align):
    if align <= 1:
        return val
    return (val + align - 1) & ~(align - 1)


def read_cstr(buf, off):
    end = buf.index(0, off)
    return buf[off:end].decode("ascii")


def convert_elf_to_dxe3(elf_path, out_path, deps, pad_size):
    data = open(elf_path, "rb").read()
    if data[:4] != ELF_MAGIC or data[4] != 1 or data[5] != 1:
        raise ValueError("Input must be ELF32 little-endian")
    e_type, e_machine, e_version, e_entry, e_phoff, e_shoff, e_flags, \
        e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx = \
        struct.unpack_from("<HHIIIIIHHHHHH", data, 16)
    if e_type != ET_REL or e_machine != EM_386:
        raise ValueError(f"Expected ET_REL EM_386, got type={e_type} machine={e_machine}")

    # Parse section headers
    secs = []
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        sh = struct.unpack_from("<10I", data, off)
        secs.append({
            "idx": i,
            "name_off": sh[0],
            "type": sh[1],
            "flags": sh[2],
            "addr": sh[3],
            "offset": sh[4],
            "size": sh[5],
            "link": sh[6],
            "info": sh[7],
            "addralign": sh[8],
            "entsize": sh[9],
        })

    shstr = data[secs[e_shstrndx]["offset"]:secs[e_shstrndx]["offset"] + secs[e_shstrndx]["size"]]
    for s in secs:
        s["name"] = read_cstr(shstr, s["name_off"])

    # Locate symtab and strtab
    symtab_sec = None
    for s in secs:
        if s["type"] == SHT_SYMTAB:
            symtab_sec = s
            break
    if symtab_sec is None:
        raise ValueError("No SHT_SYMTAB found")
    strtab_sec = secs[symtab_sec["link"]]
    strtab = data[strtab_sec["offset"]:strtab_sec["offset"] + strtab_sec["size"]]

    # Parse symbols
    syms = []
    nsyms = symtab_sec["size"] // symtab_sec["entsize"]
    for i in range(nsyms):
        off = symtab_sec["offset"] + i * symtab_sec["entsize"]
        st_name, st_value, st_size, st_info, st_other, st_shndx = struct.unpack_from("<IIIBBH", data, off)
        syms.append({
            "idx": i,
            "name": read_cstr(strtab, st_name) if st_name else "",
            "value": st_value,
            "size": st_size,
            "bind": st_info >> 4,
            "type": st_info & 0xF,
            "shndx": st_shndx,
        })
        if st_shndx == SHN_COMMON:
            raise ValueError(f"Unexpected SHN_COMMON symbol: {syms[-1]['name']}")

    # Partition included sections: PROGBITS first (.text*, .rodata*, .data*), then NOBITS (.bss*)
    def is_ignored_alloc(name):
        return name == ".eh_frame" or name.startswith(".note") or name == ".comment"

    progbits = []
    nobits = []
    for s in secs:
        if not (s["flags"] & SHF_ALLOC) or s["size"] == 0:
            continue
        if is_ignored_alloc(s["name"]):
            continue
        if s["type"] == SHT_PROGBITS:
            progbits.append(s)
        elif s["type"] == SHT_NOBITS:
            nobits.append(s)
        else:
            raise ValueError(f"Unsupported alloc section {s['name']} type={s['type']}")

    # Order PROGBITS cleanly: .text* -> .rodata* -> .data* -> anything else
    def sec_order(s):
        n = s["name"]
        if n == ".text" or n.startswith(".text."):
            return (0, n)
        if n == ".rodata" or n.startswith(".rodata."):
            return (1, n)
        if n == ".data" or n.startswith(".data."):
            return (2, n)
        return (3, n)

    progbits.sort(key=sec_order)
    nobits.sort(key=lambda s: s["name"])

    # Layout flat image
    sec_base = {}
    img = bytearray()
    for s in progbits:
        al = max(1, s["addralign"])
        pos = align_up(len(img), al)
        if pos > len(img):
            img.extend(b"\x00" * (pos - len(img)))
        sec_base[s["idx"]] = pos
        img.extend(data[s["offset"]:s["offset"] + s["size"]])

    sec_f_size = align_up(len(img), 4)
    if sec_f_size > len(img):
        img.extend(b"\x00" * (sec_f_size - len(img)))

    mem_pos = sec_f_size
    for s in nobits:
        al = max(1, s["addralign"])
        mem_pos = align_up(mem_pos, al)
        sec_base[s["idx"]] = mem_pos
        mem_pos += s["size"]
    sec_size = align_up(mem_pos, 16)

    # Process relocations
    internal_relocs = []
    unres_rel = {}  # dxe_name -> list of offsets
    unres_abs = {}  # dxe_name -> list of offsets
    n_internal_pc32 = 0

    for s in secs:
        if s["type"] == SHT_RELA:
            raise ValueError(f"Unexpected SHT_RELA section {s['name']}")
        if s["type"] != SHT_REL:
            continue
        target_idx = s["info"]
        target_sec = secs[target_idx]
        if target_idx not in sec_base:
            if is_ignored_alloc(target_sec["name"]):
                continue
            raise ValueError(f"Relocation section {s['name']} targets unincluded section {target_sec['name']}")
        if target_sec["type"] != SHT_PROGBITS:
            raise ValueError(f"Relocation targets non-PROGBITS section {target_sec['name']}")

        t_base = sec_base[target_idx]
        nrel = s["size"] // s["entsize"]
        for i in range(nrel):
            roff = s["offset"] + i * s["entsize"]
            r_offset, r_info = struct.unpack_from("<II", data, roff)
            r_type = r_info & 0xFF
            r_sym = r_info >> 8
            sym = syms[r_sym]
            P = t_base + r_offset
            if P + 4 > len(img):
                raise ValueError(f"Relocation offset 0x{P:x} out of bounds")

            if sym["shndx"] == SHN_UNDEF:
                if sym["name"] not in ALLOWED_EXT_SYMS:
                    raise ValueError(f"Disallowed unresolved external symbol: {sym['name']!r}")
                dxe_name = "_" + sym["name"]
                if r_type == R_386_PC32:
                    addend = struct.unpack_from("<i", img, P)[0]
                    if addend != -4:
                        raise ValueError(f"Unexpected R_386_PC32 addend {addend} for {sym['name']} at 0x{P:x}")
                    # Match original GL_SAGE.DXE file encoding: -(P + 4)
                    struct.pack_into("<i", img, P, -(P + 4))
                    unres_rel.setdefault(dxe_name, []).append(P)
                elif r_type == R_386_32:
                    unres_abs.setdefault(dxe_name, []).append(P)
                else:
                    raise ValueError(f"Unsupported external reloc type {r_type} for {sym['name']}")
            else:
                if sym["shndx"] not in sec_base:
                    raise ValueError(f"Relocation references symbol {sym['name']!r} in unincluded section {sym['shndx']}")
                S = sec_base[sym["shndx"]] + sym["value"]
                if r_type == R_386_32:
                    addend = struct.unpack_from("<I", img, P)[0]
                    val = (S + addend) & 0xFFFFFFFF
                    struct.pack_into("<I", img, P, val)
                    internal_relocs.append(P)
                elif r_type == R_386_PC32:
                    addend = struct.unpack_from("<i", img, P)[0]
                    disp = S + addend - P
                    struct.pack_into("<i", img, P, disp)
                    n_internal_pc32 += 1
                else:
                    raise ValueError(f"Unsupported internal reloc type {r_type} for {sym['name']!r}")

    internal_relocs.sort()
    if len(internal_relocs) != len(set(internal_relocs)):
        raise ValueError("Duplicate internal relocation offsets detected!")

    # Build export table (prepend '_' to all global defined symbols)
    exports = []
    for sym in syms:
        if sym["bind"] == STB_GLOBAL and sym["shndx"] != SHN_UNDEF and sym["name"]:
            if sym["shndx"] not in sec_base:
                raise ValueError(f"Global symbol {sym['name']!r} in unincluded section {sym['shndx']}")
            off = sec_base[sym["shndx"]] + sym["value"]
            exports.append(("_" + sym["name"], off))
    exports.sort(key=lambda kv: kv[0])

    exp_names = {k for k, _ in exports}
    missing = [req for req in REQUIRED_EXPORTS if req not in exp_names]
    if missing:
        raise ValueError(f"Missing required exports: {missing}")

    exp_bytes = bytearray()
    for name, off in exports:
        exp_bytes.extend(struct.pack("<I", off))
        exp_bytes.extend(name.encode("ascii") + b"\x00")

    hdr_size = 0x50
    exp_off = hdr_size
    exp_size = len(exp_bytes)
    code_off = align_up(exp_off + exp_size, 16)
    exp_pad = code_off - (exp_off + exp_size)

    # Build dependency table
    dep_bytes = bytearray()
    for d in deps:
        dep_bytes.extend(d.encode("ascii") + b"\x00")
    dep_off = code_off + sec_f_size
    dep_size = len(dep_bytes)

    # Build unresolved table
    unres_names = sorted(set(unres_rel.keys()) | set(unres_abs.keys()))
    unres_bytes = bytearray()
    for name in unres_names:
        r_list = sorted(unres_rel.get(name, []))
        a_list = sorted(unres_abs.get(name, []))
        unres_bytes.extend(struct.pack("<HH", len(r_list), len(a_list)))
        unres_bytes.extend(name.encode("ascii") + b"\x00")
        for o in r_list:
            unres_bytes.extend(struct.pack("<I", o))
        for o in a_list:
            unres_bytes.extend(struct.pack("<I", o))
    unres_off = dep_off + dep_size
    unres_size = len(unres_bytes)

    # Build internal relocation table
    reloc_bytes = bytearray()
    for o in internal_relocs:
        reloc_bytes.extend(struct.pack("<I", o))
    reloc_off = unres_off + unres_size

    # Build exact 80-byte DXE3 header
    hdr = struct.pack(
        "<4sIIIII"   # 0x00..0x17: magic, code_off, elem_size(-1), nrelocs, hdr_size(80), ver_flags(1)
        "IIII"       # 0x18..0x27: reloc_table, n_exp_syms, exp_table, exp_size
        "III"        # 0x28..0x33: n_deps, dep_table, dep_size
        "III"        # 0x34..0x3f: n_unres_syms, unres_table, unres_size
        "IIII",      # 0x40..0x4f: sec_size, sec_f_size, _init(-1), _fini(-1)
        b"DXE1", code_off, 0xFFFFFFFF, len(internal_relocs), hdr_size, 0x00000001,
        reloc_off, len(exports), exp_off, exp_size,
        len(deps), dep_off, dep_size,
        len(unres_names), unres_off, unres_size,
        sec_size, sec_f_size, 0xFFFFFFFF, 0xFFFFFFFF,
    )
    assert len(hdr) == 80

    out = bytearray()
    out.extend(hdr)
    out.extend(exp_bytes)
    out.extend(b"\x00" * exp_pad)
    assert len(out) == code_off
    out.extend(img)
    assert len(out) == dep_off
    out.extend(dep_bytes)
    assert len(out) == unres_off
    out.extend(unres_bytes)
    assert len(out) == reloc_off
    out.extend(reloc_bytes)

    raw_size = len(out)
    if pad_size is not None:
        if raw_size > pad_size:
            raise ValueError(f"DXE payload ({raw_size} bytes) exceeds target pad size ({pad_size} bytes)!")
        out.extend(b"\x00" * (pad_size - raw_size))

    with open(out_path, "wb") as f:
        f.write(out)

    print(f"Wrote {out_path}: raw={raw_size} bytes, final={len(out)} bytes")
    print(f"  code_off=0x{code_off:x} sec_f_size=0x{sec_f_size:x} sec_size=0x{sec_size:x} (bss=0x{sec_size - sec_f_size:x})")
    print(f"  exports={len(exports)} deps={deps} unres={len(unres_names)} internal_relocs={len(internal_relocs)} internal_pc32_fixed={n_internal_pc32}")
    return out


def verify_dxe3_roundtrip(dxe_path, expected_size):
    """Simulate DJGPP dlopen() exactly as disassembled from QDOSFX.EXE."""
    dxe = open(dxe_path, "rb").read()
    if expected_size is not None:
        assert len(dxe) == expected_size, f"Size mismatch: {len(dxe)} != {expected_size}"

    (magic, code_off, elem_size, nrelocs, hdr_size, ver_flags,
     reloc_off, n_exp, exp_off, exp_size,
     n_deps, dep_off, dep_size,
     n_unres, unres_off, unres_size,
     sec_size, sec_f_size, init_off, fini_off) = struct.unpack_from("<4s19I", dxe, 0)

    assert magic == b"DXE1", f"Bad magic {magic!r}"
    assert elem_size == 0xFFFFFFFF, f"Not DXE3: elem_size=0x{elem_size:x}"
    assert hdr_size == 0x50, f"Unexpected hdr_size {hdr_size}"
    assert (ver_flags & 0xFF) == 1, f"Bad major version {ver_flags & 0xFF}"
    assert exp_off == 0x50
    assert code_off >= 0x50 + exp_size and (code_off & 15) == 0
    assert dep_off == code_off + sec_f_size
    assert unres_off == dep_off + dep_size
    assert reloc_off == unres_off + unres_size
    assert reloc_off + nrelocs * 4 <= len(dxe)
    assert sec_size >= sec_f_size
    assert init_off == 0xFFFFFFFF and fini_off == 0xFFFFFFFF

    # Simulate dlopen contiguous reads:
    esi = code_off - 0x50
    buf1 = bytearray(dxe[0x50:0x50 + esi + sec_f_size])
    assert len(buf1) == esi + sec_f_size
    buf1.extend(b"\x00" * (sec_size - sec_f_size))  # dlopen zeroes BSS
    edi = dep_size + unres_size + nrelocs * 4
    buf2 = dxe[0x50 + esi + sec_f_size : 0x50 + esi + sec_f_size + edi]
    assert len(buf2) == edi

    # Parse export table from buf1
    p = 0
    exports = {}
    for _ in range(n_exp):
        off = struct.unpack_from("<I", buf1, p)[0]; p += 4
        end = buf1.index(0, p)
        name = buf1[p:end].decode("ascii"); p = end + 1
        assert off < sec_f_size, f"Export {name} offset 0x{off:x} >= sec_f_size 0x{sec_f_size:x}"
        assert name not in exports, f"Duplicate export {name}"
        exports[name] = off
    assert p == exp_size, f"Export table end mismatch {p} != {exp_size}"

    for req in REQUIRED_EXPORTS:
        assert req in exports, f"Missing required export {req}"

    # Parse dep table from buf2
    p2 = 0
    deps = []
    for _ in range(n_deps):
        end = buf2.index(0, p2)
        deps.append(buf2[p2:end].decode("ascii")); p2 = end + 1
    assert p2 == dep_size, f"Dep table end mismatch {p2} != {dep_size}"
    assert deps == ["glide3x.dxe"], f"Unexpected deps {deps}"

    # Simulate unresolved symbol resolution + relocation at arbitrary code_base
    sim_base = 0x10400000
    sim_code = bytearray(buf1[esi:])
    unres_map = {}
    fake_sym_base = 0x20800000
    for idx in range(n_unres):
        n_rel, n_abs = struct.unpack_from("<HH", buf2, p2); p2 += 4
        end = buf2.index(0, p2)
        name = buf2[p2:end].decode("ascii"); p2 = end + 1
        rel_offs = struct.unpack_from(f"<{n_rel}I", buf2, p2); p2 += 4 * n_rel
        abs_offs = struct.unpack_from(f"<{n_abs}I", buf2, p2); p2 += 4 * n_abs
        unres_map[name] = (list(rel_offs), list(abs_offs))
        sym_addr = fake_sym_base + idx * 0x100
        for o in rel_offs:
            assert 1 <= o and o + 4 <= sec_f_size
            # Verify CALL (0xe8) or JMP (0xe9) precedes every PC32 external call
            op = sim_code[o - 1]
            assert op in (0xE8, 0xE9), f"Unres rel ref {name} @0x{o:x} preceded by 0x{op:02x} (not call/jmp)"
            orig = struct.unpack_from("<i", sim_code, o)[0]
            assert orig == -(o + 4), f"Unres rel ref {name} @0x{o:x} has 0x{orig & 0xffffffff:08x}, expected -(o+4)"
            # dlopen writes sym_addr - (base + o) - 4
            disp = sym_addr - (sim_base + o) - 4
            struct.pack_into("<i", sim_code, o, disp)
            assert (sim_base + o + 4) + struct.unpack_from("<i", sim_code, o)[0] == sym_addr
        for o in abs_offs:
            assert o + 4 <= sec_f_size
            cur = struct.unpack_from("<I", sim_code, o)[0]
            struct.pack_into("<I", sim_code, o, (cur + sym_addr) & 0xFFFFFFFF)
    assert p2 == dep_size + unres_size, f"Unres table end mismatch {p2} != {dep_size + unres_size}"

    # Verify ONLY expected 5 Glide imports exist
    expected_unres = {"_" + s for s in ALLOWED_EXT_SYMS}
    assert set(unres_map.keys()) == expected_unres, f"Unres mismatch: {set(unres_map.keys())} vs {expected_unres}"

    # Simulate internal relocations
    relocs = struct.unpack_from(f"<{nrelocs}I", buf2, p2); p2 += 4 * nrelocs
    assert p2 == edi
    for o in relocs:
        assert o + 4 <= sec_f_size, f"Internal reloc 0x{o:x} out of range"
        val = struct.unpack_from("<I", sim_code, o)[0]
        assert val < sec_size, f"Internal reloc @0x{o:x} points outside section: 0x{val:x} >= 0x{sec_size:x}"
        struct.pack_into("<I", sim_code, o, (val + sim_base) & 0xFFFFFFFF)

    print(f"ROUND-TRIP VERIFICATION PASSED: {dxe_path}")
    print(f"  Verified {len(exports)} exports, {len(deps)} dep, {len(unres_map)} external imports, {nrelocs} internal relocs.")
    for k, (ro, ao) in sorted(unres_map.items()):
        print(f"  import {k}: {len(ro)} rel refs {[hex(x) for x in ro]}, {len(ao)} abs refs")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("elf_in")
    ap.add_argument("dxe_out")
    ap.add_argument("--dep", action="append", default=["glide3x.dxe"])
    ap.add_argument("--pad-size", type=int, default=341188)
    ap.add_argument("--verify-only", action="store_true")
    args = ap.parse_args()

    if args.verify_only:
        verify_dxe3_roundtrip(args.dxe_out, args.pad_size)
        return
    convert_elf_to_dxe3(args.elf_in, args.dxe_out, args.dep, args.pad_size)
    verify_dxe3_roundtrip(args.dxe_out, args.pad_size)


if __name__ == "__main__":
    main()
