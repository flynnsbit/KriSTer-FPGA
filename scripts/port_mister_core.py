#!/usr/bin/env python3
"""Automated MiSTer-devel -> AMD Kria KV260 (Vivado 2024.1) Core Porting Engine."""
import argparse, glob, math, os, re, shutil, subprocess, sys

VIVADO_BIN = "/data/misterplex/Xilinx/Vivado/2024.1/bin/vivado"
BOOTGEN_BIN = "/data/misterplex/Xilinx/Vivado/2024.1/bin/bootgen"

SYS_EXCLUDE_BASENAMES = {
    "sys_top.v", "sys_top.sv", "hps_io.sv", "hps_io.v",
    "ascal.vhd", "vip.v", "vip_config.sv", "hdmi_config.sv",
    "i2c.v", "ltc2944.sv", "mcp23009.sv", "joydb9md.sv", "joydb15.sv",
    "osd.sv", "sigma_delta_dac.v", "audio_out.v", "audio_mix.v",
    "ddr_svc.sv", "f2h_sdram.v", "soc_system.v",
    "pll.v", "pll_0002.v", "pll2.v", "pll2_0002.v", "pll_hdmi.v", "pll_hdmi_0002.v",
    "pll_audio.v", "pll_audio_0002.v", "pll_cfg.v", "pll_cfg_0002.v",
    "pll_hdmi_adj.vhd", "pll_q13.v", "pll_hdmi_q13.v", "pll_audio_q13.v",
    "sys_top.sdc", "avalon_st_adapter.v", "spi.v", "uart.v",
    "alsa.v", "i2s.v", "spdif.v", "lowpass2.v", "mcp23009_init.sv",
    "cyc5_io.sv", "build_id.v", "hq2x.sv", "hq2x_table.sv", "hq2x_buf.sv", "hq2x_in.sv", "hq2x_out.sv", "video_mixer.sv", "arcade_video.v", "scandoubler.v", "screen_rotate.v", "video_freak.sv", "video_cleaner.sv", "gamma_corr.sv", "shadowmask.sv",
}
SYS_EXCLUDE_PREFIXES = ("pll", "soc_system", "vip", "hdmi", "f2h_", "avalon_", "hps_io")

SYS_ALWAYS_EXCLUDE = {
    "sys_top.v", "sys_top.sv", "hps_io.sv", "hps_io.v", "build_id.v",
    "pll.v", "pll_0002.v", "pll2.v", "pll2_0002.v", "pll_hdmi.v", "pll_hdmi_0002.v",
    "pll_audio.v", "pll_audio_0002.v", "pll_cfg.v", "pll_cfg_0002.v",
    "pll_hdmi_adj.vhd", "pll_q13.v", "pll_hdmi_q13.v", "pll_audio_q13.v",
}

def read_hdl_text(path):
    """Read HDL file normalizing CRLF and sanitizing bare CR inside // comments (e.g. HD63701.v)."""
    raw = open(path, "rb").read().decode("utf-8", errors="ignore")
    raw = raw.replace("\r\n", "\n")
    if "\r" in raw:
        out_lines = []
        for ln in raw.split("\n"):
            if "\r" in ln:
                cpos = ln.find("//")
                if cpos >= 0:
                    ln = ln[:cpos] + ln[cpos:].replace("\r", " ")
                ln = ln.replace("\r", "\n")
            out_lines.append(ln)
        raw = "\n".join(out_lines)
    return raw

def find_qsf(repo_dir):
    qsfs = sorted(glob.glob(os.path.join(repo_dir, "*.qsf")))
    if not qsfs:
        raise FileNotFoundError(f"No .qsf found in {repo_dir}")
    for q in qsfs:
        bn = os.path.basename(q)
        if "_Q13" not in bn and "DualSDR" not in bn:
            return q
    for q in qsfs:
        if "DualSDR" not in os.path.basename(q):
            return q
    return qsfs[0]

def parse_qsf_and_qip(qsf_path, repo_dir):
    files, seen, macros, inc_dirs = [], set(), [], [repo_dir]
    file_re = re.compile(r'set_global_assignment\s+-name\s+(SYSTEMVERILOG_FILE|VERILOG_FILE|VHDL_FILE|QIP_FILE|SEARCH_PATH|VERILOG_MACRO)\s+(?:"([^"]+)"|(\S+))')
    qip_re = re.compile(r'set_global_assignment\s+-name\s+(SYSTEMVERILOG_FILE|VERILOG_FILE|VHDL_FILE|QIP_FILE|SEARCH_PATH|VERILOG_MACRO)\s+(?:\[file\s+join\s+\$::quartus\(qip_path\)\s+(?:"([^"]+)"|([^\]]+))\]|"([^"]+)"|(\S+))')
    def resolve_path(base_dir, raw):
        raw = raw.strip().strip('"').strip("'")
        raw = raw.replace("$::quartus(qip_path)/", "").replace("$::quartus(qip_path)", "")
        p = os.path.normpath(os.path.join(base_dir, raw))
        if not os.path.exists(p):
            p2 = os.path.normpath(os.path.join(repo_dir, raw))
            if os.path.exists(p2):
                return p2
        return p
    def should_skip(abs_path):
        rel = os.path.relpath(abs_path, repo_dir).replace("\\", "/")
        bn = os.path.basename(abs_path).lower()
        if bn in SYS_ALWAYS_EXCLUDE:
            return True
        if rel.startswith("sys/") or "/sys/" in rel:
            if bn in SYS_EXCLUDE_BASENAMES:
                return True
            for pref in SYS_EXCLUDE_PREFIXES:
                if bn.startswith(pref):
                    return True
            if bn in ("sys.qip", "sys_top.v", "sys_top.sv", "hps_io.sv"):
                return True
        if bn.endswith(".qip") and (bn.startswith("pll") or bn == "sys.qip"):
            return True
        return False
    def visit(path, is_qip=False):
        base_dir = os.path.dirname(path)
        try:
            txt = open(path, "r", errors="ignore").read()
        except OSError:
            return
        for line in txt.splitlines():
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            sm = re.match(r'^source\s+(?:"([^"]+)"|(\S+))', line)
            if sm:
                sval = (sm.group(1) or sm.group(2)).strip()
                if sval.startswith("sys/"):
                    continue
                starget = resolve_path(base_dir, sval)
                if os.path.exists(starget) and starget not in seen:
                    seen.add(starget)
                    visit(starget, is_qip=True)
                continue
            m = qip_re.search(line) if is_qip else file_re.search(line)
            if not m:
                m = qip_re.search(line)
            if not m:
                continue
            kind = m.group(1)
            val = next((g for g in m.groups()[1:] if g is not None), "").strip()
            if not val:
                continue
            if kind == "VERILOG_MACRO":
                macros.append(val.strip('"'))
                continue
            if kind == "SEARCH_PATH":
                d = resolve_path(base_dir, val)
                if os.path.isdir(d) and d not in inc_dirs:
                    inc_dirs.append(d)
                continue
            target = resolve_path(base_dir, val)
            if kind == "QIP_FILE":
                bn = os.path.basename(target).lower()
                if bn.startswith("pll") or bn == "sys.qip":
                    continue
                if os.path.exists(target) and target not in seen:
                    seen.add(target)
                    visit(target, is_qip=True)
                continue
            if not os.path.exists(target) or should_skip(target):
                continue
            if target not in seen:
                seen.add(target)
                files.append((kind, target))
    visit(qsf_path, is_qip=False)
    rtl_dir = os.path.join(repo_dir, "rtl")
    if os.path.isdir(rtl_dir) and rtl_dir not in inc_dirs:
        inc_dirs.append(rtl_dir)
    sys_dir = os.path.join(repo_dir, "sys")
    if os.path.isdir(sys_dir):
        if sys_dir not in inc_dirs:
            inc_dirs.append(sys_dir)
        keep_sys = ["math.sv"]
        for fn in keep_sys:
            fp = os.path.join(sys_dir, fn)
            if os.path.exists(fp) and fp not in seen:
                seen.add(fp)
                kind = "SYSTEMVERILOG_FILE" if fn.endswith(".sv") else "VERILOG_FILE"
                files.append((kind, fp))
    return files, macros, inc_dirs

def extract_pll_freqs(repo_dir):
    candidates = [
        os.path.join(repo_dir, "sys", "pll_0002.v"),
        os.path.join(repo_dir, "pll_0002.v"),
        os.path.join(repo_dir, "rtl", "pll_0002.v"),
        os.path.join(repo_dir, "rtl", "pll", "pll_0002.v"),
    ] + sorted(glob.glob(os.path.join(repo_dir, "**", "pll*0002.v"), recursive=True))
    freq_re = re.compile(r'output_clock_frequency(\d+)\s*\("([0-9.]+)\s*MHz"\)')
    freqs = {}
    for c in candidates:
        bn = os.path.basename(c).lower()
        if "hdmi" in bn or "audio" in bn or bn.startswith("pll2"):
            continue
        if os.path.exists(c):
            txt = open(c, "r", errors="ignore").read()
            for idx, val in freq_re.findall(txt):
                f = float(val)
                if f > 0.1:
                    freqs[int(idx)] = f
            if freqs:
                break
    if not freqs:
        freqs = {0: 48.0, 1: 24.0, 2: 12.0}
    return freqs

def solve_mmcm(freqs, clkin_mhz=50.0):
    f0 = freqs.get(0, 50.0)
    best = None
    for d in (1, 2, 3, 4, 5):
        pfd = clkin_mhz / d
        if pfd < 10.0 or pfd > 450.0:
            continue
        m_min = max(16, int(math.ceil(850.0 / pfd * 8)))
        m_max = min(1024, int(math.floor(1600.0 / pfd * 8)))
        for m8 in range(m_min, m_max + 1):
            mult_f = m8 / 8.0
            vco = pfd * mult_f
            if vco < 850.0 or vco > 1600.0:
                continue
            # Allow BUFGCE_DIV post-divider (1..8) for clocks below MMCM minimum (VCO/128)
            p0 = 1
            if vco / 128.0 > f0:
                for cand_p in (2, 4, 5, 6, 8):
                    if vco / (128.0 * cand_p) <= f0:
                        p0 = cand_p
                        break
                else:
                    p0 = 8
            div0 = max(2.0, min(128.0, round((vco / (f0 * p0)) * 8.0) / 8.0))
            err = abs((vco / (div0 * p0)) - f0) / f0
            divs = {0: div0}
            post_divs = {0: p0}
            for idx in range(1, 6):
                if idx in freqs:
                    fi = freqs[idx]
                    if vco / 128.0 <= fi:
                        di = max(1, min(128, int(round(vco / fi))))
                        pi = 1
                    else:
                        best_i = None
                        for cand_p in (2, 4, 5, 6, 8):
                            cand_d = max(1, min(128, int(round(vco / (fi * cand_p)))))
                            e_i = abs((vco / (cand_d * cand_p)) - fi) / fi
                            if best_i is None or e_i < best_i[0]:
                                best_i = (e_i, cand_d, cand_p)
                        _, di, pi = best_i
                    divs[idx] = di
                    post_divs[idx] = pi
                    err += abs((vco / (di * pi)) - fi) / fi
                else:
                    divs[idx] = max(1, min(128, int(round(vco / f0))))
                    post_divs[idx] = 1
            if best is None or err < best[0]:
                best = (err, d, mult_f, vco, divs, post_divs)
                if err < 1e-4:
                    break
        if best and best[0] < 1e-4:
            break
    err, d, mult_f, vco, divs, post_divs = best
    return {"divclk": d, "mult_f": mult_f, "vco": vco, "divs": divs, "post_divs": post_divs, "err_pct": err * 100.0}

def generate_pll_sv(sol, out_path):
    divs = sol["divs"]
    pdivs = sol.get("post_divs", {i: 1 for i in range(6)})
    bt = "`"
    lines = [
        f"{bt}timescale 1ns / 1ps",
        f"// Auto-generated Xilinx UltraScale+ MMCME4_ADV PLL (VCO={sol['vco']:.3f}MHz err={sol['err_pct']:.4f}%)",
        "/* verilator lint_off UNUSEDSIGNAL */",
        "module pll (",
        "\tinput  wire        refclk,",
        "\tinput  wire        rst,",
        "\toutput wire        outclk_0,",
        "\toutput wire        outclk_1,",
        "\toutput wire        outclk_2,",
        "\toutput wire        outclk_3,",
        "\toutput wire        outclk_4,",
        "\toutput wire        outclk_5,",
        "\toutput wire        locked,",
        "\tinput  wire [63:0] reconfig_to_pll,",
        "\toutput wire [63:0] reconfig_from_pll",
        ");",
        "\tassign reconfig_from_pll = 64'd0;",
        "\tkv260_pll_mmcm #(",
        "\t\t.CLKIN_PERIOD_NS (20.000),",
        f"\t\t.MULT_F          ({sol['mult_f']:.3f}),",
        f"\t\t.DIVCLK_DIVIDE   ({sol['divclk']}),",
        f"\t\t.CLK0_DIVIDE_F   ({divs[0]:.3f}),",
        f"\t\t.CLK1_DIVIDE     ({int(divs[1])}),",
        f"\t\t.CLK2_DIVIDE     ({int(divs[2])}),",
        f"\t\t.CLK3_DIVIDE     ({int(divs[3])}),",
        f"\t\t.CLK4_DIVIDE     ({int(divs[4])}),",
        f"\t\t.CLK5_DIVIDE     ({int(divs[5])}),",
        f"\t\t.CLK0_POST_DIV   ({int(pdivs[0])}),",
        f"\t\t.CLK1_POST_DIV   ({int(pdivs[1])}),",
        f"\t\t.CLK2_POST_DIV   ({int(pdivs[2])}),",
        f"\t\t.CLK3_POST_DIV   ({int(pdivs[3])}),",
        f"\t\t.CLK4_POST_DIV   ({int(pdivs[4])}),",
        f"\t\t.CLK5_POST_DIV   ({int(pdivs[5])})",
        "\t) u_mmcm (",
        "\t\t.refclk(refclk), .rst(rst), .outclk_0(outclk_0), .outclk_1(outclk_1),",
        "\t\t.outclk_2(outclk_2), .outclk_3(outclk_3), .outclk_4(outclk_4), .outclk_5(outclk_5), .locked(locked)",
        "\t);",
        "endmodule",
        "module pll2 (",
        "\tinput  wire        refclk,",
        "\tinput  wire        rst,",
        "\toutput wire        outclk_0,",
        "\toutput wire        outclk_1,",
        "\toutput wire        outclk_2,",
        "\toutput wire        outclk_3,",
        "\toutput wire        outclk_4,",
        "\toutput wire        outclk_5,",
        "\toutput wire        locked,",
        "\tinput  wire [63:0] reconfig_to_pll,",
        "\toutput wire [63:0] reconfig_from_pll",
        ");",
        "\tassign reconfig_from_pll = 64'd0;",
        "\tkv260_pll_mmcm #(",
        "\t\t.CLKIN_PERIOD_NS (20.000),",
        "\t\t.MULT_F          (29.000),",
        "\t\t.DIVCLK_DIVIDE   (1),",
        "\t\t.CLK0_DIVIDE_F   (27.000),",
        "\t\t.CLK1_DIVIDE     (27),",
        "\t\t.CLK2_DIVIDE     (27),",
        "\t\t.CLK3_DIVIDE     (27),",
        "\t\t.CLK4_DIVIDE     (27),",
        "\t\t.CLK5_DIVIDE     (27)",
        "\t) u_mmcm (",
        "\t\t.refclk(refclk), .rst(rst), .outclk_0(outclk_0), .outclk_1(outclk_1),",
        "\t\t.outclk_2(outclk_2), .outclk_3(outclk_3), .outclk_4(outclk_4), .outclk_5(outclk_5), .locked(locked)",
        "\t);",
        "endmodule",
        "module pll_cfg (",
        "\tinput wire mgmt_clk, input wire mgmt_reset, output wire mgmt_waitrequest,",
        "\tinput wire mgmt_read, input wire mgmt_write, output wire [31:0] mgmt_readdata,",
        "\tinput wire [5:0] mgmt_address, input wire [31:0] mgmt_writedata,",
        "\toutput wire [63:0] reconfig_to_pll, input wire [63:0] reconfig_from_pll",
        ");",
        "\tassign mgmt_waitrequest = 1'b0; assign mgmt_readdata = 32'd0; assign reconfig_to_pll = 64'd0;",
        "endmodule",
        "/* verilator lint_on UNUSEDSIGNAL */",
    ]
    open(out_path, "w").write("\n".join(lines) + "\n")

