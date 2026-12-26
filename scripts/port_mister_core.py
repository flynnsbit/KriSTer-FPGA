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
    "cyc5_io.sv", "build_id.v", "build_id_num.v", "hq2x.sv", "hq2x_table.sv", "hq2x_buf.sv", "hq2x_in.sv", "hq2x_out.sv", "video_mixer.sv", "arcade_video.v", "scandoubler.v", "screen_rotate.v", "video_freak.sv", "video_cleaner.sv", "gamma_corr.sv", "shadowmask.sv",
}
SYS_EXCLUDE_PREFIXES = ("pll", "soc_system", "vip", "hdmi", "f2h_", "avalon_", "hps_io")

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
        if bn in SYS_EXCLUDE_BASENAMES:
            return True
        if rel.startswith("sys/") or "/sys/" in rel:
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
            div0 = max(2.0, min(128.0, round((vco / f0) * 8.0) / 8.0))
            err = abs((vco / div0) - f0) / f0
            divs = {0: div0}
            for idx in range(1, 6):
                if idx in freqs:
                    fi = freqs[idx]
                    di = max(1, min(128, int(round(vco / fi))))
                    divs[idx] = di
                    err += abs((vco / di) - fi) / fi
                else:
                    divs[idx] = max(1, min(128, int(round(vco / f0))))
            if best is None or err < best[0]:
                best = (err, d, mult_f, vco, divs)
                if err < 1e-4:
                    break
        if best and best[0] < 1e-4:
            break
    err, d, mult_f, vco, divs = best
    return {"divclk": d, "mult_f": mult_f, "vco": vco, "divs": divs, "err_pct": err * 100.0}

def generate_pll_sv(sol, out_path):
    divs = sol["divs"]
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
        f"\t\t.CLK5_DIVIDE     ({int(divs[5])})",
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
        "\t\t.outclk_2(), .outclk_3(), .outclk_4(), .outclk_5(), .locked(locked)",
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

