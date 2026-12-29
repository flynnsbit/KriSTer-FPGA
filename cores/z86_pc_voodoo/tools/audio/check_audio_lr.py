#!/usr/bin/env python3
import sys, subprocess, struct, math, cmath
def analyze(path):
    cmd = ["ffmpeg", "-v", "error", "-i", path, "-ac", "2", "-ar", "48000", "-f", "s16le", "-"]
    raw = subprocess.check_output(cmd)
    n = len(raw) // 4
    if n < 4096: return print(f"{path}: TOO SHORT ({n} frames)")
    fl = [struct.unpack_from("<h", raw, i*4)[0] for i in range(n)]
    fr = [struct.unpack_from("<h", raw, i*4+2)[0] for i in range(n)]
    # Find loudest 1024-sample window (step 2048)
    best_i, best_e = 0, -1
    for i in range(0, n - 1024, 2048):
        e = sum(fl[j]*fl[j] + fr[j]*fr[j] for j in range(i, i+1024))
        if e > best_e: best_e, best_i = e, i
    N = 512; fs = 48000.0
    win = [0.5 - 0.5*math.cos(2*math.pi*k/(N-1)) for k in range(N)]
    def bands(seg):
        x = [seg[k]*win[k] for k in range(N)]
        mags = [(k*fs/N, abs(sum(x[m]*cmath.exp(-2j*math.pi*k*m/N) for m in range(N)))) for k in range(N//2)]
        def rms(f0, f1):
            vals = [m*m for f, m in mags if f0 <= f <= f1]
            return math.sqrt(sum(vals)/(len(vals)+1e-12))
        base = rms(100, 4000) + 1e-12
        img12 = rms(10500, 13500)
        hi16 = rms(16000, 22000)
        return 20*math.log10(img12/base + 1e-12), 20*math.log10(hi16/base + 1e-12), math.sqrt(sum(s*s for s in seg)/N)
    l12, lhi, lrms = bands(fl[best_i:best_i+N])
    r12, rhi, rrms = bands(fr[best_i:best_i+N])
    lr_asym_db = abs(l12 - r12)
    verdict = "CLEAN" if (lr_asym_db < 4.0 and lrms > 200 and rrms > 200) else "CHECK"
    print(f"{path.split('/')[-1]:22s} | rms L/R={lrms:6.0f}/{rrms:6.0f} | 12k_band L/R={l12:+5.1f}/{r12:+5.1f}dB (asym={lr_asym_db:4.1f}dB) | hi16-22k L/R={lhi:+5.1f}/{rhi:+5.1f}dB | {verdict}")
for p in sys.argv[1:]: analyze(p)