def find_emu_file(files, repo_dir):
    emu_re = re.compile(r"\bmodule\s+emu\b")
    for _, fp in files:
        if fp.endswith((".sv", ".v")):
            if emu_re.search(open(fp, "r", errors="ignore").read()):
                return fp
    for p in glob.glob(os.path.join(repo_dir, "*.sv")) + glob.glob(os.path.join(repo_dir, "*.v")):
        if emu_re.search(open(p, "r", errors="ignore").read()):
            return p
    raise FileNotFoundError(f"Could not find module emu in {repo_dir}")


def convert_altsyncram_defparam(txt):
    # Convert "altsyncram <inst> (...); defparam <inst>.p = v, ...;" -> "altsyncram #(.p(v), ...) <inst> (...);"
    def_re = re.compile(r"\bdefparam\s+([A-Za-z_][A-Za-z0-9_]*)\s*\.([\s\S]*?);", re.M)
    for m in list(def_re.finditer(txt)):
        inst = m.group(1)
        body = m.group(1) + "." + m.group(2)
        pairs = re.findall(rf"\b{re.escape(inst)}\.([A-Za-z_][A-Za-z0-9_]*)\s*=\s*([^,;]+)", body)
        if not pairs:
            continue
        param_str = "#(\n" + ",\n".join(f"\t.{k}({v.strip()})" for k, v in pairs) + "\n) "
        inst_re = re.compile(rf"(\b[A-Za-z_][A-Za-z0-9_]*\s+)({re.escape(inst)}\s*\()")
        if inst_re.search(txt):
            txt = inst_re.sub(lambda im: im.group(1) + param_str + im.group(2), txt, count=1)
            txt = txt.replace(m.group(0), "// [kv260] defparam converted to #() above", 1)
    return txt