def patch_emu_and_build_adapter(emu_path, repo_dir, core_id, out_dir, sdram_row_low=0):
    bt = "`"
    txt = open(emu_path, "r", errors="ignore").read()
    inc_m = re.search(bt + r'include\s+"([^"]*emu_ports\.vh)"', txt)
    if inc_m:
        vh_path = os.path.join(repo_dir, inc_m.group(1))
        if not os.path.exists(vh_path):
            vh_path = os.path.join(repo_dir, "sys", "emu_ports.vh")
        if os.path.exists(vh_path):
            txt = txt[:inc_m.start()] + open(vh_path, "r", errors="ignore").read() + txt[inc_m.end():]
    txt = txt.replace(bt + 'include "build_id.v"', bt + 'define BUILD_DATE "261225"')
    txt = txt.replace(bt + 'include "build_id_num.v"', bt + 'define BUILD_NUMBER "001"')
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
    # Hoist Quartus-style late localparam/reg declarations & promote procedurally-assigned wires to logic
    body_start = mod_m.end(3) + (len(injected) - len(port_body))
    em_end = re.search(r"\bendmodule\b", patched[body_start:])
    body_end = (body_start + em_end.start()) if em_end else len(patched)
    body = patched[body_start:body_end]
    # Find identifiers procedurally assigned inside module emu (not via continuous assign)
    proc_assigned = set()
    for ln in body.splitlines():
        s = re.sub(r"//.*", "", ln).strip()
        if not s or s.startswith(("assign ", "wire ", "reg ", "logic ", "localparam ", "parameter ")):
            continue
        for am in re.finditer(r"(?:^|[;:\s])([A-Za-z_][A-Za-z0-9_]*)\s*(?:\[[^\]]+\]\s*)?(?:<=|=(?!=))", s):
            proc_assigned.add(am.group(1))
    hoisted_lp = []
    hoisted_reg = []
    new_lines = []
    seen_text = ""
    lp_re = re.compile(r"^\s*localparam\b.*;\s*(?://.*)?$")
    reg_decl_re = re.compile(r"^\s*(?:reg|logic)\s+(?:signed\s+)?(?:\[[^\]]+\]\s*)*([A-Za-z_][A-Za-z0-9_]*(?:\s*(?:\[[^\]]+\]|=\s*[^,;]+))?(?:\s*,\s*[A-Za-z_][A-Za-z0-9_]*(?:\s*(?:\[[^\]]+\]|=\s*[^,;]+))?)*)\s*;\s*(?://.*)?$")
    wire_decl_re = re.compile(r"^(\s*)wire(\s+(?:signed\s+)?(?:\[[^\]]+\]\s*)*)([A-Za-z_][A-Za-z0-9_]*(?:\s*\[[^\]]+\])?(?:\s*,\s*[A-Za-z_][A-Za-z0-9_]*(?:\s*\[[^\]]+\])?)*)(\s*;\s*(?://.*)?)$")
    wire_init_re = re.compile(r"^(\s*)wire(\s+(?:signed\s+)?(?:\[[^\]]+\]\s*)*)([A-Za-z_][A-Za-z0-9_]*)\s*=\s*([^;]+);(\s*(?://.*)?)$")
    wire_ml_init_re = re.compile(r"^(\s*)wire(\s+(?:signed\s+)?(?:\[[^\]]+\]\s*)*)([A-Za-z_][A-Za-z0-9_]*)\s*=(.*)$")
    blk_depth = 0
    struct_depth = 0
    ifdef_depth = 0
    wire_promoted = False
    for ln in body.splitlines():
        nc = re.sub(r"//.*", "", ln)
        s_nc = nc.strip()
        if re.match(r"^`(?:ifdef|ifndef)\b", s_nc):
            ifdef_depth += 1
        elif re.match(r"^`endif\b", s_nc):
            ifdef_depth = max(0, ifdef_depth - 1)
        if re.search(r"\b(?:struct|union|enum)\b.*\{", nc):
            struct_depth += 1
        n_beg = len(re.findall(r"\bbegin\b", nc))
        n_end = len(re.findall(r"\bend\b", nc))
        wm = wire_decl_re.match(ln)
        if wm:
            wnames = [re.match(r"([A-Za-z_][A-Za-z0-9_]*)", w.strip()).group(1) for w in wm.group(3).split(",")]
            if any(w in proc_assigned for w in wnames):
                ln = wm.group(1) + "logic" + wm.group(2) + wm.group(3) + wm.group(4)
                wire_promoted = True
                wm = None
        if lp_re.match(ln) and ifdef_depth == 0:
            hoisted_lp.append(ln.strip())
            continue
        if blk_depth == 0 and struct_depth == 0 and ifdef_depth == 0:
            # Hoist forward-referenced wire decls (prevents Vivado Synth 8-8895 1-bit implicit wire truncation!)
            if wm:
                wnames = [re.match(r"([A-Za-z_][A-Za-z0-9_]*)", w.strip()).group(1) for w in wm.group(3).split(",")]
                if any(re.search(r"(?<!\.)\b" + re.escape(wn) + r"\b", seen_text) for wn in wnames):
                    hoisted_reg.append(ln.strip())
                    continue
            wim = wire_init_re.match(ln)
            if wim:
                wn = wim.group(3)
                if re.search(r"(?<!\.)\b" + re.escape(wn) + r"\b", seen_text):
                    hoisted_reg.append(f"wire{wim.group(2)}{wn};")
                    ln = f"{wim.group(1)}assign {wn} = {wim.group(4)};{wim.group(5)}"
                    new_lines.append(ln)
                    seen_text += "\n" + re.sub(r"//.*", "", ln)
                    blk_depth = max(0, blk_depth + n_beg - n_end)
                    continue
            wml = wire_ml_init_re.match(ln)
            if wml and ";" not in nc:
                wn = wml.group(3)
                if re.search(r"(?<!\.)\b" + re.escape(wn) + r"\b", seen_text):
                    hoisted_reg.append(f"wire{wml.group(2)}{wn};")
                    ln = f"{wml.group(1)}assign {wn} ={wml.group(4)}"
                    new_lines.append(ln)
                    seen_text += "\n" + re.sub(r"//.*", "", ln)
                    blk_depth = max(0, blk_depth + n_beg - n_end)
                    continue
            rm = reg_decl_re.match(ln)
            if rm:
                rnames = [re.match(r"([A-Za-z_][A-Za-z0-9_]*)", p.strip()).group(1) for p in rm.group(1).split(",") if re.match(r"([A-Za-z_][A-Za-z0-9_]*)", p.strip())]
                if any(re.search(r"(?<!\.)\b" + re.escape(rn) + r"\b", seen_text) for rn in rnames):
                    hoisted_reg.append(ln.strip())
                    continue
        new_lines.append(ln)
        seen_text += "\n" + nc
        blk_depth = max(0, blk_depth + n_beg - n_end)
        if struct_depth > 0 and "}" in nc:
            struct_depth = max(0, struct_depth - nc.count("}"))
    hoisted = hoisted_lp + hoisted_reg
    if hoisted or wire_promoted:
        hdr = ("\n// Auto-hoisted late localparam/reg decls for Vivado SV\n" + "\n".join(hoisted) + "\n") if hoisted else "\n"
        patched = patched[:body_start] + hdr + "\n".join(new_lines) + patched[body_end:]
    # Promote any procedurally-assigned emu output ports (e.g., c64 UART_TXD/RTS/DTR) from implicit wire to output logic
    patched, _ = patch_upstream_sv(patched, False)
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
    for opt_in, val in [("UART_RXD","1'b1"),("UART_CTS","1'b0"),("UART_DSR","1'b0"),("OSD_STATUS","1'b0"),("USER_IN","7'd0"),("CLK_AUDIO","CLK_50M"),("AUDIO_IN","1'b0"),("TAPE_IN","1'b0"),("ADC_BUS","4'd0"),("SD_MISO","1'b1"),("SD_CD","1'b1")]:
        if opt_in in port_names: conns.append(f"\t\t.{opt_in}({val})")
    if has_sdram_phy:
        sdram_block = f"""
	wire phy_sdram_clk, phy_sdram_cke, phy_sdram_ncs, phy_sdram_nras, phy_sdram_ncas, phy_sdram_nwe, phy_sdram_dqml, phy_sdram_dqmh;
	wire [1:0] phy_sdram_ba; wire [12:0] phy_sdram_a; wire [15:0] phy_sdram_dq; wire [15:0] phy_dq_out; wire phy_dq_oe;
	assign phy_sdram_dq = phy_dq_oe ? phy_dq_out : 16'hZZZZ;
	kv260_sdram_phy_bridge #(.ROW_LOW({sdram_row_low})) u_sdram_phy (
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

def generate_vivado_tcl(core_id, dirtfox_dir, build_dir, out_src_dir, rtl_files, inc_dirs, macros, jobs):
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
    # Auto-add local include files recursively (fixes apple2, ao486 autogen/defines.v, atarist HD63701_defs.i)
    extra_vh = []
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
                        new_item = ('VERILOG_FILE', ap) if isinstance(item, tuple) else ap
                        extra_vh.append(new_item)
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
    # Extract file-scope typedef enum blocks preceding 'module' into global include (fixes atari7800 detect2600/cart2600)
    unit_typedefs = []
    td_re = re.compile(r"(typedef\s+enum\b[\s\S]*?\}\s*[A-Za-z_][A-Za-z0-9_]*\s*;)", re.M)
    new_rtl_files = []
    for kind, fp in rtl_files:
        if fp.endswith(".sv"):
            with open(fp, "r", errors="ignore") as f:
                svt = f.read()
            mod_pos = svt.find("module ")
            if mod_pos > 0 and ("package " not in svt[:mod_pos]):
                head = svt[:mod_pos]
                tds = list(td_re.finditer(head))
                if tds:
                    for td in tds:
                        unit_typedefs.append(td.group(1))
                    new_head = td_re.sub("// [kv260] moved to unit_typedefs.svh", head)
                    pf = os.path.join(out_src_dir, f"td_{os.path.basename(fp)}")
                    with open(pf, "w") as f:
                        f.write(new_head + svt[mod_pos:])
                    new_rtl_files.append((kind, pf))
                    continue
        new_rtl_files.append((kind, fp))
    rtl_files = new_rtl_files
    if unit_typedefs:
        dedup_td, seen_td = [], set()
        for td_s in unit_typedefs:
            nm = re.search(r"\}\s*([A-Za-z_][A-Za-z0-9_]*)\s*;", td_s)
            key = nm.group(1) if nm else td_s
            if key not in seen_td:
                seen_td.add(key)
                dedup_td.append(td_s)
        td_path = os.path.join(out_src_dir, "unit_typedefs.svh")
        _bt = chr(96)
        with open(td_path, "w") as f:
            f.write(_bt + "ifndef KV260_UNIT_TYPEDEFS_SVH\n" + _bt + "define KV260_UNIT_TYPEDEFS_SVH\n" + "\n".join(dedup_td) + "\n" + _bt + "endif\n")
        inc_rtl = []
        for idx_f, (kind, fp) in enumerate(rtl_files):
            if fp.endswith(".sv"):
                svt = open(fp, "r", errors="ignore").read()
                if "unit_typedefs.svh" not in svt:
                    pf = os.path.join(out_src_dir, f"tdi{idx_f}_{os.path.basename(fp)}")
                    open(pf, "w").write(_bt + 'include "unit_typedefs.svh"\n' + svt)
                    inc_rtl.append((kind, pf))
                    continue
            inc_rtl.append((kind, fp))
        rtl_files = [("SV", td_path)] + inc_rtl

    all_files = kv_rtl + [fp for _, fp in rtl_files]
    files_tcl = " \\\n  ".join([f'"{p}"' for p in all_files])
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
foreach f [get_files -filter {{FILE_TYPE == Verilog && NAME !~ *bd_wrapper.v}}] {{
  set fh [open $f r]; set ftxt [read $fh]; close $fh
  regsub -all -line {{//.*$}} $ftxt "" ftxt_nc
  if {{ ![regexp {{\\mdo\\M}} $ftxt_nc] }} {{
    set_property file_type SystemVerilog $f
  }}
}}
catch {{ set_property library altera_mf [get_files *altera_mf_components.vhd] }}
catch {{ set_property is_global_include false [get_files *unit_typedefs.svh] }}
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
connect_bd_net [get_bd_pins template_0/ddram_clk_out] [get_bd_pins sc_ddram/aclk1]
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
puts $xfh {{set_clock_groups -asynchronous -group [get_clocks -of_objects [get_pins -hier *u_clk_rst/u_mmcm/CLKOUT0]] -group [get_clocks -of_objects [get_pins -hier *u_clk_rst/u_mmcm_dp/CLKOUT0]]}}
puts $xfh {{set core_clks [get_clocks -quiet -of_objects [get_pins -quiet -hier *u_core_emu*/u_mmcm/CLKOUT*]]}}
puts $xfh {{if {{[llength $core_clks] > 0}} {{ set_clock_groups -asynchronous -group [get_clocks -of_objects [get_pins -hier *u_clk_rst/u_mmcm/CLKOUT0]] -group $core_clks }}}}
puts $xfh {{if {{[llength $core_clks] > 0}} {{ set_clock_groups -asynchronous -group [get_clocks -of_objects [get_pins -hier *u_clk_rst/u_mmcm_dp/CLKOUT0]] -group $core_clks }}}}
close $xfh
add_files -fileset constrs_1 -norecurse $xdc_clk
launch_runs synth_1 -jobs {jobs}
wait_on_run synth_1
if {{ [get_property PROGRESS [get_runs synth_1]] != "100%" }} {{ error "synth_1 failed for {core_id}" }}
set tmpl_dcp_src "$build_dir/$proj_name.runs/{proj_name}_bd_template_0_0_synth_1/{proj_name}_bd_template_0_0.dcp"
set tmpl_dcp_dst "$build_dir/$proj_name.gen/sources_1/bd/{proj_name}_bd/ip/{proj_name}_bd_template_0_0/{proj_name}_bd_template_0_0.dcp"
if {{ [file exists $tmpl_dcp_src] && ![file exists $tmpl_dcp_dst] }} {{ file copy -force $tmpl_dcp_src $tmpl_dcp_dst; add_files -norecurse $tmpl_dcp_src }}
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
    # frogger: procedural assignment to inout SDRAM_DQ -> internal reg + continuous assign
    if re.search(r"\binout\b[^;\n]*\bSDRAM_DQ\b", vnew) and re.search(r"\bSDRAM_DQ\s*(?:\}\s*)?<=", vnew):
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
    # c64 rtl/sdram.v: inout reg [15:0] sd_data procedural assignment not permitted in Vivado
    if "inout  reg [15:0]\tsd_data," in vnew and "sd_data <= 16'bZ;" in vnew:
        vnew = vnew.replace("inout  reg [15:0]\tsd_data,", "inout  [15:0]\tsd_data,")
        vnew = vnew.replace("always @(posedge clk) begin", "reg [15:0] sd_data_out = 16'bZ;\nassign sd_data = sd_data_out;\nalways @(posedge clk) begin", 1)
        vnew = vnew.replace("sd_data <=", "sd_data_out <=")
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
    # msx rtl/package.sv: package MSX cannot reference $unit::device_t / DEV_* in IEEE 1800-2017 Vivado SV
    if "package MSX;" in vnew and "function automatic logic [2:0] dev_slots(input device_t d);" in vnew:
        vnew = vnew.replace(
            "function automatic logic [2:0] dev_slots(input device_t d);",
            "function automatic logic [2:0] dev_slots(input logic [4:0] d);\n"
            "        localparam logic [4:0] DEV_OPLL = 5'd1, DEV_SCC = 5'd2, DEV_WD2793 = 5'd3, DEV_MSX2_RAM = 5'd4,\n"
            "            DEV_LATCH_PORT = 5'd5, DEV_PSG = 5'd11, DEV_RESET_STATUS = 5'd13, DEV_TC8566AF = 5'd14,\n"
            "            DEV_OPM = 5'd15, DEV_DAC = 5'd17, DEV_OPL4 = 5'd22;"
        )
        changed = True
    # c64 rtl/sid/sid_filter.sv & sid_tables.sv: Vivado SV rejects 'wire' in function argument lists
    if re.search(r"\bfunction\b[^;\n]*\([^)]*\bwire\b", vnew):
        vnew2 = re.sub(
            r"(\bfunction\b[^;\n]*\()([^)]*\bwire\b[^)]*)(\)\s*;)",
            lambda m: m.group(1) + re.sub(r"\bwire\b", "input logic", m.group(2)) + m.group(3),
            vnew,
        )
        if vnew2 != vnew:
            vnew = vnew2
            changed = True
    # c64 rtl/sid/sid_top.sv: _st_out/p_t_out/ps__out/pst_out procedurally assigned in always @(posedge clk) -> reg
    if "wire  [7:0] _st_out[N*3];" in vnew and "_st_out[v] <= f__st_out;" in vnew:
        for _sig in ("_st_out", "p_t_out", "ps__out", "pst_out"):
            vnew = vnew.replace(f"wire  [7:0] {_sig}[N*3];", f"reg   [7:0] {_sig}[N*3];")
        changed = True
    # c64 rtl/opl3/opl3.sv: hoist initialized local reg counter out of always @(posedge clk) in module timer
    if "module timer #(parameter OPLCLK)" in vnew and "reg [7:0] counter = 0;" in vnew:
        vnew2 = re.sub(
            r"always @\(posedge clk\) begin\s*reg \[7:0\] counter = 0;\s*reg\s+old_act;",
            "reg [7:0] counter = 0;\nreg old_act;\nalways @(posedge clk) begin",
            vnew,
            count=1,
        )
        if vnew2 != vnew:
            vnew = vnew2
            changed = True
    # c64 rtl/c1541/iecdrv_misc.sv: Vivado cannot infer 8-bit/1-bit mixed-width TDP RAM in iecdrv_bitmem -> 8x 1-bit TDP RAMs
    if "module iecdrv_bitmem #(parameter ADDRWIDTH)" in vnew and "ram[address_b_d[ADDRWIDTH+2:3]][address_b_d[2:0]]" in vnew:
        _new_bm = """module iecdrv_bitmem #(parameter ADDRWIDTH)
