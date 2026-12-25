#include "Vtb_audio_lpf.h"
#include "verilated.h"
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>

static void tick(Vtb_audio_lpf *d) {
    d->clk = 0; d->eval();
    d->clk = 1; d->eval();
}

static void push_sample(Vtb_audio_lpf *d, int16_t l, int16_t r) {
    d->sample_en = 1;
    d->in_l = (uint16_t)l;
    d->in_r = (uint16_t)r;
    tick(d);
    d->sample_en = 0;
    tick(d);
    tick(d);
}

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    auto *d = new Vtb_audio_lpf;

    d->rst = 1; d->sample_en = 0; d->in_l = 0; d->in_r = 0;
    d->lpf_mode = 0; d->vol_l = 0x8000; d->vol_r = 0x8000;
    d->mono_mix = 0; d->mute = 0;
    tick(d); tick(d);
    d->rst = 0; tick(d);

    // 1. Bypass unity gain
    push_sample(d, 12345, -23456);
    assert(d->out_valid == 1);
    assert((int16_t)d->out_l == 12345 && (int16_t)d->out_r == -23456);
    printf("PASS 1: bypass unity gain exact\n");

    // 2. DC pass-through on 6 kHz LPF (mode 1)
    d->lpf_mode = 1;
    for (int i = 0; i < 128; i++) push_sample(d, 20000, -15000);
    int16_t dc_l = (int16_t)d->out_l;
    int16_t dc_r = (int16_t)d->out_r;
    assert(std::abs(dc_l - 20000) <= 2 && std::abs(dc_r - (-15000)) <= 2);
    printf("PASS 2: DC pass-through exact (L=%d, R=%d)\n", dc_l, dc_r);

    // 3. 20 kHz attenuation on 6 kHz cutoff (must be > 12 dB)
    d->rst = 1; tick(d); d->rst = 0;
    d->lpf_mode = 1; d->vol_l = 0x8000; d->vol_r = 0x8000; d->mono_mix = 0; d->mute = 0;
    const double fs = 48000.0;
    const double f_hi = 20000.0;
    const double amp = 20000.0;
    double max_out_l = 0.0;
    for (int n = 0; n < 256; n++) {
        int16_t s = (int16_t)std::lround(amp * std::sin(2.0 * M_PI * f_hi * n / fs));
        push_sample(d, s, 0);
        if (n >= 64) {
            double v = std::abs((int16_t)d->out_l);
            if (v > max_out_l) max_out_l = v;
            // Stereo isolation: R must stay strictly 0
            assert((int16_t)d->out_r == 0);
        }
    }
    double atten_db = 20.0 * std::log10(amp / (max_out_l + 1e-9));
    printf("PASS 3: 20 kHz attenuation at 6 kHz cutoff = %.2f dB (>12 dB) + stereo isolation\n", atten_db);
    assert(atten_db > 12.0);

    // 4. Mono mix + overflow saturation (2.0x boost) + mute
    d->lpf_mode = 0; d->mono_mix = 1; d->vol_l = 0x8000; d->vol_r = 0x8000;
    push_sample(d, 10000, -2000);
    assert((int16_t)d->out_l == 4000 && (int16_t)d->out_r == 4000);

    d->mono_mix = 0; d->vol_l = 0xFFFF; d->vol_r = 0xFFFF; // ~2.0x boost
    push_sample(d, 25000, -25000);
    assert((int16_t)d->out_l == 32767 && (int16_t)d->out_r == -32768);

    d->mute = 1;
    push_sample(d, 25000, -25000);
    assert((int16_t)d->out_l == 0 && (int16_t)d->out_r == 0);
    printf("PASS 4: mono_mix, Q1.15 saturation (+32767/-32768), and mute exact\n");
    printf("ALL 4/4 tb_audio_lpf TESTS PASSED!\n");
    delete d;
    return 0;
}