def mif_to_mem(mif_path, mem_path):
    """Convert Altera .mif to Vivado $readmemh-compatible .mem (1 hex word per line)."""
    txt = open(mif_path, "r", errors="ignore").read()
    txt = re.sub(r"--[^\n]*", "", txt)
    txt = re.sub(r"%[^%]*%", "", txt)
    dm = re.search(r"\bDEPTH\s*=\s*(\d+)", txt, re.I)
    wm = re.search(r"\bWIDTH\s*=\s*(\d+)", txt, re.I)
    if not dm or not wm:
        return False
    depth, width = int(dm.group(1)), int(wm.group(1))
    ar_m = re.search(r"\bADDRESS_RADIX\s*=\s*(\w+)", txt, re.I)
    dr_m = re.search(r"\bDATA_RADIX\s*=\s*(\w+)", txt, re.I)
    rad_map = {"HEX": 16, "DEC": 10, "UNS": 10, "BIN": 2, "OCT": 8}
    a_rad = rad_map.get((ar_m.group(1).upper() if ar_m else "HEX"), 16)
    d_rad = rad_map.get((dr_m.group(1).upper() if dr_m else "HEX"), 16)
    bm = re.search(r"\bCONTENT\s+BEGIN\b([\s\S]*?)\bEND\s*;", txt, re.I)
    if not bm:
        return False
    mem = [0] * depth
    mask = (1 << width) - 1
    for stmt in bm.group(1).split(";"):
        stmt = stmt.strip()
        if not stmt or ":" not in stmt:
            continue
        lhs, rhs = stmt.split(":", 1)
        lhs, rhs = lhs.strip(), rhs.strip()
        vals = [int(tok, d_rad) & mask for tok in rhs.split() if tok]
        if not vals:
            continue
        rm = re.match(r"^\[\s*([0-9A-Fa-f]+)\s*\.\.\s*([0-9A-Fa-f]+)\s*\]$", lhs)
        if rm:
            lo, hi = int(rm.group(1), a_rad), int(rm.group(2), a_rad)
            for idx, addr in enumerate(range(lo, min(hi + 1, depth))):
                mem[addr] = vals[idx % len(vals)]
        else:
            base = int(lhs, a_rad)
            for off, val in enumerate(vals):
                if base + off < depth:
                    mem[base + off] = val
    hex_w = max(1, (width + 3) // 4)
    fmt = f"{{:0{hex_w}X}}\n"
    with open(mem_path, "w") as fh:
        for v in mem:
            fh.write(fmt.format(v))
    return True

def rewrite_mif_and_mem_refs(txt, src_file, repo_dir, out_src_dir, mem_files):
    """Convert .mif references to .mem in out_src_dir and stage $readmem files for Vivado."""
    changed = False
    search_roots = [os.path.dirname(src_file), repo_dir, os.path.join(repo_dir, "rtl")]
    def find_asset(rel_name):
        for root in search_roots:
            cand = os.path.normpath(os.path.join(root, rel_name))
            if os.path.isfile(cand):
                return cand
        # Fallback: search by basename under repo_dir (excluding sim/tb)
        bn = os.path.basename(rel_name)
        for root_d, _, fns in os.walk(repo_dir):
            if "/sim" in root_d or "/tb" in root_d:
                continue
            if bn in fns:
                return os.path.join(root_d, bn)
        return None
    # 1. Quartus (* ram_init_file = "foo.mif" *) reg [...] name[DEPTH];
    rif_re = re.compile(
        r'\(\*\s*ram_init_file\s*=\s*"([^"]+\.mif)"\s*\*\)\s*(reg\s+(?:\[[^\]]+\]\s*)?([A-Za-z_][A-Za-z0-9_]*)\s*\[[^\]]+\]\s*;)'
    )
    def _repl_rif(m):
        nonlocal changed
        mif_ref, decl, arr_name = m.group(1), m.group(2), m.group(3)
        mif_abs = find_asset(mif_ref)
        if not mif_abs:
            return m.group(0)
        mem_bn = os.path.splitext(os.path.basename(mif_abs))[0] + ".mem"
        mem_dst = os.path.join(out_src_dir, mem_bn)
        if not os.path.exists(mem_dst):
            if not mif_to_mem(mif_abs, mem_dst):
                return m.group(0)
        if mem_dst not in mem_files:
            mem_files.append(mem_dst)
        changed = True
        return f'{decl}\ninitial $readmemh("{mem_bn}", {arr_name});'
    txt = rif_re.sub(_repl_rif, txt)
    # 2. String literals ending in .mif (e.g. mem_init_file("kbd.mif"), INIT_FILE = "rtl/init/nvram_init.mif")
    for mm in list(re.finditer(r'"([^"\n]+\.mif)"', txt)):
        mif_ref = mm.group(1)
        mif_abs = find_asset(mif_ref)
        if not mif_abs:
            continue
        mem_bn = os.path.splitext(os.path.basename(mif_abs))[0] + ".mem"
        mem_dst = os.path.join(out_src_dir, mem_bn)
        if not os.path.exists(mem_dst):
            if not mif_to_mem(mif_abs, mem_dst):
                continue
        if mem_dst not in mem_files:
            mem_files.append(mem_dst)
        txt = txt.replace(f'"{mif_ref}"', f'"{mem_bn}"')
        changed = True
    # 3. Stage $readmemh / $readmemb .mem / .hex assets into out_src_dir and normalize relative paths
    for rm in list(re.finditer(r'\$readmem[hb]\s*\(\s*"([^"\n]+)"', txt)):
        ref = rm.group(1)
        if ref.endswith(".mem") and os.path.isfile(os.path.join(out_src_dir, ref)):
            ap = os.path.join(out_src_dir, ref)
            if ap not in mem_files:
                mem_files.append(ap)
            continue
        asset_abs = find_asset(ref)
        if not asset_abs:
            continue
        bn = os.path.basename(asset_abs)
        dst = os.path.join(out_src_dir, bn)
        if not os.path.exists(dst):
            shutil.copy2(asset_abs, dst)
        if dst not in mem_files:
            mem_files.append(dst)
        if ref != bn:
            txt = txt.replace(f'"{ref}"', f'"{bn}"')
            changed = True
    return txt, changed

def topo_sort_localparams(lp_lines):
    """Order localparam statements so dependencies come before dependents (e.g. atarist hps_ext.v)."""
    if len(lp_lines) <= 1:
        return lp_lines
    def _lp_names(line):
        nc = re.sub(r"//.*", "", line)
        m = re.match(r"^\s*localparam\s+(?:(?:integer|int|bit|logic|reg|signed|unsigned)\s+)*(?:\[[^\]]+\]\s*)*(.*);", nc)
        if not m:
            return set(), ""
        names = set()
        rhs_all = []
        for part in m.group(1).split(","):
            if "=" in part:
                lhs, rhs = part.split("=", 1)
                nm = re.search(r"([A-Za-z_][A-Za-z0-9_]*)\s*$", lhs.strip())
                if nm:
                    names.add(nm.group(1))
                rhs_all.append(rhs)
        return names, " ".join(rhs_all)
    items = [(ln, *_lp_names(ln)) for ln in lp_lines]
    all_names = set().union(*(ns for _, ns, _ in items)) if items else set()
    placed, remaining = [], list(items)
    placed_names = set()
    while remaining:
        progressed = False
        next_rem = []
        for ln, ns, rhs in remaining:
            deps = (set(re.findall(r"\b[A-Za-z_][A-Za-z0-9_]*\b", rhs)) & all_names) - ns
            if deps.issubset(placed_names):
                placed.append(ln)
                placed_names |= ns
                progressed = True
            else:
                next_rem.append((ln, ns, rhs))
        if not progressed:
            placed.extend(ln for ln, _, _ in next_rem)
            break
        remaining = next_rem
    return placed

def hoist_module_late_decls(body, promote_wires=True):
    """Hoist late localparam, reg/logic, and wire declarations used before declaration inside a module body."""
    proc_assigned = set()
    if promote_wires:
        for ln in body.splitlines():
            s = re.sub(r"//.*", "", ln).strip()
            if not s or s.startswith(("assign ", "wire ", "reg ", "logic ", "localparam ", "parameter ")):
                continue
            for am in re.finditer(r"(?:^|[;:\s])([A-Za-z_][A-Za-z0-9_]*)\s*(?:\[[^\]]+\]\s*)?(?:<=|=(?!=))", s):
                proc_assigned.add(am.group(1))
    hoisted_lp = []
    hoisted_reg = []
    hoisted_wire = []
    new_lines = []
    seen_text = ""
    lp_re = re.compile(r"^\s*localparam\b.*;\s*(?://.*)?$")
    reg_decl_re = re.compile(r"^\s*(?:reg|logic)\s+(?:signed\s+)?(?:\[[^\]]+\]\s*)?([A-Za-z_][A-Za-z0-9_]*(?:\s*(?:\[[^\]]+\]|=\s*[^,;]+))?(?:\s*,\s*[A-Za-z_][A-Za-z0-9_]*(?:\s*(?:\[[^\]]+\]|=\s*[^,;]+))?)*)\s*;\s*(?://.*)?$")
    wire_decl_re = re.compile(r"^(\s*)wire(\s+(?:signed\s+)?(?:\[[^\]]+\]\s*)?)([A-Za-z_][A-Za-z0-9_]*(?:\s*\[[^\]]+\])?(?:\s*,\s*[A-Za-z_][A-Za-z0-9_]*(?:\s*\[[^\]]+\])?)*)(\s*;\s*(?://.*)?)$")
    wire_init_re = re.compile(r"^(\s*)wire(\s+(?:signed\s+)?(?:\[[^\]]+\]\s*)?)([A-Za-z_][A-Za-z0-9_]*)\s*=\s*(.+?);\s*(?://.*)?$")
    blk_depth = 0
    gen_depth = 0
    fn_depth = 0
    ifdef_depth = 0
    brace_depth = 0
    changed = False
    for ln in body.splitlines():
        nc = re.sub(r"//.*", "", ln)
        nc = re.sub(r"/\*.*?\*/", "", nc)
        s_nc = nc.strip()
        if re.match(r"^`(?:ifdef|ifndef)\b", s_nc):
            ifdef_depth += 1
        elif re.match(r"^`endif\b", s_nc):
            ifdef_depth = max(0, ifdef_depth - 1)
        n_beg = len(re.findall(r"\bbegin\b", nc))
        n_end = len(re.findall(r"\bend\b", nc))
        n_gen_b = len(re.findall(r"\bgenerate\b", nc))
        n_gen_e = len(re.findall(r"\bendgenerate\b", nc))
        n_fn_b = len(re.findall(r"\b(?:function|task)\b", nc))
        n_fn_e = len(re.findall(r"\b(?:endfunction|endtask)\b", nc))
        n_lb = nc.count("{")
        n_rb = nc.count("}")
        at_top = (blk_depth == 0 and gen_depth == 0 and fn_depth == 0 and ifdef_depth == 0 and brace_depth == 0)
        wm = wire_decl_re.match(ln)
        if wm and promote_wires:
            wnames = [re.match(r"([A-Za-z_][A-Za-z0-9_]*)", w.strip()).group(1) for w in wm.group(3).split(",") if re.match(r"([A-Za-z_][A-Za-z0-9_]*)", w.strip())]
            if any(w in proc_assigned for w in wnames):
                ln = wm.group(1) + "logic" + wm.group(2) + wm.group(3) + wm.group(4)
                changed = True
                wm = None
        if at_top and lp_re.match(ln) and "`" not in nc:
            hoisted_lp.append(ln.strip())
            changed = True
            continue
        if at_top and "`" not in nc:
            rm = reg_decl_re.match(ln)
            if rm:
                rnames = [re.match(r"([A-Za-z_][A-Za-z0-9_]*)", p.strip()).group(1) for p in rm.group(1).split(",") if re.match(r"([A-Za-z_][A-Za-z0-9_]*)", p.strip())]
                if any(re.search(r"\b" + re.escape(rn) + r"\b", seen_text) for rn in rnames):
                    hoisted_reg.append(ln.strip())
                    changed = True
                    continue
            if wm:
                wnames = [re.match(r"([A-Za-z_][A-Za-z0-9_]*)", w.strip()).group(1) for w in wm.group(3).split(",") if re.match(r"([A-Za-z_][A-Za-z0-9_]*)", w.strip())]
                if any(re.search(r"\b" + re.escape(wn) + r"\b", seen_text) for wn in wnames):
                    hoisted_wire.append(ln.strip())
                    changed = True
                    continue
            wim = wire_init_re.match(ln)
            if wim:
                wn = wim.group(3)
                if re.search(r"\b" + re.escape(wn) + r"\b", seen_text):
                    hoisted_wire.append(f"wire{wim.group(2)}{wn};")
                    ln = f"{wim.group(1)}assign {wn} = {wim.group(4)};"
                    changed = True
        new_lines.append(ln)
        seen_text += "\n" + nc
        blk_depth = max(0, blk_depth + n_beg - n_end)
        gen_depth = max(0, gen_depth + n_gen_b - n_gen_e)
        fn_depth = max(0, fn_depth + n_fn_b - n_fn_e)
        brace_depth = max(0, brace_depth + n_lb - n_rb)
    hoisted_lp = topo_sort_localparams(hoisted_lp)
    hoisted = hoisted_lp + hoisted_reg + hoisted_wire
    if not hoisted and not changed:
        return body, False
    # Insert hoisted decls after any top-level parameter declarations so widths/values resolve
    insert_at = 0
    for idx_l, ln in enumerate(new_lines):
        s_l = re.sub(r"//.*", "", ln).strip()
        if re.match(r"^parameter\b", s_l):
            insert_at = idx_l + 1
        elif s_l and not s_l.startswith(("`", "import ", "//", "/*")):
            if idx_l > 40:
                break
    if hoisted:
        hdr_lines = ["// Auto-hoisted late localparam/reg/wire decls for Vivado SV"] + hoisted
        new_lines = new_lines[:insert_at] + hdr_lines + new_lines[insert_at:]
    return "\n".join(new_lines), True

def patch_emu_and_build_adapter(emu_path, repo_dir, core_id, out_dir, mem_files=None):
    if mem_files is None:
        mem_files = []
    bt = "`"
    txt = read_hdl_text(emu_path)
    inc_m = re.search(bt + r'include\s+"([^"]*emu_ports\.vh)"', txt)
    if inc_m:
        vh_path = os.path.join(repo_dir, inc_m.group(1))
        if not os.path.exists(vh_path):
            vh_path = os.path.join(repo_dir, "sys", "emu_ports.vh")
        if os.path.exists(vh_path):
            txt = txt[:inc_m.start()] + open(vh_path, "r", errors="ignore").read() + txt[inc_m.end():]
    txt = txt.replace(bt + 'include "build_id.v"', bt + 'define BUILD_DATE "261225"')
    txt = convert_altsyncram_defparam(txt)
    # nes: inject import regs_savestates in emu BEFORE mod_m search so offsets stay valid
    if ("SSREG_INDEX_" in txt and "package regs_savestates" not in txt
            and "import regs_savestates" not in txt):
        txt = re.sub(r"^(\s*module\s+emu\b)", r"import regs_savestates::*;\n\1", txt, count=1, flags=re.M)
    mod_m = re.search(r"(module\s+emu\s*\()([^;]+)(\);)", txt, re.S)
    if not mod_m:
        raise RuntimeError(f"Could not parse module emu header in {emu_path}")
    port_body = mod_m.group(2)
    clean = re.sub(r"//.*", "", port_body)
    clean = re.sub(r"/\*.*?\*/", "", clean, flags=re.S)
    port_names, port_widths = set(), {}
    for item in clean.split(","):
        item = item.strip()
        if not item:
            continue
        wm = re.search(r"\[\s*(\d+)\s*:\s*0\s*\]", item)
        nm = re.search(r"([A-Za-z_][A-Za-z0-9_]*)\s*$", item)
        if nm:
            port_names.add(nm.group(1))
            port_widths[nm.group(1)] = int(wm.group(1)) + 1 if wm else 1
    # Promote output [6:0] USER_OUT (and similar procedurally-assigned emu outputs) to output logic
    port_body_fixed = re.sub(r"(\boutput\s+)(?!reg\b|logic\b|wire\b)((?:signed\s+)?(?:\[[^\]]+\]\s*)?)(USER_OUT|LED_USER|LED_DISK|LED_POWER|VIDEO_ARX|VIDEO_ARY|AUDIO_L|AUDIO_R|VGA_DISABLE)\b", r"\1logic \2\3", port_body)
    injected = (port_body_fixed.rstrip()
        + "\n\t, input  kv260_hps_pkg::kv260_hps_to_core_t kv260_hps_in"
        + "\n\t, output kv260_hps_pkg::kv260_core_to_hps_t kv260_hps_out\n")
    patched = txt[:mod_m.start(2)] + injected + txt[mod_m.end(2):]
    hps_inst_re = re.compile(r"(\bhps_io\b\s*(?:#\s*\([^;]*?\))?\s+[A-Za-z_][A-Za-z0-9_]*\s*\()", re.S)
    patched, n_sub = hps_inst_re.subn(r"\1\n\t.kv260_hps_in(kv260_hps_in),\n\t.kv260_hps_out(kv260_hps_out),\n", patched, count=1)
    # spaceinvaders: arcade_video/screen_rotate .* requires rotate_ccw/no_rotate/flip nets declared in emu scope
    if ("arcade_video" in patched or "screen_rotate" in patched) and ".*" in patched:
        _decls = []
        for _sig in ("rotate_ccw", "no_rotate", "flip"):
            if not re.search(rf"\b(?:wire|reg|logic|input|output)\b[^;\n]*\b{_sig}\b", patched):
                _decls.append(f"wire {_sig} = 1'b0;")
        if _decls:
            patched = re.sub(r"^([ \t]*(?:arcade_video|screen_rotate)\b)", "\n".join(_decls) + "\n\\1", patched, count=1, flags=re.M)
    # Hoist Quartus-style late localparam/reg/wire declarations & promote procedurally-assigned wires to logic
    body_start = mod_m.end(3) + (len(injected) - len(port_body))
    em_end = re.search(r"\bendmodule\b", patched[body_start:])
    body_end = (body_start + em_end.start()) if em_end else len(patched)
    body = patched[body_start:body_end]
    new_body, _hoist_ch = hoist_module_late_decls(body, promote_wires=True)
    if _hoist_ch:
        patched = patched[:body_start] + "\n" + new_body + "\n" + patched[body_end:]
    # amiga: avoid 46-bit concat on inout [48:0] HPS_BUS
    if ".HPS_BUS({HPS_BUS[45:42],ce_pix,HPS_BUS[40:0]})" in patched:
        patched = patched.replace(".HPS_BUS({HPS_BUS[45:42],ce_pix,HPS_BUS[40:0]})", ".HPS_BUS(HPS_BUS)")
    # tg16: route HuCard ROM + 2MB CD RAM + 2MB Arcade Card RAM via 32MB HP0 DDR4 (avoids 1MB SDRAM URAM aliasing at 0x400000)
    if core_id == "tg16" and "use_sdr <= LITE ? ~status[6] : |sdram_sz[14:0];" in patched:
        patched = patched.replace(
            "use_sdr <= LITE ? ~status[6] : |sdram_sz[14:0];",
            "use_sdr <= 1'b0; // [kv260] force HP0 32MB DDRAM for full HuCard + CD/Arcade Card RAM",
            1,
        )
    # ao486: strip floating SDRAM 'Z tie-off when GUS/system drives SDRAM_*
    if "assign {SDRAM_A, SDRAM_BA, SDRAM_DQ, SDRAM_CLK, SDRAM_CKE, SDRAM_DQML, SDRAM_DQMH, SDRAM_nWE, SDRAM_nCAS, SDRAM_nRAS, SDRAM_nCS} = 'Z;" in patched and ".SDRAM_DQ" in patched:
        patched = patched.replace(
            "assign {SDRAM_A, SDRAM_BA, SDRAM_DQ, SDRAM_CLK, SDRAM_CKE, SDRAM_DQML, SDRAM_DQMH, SDRAM_nWE, SDRAM_nCAS, SDRAM_nRAS, SDRAM_nCS} = 'Z;",
            "// [kv260] removed 'Z tie-off: SDRAM_* driven by GUS/system"
        )
    # Promote any procedurally-assigned emu output ports (e.g., c64 UART_TXD/RTS/DTR) from implicit wire to output logic
    patched, _ = patch_upstream_sv(patched, False)
    patched, _ = rewrite_mif_and_mem_refs(patched, emu_path, repo_dir, out_dir, mem_files)
    # bbcmicro: procedural assignment to wire arrays sd_buff_din/sd_lba -> reg + continuous assign
    if "sd_buff_din[1] <= fd_sd_buff_din;" in patched and "fd_sd_buff_din_r" not in patched:
        patched = re.sub(
            r"always\s*@\(posedge\s+clk_32/\*clk_sys\*/\)\s*begin.*?end",
            "reg [31:0] fd_sd_lba_r; reg [7:0] fd_sd_buff_din_r;\nalways @(posedge clk_32) begin\n\tfd_sd_buff_din_r <= fd_sd_buff_din;\n\tfd_sd_lba_r <= fd_sd_lba;\nend\nassign sd_buff_din[1] = fd_sd_buff_din_r;\nassign sd_lba[1] = fd_sd_lba_r;\nassign sd_buff_din[2] = fd_sd_buff_din_r;\nassign sd_lba[2] = fd_sd_lba_r;",
            patched, count=1, flags=re.S
        )
    # atari7800 lfsr: replace unclocked lcell ring oscillator with constant seed (avoids Vivado LUTLP-1 DRC)
    if "lcell lc0(~(rnd[N - 1]" in patched:
        patched = re.sub(
            r"module\s+lfsr\s*\(\s*output\s*\[N-1:0\]\s*rnd\s*\);.*?endmodule",
            "module lfsr #(parameter N = 63) (output [N-1:0] rnd);\nassign rnd = 0;\nendmodule",
            patched, count=1, flags=re.S
        )
    emu_out = os.path.join(out_dir, "emu_patched.sv")
    open(emu_out, "w").write("`default_nettype wire\n" + patched)
    has_ddram = "DDRAM_CLK" in port_names
    has_sdram_phy = ("SDRAM_A" in port_names and "SDRAM_DQ" in port_names)
    hps_w = port_widths.get("HPS_BUS", 49)
    arx_w = port_widths.get("VIDEO_ARX", 13)
    ary_w = port_widths.get("VIDEO_ARY", 13)
    sig = sum(ord(c) * (i + 1) for i, c in enumerate(core_id)) & 0xFFFF
    conns = [
        "\t\t.CLK_50M(CLK_50M)", "\t\t.RESET(RESET)", "\t\t.HPS_BUS(emu_hps_bus)",
        "\t\t.kv260_hps_in(kv260_hps_in)", "\t\t.kv260_hps_out(kv260_hps_out)",
    ]
    if "CLK_VIDEO" in port_names: conns.append("\t\t.CLK_VIDEO(CLK_VIDEO)")
    elif "VGA_CLK" in port_names: conns.append("\t\t.VGA_CLK(CLK_VIDEO)")
    if "CE_PIXEL" in port_names: conns.append("\t\t.CE_PIXEL(CE_PIXEL)")
    elif "VGA_CE" in port_names: conns.append("\t\t.VGA_CE(CE_PIXEL)")
    if "VIDEO_ARX" in port_names: conns.append("\t\t.VIDEO_ARX(emu_arx)")
    if "VIDEO_ARY" in port_names: conns.append("\t\t.VIDEO_ARY(emu_ary)")
    for p in ("VGA_R", "VGA_G", "VGA_B", "VGA_HS", "VGA_VS", "VGA_DE", "AUDIO_L", "AUDIO_R"):
        if p in port_names: conns.append(f"\t\t.{p}({p})")
    if has_ddram:
        for p in ("DDRAM_CLK","DDRAM_BUSY","DDRAM_BURSTCNT","DDRAM_ADDR","DDRAM_DOUT","DDRAM_DOUT_READY","DDRAM_RD","DDRAM_DIN","DDRAM_BE","DDRAM_WE"):
            if p in port_names: conns.append(f"\t\t.{p}({p})")
    if has_sdram_phy:
        for p, sn in [("SDRAM_CLK","phy_sdram_clk"),("SDRAM_CKE","phy_sdram_cke"),("SDRAM_A","phy_sdram_a"),("SDRAM_BA","phy_sdram_ba"),("SDRAM_DQ","phy_sdram_dq"),("SDRAM_DQML","phy_sdram_dqml"),("SDRAM_DQMH","phy_sdram_dqmh"),("SDRAM_nCS","phy_sdram_ncs"),("SDRAM_nCAS","phy_sdram_ncas"),("SDRAM_nRAS","phy_sdram_nras"),("SDRAM_nWE","phy_sdram_nwe")]:
            if p in port_names: conns.append(f"\t\t.{p}({sn})")
    for opt_in, val in [("UART_RXD","1'b1"),("UART_CTS","1'b0"),("UART_DSR","1'b0"),("OSD_STATUS","1'b0"),("USER_IN","7'd0"),("CLK_AUDIO","CLK_50M"),("AUDIO_IN","1'b0"),("TAPE_IN","1'b0"),("ADC_BUS","emu_adc_bus"),("SD_MISO","1'b1"),("SD_CD","1'b1")]:
        if opt_in in port_names: conns.append(f"\t\t.{opt_in}({val})")
    if has_sdram_phy:
        sdram_aw = 12 if core_id == "tg16" else 19
        sdram_block = f"""
	wire phy_sdram_clk, phy_sdram_cke, phy_sdram_ncs, phy_sdram_nras, phy_sdram_ncas, phy_sdram_nwe, phy_sdram_dqml, phy_sdram_dqmh;
	wire [1:0] phy_sdram_ba; wire [12:0] phy_sdram_a; wire [15:0] phy_sdram_dq; wire [15:0] phy_dq_out; wire phy_dq_oe;
	assign phy_sdram_dq = phy_dq_oe ? phy_dq_out : 16'hZZZZ;
	kv260_sdram_phy_bridge #(.MEM_AW({sdram_aw})) u_sdram_phy (
		.clk(phy_sdram_clk), .rst(RESET), .sdram_cke(phy_sdram_cke), .sdram_ncs(phy_sdram_ncs),
		.sdram_nras(phy_sdram_nras), .sdram_ncas(phy_sdram_ncas), .sdram_nwe(phy_sdram_nwe),
		.sdram_ba(phy_sdram_ba), .sdram_a(phy_sdram_a), .sdram_dqml(phy_sdram_dqml), .sdram_dqmh(phy_sdram_dqmh),
		.sdram_dq_in(phy_sdram_dq), .sdram_dq_out(phy_dq_out), .sdram_dq_oe(phy_dq_oe),
		.br_addr(SDRAM_ADDR), .br_din(SDRAM_DIN), .br_dout(SDRAM_DOUT), .br_rd(SDRAM_RD),
		.br_wr(SDRAM_WR), .br_ds(SDRAM_DS), .br_ready(SDRAM_READY), .br_ack(SDRAM_ACK)
	);"""
    else:
        sdram_block = "\tassign SDRAM_ADDR = 26'd0; assign SDRAM_DIN = 16'd0; assign SDRAM_RD = 1'b0; assign SDRAM_WR = 1'b0; assign SDRAM_DS = 2'b00;"
    ddram_tie = "" if has_ddram else "\tassign DDRAM_CLK = CLK_50M; assign DDRAM_BURSTCNT = 8'd0; assign DDRAM_ADDR = 29'd0; assign DDRAM_RD = 1'b0; assign DDRAM_DIN = 64'd0; assign DDRAM_BE = 8'd0; assign DDRAM_WE = 1'b0;"
    arx_assign = f"assign VIDEO_ARX = {{{13-arx_w}'d0, emu_arx}};" if ("VIDEO_ARX" in port_names and arx_w < 13) else ("assign VIDEO_ARX = emu_arx[12:0];" if "VIDEO_ARX" in port_names else "assign VIDEO_ARX = 13'd4;")
    ary_assign = f"assign VIDEO_ARY = {{{13-ary_w}'d0, emu_ary}};" if ("VIDEO_ARY" in port_names and ary_w < 13) else ("assign VIDEO_ARY = emu_ary[12:0];" if "VIDEO_ARY" in port_names else "assign VIDEO_ARY = 13'd3;")
    adapter_sv = f"""{bt}timescale 1ns / 1ps
// Auto-generated KV260 emu adapter for MiSTer core: {core_id}
/* verilator lint_off UNUSEDSIGNAL */
module kv260_core_emu_adapter (
	input wire CLK_50M, input wire RESET, inout wire [48:0] HPS_BUS,
	input kv260_hps_pkg::kv260_hps_to_core_t kv260_hps_in,
	output kv260_hps_pkg::kv260_core_to_hps_t kv260_hps_out,
	output wire CLK_VIDEO, output wire CE_PIXEL,
	output wire [12:0] VIDEO_ARX, output wire [12:0] VIDEO_ARY,
	output wire [7:0] VGA_R, output wire [7:0] VGA_G, output wire [7:0] VGA_B,
	output wire VGA_HS, output wire VGA_VS, output wire VGA_DE, output wire [1:0] VIDEO_ROTATE,
	output wire signed [15:0] AUDIO_L, output wire signed [15:0] AUDIO_R,
	output wire DDRAM_CLK, input wire DDRAM_BUSY, output wire [7:0] DDRAM_BURSTCNT,
	output wire [28:0] DDRAM_ADDR, input wire [63:0] DDRAM_DOUT, input wire DDRAM_DOUT_READY,
	output wire DDRAM_RD, output wire [63:0] DDRAM_DIN, output wire [7:0] DDRAM_BE, output wire DDRAM_WE,
	output wire [25:0] SDRAM_ADDR, output wire [15:0] SDRAM_DIN, input wire [15:0] SDRAM_DOUT,
	output wire SDRAM_RD, output wire SDRAM_WR, output wire [1:0] SDRAM_DS,
	input wire SDRAM_READY, input wire SDRAM_ACK, output wire [31:0] DIAG_OUT
);
	wire [{hps_w-1}:0] emu_hps_bus = HPS_BUS[{hps_w-1}:0];
	wire [3:0] emu_adc_bus = 4'd0;
	wire [{arx_w-1}:0] emu_arx; wire [{ary_w-1}:0] emu_ary;
	{arx_assign}
	{ary_assign}
	assign VIDEO_ROTATE = 2'b00;
	assign DIAG_OUT = 32'hA55A_{sig:04X};
{ddram_tie}
{sdram_block}
	emu u_core_emu (
{",\n".join(conns)}
	);
endmodule
/* verilator lint_on UNUSEDSIGNAL */
"""
    adapter_out = os.path.join(out_dir, "kv260_core_emu_adapter.sv")
    open(adapter_out, "w").write(adapter_sv)
    return emu_out, adapter_out, n_sub

def generate_vivado_tcl(core_id, dirtfox_dir, build_dir, out_src_dir, rtl_files, inc_dirs, macros, jobs, mem_files=None):
    if mem_files is None:
        mem_files = []
    proj_name = f"mister_{core_id}_kv260"
    kv_rtl = [
        f"{dirtfox_dir}/rtl/kv260_clk_rst.sv",
        f"{dirtfox_dir}/rtl/kv260_hps_io.sv",
        f"{dirtfox_dir}/rtl/kv260_ddram_axi.sv",
        f"{dirtfox_dir}/rtl/kv260_sdram_bridge.sv",
        f"{dirtfox_dir}/rtl/kv260_ascal.sv",
        f"{dirtfox_dir}/rtl/kv260_gamma_lut.sv",
        f"{dirtfox_dir}/rtl/kv260_crt_filter.sv",
        f"{dirtfox_dir}/rtl/kv260_osd_overlay.sv",
        f"{dirtfox_dir}/rtl/kv260_audio_lpf.sv",
        f"{dirtfox_dir}/rtl/kv260_sys/altera_mf_components.vhd",
        f"{dirtfox_dir}/rtl/kv260_sys/mister_compat_shims.sv",
        f"{dirtfox_dir}/rtl/kv260_sys/kv260_mister_bridge.sv",
        f"{out_src_dir}/pll.sv",
        f"{out_src_dir}/emu_patched.sv",
        f"{out_src_dir}/kv260_core_emu_adapter.sv",
        f"{dirtfox_dir}/rtl/kv260_sys/kv260_mister_sys_top.sv",
        f"{dirtfox_dir}/rtl/kv260_sys/kv260_template_bd_top.sv",
        f"{dirtfox_dir}/rtl/kv260_sys/kv260_template_bd_wrapper.v",
    ]
    # Auto-add local include files recursively (fixes apple2, ao486 autogen/defines.v, atarist HD63701_defs.i, bbcmicro gen_flag_v3.v)
    extra_vh = []
    include_only_paths = []
    seen_all = set(os.path.abspath(f[1] if isinstance(f, tuple) else f) for f in rtl_files)
    worklist = list(rtl_files) + [("SYSTEMVERILOG", f"{out_src_dir}/emu_patched.sv")]
    scanned_inc = set()
    while worklist:
        item = worklist.pop(0)
        f = item[1] if isinstance(item, tuple) else item
        if f in scanned_inc:
            continue
        scanned_inc.add(f)
        if f.endswith(('.v', '.sv', '.vh', '.svh', '.inc', '.i')) and os.path.exists(f):
            try:
                ft = open(f, errors='ignore').read()
            except Exception:
                continue
            for im in re.finditer(r'`include\s+"([^"]+\.(?:vh|v|svh|sv|inc|i))"', ft):
                inc_name = im.group(1)
                cands = [os.path.join(os.path.dirname(f), inc_name)] + [os.path.join(d, inc_name) for d in inc_dirs]
                for cp in cands:
                    ap = os.path.abspath(cp)
                    if os.path.exists(ap) and ap not in seen_all:
                        seen_all.add(ap)
                        new_item = ('VERILOG_HEADER', ap) if isinstance(item, tuple) else ap
                        extra_vh.append(new_item)
                        include_only_paths.append(ap)
                        worklist.append(new_item)
                        break
    # Auto-add sys/sd_card.sv if core instantiates sd_card (fixes zxspectrum)
    _emu_p = os.path.join(out_src_dir, "emu_patched.sv")
    if os.path.exists(_emu_p) and re.search(r"\bsd_card\b", open(_emu_p, errors="ignore").read()):
        for _d in inc_dirs:
            _sdc = os.path.abspath(os.path.join(_d, "sys", "sd_card.sv"))
            if os.path.exists(_sdc) and _sdc not in seen_all:
                seen_all.add(_sdc)
                extra_vh.append(("SYSTEMVERILOG", _sdc))
                break
    rtl_files = extra_vh + list(rtl_files)
    # Mark any .v/.sv file without a module/package/interface/primitive decl as Verilog Header (fixes ao486 autogen/*.v, defines.v)
    include_only_set = set(os.path.abspath(p) for p in include_only_paths)
    for kind, fp in rtl_files:
        ap = os.path.abspath(fp)
        if ap in include_only_set:
            continue
        if fp.endswith((".v", ".sv", ".vh", ".svh", ".inc", ".i")) and os.path.exists(fp):
            ft_nc = re.sub(r"//.*", "", open(fp, "r", errors="ignore").read())
            ft_nc = re.sub(r"/\*.*?\*/", "", ft_nc, flags=re.S)
            if not re.search(r"\b(?:module|macromodule|package|interface|primitive)\b", ft_nc):
                include_only_paths.append(ap)
                include_only_set.add(ap)
    # Extract file-scope typedef enum/struct and file-scope parameter blocks preceding module/interface/package into kv260_unit_pkg.sv
    # (fixes atari7800, msx package.sv $unit enums & msx_config.sv CONF_STR_*, atarist stBlitter.sv blt_clks struct)
    unit_typedefs = []
    td_re = re.compile(r'((?:typedef\s+(?:enum|struct(?:\s+packed)?)\b[\s\S]*?\}\s*[A-Za-z_][A-Za-z0-9_]*\s*;)|(?:^\s*parameter\s+[A-Za-z_][A-Za-z0-9_]*\s*=\s*(?:[^";]|"[^"]*")*;))', re.M)
    top_decl_re = re.compile(r"^\s*(?:module|interface|package)\s+", re.M)
    new_rtl_files = []
    for kind, fp in rtl_files:
        if fp.endswith(".sv") and os.path.abspath(fp) not in include_only_set:
            with open(fp, "r", errors="ignore") as f:
                svt = f.read()
            tm = top_decl_re.search(svt)
            if tm and tm.start() > 0:
                head = svt[:tm.start()]
                tds = list(td_re.finditer(head))
                if tds:
                    for td in tds:
                        item_s = td.group(1).strip()
                        if item_s.startswith("parameter "):
                            item_s = "localparam " + item_s[len("parameter "):]
                        unit_typedefs.append(item_s)
                    new_head = td_re.sub("// [kv260] moved to kv260_unit_pkg", head)
                    rest = svt[tm.start():]
                    if "package MSX;" in rest and "import kv260_unit_pkg::*;" not in rest:
                        rest = rest.replace("package MSX;", "package MSX;\n    import kv260_unit_pkg::*;", 1)
                    pf = os.path.join(out_src_dir, f"td_{os.path.basename(fp)}")
                    with open(pf, "w") as f:
                        f.write(new_head + rest)
                    new_rtl_files.append((kind, pf))
                    continue
        new_rtl_files.append((kind, fp))
    rtl_files = new_rtl_files
    unit_pkg_files = []
    if unit_typedefs:
        dedup_td, seen_td = [], set()
        for td_s in unit_typedefs:
            nm = re.search(r"\}\s*([A-Za-z_][A-Za-z0-9_]*)\s*;", td_s) or re.match(r"localparam\s+([A-Za-z_][A-Za-z0-9_]*)\b", td_s)
            key = nm.group(1) if nm else td_s
            if key not in seen_td:
                seen_td.add(key)
                dedup_td.append(td_s)
        pkg_path = os.path.join(out_src_dir, "kv260_unit_pkg.sv")
        with open(pkg_path, "w") as f:
            f.write("package kv260_unit_pkg;\n" + "\n".join(dedup_td) + "\nendpackage\n")
        unit_pkg_files = [pkg_path]
        # Import kv260_unit_pkg in emu_patched.sv and all non-package .sv files
        if os.path.exists(_emu_p):
            et = open(_emu_p, "r", errors="ignore").read()
            if "import kv260_unit_pkg::*;" not in et:
                et = re.sub(r"^([ \t]*module\s+emu\b)", "import kv260_unit_pkg::*;\n\\1", et, count=1, flags=re.M)
                open(_emu_p, "w").write(et)
        inc_rtl = []
        for idx_f, (kind, fp) in enumerate(rtl_files):
            if fp.endswith(".sv") and os.path.abspath(fp) not in include_only_set:
                svt = open(fp, "r", errors="ignore").read()
                if "import kv260_unit_pkg::*;" not in svt:
                    # Inject before first module or interface (not before standalone package files)
                    svt2, n_imp = re.subn(r"^([ \t]*(?:module|interface)\b)", "import kv260_unit_pkg::*;\n\\1", svt, count=1, flags=re.M)
                    if n_imp > 0:
                        pf = os.path.join(out_src_dir, f"tdi{idx_f}_{os.path.basename(fp)}")
                        open(pf, "w").write(svt2)
                        inc_rtl.append((kind, pf))
                        continue
            inc_rtl.append((kind, fp))
        rtl_files = inc_rtl

    # Put kv260_unit_pkg.sv before emu_patched.sv so package imports resolve in compile order
    emu_idx = next((i for i, p in enumerate(kv_rtl) if p.endswith("emu_patched.sv")), len(kv_rtl))
    all_files = kv_rtl[:emu_idx] + unit_pkg_files + kv_rtl[emu_idx:] + [fp for _, fp in rtl_files] + list(mem_files)
    files_tcl = " \\\n  ".join([f'"{p}"' for p in all_files])
    vh_tcl = "\n".join([f'catch {{ set_property file_type {{Verilog Header}} [get_files -quiet "{p}"] }}' for p in include_only_paths])
    inc_tcl = " ".join([f'"{d}"' for d in ([out_src_dir] + inc_dirs)])
    macro_list = [m for m in macros if m and ("=" in m or m.isidentifier())]
    macro_tcl = f"set_property verilog_define [list {' '.join(macro_list)}] [current_fileset]" if macro_list else ""
    tcl = f"""# Auto-generated Vivado 2024.1 KV260 Bitstream Build for MiSTer core: {core_id}
set proj_name "{proj_name}"
set build_dir "{build_dir}"
set part_name "xck26-sfvc784-2LV-c"
file mkdir $build_dir
create_project -force $proj_name $build_dir -part $part_name
catch {{ set_property board_part xilinx.com:kv260_som:part0:1.4 [current_project] }}
set_param general.maxThreads {jobs}
set rtl_files [list \\
  {files_tcl} \\
]
add_files -norecurse $rtl_files
{vh_tcl}
foreach f [get_files -filter {{FILE_TYPE == Verilog && NAME !~ *bd_wrapper.v}}] {{
  set fh [open $f r]; set ftxt [read $fh]; close $fh
  regsub -all -line {{//.*$}} $ftxt "" ftxt_nc
  if {{ ![regexp {{\\mdo\\M}} $ftxt_nc] }} {{
    set_property file_type SystemVerilog $f
  }}
}}
catch {{ set_property library altera_mf [get_files *altera_mf_components.vhd] }}
catch {{ set_property file_type {{VHDL 2008}} [get_files -quiet *bram.vhd] }}
catch {{ set_property file_type {{Memory Initialization Files}} [get_files -quiet *.hex] }}
set_property include_dirs [list {inc_tcl}] [current_fileset]
{macro_tcl}
add_files -fileset constrs_1 -norecurse "{dirtfox_dir}/vivado/kv260_template.xdc"
{("set_property file_type {VHDL 2008} [get_files -filter {FILE_TYPE == VHDL}]\n" if core_id == "psx" else "")}update_compile_order -fileset sources_1
create_bd_design "{proj_name}_bd"
set ps [create_bd_cell -type ip -vlnv xilinx.com:ip:zynq_ultra_ps_e:* zynq_ps]
catch {{ apply_bd_automation -rule xilinx.com:bd_rule:zynq_ultra_ps_e -config {{apply_board_preset "1"}} $ps }}
set_property -dict [list \\
  CONFIG.PSU__DDRC__CWL {{12}} CONFIG.PSU__FPGA_PL0_ENABLE {{1}} CONFIG.PSU__CRL_APB__PL0_REF_CTRL__FREQMHZ {{100}} \\
  CONFIG.PSU__FPGA_PL1_ENABLE {{1}} CONFIG.PSU__CRL_APB__PL1_REF_CTRL__FREQMHZ {{100}} \\
  CONFIG.PSU__USE__M_AXI_GP0 {{0}} CONFIG.PSU__USE__M_AXI_GP1 {{0}} CONFIG.PSU__USE__M_AXI_GP2 {{1}} \\
  CONFIG.PSU__USE__S_AXI_GP2 {{1}} CONFIG.PSU__USE__S_AXI_GP3 {{1}} CONFIG.PSU__USE__S_AXI_GP4 {{0}} CONFIG.PSU__USE__S_AXI_GP5 {{0}} \\
  CONFIG.PSU__SAXIGP2__DATA_WIDTH {{64}} CONFIG.PSU__SAXIGP3__DATA_WIDTH {{64}} \\
  CONFIG.PSU__DISPLAYPORT__PERIPHERAL__ENABLE {{1}} CONFIG.PSU__USE__VIDEO {{1}} CONFIG.PSU__USE__AUDIO {{1}} ] $ps
set tmpl [create_bd_cell -type module -reference kv260_template_bd_wrapper template_0]
set rst_ps [create_bd_cell -type ip -vlnv xilinx.com:ip:proc_sys_reset:* rst_ps_100m]
connect_bd_net [get_bd_pins zynq_ps/pl_clk0] [get_bd_pins rst_ps_100m/slowest_sync_clk]
connect_bd_net [get_bd_pins zynq_ps/pl_resetn0] [get_bd_pins rst_ps_100m/ext_reset_in]
connect_bd_net [get_bd_pins zynq_ps/pl_clk0] [get_bd_pins template_0/pl_clk0] [get_bd_pins zynq_ps/maxihpm0_lpd_aclk] [get_bd_pins zynq_ps/saxihp0_fpd_aclk] [get_bd_pins zynq_ps/saxihp1_fpd_aclk]
connect_bd_net [get_bd_pins zynq_ps/pl_clk1] [get_bd_pins template_0/pl_clk1]
connect_bd_net [get_bd_pins template_0/clk_dp_out] [get_bd_pins zynq_ps/dp_video_in_clk]
connect_bd_net [get_bd_pins zynq_ps/pl_resetn0] [get_bd_pins template_0/pl_resetn]
connect_bd_net [get_bd_pins template_0/dp_live_video_in_pixel1] [get_bd_pins zynq_ps/dp_live_video_in_pixel1]
connect_bd_net [get_bd_pins template_0/dp_live_video_in_hsync] [get_bd_pins zynq_ps/dp_live_video_in_hsync]
connect_bd_net [get_bd_pins template_0/dp_live_video_in_vsync] [get_bd_pins zynq_ps/dp_live_video_in_vsync]
connect_bd_net [get_bd_pins template_0/dp_live_video_in_de] [get_bd_pins zynq_ps/dp_live_video_in_de]
connect_bd_net [get_bd_pins template_0/clk_aud_out] [get_bd_pins zynq_ps/dp_s_axis_audio_clk]
connect_bd_intf_net [get_bd_intf_pins template_0/dp_audio] [get_bd_intf_pins zynq_ps/S_AXIS_AUDIO]
set sc_ctrl [create_bd_cell -type ip -vlnv xilinx.com:ip:smartconnect:* sc_ctrl]
set_property -dict [list CONFIG.NUM_SI {{1}} CONFIG.NUM_MI {{1}} CONFIG.NUM_CLKS {{2}}] $sc_ctrl
connect_bd_net [get_bd_pins zynq_ps/pl_clk0] [get_bd_pins sc_ctrl/aclk]
connect_bd_net [get_bd_pins template_0/clk_sys_out] [get_bd_pins sc_ctrl/aclk1]
connect_bd_net [get_bd_pins rst_ps_100m/peripheral_aresetn] [get_bd_pins sc_ctrl/aresetn]
connect_bd_intf_net [get_bd_intf_pins zynq_ps/M_AXI_HPM0_LPD] [get_bd_intf_pins sc_ctrl/S00_AXI]
connect_bd_intf_net [get_bd_intf_pins sc_ctrl/M00_AXI] [get_bd_intf_pins template_0/s_axi]
set sc_ddram [create_bd_cell -type ip -vlnv xilinx.com:ip:smartconnect:* sc_ddram]
set_property -dict [list CONFIG.NUM_SI {{1}} CONFIG.NUM_MI {{1}} CONFIG.NUM_CLKS {{2}}] $sc_ddram
connect_bd_net [get_bd_pins zynq_ps/pl_clk0] [get_bd_pins sc_ddram/aclk]
connect_bd_net [get_bd_pins template_0/clk_ddram_out] [get_bd_pins sc_ddram/aclk1]
connect_bd_net [get_bd_pins rst_ps_100m/peripheral_aresetn] [get_bd_pins sc_ddram/aresetn]
connect_bd_intf_net [get_bd_intf_pins template_0/m_axi_ddram] [get_bd_intf_pins sc_ddram/S00_AXI]
connect_bd_intf_net [get_bd_intf_pins sc_ddram/M00_AXI] [get_bd_intf_pins zynq_ps/S_AXI_HP0_FPD]
set sc_sdram [create_bd_cell -type ip -vlnv xilinx.com:ip:smartconnect:* sc_sdram]
set_property -dict [list CONFIG.NUM_SI {{1}} CONFIG.NUM_MI {{1}} CONFIG.NUM_CLKS {{2}}] $sc_sdram
connect_bd_net [get_bd_pins zynq_ps/pl_clk0] [get_bd_pins sc_sdram/aclk]
connect_bd_net [get_bd_pins template_0/clk_sys_out] [get_bd_pins sc_sdram/aclk1]
connect_bd_net [get_bd_pins rst_ps_100m/peripheral_aresetn] [get_bd_pins sc_sdram/aresetn]
connect_bd_intf_net [get_bd_intf_pins template_0/m_axi_sdram] [get_bd_intf_pins sc_sdram/S00_AXI]
connect_bd_intf_net [get_bd_intf_pins sc_sdram/M00_AXI] [get_bd_intf_pins zynq_ps/S_AXI_HP1_FPD]
assign_bd_address
set ctrl_seg [get_bd_addr_segs -of_objects [get_bd_addr_spaces zynq_ps/Data] -filter {{NAME =~ *template_0*}}]
if {{ [llength $ctrl_seg] > 0 }} {{ set_property offset 0x80000000 $ctrl_seg; set_property range 16K $ctrl_seg }}
validate_bd_design
save_bd_design
make_wrapper -files [get_files $build_dir/$proj_name.srcs/sources_1/bd/{proj_name}_bd/{proj_name}_bd.bd] -top
add_files -norecurse $build_dir/$proj_name.gen/sources_1/bd/{proj_name}_bd/hdl/{proj_name}_bd_wrapper.v
set_property top {proj_name}_bd_wrapper [current_fileset]
set xdc_clk "$build_dir/core_async_clks.xdc"
set xfh [open $xdc_clk w]
puts $xfh {{set_clock_groups -asynchronous -group [get_clocks -quiet -of_objects [get_pins -quiet -hier -filter {{NAME =~ *u_clk/u_mmcm/CLKOUT0}}]] -group [get_clocks -quiet -include_generated_clocks -of_objects [get_pins -quiet -hier -filter {{NAME =~ *u_clk/u_mmcm_dp/CLKOUT0}}]] -group [get_clocks -quiet -include_generated_clocks -of_objects [get_pins -quiet -hier -filter {{NAME =~ *u_core_emu*/u_mmcm/CLKOUT*}}]]}}
close $xfh
add_files -fileset constrs_1 -norecurse $xdc_clk
launch_runs synth_1 -jobs {jobs}
wait_on_run synth_1
if {{ [get_property PROGRESS [get_runs synth_1]] != "100%" }} {{ error "synth_1 failed for {core_id}" }}
set tmpl_dcp_src "$build_dir/$proj_name.runs/{proj_name}_bd_template_0_0_synth_1/{proj_name}_bd_template_0_0.dcp"
set tmpl_dcp_dst "$build_dir/$proj_name.gen/sources_1/bd/{proj_name}_bd/ip/{proj_name}_bd_template_0_0/{proj_name}_bd_template_0_0.dcp"
if {{ [file exists $tmpl_dcp_src] && ![file exists $tmpl_dcp_dst] }} {{ file copy -force $tmpl_dcp_src $tmpl_dcp_dst }}
set_property STEPS.WRITE_BITSTREAM.ARGS.BIN_FILE true [get_runs impl_1]
launch_runs impl_1 -to_step write_bitstream -jobs {jobs}
wait_on_run impl_1
if {{ [get_property PROGRESS [get_runs impl_1]] != "100%" }} {{ error "impl_1 failed for {core_id}" }}
open_run impl_1
report_utilization -file $build_dir/utilization_summary.rpt
report_timing_summary -file $build_dir/timing_summary.rpt
set wns [get_property SLACK [get_timing_paths -max_paths 1 -nworst 1 -setup]]
puts "KV260_BUILD_OK {core_id} WNS=${{wns}}"
"""

    tcl_path = os.path.join(out_src_dir, f"build_{core_id}_kv260.tcl")
    open(tcl_path, "w").write(tcl)
    return tcl_path

CORE_DISPLAY_META = {
    "tg16": (
        "TurboGrafx-16 / TurboGrafx-CD (Turbo Duo)",
        "Upstream MiSTer-devel TurboGrafx-16, SuperGrafx & TurboGrafx-CD (Turbo Duo) core ported to AMD Kria KV260 (HuCard PCE/SGX + CD-ROM CUE/CHD via S0,CUECHD; BIOS: /media/fat/games/TGFX16-CD/cd_bios.rom)",
    ),
}

def write_kvcore_manifest(core_id, category, out_path):
    nice, desc = CORE_DISPLAY_META.get(
        core_id,
        (
            core_id.replace("_", " ").title(),
            f"Upstream MiSTer-devel {core_id.replace('_', ' ').title()} core ported to AMD Kria KV260 (URAM288 0-BRAM kit)",
        ),
    )
    txt = f"""# KV260 Drop-In MiSTer Core Manifest: {nice}
id={core_id}
name={nice} (MiSTer KV260)
category={category}
description={desc}
bitstream=/lib/firmware/mister-{core_id}/mister_{core_id}_kv260.bit.bin
dtbo=/lib/firmware/mister-{core_id}/mister_{core_id}_kv260.dtbo
overlay=mister-{core_id}
launcher=/usr/local/bin/kv260-hps-daemon
args=--base 0x80000000 --core {core_id}
hps_daemon=1
hps_base=0x80000000
config_section={core_id}
nvram_dir=/media/fat/config/nvram/{core_id}
enabled=1
"""
    open(out_path, "w").write(txt)


def patch_upstream_sv(vtxt, is_v):
    vnew = vtxt
    changed = False
    if "defparam" in vnew:
        vconv = convert_altsyncram_defparam(vnew)
        if vconv != vnew:
            vnew = vconv
            changed = True
    nettype_re = re.compile(r"^(\s*)`default_nettype\s+none\b", re.M)
    if nettype_re.search(vnew):
        vnew = nettype_re.sub(r"\1// default_nettype none (disabled for Vivado)", vnew)
        changed = True
    if is_v and re.search(r"\.do\s*\(", vnew):
        vnew = re.sub(r"\.do(\s*\()", r".\\do \1", vnew)
        changed = True
    # centipede: Verilog-2001 unnamed begin block with local reg/integer decl -> name the block
    if is_v and re.search(r"\bdo\b", re.sub(r"//.*", "", vnew)):
        _blk_n = [0]
        def _name_blk(m):
            _blk_n[0] += 1
            return f"{m.group(1)}begin : kv_blk_{_blk_n[0]}\n{m.group(2)}"
        vnew2 = re.sub(r"^([ \t]*)begin[ \t]*\n([ \t]*(?:reg|integer)\b)", _name_blk, vnew, flags=re.M)
        if vnew2 != vnew:
            vnew = vnew2
            changed = True
    # dkong_top.v: nonexistent empty port .I_DB(/*W_2N_DO*/), on dkong_obj
    if ".p2_low_imp_o()," in vnew:
        vnew = vnew.replace(".p2_low_imp_o(),", "// .p2_low_imp_o(),")
        changed = True
    # sms jt89.v: lowercase soundL/soundR ports (keeping .soundL/.soundR on jt89_mixer) for VHDL binding
    if "module jt89(" in vnew and "soundL" in vnew:
        vnew = re.sub(r"(?<!\.)\bsoundL\b", "soundl", vnew)
        vnew = re.sub(r"(?<!\.)\bsoundR\b", "soundr", vnew)
        changed = True
    if "input[15:0] inputs[1:0]," in vnew:
        vnew = vnew.replace("input[15:0] inputs[1:0],", "input signed [15:0] inputs[1:0],")
        changed = True
    if ".p1_low_imp_o()," in vnew:
        vnew = vnew.replace(".p1_low_imp_o(),", "// .p1_low_imp_o(),")
        changed = True
    if ".I_DB(/*W_2N_DO*/)," in vnew:
        vnew = vnew.replace(".I_DB(/*W_2N_DO*/),", "// .I_DB(/*W_2N_DO*/),")
        changed = True
    # dkong: wrap real cast in $rtoi(...)
    rtoi_re = re.compile(r"(\([^)\n]+\)'\()([^)\n]*FRACTION[^)\n]*)(\))")
    if rtoi_re.search(vnew) and "$rtoi(" not in vnew:
        vnew = rtoi_re.sub(r"\1$rtoi(\2)\3", vnew)
        changed = True
    # nes: inject import regs_savestates::*; when SSREG_INDEX_ is used unqualified
    if ("SSREG_INDEX_" in vnew and "package regs_savestates" not in vnew
            and "import regs_savestates" not in vnew and "regs_savestates::" not in vnew):
        vnew = re.sub(r"^(\s*module\s+)", r"import regs_savestates::*;\n\1", vnew, count=1, flags=re.M)
        changed = True
    # frogger/msx/ao486: procedural assignment to inout SDRAM_DQ -> internal reg + continuous assign (and strip inout reg)
    if re.search(r"\binout\b[^;\n]*\bSDRAM_DQ\b", vnew) and re.search(r"\bSDRAM_DQ\s*(?:\}\s*)?<=", vnew):
        vnew = re.sub(r"(\binout\s+)reg(\s+(?:\[[^\]]+\]\s*)?SDRAM_DQ\b)", r"\1\2", vnew)
        mod_hdr = re.search(r"\bmodule\s+[A-Za-z_][A-Za-z0-9_]*\s*(?:#\s*\([^;]*?\))?\s*\([^;]*?\)\s*;", vnew, re.S)
        if mod_hdr:
            ins = "\nreg [15:0] kv260_sdram_dq_out;\nreg kv260_sdram_dq_oe;\nassign SDRAM_DQ = kv260_sdram_dq_oe ? kv260_sdram_dq_out : 16'hZZZZ;\n"
            vnew = vnew[:mod_hdr.end()] + ins + vnew[mod_hdr.end():]
            vnew = re.sub(r"\bSDRAM_DQ\s*<=\s*(?:16'[bBhH][zZ_]+|'[zZ])\s*;", "kv260_sdram_dq_oe <= 1'b0;", vnew)
            vnew = re.sub(r"\{([^}]+),\s*SDRAM_DQ\s*\}\s*<=\s*\{([^,]+),\s*([^}]+)\}\s*;", r"begin {\1} <= \2; kv260_sdram_dq_out <= \3; kv260_sdram_dq_oe <= 1'b1; end", vnew)
            vnew = re.sub(r"\bSDRAM_DQ\s*<=\s*([^;]+);", r"begin kv260_sdram_dq_out <= \1; kv260_sdram_dq_oe <= 1'b1; end", vnew)
            changed = True
    # General SV promoter: promote procedurally-assigned output/wire to logic (SV + SV-promoted .v)
    v_no_cmt = re.sub(r"//.*", "", vnew)
    v_no_esc = re.sub(r"\\do\s", "", v_no_cmt)
    if (not is_v) or (not re.search(r"\bdo\b", v_no_esc)):
        proc_assigned = set()
        for ln in vnew.splitlines():
            s = re.sub(r"//.*", "", ln).strip()
            if not s or s.startswith(("assign ", "wire ", "reg ", "logic ", "localparam ", "parameter ", "output ", "input ", "inout ", "module ")):
                continue
            for am in re.finditer(r"(?:^|[;:])\s*(?:else\s+)?([A-Za-z_][A-Za-z0-9_]*)\s*(?:\[[^\]]+\]\s*)?(?:<=|=(?!=))", s):
                proc_assigned.add(am.group(1))
            for cm in re.finditer(r"\{([^}]+)\}\s*(?:<=|=(?!=))", s):
                for tok in cm.group(1).split(","):
                    tm = re.match(r"^\s*([A-Za-z_][A-Za-z0-9_]*)\s*(?:\[[^\]]+\])?\s*$", tok)
                    if tm:
                        proc_assigned.add(tm.group(1))
        if proc_assigned:
            out_re = re.compile(r"^(\s*output\s+)(?:wire\s+)?(?!reg\b|logic\b|signed\s+reg\b|signed\s+logic\b)((?:signed\s+)?(?:\[[^\]]+\]\s*)?)([A-Za-z_][A-Za-z0-9_]*)((?:\s*\[[^\]]+\])*\s*(?:,|\)|;)?\s*(?://.*)?)$")
            wire_re = re.compile(r"^(\s*)wire(\s+(?:signed\s+)?(?:\[[^\]]+\]\s*)?)([A-Za-z_][A-Za-z0-9_]*(?:\s*,\s*[A-Za-z_][A-Za-z0-9_]*)*)(\s*;\s*(?://.*)?)$")
            out_lines = []
            for ln in vnew.splitlines():
                om = out_re.match(ln)
                if om and om.group(3) in proc_assigned:
                    ln = om.group(1) + "logic " + om.group(2) + om.group(3) + om.group(4)
                    changed = True
                else:
                    wm = wire_re.match(ln)
                    if wm:
                        wnames = [w.strip() for w in wm.group(3).split(",")]
                        if any(w in proc_assigned for w in wnames):
                            ln = wm.group(1) + "logic" + wm.group(2) + wm.group(3) + wm.group(4)
                            changed = True
                out_lines.append(ln)
            vnew = "\n".join(out_lines) + ("\n" if vnew.endswith("\n") else "")
    # Reset leaking default_nettype none at EOF (fixes atari7800)
    if re.search(r"`default_nettype\s+none\b", vnew) and not re.search(r"`default_nettype\s+wire\b\s*$", vnew):
        vnew = vnew.rstrip() + "\n`default_nettype wire\n"
        changed = True
    # neogeo irq.v: mixed initialized/uninitialized wire decls (Synth 8-1577)
    if "wire B56_Q, B56_nQ = ~B56_Q, B52_Q, B52_nQ = ~B52_Q, C52_Q;" in vnew:
        vnew = vnew.replace("wire B56_Q, B56_nQ = ~B56_Q, B52_Q, B52_nQ = ~B52_Q, C52_Q;", "wire B56_Q, B52_Q, C52_Q; wire B56_nQ = ~B56_Q; wire B52_nQ = ~B52_Q;")
        changed = True
    # General mixed initialized/uninitialized wire decls (general Synth 8-1577, fixes neogeo lspc2_a2.v/irq.v)
    def _split_mixed_wire(m):
        indent, wtype, body, cmt = m.group(1), m.group(2), m.group(3), m.group(4) or ""
        if "=" not in body or "," not in body:
            return m.group(0)
        parts, depth, cur = [], 0, []
        for ch in body:
            if ch in "([{":
                depth += 1
            elif ch in ")]}":
                depth = max(0, depth - 1)
            if ch == "," and depth == 0:
                parts.append("".join(cur).strip())
                cur = []
            else:
                cur.append(ch)
        if cur:
            parts.append("".join(cur).strip())
        if not (any("=" in p for p in parts) and any("=" not in p for p in parts)):
            return m.group(0)
        return "\n".join(f"{indent}{wtype} {p};" for p in parts if p) + cmt
    vnew2 = re.sub(r"^([ \t]*)(wire(?:\s+signed)?(?:\s*\[[^\]]+\])?)\s+([^;\n]+);([ \t]*(?://.*)?)$", _split_mixed_wire, vnew, flags=re.M)
    if vnew2 != vnew:
        vnew = vnew2
        changed = True
    # zxspectrum wd1793.sv: hoist buff_wr and spt_addr out of unnamed generate blocks
    if "reg buff_wr;" in vnew and "if(RWMODE) begin" in vnew:
        vnew = vnew.replace("\t\treg buff_wr;\n", "", 1).replace("generate\n\tif(RWMODE) begin", "reg buff_wr;\ngenerate\n\tif(RWMODE) begin", 1)
        changed = True
    if "reg  [7:0] spt_addr;" in vnew and "if(EDSK) begin" in vnew:
        vnew = vnew.replace("\t\treg  [7:0] spt_addr;\n", "", 1).replace("generate\n\tif(EDSK) begin", "reg [7:0] spt_addr;\ngenerate\n\tif(EDSK) begin", 1)
        changed = True
    # c64 & atarist rtl/sdram.v: inout reg [15:0] sd_data procedural assignment not permitted in Vivado
    if re.search(r"\binout\s+reg\s+\[15:0\]\s*sd_data\b", vnew) and re.search(r"\bsd_data\s*<=\s*16'[bBhH][zZ_]+\s*;", vnew):
        vnew = re.sub(r"(\binout\s+)reg(\s+\[15:0\]\s*sd_data\b)", r"\1\2", vnew)
        vnew = re.sub(r"(always\s*@\(\s*posedge\s+clk[A-Za-z0-9_]*)", "reg [15:0] sd_data_out = 16'hZZZZ;\nassign sd_data = sd_data_out;\n\\1", vnew, count=1)
        vnew = re.sub(r"\bsd_data\s*<=", "sd_data_out <=", vnew)
        changed = True
    # snes main.v: SNI_JOY driven by output port connection -> output wire, not output reg
    if "output reg [63:0] SNI_JOY," in vnew:
        vnew = vnew.replace("output reg [63:0] SNI_JOY,", "output [63:0] SNI_JOY,")
        changed = True
    # amiga rtl/sdram_ctrl.v: inout reg [15:0] sd_data procedural assignment
    if "inout  reg [15:0] sd_data," in vnew and "sd_data <= p_oe ? p_data : 16'hZZZZ;" in vnew:
        vnew = vnew.replace("inout  reg [15:0] sd_data,", "inout  [15:0] sd_data,")
        vnew = vnew.replace("sd_data <= p_oe ? p_data : 16'hZZZZ;", "sd_data_out <= p_oe ? p_data : 16'hZZZZ;")
        vnew = vnew.replace("reg [15:0] sdata_reg;", "reg [15:0] sdata_reg;\nreg [15:0] sd_data_out = 16'hZZZZ;\nassign sd_data = sd_data_out;")
        changed = True
    # amstrad rtl/hid.sv: mouse_axis output[1:0] dir procedurally assigned -> output reg [1:0] dir
    if "module mouse_axis" in vnew and "output[1:0] dir" in vnew:
        vnew = vnew.replace("output[1:0] dir", "output reg [1:0] dir")
        changed = True
    # atari7800 cpu_phase_controller: initial block + always_ff on output logic -> inline init
    if "module cpu_phase_controller" in vnew and "active_tia = 1'b0;" in vnew and "phase_valid = 1'b0;" in vnew:
        vnew2 = re.sub(
            r"initial\s+begin\s+active_tia\s*=\s*1'b0;\s+phase_valid\s*=\s*1'b0;\s+end",
            "// [kv260] moved init to port decl to satisfy Vivado always_ff single-driver rule",
            vnew, count=1, flags=re.S
        )
        if vnew2 != vnew:
            vnew2 = vnew2.replace("output logic active_tia,", "output logic active_tia = 1'b0,", 1)
            vnew2 = vnew2.replace("output logic phase_valid", "output logic phase_valid = 1'b0", 1)
            vnew = vnew2
            changed = True
    # msx/general SV: initial + always_ff triggers Vivado single-driver error (Synth 8-9084 / 8-6859) -> plain always
    if re.search(r"\binitial\b", vnew) and re.search(r"\balways_ff\b", vnew) and "module cpu_phase_controller" not in vnew:
        vnew = re.sub(r"\balways_ff\b", "always", vnew)
        changed = True
    # amiga akiko_nvram.v: untyped parameter INIT_FILE passed to VHDL string generic -> parameter string
    if "module akiko_nvram" in vnew and "parameter INIT_FILE =" in vnew:
        vnew = vnew.replace("parameter INIT_FILE =", "parameter string INIT_FILE =")
        changed = True
    # ao486 cdda.v: redundant reg init + initial block on filled_cnt
    if "reg [BUFFER_WIDTH:0] filled_cnt = 0;" in vnew and "initial filled_cnt = 0;" in vnew:
        vnew = vnew.replace("initial filled_cnt = 0;", "// [kv260] redundant initial removed")
        changed = True
    # atarist linedoubler.v / latch.v / register.v / fdc1772.sv: body parameters referenced in ANSI port list
    if "module linedoubler" in vnew and "parameter COLOR_DEPTH = 4;" in vnew:
        vnew = vnew.replace("module linedoubler\n(", "module linedoubler #(\n\tparameter HCNT_WIDTH = 10,\n\tparameter COLOR_DEPTH = 4\n) (", 1)
        vnew = vnew.replace("parameter HCNT_WIDTH  = 10;", "// [kv260] hoisted HCNT_WIDTH")
        vnew = vnew.replace("parameter COLOR_DEPTH = 4;", "// [kv260] hoisted COLOR_DEPTH")
        changed = True
    for _mname in ("stlatch", "register"):
        if f"module {_mname} (" in vnew and "parameter WIDTH = 1;" in vnew:
            vnew = vnew.replace(f"module {_mname} (", f"module {_mname} #(parameter WIDTH = 1) (", 1)
            vnew = vnew.replace("parameter WIDTH = 1;", "// [kv260] hoisted WIDTH")
            changed = True
    if "module fdc1772 (" in vnew and "localparam W    = FD_NUM - 1;" in vnew:
        vnew = vnew.replace(
            "module fdc1772 (",
            "module fdc1772 #(\n"
            "\tparameter CLK_EN = 16'd8000,\n"
            "\tparameter CLKCPU_KHZ = 32000,\n"
            "\tparameter FD_NUM = 2,\n"
            "\tparameter MODEL = 2,\n"
            "\tparameter EXT_MOTOR = 1'b0,\n"
            "\tparameter INVERT_HEAD_RA = 1'b0,\n"
            "\tparameter IMG_TYPE = 0\n"
            ") (",
            1
        )
        vnew = re.sub(r"\[W:0\]", "[FD_NUM-1:0]", vnew)
        vnew = re.sub(r"^\s*parameter\s+(?:CLK_EN|CLKCPU_KHZ|FD_NUM|MODEL|EXT_MOTOR|INVERT_HEAD_RA|IMG_TYPE)\s*=.*;\s*(?://.*)?$", "// [kv260] hoisted param", vnew, flags=re.M)
        changed = True
    # atarist fdc1772_dpram: packed 2D array written by 2 always blocks fails Vivado TDP BRAM inference (8192x DRC MDRV-1)
    if "module fdc1772_dpram" in vnew and "logic [1:0][7:0] ram" in vnew:
        vnew = re.sub(
            r"module\s+fdc1772_dpram\b[\s\S]*?endmodule",
            """module fdc1772_dpram #(parameter ADDRWIDTH=9)
(
	input                  clock,
	input  [ADDRWIDTH-2:0] address_a,
	input           [15:0] data_a,
	input                  wren_a,
	output          [15:0] q_a,
	input  [ADDRWIDTH-1:0] address_b,
	input            [7:0] data_b,
	input                  wren_b,
	output           [7:0] q_b
);
	wire [7:0] qa_lo, qa_hi, qb_lo, qb_hi;
	reg        qb_sel;
	always @(posedge clock) qb_sel <= address_b[0];
	altsyncram #(
		.operation_mode("BIDIR_DUAL_PORT"), .width_a(8), .widthad_a(ADDRWIDTH-1),
		.width_b(8), .widthad_b(ADDRWIDTH-1), .address_reg_b("CLOCK0"),
		.outdata_reg_a("UNREGISTERED"), .outdata_reg_b("UNREGISTERED")
	) u_lo (
		.clock0(clock), .clock1(clock), .clocken0(1'b1), .clocken1(1'b1), .clocken2(1'b1), .clocken3(1'b1),
		.aclr0(1'b0), .aclr1(1'b0), .addressstall_a(1'b0), .addressstall_b(1'b0),
		.byteena_a(1'b1), .byteena_b(1'b1), .rden_a(1'b1), .rden_b(1'b1), .eccstatus(),
		.address_a(address_a), .data_a(data_a[7:0]), .wren_a(wren_a), .q_a(qa_lo),
		.address_b(address_b[ADDRWIDTH-1:1]), .data_b(data_b), .wren_b(wren_b & ~address_b[0]), .q_b(qb_lo)
	);
	altsyncram #(
		.operation_mode("BIDIR_DUAL_PORT"), .width_a(8), .widthad_a(ADDRWIDTH-1),
		.width_b(8), .widthad_b(ADDRWIDTH-1), .address_reg_b("CLOCK0"),
		.outdata_reg_a("UNREGISTERED"), .outdata_reg_b("UNREGISTERED")
	) u_hi (
		.clock0(clock), .clock1(clock), .clocken0(1'b1), .clocken1(1'b1), .clocken2(1'b1), .clocken3(1'b1),
		.aclr0(1'b0), .aclr1(1'b0), .addressstall_a(1'b0), .addressstall_b(1'b0),
		.byteena_a(1'b1), .byteena_b(1'b1), .rden_a(1'b1), .rden_b(1'b1), .eccstatus(),
		.address_a(address_a), .data_a(data_a[15:8]), .wren_a(wren_a), .q_a(qa_hi),
		.address_b(address_b[ADDRWIDTH-1:1]), .data_b(data_b), .wren_b(wren_b & address_b[0]), .q_b(qb_hi)
	);
	assign q_a = {qa_hi, qa_lo};
	assign q_b = qb_sel ? qb_hi : qb_lo;
endmodule""",
            vnew, count=1
        )
        changed = True
    # msx FDC package: avoid collision with Xilinx UNISIM primitive FDC (Synth 8-11475)
    if re.search(r"\bpackage\s+FDC\s*;", vnew):
        vnew = re.sub(r"\bpackage\s+FDC\s*;", "package FDC_pkg;", vnew)
        changed = True
    if "FDC::" in vnew:
        vnew = vnew.replace("FDC::", "FDC_pkg::")
        changed = True
    # General per-module late localparam/reg/wire hoister for SV-promoted upstream files (fixes atarist & ao486 forward refs)
    if ((not is_v) or (not re.search(r"\bdo\b", v_no_esc))) and "module emu" not in vnew:
        mod_blk_re = re.compile(r"(\bmodule\s+[A-Za-z_][A-Za-z0-9_]*\s*(?:#\s*\([^;]*?\))?\s*\([^;]*?\)\s*;)([\s\S]*?)(\bendmodule\b)")
        def _hoist_mod(mm):
            nonlocal changed
            hdr, mbody, endm = mm.group(1), mm.group(2), mm.group(3)
            nb, hch = hoist_module_late_decls(mbody, promote_wires=False)
            if hch:
                changed = True
                return hdr + "\n" + nb + "\n" + endm
            return mm.group(0)
        vnew = mod_blk_re.sub(_hoist_mod, vnew)
    return vnew, changed

def patch_upstream_vhd(vtxt):
    vnew = vtxt
    changed = False
    # sms jt89.vhd / system.vhd: avoid VHDL package jt89 shadowing Verilog module jt89 in work
    if re.search(r"\bpackage\s+jt89\s+is\b", vnew, re.I):
        vnew = re.sub(r"\bpackage\s+jt89\s+is\b", "package jt89_pkg is", vnew, flags=re.I)
        changed = True
    if re.search(r"\buse\s+work\.jt89\.all\s*;", vnew, re.I):
        vnew = re.sub(r"\buse\s+work\.jt89\.all\s*;", "use work.jt89_pkg.all;", vnew, flags=re.I)
        changed = True
    vhdl_inst_re = re.compile(r"^(\s*[A-Za-z_][A-Za-z0-9_]*\s*:\s*)(work\.[A-Za-z_][A-Za-z0-9_]*\b)", re.M)
    if vhdl_inst_re.search(vnew):
        vnew = vhdl_inst_re.sub(r"\1entity \2", vnew)
        changed = True
    # robotron hc55564.vhd: VHDL slice of unsigned(std_logic_vector(resize(...)))(9 downto 4)
    vhd_slice_re = re.compile(r"unsigned\(\s*std_logic_vector\(\s*(resize\([^;]+?\))\s*\)\s*\)\(\s*9\s+downto\s+4\s*\)", re.S)
    if vhd_slice_re.search(vnew):
        vnew = vhd_slice_re.sub(r"resize(shift_right(unsigned(std_logic_vector(\1)), 4), 6)", vnew)
        changed = True
    # galaga.vhd: VHDL '&' has higher precedence than 'xor' -> parenthesize 2-bit xor
    galaga_xor_re = re.compile(r"unsigned\(('\d')\s*&\s*\((hcnt\(1 downto 0\))\)\s+xor\s+\((flip_hs\s*&\s*flip_hs)\)\)")
    if galaga_xor_re.search(vnew):
        vnew = galaga_xor_re.sub(r"unsigned(\1 & ((\2) xor (\3)))", vnew)
        changed = True
    # T80.vhd: 9-bit ioq and 4-bit x"7" width mismatch in Vivado VHDL
    if 'ioq and x"7"' in vnew:
        vnew = vnew.replace('ioq and x"7"', 'ioq and "000000111"')
        changed = True
    # frogger scramble_video.vhd: move entity/architecture MC_STARS before SCRAMBLE_VIDEO (preserve verbatim header w/ scramble_pack)
    if "entity work.MC_STARS" in vnew and "entity MC_STARS is" in vnew:
        mc_idx = vnew.find("entity MC_STARS is")
        sv_idx = vnew.find("entity SCRAMBLE_VIDEO is")
        if 0 <= sv_idx < mc_idx:
            mc_lib = vnew.rfind("library ieee;", sv_idx, mc_idx)
            mc_start = mc_lib if mc_lib > sv_idx else mc_idx
            blk = vnew[mc_start:]
            vnew = blk + "\n" + vnew[:sv_idx] + vnew[sv_idx:mc_start]
            changed = True
    # ao486/uart (gh_fifo_async_sr.vhd): replace non-locally-static aggregate
    #   sig <= (queue_depth => '1', (queue_depth-1) => '1', others => '0');
    # with VHDL-93/2008-clean sequential assignments.
    if "(queue_depth => '1', (queue_depth-1) => '1', others => '0')" in vnew:
        vnew = re.sub(
            r"(\b\w+\b)\s*<=\s*\(queue_depth\s*=>\s*'1'\s*,\s*\(queue_depth-1\)\s*=>\s*'1'\s*,\s*others\s*=>\s*'0'\)\s*;",
            lambda m: f"{m.group(1)} <= (others => '0'); {m.group(1)}(queue_depth downto queue_depth-1) <= \"11\";",
            vnew,
        )
        vnew = re.sub(
            r"\bxor\s+(n_add_(?:WR|RD))\(queue_depth\s+downto\s+1\)",
            r"xor ('0' & \1(queue_depth downto 1))",
            vnew,
        )
        changed = True

    # MiSTer bram.vhd/dpram.vhd (nes, genesis, snes, etc.): reorder forward-referenced spram_sz/dpram_dif before spram/dpram
    for _caller, _callee in (("spram", "spram_sz"), ("DualPortRAM", "dpram_dif"), ("dpram", "dpram_dif")):
        if re.search(rf"\bentity\s+work\.{_callee}\b", vnew, re.I):
            _cm = re.search(rf"^[ \t]*entity\s+{_caller}\s+is\b", vnew, re.I | re.M)
            _em = re.search(rf"^[ \t]*entity\s+{_callee}\s+is\b", vnew, re.I | re.M)
            if _cm and _em and _cm.start() < _em.start():
                _dp_idx, _dif_idx = _cm.start(), _em.start()
                _libs_mid = list(re.finditer(r"library\s+ieee\s*;", vnew[_dp_idx:_dif_idx], re.I))
                _hdr_start = (_dp_idx + _libs_mid[-1].start()) if _libs_mid else _dif_idx
                _libs_pre = list(re.finditer(r"library\s+ieee\s*;", vnew[:_dp_idx], re.I))
                _dp_start = _libs_pre[-1].start() if _libs_pre else _dp_idx
                _next_ent = re.search(r"\n[ \t]*(?:library\s+ieee\s*;|entity\s+\w+\s+is\b)", vnew[_dif_idx + 10:], re.I)
                _dif_end = (_dif_idx + 10 + _next_ent.start()) if _next_ent else len(vnew)
                _dif_blk = vnew[_hdr_start:_dif_end]
                vnew = vnew[:_dp_start] + _dif_blk + "\n" + vnew[_dp_start:_hdr_start] + vnew[_dif_end:]
                changed = True
    # sms/nes/msx VM2413 controller.vhd & voicememory.vhd: integer subtype 'range -> 'low to 'high
    if "ch_type'range" in vnew:
        vnew = vnew.replace("ch_type'range", "ch_type'low to ch_type'high")
        changed = True
    if "VOICE_ID_TYPE'range" in vnew:
        vnew = vnew.replace("VOICE_ID_TYPE'range", "VOICE_ID_TYPE'low to VOICE_ID_TYPE'high")
        changed = True
    # snes CX4Map.vhd: 22-bit CART_ADDR and 23-bit ROM_MASK(22 downto 0) -> zero-extend CART_ADDR
    if "CART_ADDR and ROM_MASK(22 downto 0)" in vnew and "('0' & CART_ADDR)" not in vnew:
        vnew = vnew.replace("CART_ADDR and ROM_MASK(22 downto 0)", "('0' & CART_ADDR) and ROM_MASK(22 downto 0)")
        changed = True
    # tg16 HUC6280/psg.vhd: 5-bit WF_DATA xor 4-bit "1000" -> 5-bit "10000"
    if 'xor "1000";' in vnew:
        vnew = vnew.replace('xor "1000";', 'xor "10000";')
        changed = True
    # snes DSPn.vhd: 11-bit DATA_RAM_ADDR_A or 8-bit x"40" -> 11-bit "00001000000"
    if 'DATA_RAM_ADDR_A or x"40";' in vnew:
        vnew = vnew.replace('DATA_RAM_ADDR_A or x"40";', 'DATA_RAM_ADDR_A or "00001000000";')
        changed = True
    # tg16 huc6270.vhd: 4-bit PAL record element initialized with 2-bit "00" -> (others=>'0')
    if "'0',\"00\",'0','0',\"00\"," in vnew:
        vnew = vnew.replace("'0',\"00\",'0','0',\"00\",", "'0',(others=>'0'),'0','0',(others=>'0'),")
        changed = True
    # gameboy gbc_snd.vhd: signal'high on integer signal -> 100
    if "dac_decay_timer'high" in vnew:
        vnew = vnew.replace("dac_decay_timer'high", "100")
        changed = True
    # gba SyncRamDualByteEnable.vhd: force altsyncram (byte-banked BRAM shim) instead of 2-process 2D-array FF inference (523k FFs!)
    if "entity SyncRamDualByteEnable is" in vnew and "gsynth_cyclone5 : if is_simu = '0' and is_cyclone5 = '1' generate" in vnew:
        vnew = vnew.replace("gsynth : if is_simu = '0' and is_cyclone5 = '0' generate", "gsynth : if false generate")
        vnew = vnew.replace("gsynth_cyclone5 : if is_simu = '0' and is_cyclone5 = '1' generate", "gsynth_cyclone5 : if is_simu = '0' generate")
        changed = True
    # gba: library MEM / entity MEM.SyncRam* -> work
    if re.search(r"\b(?:library|entity)\s+mem\b", vnew, re.I):
        vnew = re.sub(r"^(\s*library\s+mem\s*;)", r"-- \1", vnew, flags=re.M | re.I)
        vnew = re.sub(r"^(\s*use\s+mem\.)", r"-- \1", vnew, flags=re.M | re.I)
        vnew = re.sub(r"\bentity\s+mem\.", "entity work.", vnew, flags=re.I)
        changed = True
    # psx gte_mac0.vhd: VHDL-2008 implicit boolean + read from out port ir_writeback
    if "if (MAC0req.checkOvf) then" in vnew:
        vnew = vnew.replace("if (MAC0req.checkOvf) then", "if (MAC0req.checkOvf = '1') then")
        changed = True
    if "if (MAC0req.useIR) then" in vnew:
        vnew = vnew.replace("if (MAC0req.useIR) then", "if (MAC0req.useIR = '1') then")
        changed = True
    if "ir_writeback   : out std_logic := '0';" in vnew and "process (ir_writeback," in vnew:
        vnew = vnew.replace("signal IRshift_1     : std_logic;", "signal IRshift_1     : std_logic;\n   signal ir_writeback_i : std_logic := '0';")
        vnew = vnew.replace("begin \n", "begin \n   ir_writeback <= ir_writeback_i;\n", 1)
        vnew = vnew.replace("ir_writeback   <= '0';", "ir_writeback_i <= '0';")
        vnew = vnew.replace("ir_writeback <= '1';", "ir_writeback_i <= '1';")
        vnew = vnew.replace("process (ir_writeback,", "process (ir_writeback_i,")
        vnew = vnew.replace("if (ir_writeback = '1') then", "if (ir_writeback_i = '1') then")
        changed = True
    # snes GSU.vhd: split dual-edge process(CLK, RST_N) into 2 disjoint processes
    if "elsif falling_edge(CLK) then" in vnew and "elsif rising_edge(CLK) then" in vnew:
        def _split_dual_edge(m):
            hdr, decls, rst_blk, fall_blk, rise_blk = m.group(1), m.group(2), m.group(3), m.group(4), m.group(5)
            fall_sigs = set(re.findall(r"\b([A-Za-z_][A-Za-z0-9_]*)\s*(?:\([^)]*\))?\s*<=", fall_blk))
            rise_sigs = set(re.findall(r"\b([A-Za-z_][A-Za-z0-9_]*)\s*(?:\([^)]*\))?\s*<=", rise_blk))
            if fall_sigs & rise_sigs:
                return m.group(0)
            fall_rst, rise_rst = [], []
            for ln in rst_blk.splitlines():
                sm = re.match(r"^\s*([A-Za-z_][A-Za-z0-9_]*)", ln)
                if sm and sm.group(1) in fall_sigs:
                    fall_rst.append(ln)
                else:
                    rise_rst.append(ln)
            nl = "\n"
            p_fall = hdr + nl + "begin" + nl + "\tif RST_N = '0' then" + nl + nl.join(fall_rst) + nl + "\telsif falling_edge(CLK) then" + fall_blk + "\tend if;" + nl + "end process;"
            p_rise = hdr + decls + "begin" + nl + "\tif RST_N = '0' then" + nl + nl.join(rise_rst) + nl + "\telsif rising_edge(CLK) then" + rise_blk + "\tend if;" + nl + "end process;"
            return p_fall + nl + p_rise
        vnew2 = re.sub(r"(process\s*\(\s*CLK\s*,\s*RST_N\s*\))(.*?)\bbegin\s+if\s+RST_N\s*=\s*'0'\s+then(.*?)elsif\s+falling_edge\s*\(\s*CLK\s*\)\s+then(.*?)elsif\s+rising_edge\s*\(\s*CLK\s*\)\s+then(.*?)end\s+if\s*;\s*end\s+process\s*;", _split_dual_edge, vnew, flags=re.S | re.I)
        if vnew2 != vnew:
            vnew = vnew2
            changed = True
    # psx gte_mac123.vhd: VHDL-2008 implicit boolean + read from out port ir_writeback
    if "if (MACreq.useIR) then" in vnew:
        vnew = vnew.replace("if (MACreq.useIR) then", "if (MACreq.useIR = '1') then")
        changed = True
    if "ir_writeback   : out std_logic := '0';" in vnew and "process (macResult_1, ir_writeback," in vnew:
        vnew = vnew.replace("signal IRshift_1     : std_logic;", "signal IRshift_1     : std_logic;\n   signal ir_writeback_i : std_logic := '0';")
        vnew = vnew.replace("begin \n", "begin \n   ir_writeback <= ir_writeback_i;\n", 1)
        vnew = vnew.replace("ir_writeback   <= '0';", "ir_writeback_i <= '0';")
        vnew = vnew.replace("ir_writeback <= '1';", "ir_writeback_i <= '1';")
        vnew = vnew.replace("process (macResult_1, ir_writeback,", "process (macResult_1, ir_writeback_i,")
        vnew = vnew.replace("if (ir_writeback = '1') then", "if (ir_writeback_i = '1') then")
        changed = True
    # psx gte.vhd: read from out port gte_busy -> internal signal gte_busy_i
    if "gte_busy             : out std_logic;" in vnew and "gte_busy_i" not in vnew:
        _ai = vnew.find("architecture arch of gte is")
        if _ai >= 0:
            _bi = vnew.find("\nbegin", _ai)
            if _bi >= 0:
                _head = vnew[:_bi] + "\n   signal gte_busy_i : std_logic;"
                _body = vnew[_bi:].replace("gte_busy", "gte_busy_i")
                _body = _body.replace("\nbegin", "\nbegin\n   gte_busy <= gte_busy_i;", 1)
                vnew = _head + _body
                changed = True
    # snes SPC7110_DEC.vhd: split dual-edge process(RST_N, CLK) where rising_edge precedes falling_edge
    if "entity SPC7110_DEC is" in vnew and "elsif rising_edge(CLK) then" in vnew and "elsif falling_edge(CLK) then" in vnew:
        def _split_spc7110_dual(m):
            hdr, decls, rst_blk, rise_blk, fall_blk = m.group(1), m.group(2), m.group(3), m.group(4), m.group(5)
            rise_blk = rise_blk.replace("DBG_PROB <= PROB;", "-- DBG_PROB moved to falling_edge")
            fall_blk = fall_blk.replace("PROB := GetProb(NEXT_CON, CTX_TBL);", "PROB := GetProb(NEXT_CON, CTX_TBL);\n\t\t\t\t\t\tDBG_PROB <= PROB;")
            rise_sigs = set(re.findall(r"\b([A-Za-z_][A-Za-z0-9_]*)\s*(?:\([^)]*\))?\s*<=", rise_blk))
            fall_sigs = set(re.findall(r"\b([A-Za-z_][A-Za-z0-9_]*)\s*(?:\([^)]*\))?\s*<=", fall_blk))
            if fall_sigs & rise_sigs:
                return m.group(0)
            fall_rst, rise_rst = [], []
            for ln in rst_blk.splitlines():
                sm = re.match(r"^\s*([A-Za-z_][A-Za-z0-9_]*)", ln)
                if sm and sm.group(1) in fall_sigs:
                    fall_rst.append(ln)
                else:
                    rise_rst.append(ln)
            nl = "\n"
            p_rise = hdr + decls + "begin" + nl + "\tif RST_N = '0' then" + nl + nl.join(rise_rst) + nl + "\telsif rising_edge(CLK) then" + rise_blk + "\tend if;" + nl + "end process;"
            p_fall = hdr + decls + "begin" + nl + "\tif RST_N = '0' then" + nl + nl.join(fall_rst) + nl + "\telsif falling_edge(CLK) then" + fall_blk + "\tend if;" + nl + "end process;"
            return p_rise + nl + p_fall
        vnew2 = re.sub(
            r"(process\s*\(\s*RST_N\s*,\s*CLK\s*\))(.*?)\bbegin\s+if\s+RST_N\s*=\s*'0'\s+then(.*?)elsif\s+rising_edge\s*\(\s*CLK\s*\)\s+then(.*?)elsif\s+falling_edge\s*\(\s*CLK\s*\)\s+then(.*?)end\s+if\s*;\s*end\s+process\s*;",
            _split_spc7110_dual, vnew, flags=re.S | re.I
        )
        if vnew2 != vnew:
            vnew = vnew2
            changed = True
    # apple2 hdd.vhd: true dual-port RAM must use clean canonical 2-process shared variable template in Vivado VHDL
    if "signal sector_buf : sector_ram;" in vnew and "sector_buf(to_integer(ram_addr)) <= ram_di;" in vnew:
        vnew = vnew.replace(
            "signal sector_buf : sector_ram;",
            "shared variable sector_buf : sector_ram;\n  signal sec_buf_dout : unsigned(7 downto 0);\n  signal sec_buf_we : std_logic;"
        )
        vnew = vnew.replace("D_OUT <= sector_buf(to_integer(sec_addr));", "D_OUT <= sec_buf_dout;")
        vnew = vnew.replace("sector_buf(to_integer(sec_addr)) <= D_IN;", "-- written by sec_port_a")
        vnew = vnew.replace("sector_buf(to_integer(ram_addr)) <= ram_di;", "sector_buf(to_integer(ram_addr)) := ram_di;")
        vnew = vnew.replace(
            "sec_storage : process (CLK_14M)",
            "sec_buf_we <= '1' when (reset = '0' and DEVICE_SELECT = '1' and RD = '0' and A(3 downto 0) = X\"8\") else '0';\n"
            "  sec_port_a : process (CLK_14M)\n"
            "  begin\n"
            "    if rising_edge(CLK_14M) then\n"
            "      if sec_buf_we = '1' then\n"
            "        sector_buf(to_integer(sec_addr)) := D_IN;\n"
            "      end if;\n"
            "      sec_buf_dout <= sector_buf(to_integer(sec_addr));\n"
            "    end if;\n"
            "  end process;\n\n"
            "  sec_storage : process (CLK_14M)"
        )
        changed = True
    # psx joypad_pad.vhd: VHDL-2008 implicit boolean on joypad.WheelMap + read from out port isActive
    if "entity joypad_pad is" in vnew:
        vnew2 = re.sub(r"\bisActive\s*:\s*out\s+std_logic\s*:=\s*'0'\s*;", "isActive             : buffer std_logic := '0';", vnew)
        vnew2 = vnew2.replace("(joypad.WheelMap)", "(joypad.WheelMap = '1')")
        if vnew2 != vnew:
            vnew = vnew2
            changed = True
    # bbcmicro bbc_micro_core.vhd: VHDL-2008 process(all) and implicit std_logic boolean if (cpu_clken)
    if "entity bbc_micro_core is" in vnew:
        vnew2 = vnew.replace(
            "process(all)",
            "process(m128_mode, cpu_dout_us, cpu_addr_us, cpu_r_nw_c02, cpu_sync_c02, cpu_do_t65, cpu_a_t65, cpu_r_nw_t65, cpu_sync_t65)"
        )
        vnew2 = vnew2.replace("if (cpu_clken) then", "if (cpu_clken = '1') then")
        if vnew2 != vnew:
            vnew = vnew2
            changed = True
    return vnew, changed


def collect_vhdl_default_one_ports(files):
    """Find VHDL entities whose IN STD_LOGIC ports default to '1' (e.g. dpram enable_a/enable_b).
    Vivado ties omitted Verilog->VHDL input ports to 1'b0 instead of honoring VHDL := '1'."""
    out = {}
    ent_re = re.compile(r"\bentity\s+([A-Za-z_][A-Za-z0-9_]*)\s+is\b(.*?)\bend\s+(?:entity(?:\s+\1)?|\1)\s*;", re.I | re.S)
    port_re = re.compile(r"\b([A-Za-z_][A-Za-z0-9_]*)\s*:\s*in\s+std_logic\s*:=\s*'1'", re.I)
    for _k, p in files:
        if not p.lower().endswith((".vhd", ".vhdl")):
            continue
        txt = open(p, "r", errors="ignore").read()
        for m in ent_re.finditer(txt):
            ename = m.group(1)
            ports = [pm.group(1) for pm in port_re.finditer(m.group(2)) if not pm.group(1).lower().startswith("clock")]
            if ports:
                out[ename] = ports
    return out

def inject_vhdl_default_ones(vtxt, vhdl_def1):
    """Inject .port(1'b1) on Verilog/SV named-port instantiations of VHDL entities that omit := '1' inputs."""
    if not vhdl_def1:
        return vtxt, False
    changed = False
    vnew = vtxt
    for ename, ports in vhdl_def1.items():
        if ename not in vnew:
            continue
        inst_re = re.compile(
            r"(\b" + re.escape(ename) + r"\b\s*(?:#\s*\([^;]*?\)\s*)?[A-Za-z_][A-Za-z0-9_]*\s*\()([^;]*?)(\)\s*;)",
            re.S,
        )
        def _repl(m):
            nonlocal changed
            head, body, tail = m.group(1), m.group(2), m.group(3)
            if "." not in body:
                return m.group(0)
            missing = [pt for pt in ports if not re.search(r"\." + re.escape(pt) + r"\s*\(", body, re.I)]
            if not missing:
                return m.group(0)
            changed = True
            inj = "".join(f".{pt}(1'b1), " for pt in missing)
            return head + inj + body + tail
        vnew = inst_re.sub(_repl, vnew)
    return vnew, changed

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--core", required=True)
    ap.add_argument("--category", default="Arcade")
    ap.add_argument("--repo", required=True)
    ap.add_argument("--dirtfox", default="/home/flynnsbit/dirtfox-kv260")
    ap.add_argument("--out-root", default="/data/misterplex/kv260-cores/builds")
    ap.add_argument("--jobs", type=int, default=6)
    ap.add_argument("--prepare-only", action="store_true")
    args = ap.parse_args()
    out_src = os.path.join(args.out_root, args.core, "src")
    build_dir = os.path.join(args.out_root, args.core, "vivado")
    os.makedirs(out_src, exist_ok=True)
    os.makedirs(build_dir, exist_ok=True)
    qsf = find_qsf(args.repo)
    files, macros, inc_dirs = parse_qsf_and_qip(qsf, args.repo)
    emu_path = find_emu_file(files, args.repo)
    files = [(k, p) for (k, p) in files if os.path.abspath(p) != os.path.abspath(emu_path)]
    vhdl_def1 = collect_vhdl_default_one_ports(files)
    # Patch Quartus-permissive VHDL/SV/V idioms for Vivado 2024.1
    patched_files = []
    mem_files = []
    for idx, (k, p) in enumerate(files):
        pl = p.lower()
        if pl.endswith((".vhd", ".vhdl")):
            vtxt = open(p, "r", errors="ignore").read()
            vnew, changed = patch_upstream_vhd(vtxt)
            vnew, m_changed = rewrite_mif_and_mem_refs(vnew, p, args.repo, out_src, mem_files)
            if changed or m_changed:
                out_v = os.path.join(out_src, f"p{idx}_" + os.path.basename(p))
                open(out_v, "w").write(vnew)
                patched_files.append((k, out_v))
                continue
        elif pl.endswith((".v", ".sv")):
            vtxt = read_hdl_text(p)
            vnew, changed = patch_upstream_sv(vtxt, pl.endswith(".v"))
            vnew, m_changed = rewrite_mif_and_mem_refs(vnew, p, args.repo, out_src, mem_files)
            vnew, c_def1 = inject_vhdl_default_ones(vnew, vhdl_def1)
            changed = changed or m_changed or c_def1
            if changed or ("\r" in open(p, "rb").read().decode("utf-8", errors="ignore").replace("\r\n", "")):
                orig_d = os.path.dirname(os.path.abspath(p))
                if orig_d not in inc_dirs:
                    inc_dirs.append(orig_d)
                out_v = os.path.join(out_src, f"p{idx}_" + os.path.basename(p))
                open(out_v, "w").write(vnew)
                patched_files.append((k, out_v))
                continue
        patched_files.append((k, p))
    files = patched_files
    freqs = extract_pll_freqs(args.repo)
    sol = solve_mmcm(freqs)
    generate_pll_sv(sol, os.path.join(out_src, "pll.sv"))
    _, _, n_hps = patch_emu_and_build_adapter(emu_path, args.repo, args.core, out_src, mem_files)
    if vhdl_def1:
        _ep = os.path.join(out_src, "emu_patched.sv")
        _et, _ec = inject_vhdl_default_ones(open(_ep, "r", errors="ignore").read(), vhdl_def1)
        if _ec:
            open(_ep, "w").write(_et)
    tcl_path = generate_vivado_tcl(args.core, args.dirtfox, build_dir, out_src, files, inc_dirs, macros, args.jobs, mem_files)
    kvcore_path = os.path.join(args.out_root, args.core, f"{args.core}.kvcore")
    write_kvcore_manifest(args.core, args.category, kvcore_path)
    print(f"PREPARED {args.core:14s} cat={args.category:8s} files={len(files):3d} hps_sub={n_hps} pll_c0={freqs.get(0,50.0):.3f}MHz err={sol['err_pct']:.3f}%")
    if args.prepare_only:
        return 0
    log_path = os.path.join(args.out_root, args.core, "vivado.log")
    env = os.environ.copy()
    env["LD_LIBRARY_PATH"] = "/data/misterplex/compat-lib:" + env.get("LD_LIBRARY_PATH", "")
    rc = subprocess.call([VIVADO_BIN, "-mode", "batch", "-nojournal", "-log", log_path, "-source", tcl_path], cwd=args.dirtfox, env=env)
    if rc != 0:
        print(f"VIVADO_FAIL {args.core} rc={rc} log={log_path}", file=sys.stderr)
        return rc
    bit_file = os.path.join(build_dir, f"mister_{args.core}_kv260.runs", "impl_1", f"mister_{args.core}_kv260_bd_wrapper.bit")
    bif_path = os.path.join(build_dir, f"{args.core}.bif")
    open(bif_path, "w").write(f"all:\n{{\n  [destination_device = pl] {bit_file}\n}}\n")
    bin_out = os.path.join(args.out_root, args.core, f"mister_{args.core}_kv260.bit.bin")
    if not os.path.exists(bit_file):
        print(f"BIT_MISSING {args.core} {bit_file}", file=sys.stderr)
        return 1
    rc2 = subprocess.call([BOOTGEN_BIN, "-image", bif_path, "-arch", "zynqmp", "-o", bin_out, "-w"], env=env)
    if rc2 != 0:
        print(f"BOOTGEN_FAIL {args.core} rc={rc2}", file=sys.stderr)
        return rc2
    print(f"BUILT_OK {args.core} -> {bin_out} ({os.path.getsize(bin_out)} bytes)")
    return 0

if __name__ == "__main__":
    sys.exit(main())