(
	input	                     clock_a,
	input	     [ADDRWIDTH-1:0] address_a,
	input	               [7:0] data_a,
	input	                     wren_a,
	output               [7:0] q_a,

	input	                     clock_b,
	input	     [ADDRWIDTH+2:0] address_b,
	input	                     data_b,
	input	                     wren_b,
	output                     q_b
);

reg                 wren_a_d;
reg [ADDRWIDTH-1:0] address_a_d;
reg           [7:0] data_a_d;
always @(posedge clock_a) begin
	wren_a_d    <= wren_a;
	address_a_d <= address_a;
	data_a_d    <= data_a;
end

reg                 wren_b_d;
reg [ADDRWIDTH+2:0] address_b_d;
reg                 data_b_d;
reg           [2:0] b_sel_q;
always @(posedge clock_b) begin
	wren_b_d    <= wren_b;
	address_b_d <= address_b;
	data_b_d    <= data_b;
	b_sel_q     <= address_b_d[2:0];
end

wire [7:0] q_a_bits;
wire [7:0] q_b_bits;
genvar b;
generate
	for (b = 0; b < 8; b = b + 1) begin : bit_ram
		reg ram[0:(1<<ADDRWIDTH)-1];
		reg qa_r, qb_r;
		always @(posedge clock_a) begin
			if (wren_a_d) begin
				ram[address_a_d] <= data_a_d[b];
				qa_r <= data_a_d[b];
			end else begin
				qa_r <= ram[address_a_d];
			end
		end
		always @(posedge clock_b) begin
			if (wren_b_d && (address_b_d[2:0] == b[2:0])) begin
				ram[address_b_d[ADDRWIDTH+2:3]] <= data_b_d;
				qb_r <= data_b_d;
			end else begin
				qb_r <= ram[address_b_d[ADDRWIDTH+2:3]];
			end
		end
		assign q_a_bits[b] = qa_r;
		assign q_b_bits[b] = qb_r;
	end
endgenerate

assign q_a = q_a_bits;
assign q_b = q_b_bits[b_sel_q];

endmodule"""
        vnew2 = re.sub(
            r"module iecdrv_bitmem #\(parameter ADDRWIDTH\).*?endmodule",
            _new_bm,
            vnew,
            count=1,
            flags=re.S,
        )
        if vnew2 != vnew:
            vnew = vnew2
            changed = True
    # coco3 rtl/fdc.sv: WR[4] and RD_E[4] procedurally assigned in always @(negedge CLK or negedge RESET_N) -> reg
    if "wire\t\t\tWR[4];" in vnew and "wire\t\t\tRD_E[4];" in vnew:
        vnew = vnew.replace("wire\t\t\tWR[4];", "reg\t\t\tWR[4];").replace("wire\t\t\tRD_E[4];", "reg\t\t\tRD_E[4];")
        changed = True
    if "wire\t\t\tWR[2];" in vnew and "wire\t\t\tRD_E[2];" in vnew:
        vnew = vnew.replace("wire\t\t\tWR[2];", "reg\t\t\tWR[2];").replace("wire\t\t\tRD_E[2];", "reg\t\t\tRD_E[2];")
        changed = True
    # atari7800 rtl/banks2600.sv: Vivado SV does not support unpacked array .sum() reduction method
    if "header_array.sum()" in vnew:
        vnew = vnew.replace(
            "header_array.sum()",
            "(header_array[0] + header_array[1] + header_array[2] + header_array[3] + header_array[4] + header_array[5] + header_array[6] + header_array[7])",
        )
        changed = True
    # c64 rtl/opl3/opl3fm.sv: merge dual-write always blocks on same clk in opl3_mem to avoid DRC MDRV-1
    if "module opl3_mem" in vnew and "ram[addr1 / RATIO][addr1 % RATIO] = data_in1;" in vnew:
        _opl_old = """// Port A
always@(posedge clk) if(we1) ram[addr1 / RATIO][addr1 % RATIO] = data_in1;
always@(posedge clk) data_out1 <= ram[addr1 / RATIO][addr1 % RATIO];

// port B
always@(posedge clk) if(we2) ram[addr2] = data_in2;
always@(posedge clk) data_out2 <= ram[addr2];"""
        _opl_new = """// Merged single-clock dual-port access (avoids Vivado DRC MDRV-1)
always @(posedge clk) begin
	if (we1) ram[addr1 / RATIO][addr1 % RATIO] <= data_in1;
	if (we2) ram[addr2] <= data_in2;
	data_out1 <= ram[addr1 / RATIO][addr1 % RATIO];
	data_out2 <= ram[addr2];
end"""
        if _opl_old in vnew:
            vnew = vnew.replace(_opl_old, _opl_new)
            changed = True
    # atari7800 rtl/cache_ram.v: route cache_ram_tdp_dc_be to altsyncram shim (native per-byte Xilinx BRAM36E2 inference)
    if "module cache_ram_tdp_dc_be" in vnew and "`ifdef ALTERA_RESERVED_QIS" in vnew:
        vnew = vnew.replace("`ifdef ALTERA_RESERVED_QIS", "`ifndef KV260_FORCE_ALTSYNCRAM_OFF")
        changed = True
    # amstrad rtl/Amstrad_motherboard.v: hoist crtc_dout/ppi_dout/kbd_out 8-bit wire decls before T80pa .di() (Vivado implicit 1-bit wire bug!)
    if ".di(crtc_dout & ppi_dout & cpu_din)," in vnew and "wire  [7:0] crtc_dout;" in vnew:
        vnew = vnew.replace("wire  [7:0] crtc_dout;", "// [kv260] hoisted crtc_dout")
        vnew = vnew.replace("wire [7:0] ppi_dout;", "// [kv260] hoisted ppi_dout")
        vnew = vnew.replace("wire [7:0] kbd_out;", "// [kv260] hoisted kbd_out")
        vnew = vnew.replace("T80pa CPU", "wire [7:0] crtc_dout, ppi_dout, kbd_out;\nT80pa CPU", 1)
        changed = True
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
    # gba/psx SyncRamDual & SyncRamDualNotPow2: split single-process TDP RAM into 2 processes with shared variable so Vivado infers BRAM (avoids 519K FF Synth 8-4767 dissolution!)
    if "signal ram : memory_t" in vnew and "ram(addr_b) <= datain_b;" in vnew:
        vnew2 = re.sub(
            r"signal\s+ram\s*:\s*memory_t\s*:=\s*\([^;]+\)\s*;\s*begin\s*(?:--[^\n]*\n)?\s*process\s*\(\s*clk\s*\)\s*begin\s*if\s*\(\s*rising_edge\s*\(\s*clk\s*\)\s*\)\s*then\s*if\s*\(\s*we_a\s*=\s*'1'\s*\)\s*then\s*ram\s*\(\s*addr_a\s*\)\s*<=\s*datain_a\s*;\s*end\s+if\s*;\s*if\s*\(\s*re_a\s*=\s*'1'\s*\)\s*then\s*dataout_a\s*<=\s*ram\s*\(\s*addr_a\s*\)\s*;\s*end\s+if\s*;\s*if\s*\(\s*we_b\s*=\s*'1'\s*\)\s*then\s*ram\s*\(\s*addr_b\s*\)\s*<=\s*datain_b\s*;\s*end\s+if\s*;\s*if\s*\(\s*re_b\s*=\s*'1'\s*\)\s*then\s*dataout_b\s*<=\s*ram\s*\(\s*addr_b\s*\)\s*;\s*end\s+if\s*;\s*end\s+if\s*;\s*end\s+process\s*;",
            """shared variable ram : memory_t := (others => (others => '0'));

begin

   -- Port A
   process(clk)
   begin
      if(rising_edge(clk)) then
         if(we_a = '1') then
            ram(addr_a) := datain_a;
         end if;
         if (re_a = '1') then
            dataout_a <= ram(addr_a);
         end if;
      end if;
   end process;

   -- Port B
   process(clk)
   begin
      if(rising_edge(clk)) then
         if(we_b = '1') then
            ram(addr_b) := datain_b;
         end if;
         if (re_b = '1') then
            dataout_b <= ram(addr_b);
         end if;
      end if;
   end process;""",
            vnew, count=1, flags=re.S
        )
        if vnew2 != vnew:
            vnew = vnew2
            changed = True
    # coco3 OVO.vhd: replace non-constant dynamic slice vin_v((hcpt/8)*5 TO (hcpt/8)*5+4) with 5-bit loop
    if "char_v:=vin_v((hcpt/8)*5 TO (hcpt/8)*5+4);" in vnew:
        vnew = vnew.replace(
            "char_v:=vin_v((hcpt/8)*5 TO (hcpt/8)*5+4);",
            "for ci in 0 to 4 loop char_v(4 - ci) := vin_v((hcpt/8)*5 + ci); end loop;"
        )
        changed = True
    return vnew, changed


def convert_mif_to_hex(mif_path, hex_path):
    """Convert an Altera .mif file to a Vivado $readmemh-compatible .hex file."""
    txt = open(mif_path, "r", errors="ignore").read()
    txt = re.sub(r"--[^\n]*", "", txt)
    txt = re.sub(r"%[^%]*%", "", txt)
    dm = re.search(r"\bDEPTH\s*=\s*(\d+)", txt, re.I)
    wm = re.search(r"\bWIDTH\s*=\s*(\d+)", txt, re.I)
    am = re.search(r"\bADDRESS_RADIX\s*=\s*([A-Z]+)", txt, re.I)
    rm = re.search(r"\bDATA_RADIX\s*=\s*([A-Z]+)", txt, re.I)
    depth = int(dm.group(1)) if dm else 0
    width = int(wm.group(1)) if wm else 8
    base_map = {"HEX": 16, "DEC": 10, "UNS": 10, "BIN": 2, "OCT": 8}
    abase = base_map.get(am.group(1).upper(), 16) if am else 16
    dbase = base_map.get(rm.group(1).upper(), 16) if rm else 16
    cm = re.search(r"\bCONTENT\s+BEGIN\b(.*?)\bEND\s*;", txt, re.I | re.S)
    if not cm or depth <= 0:
        return False
    mem = [0] * depth
    mask = (1 << width) - 1
    for stmt in cm.group(1).split(";"):
        stmt = stmt.strip()
        if not stmt or ":" not in stmt:
            continue
        lhs, rhs = stmt.split(":", 1)
        lhs, rhs = lhs.strip(), rhs.strip()
        vals = [int(tok, dbase) & mask for tok in rhs.split() if tok]
        if not vals:
            continue
        rng = re.match(r"^\[\s*([0-9A-Fa-f]+)\s*\.\.\s*([0-9A-Fa-f]+)\s*\]$", lhs)
        if rng:
            lo, hi = int(rng.group(1), abase), int(rng.group(2), abase)
            for a in range(lo, min(hi + 1, depth)):
                mem[a] = vals[(a - lo) % len(vals)]
        else:
            a0 = int(lhs, abase)
            for i, v in enumerate(vals):
                if 0 <= a0 + i < depth:
                    mem[a0 + i] = v
    ndig = (width + 3) // 4
    with open(hex_path, "w") as fh:
        for v in mem:
            fh.write(f"{v:0{ndig}X}\n")
    return True

def build_mif_hex_map(repo_dir, out_src):
    """Convert all .mif files in repo_dir to Vivado .hex files in out_src."""
    mif_map = {}
    idx = 0
    for rt, _ds, fs in os.walk(repo_dir):
        for fn in sorted(fs):
            if fn.lower().endswith(".mif"):
                full = os.path.join(rt, fn)
                rel = os.path.relpath(full, repo_dir).replace("\\", "/")
                hex_p = os.path.join(out_src, f"mif{idx}_" + os.path.splitext(fn)[0] + ".hex")
                idx += 1
                if convert_mif_to_hex(full, hex_p):
                    mif_map[rel.lower()] = hex_p
                    mif_map[fn.lower()] = hex_p
    return mif_map

def build_mem_file_map(repo_dir):
    """Index .mem/.hex/.bin/.rom/.dat files in repo_dir for $readmemh/$readmemb path resolution."""
    mem_map = {}
    exts = (".mem", ".hex", ".bin", ".rom", ".dat")
    for rt, ds, fs in os.walk(repo_dir):
        ds[:] = [d for d in ds if d != ".git"]
        for fn in sorted(fs):
            if fn.lower().endswith(exts):
                full = os.path.abspath(os.path.join(rt, fn))
                rel = os.path.relpath(full, repo_dir).replace("\\", "/")
                mem_map[rel.lower()] = full
                mem_map.setdefault(fn.lower(), full)
    return mem_map

def rewrite_mem_refs(txt, mem_map):
    """Rewrite relative $readmemh/$readmemb file paths to absolute repo paths so patched files in out_src find them."""
    if not mem_map or "$readmem" not in txt.lower():
        return txt, False
    changed = False
    def _sub(m):
        nonlocal changed
        raw = m.group(2).replace("\\", "/").lstrip("./")
        hit = mem_map.get(raw.lower()) or mem_map.get(os.path.basename(raw).lower())
        if hit and hit != m.group(2):
            changed = True
            return f'{m.group(1)}"{hit}"'
        return m.group(0)
    out = re.sub(r'(\$readmem[bh]\s*\(\s*)"([^"]+)"', _sub, txt, flags=re.I)
    return out, changed

def rewrite_mif_refs(txt, mif_map):
    if not mif_map or ".mif" not in txt.lower():
        return txt, False
    changed = False
    def _sub(m):
        nonlocal changed
        raw = m.group(1).replace("\\", "/").lstrip("./")
        hit = mif_map.get(raw.lower()) or mif_map.get(os.path.basename(raw).lower())
        if hit:
            changed = True
            return f'"{hit}"'
        return m.group(0)
    out = re.sub(r'"([^"]+\.mif)"', _sub, txt, flags=re.I)
    return out, changed

def collect_vhdl_default_one_ports(files):
    """Scan VHDL entities for: (1) IN STD_LOGIC ports defaulting to '1', and (2) exact port-name casing.
    Vivado ties omitted Verilog->VHDL := '1' ports to 0 and matches Verilog->VHDL port names case-sensitively."""
    out = {}
    ent_re = re.compile(r"\bentity\s+([A-Za-z_][A-Za-z0-9_]*)\s+is\b(.*?)\bend\s+(?:entity\s*)?(?:\1\s*)?;", re.I | re.S)
    def1_re = re.compile(r"\b([A-Za-z_][A-Za-z0-9_]*)\s*:\s*in\s+std_logic\s*:=\s*'1'", re.I)
    any_port_re = re.compile(r"^\s*([A-Za-z_][A-Za-z0-9_]*(?:\s*,\s*[A-Za-z_][A-Za-z0-9_]*)*)\s*:\s*(?:in|out|inout|buffer)\b", re.I | re.M)
    for _k, p in files:
        if not p.lower().endswith((".vhd", ".vhdl")):
            continue
        txt = open(p, "r", errors="ignore").read()
        txt_nc = re.sub(r"--[^\n]*", "", txt)
        for m in ent_re.finditer(txt_nc):
            ename = m.group(1)
            body = m.group(2)
            pm_sec = re.search(r"\bport\s*\(", body, re.I)
            if not pm_sec:
                continue
            port_body = body[pm_sec.end():]
            def1 = [pm.group(1) for pm in def1_re.finditer(port_body) if not pm.group(1).lower().startswith("clock")]
            cmap = {}
            for am in any_port_re.finditer(port_body):
                for tok in am.group(1).split(","):
                    tok = tok.strip()
                    if tok:
                        cmap[tok.lower()] = tok
            if def1 or cmap:
                out[ename] = {"def1": def1, "cmap": cmap}
    return out

def inject_vhdl_default_ones(vtxt, vhdl_info):
    """On Verilog/SV named-port instantiations of VHDL entities:
    1. Canonicalize .port( casing to match VHDL entity declaration (fixes Vivado case-sensitive Verilog->VHDL binding).
    2. Inject .port(1'b1) for omitted IN STD_LOGIC := '1' inputs."""
    if not vhdl_info:
        return vtxt, False
    changed = False
    vnew = vtxt
    for ename, info in vhdl_info.items():
        if ename not in vnew:
            continue
        ports = info["def1"]
        cmap = info["cmap"]
        inst_re = re.compile(
            r"(\b" + re.escape(ename) + r"\b\s*(?:#\s*\([^;]*?\)\s*)?[A-Za-z_][A-Za-z0-9_]*\s*\()([^;]*?)(\)\s*;)",
            re.S,
        )
        def _repl(m):
            nonlocal changed
            head, body, tail = m.group(1), m.group(2), m.group(3)
            if "." not in body:
                return m.group(0)
            # 1. Canonicalize port name casing (including escaped .\do -> .DO when VHDL port is uppercase)
            def _fix_case(pm):
                nonlocal changed
                raw_p = pm.group(1).lstrip("\\").strip()
                exact = cmap.get(raw_p.lower())
                if exact and exact != raw_p:
                    changed = True
                    # Re-escape only if exact VHDL name is lowercase 'do'
                    rep_name = "\\do " if exact == "do" else exact
                    return "." + rep_name + pm.group(2)
                return pm.group(0)
            body2 = re.sub(r"\.(\\[A-Za-z_][A-Za-z0-9_]*\s+|[A-Za-z_][A-Za-z0-9_]*)(\s*\()", _fix_case, body)
            # 2. Inject omitted := '1' ports
            missing = [pt for pt in ports if not re.search(r"\." + re.escape(pt) + r"\s*\(", body2, re.I)]
            if missing:
                changed = True
                inj = "".join(f".{pt}(1'b1), " for pt in missing)
                body2 = inj + body2
            return head + body2 + tail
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
    mif_map = build_mif_hex_map(args.repo, out_src)
    mem_map = build_mem_file_map(args.repo)
    # Patch Quartus-permissive VHDL/SV/V idioms for Vivado 2024.1
    patched_files = []
    for idx, (k, p) in enumerate(files):
        pl = p.lower()
        if pl.endswith((".vhd", ".vhdl")):
            vtxt = open(p, "r", errors="ignore").read()
            vnew, changed = patch_upstream_vhd(vtxt)
            vnew, c_mif = rewrite_mif_refs(vnew, mif_map)
            changed = changed or c_mif
            if changed:
                out_v = os.path.join(out_src, f"p{idx}_" + os.path.basename(p))
                open(out_v, "w").write(vnew)
                patched_files.append((k, out_v))
                continue
        elif pl.endswith((".v", ".sv")):
            vtxt = open(p, "r", errors="ignore").read()
            vnew, changed = patch_upstream_sv(vtxt, pl.endswith(".v"))
            vnew, c_def1 = inject_vhdl_default_ones(vnew, vhdl_def1)
            vnew, c_mif = rewrite_mif_refs(vnew, mif_map)
            vnew, c_mem = rewrite_mem_refs(vnew, mem_map)
            changed = changed or c_def1 or c_mif or c_mem
            if changed:
                out_v = os.path.join(out_src, f"p{idx}_" + os.path.basename(p))
                open(out_v, "w").write(vnew)
                patched_files.append((k, out_v))
                continue
        patched_files.append((k, p))
    files = patched_files
    freqs = extract_pll_freqs(args.repo)
    sol = solve_mmcm(freqs)
    generate_pll_sv(sol, os.path.join(out_src, "pll.sv"))
    sdram_row_low = 0
    for _rt, _ds, _fs in os.walk(args.repo):
        if "/sys" in _rt:
            continue
        for _fn in _fs:
            if "sdram" in _fn.lower() and _fn.endswith((".sv", ".v")):
                try:
                    _stxt = open(os.path.join(_rt, _fn), "r", errors="ignore").read()
                    if re.search(r"SDRAM_A\s*<=\s*a\[13:1\]", _stxt):
                        sdram_row_low = 1
                        break
                except OSError:
                    pass
        if sdram_row_low:
            break
    print(f"SDRAM_PHY {args.core}: ROW_LOW={sdram_row_low}")
    _, _, n_hps = patch_emu_and_build_adapter(emu_path, args.repo, args.core, out_src, sdram_row_low=sdram_row_low)
    if vhdl_def1 or mif_map or mem_map:
        _ep = os.path.join(out_src, "emu_patched.sv")
        _et = open(_ep, "r", errors="ignore").read()
        _et, _ec1 = inject_vhdl_default_ones(_et, vhdl_def1)
        _et, _ec2 = rewrite_mif_refs(_et, mif_map)
        _et, _ec3 = rewrite_mem_refs(_et, mem_map)
        if _ec1 or _ec2 or _ec3:
            open(_ep, "w").write(_et)
    tcl_path = generate_vivado_tcl(args.core, args.dirtfox, build_dir, out_src, files, inc_dirs, macros, args.jobs)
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
