// Verilator unit test for kv260_dp_audio (split L/R DP live audio).
#include "Vtb_dp_audio.h"
#include "verilated.h"
#include <cstdio>
#include <cstdint>
#include <vector>
#include <cmath>

static Vtb_dp_audio *d;
static uint64_t sys_cycles = 0;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

struct Word { uint32_t d; uint8_t tid; uint64_t aud_cyc; bool stall; };
static std::vector<Word> words;
static uint64_t aud_cycles = 0;
static bool clk_aud_state = false;

// one clk_sys cycle; clk_aud toggles every clk_sys cycle (clk_aud = clk_sys/2, rising on even)
static void step(bool sample_inputs_drive) {
	(void)sample_inputs_drive;
	d->clk_sys = 0; d->eval();
	// clk_aud changes on clk_sys rising edge (BUFGCE_DIV-like model: toggle)
	// sample the offered subframe before the clk_aud rising edge accepts it
	bool pre_v = d->tvalid, pre_r = d->tready; uint32_t pre_d = d->tdata; uint8_t pre_t = (uint8_t)d->tid;
	d->clk_sys = 1;
	clk_aud_state = !clk_aud_state;
	d->clk_aud = clk_aud_state;
	d->eval();
	sys_cycles++;
	if (clk_aud_state) {
		aud_cycles++;
		if (d->tvalid && d->tready)
			words.push_back({d->tdata, (uint8_t)d->tid, aud_cycles, false});
	}
}

static int16_t sq(uint64_t n, int period, int amp) { return ((n / (period / 2)) & 1) ? -amp : amp; }

// run for 'frames' 48k frames with given sources
static void run(int frames, bool c0_on, bool c1_on, int mode, int mute, int test, bool bp) {
	uint64_t target = words.size(); (void)target;
	for (int f = 0; f < frames * 1024; f++) {
		uint64_t n = sys_cycles;
		// chip sample strobes: YM every 879 clocks (pulse 1), C140 every 2304
		d->c0_ym_stb = (n % 879) < 4; d->c1_ym_stb = (n % 879) < 4;
		d->c0_c140_stb = (n % 2304) == 0; d->c1_c140_stb = (n % 2304) == 0;
		int16_t a0 = c0_on ? sq(n / 879, 16, 12000) : 0;   // ~3.5 kHz-ish tone
		int16_t a1 = c1_on ? sq(n / 879, 64, 6000) : 0;    // ~0.9 kHz tone
		d->c0_ym = a0; d->c0_c140 = c0_on ? sq(n / 2304, 8, 8000) : 0;
		d->c1_ym = a1; d->c1_c140 = c1_on ? sq(n / 2304, 20, 4000) : 0;
		d->audio_mode = mode; d->audio_mute = mute; d->audio_test = test;
		// ZynqMP DP live-audio port paces subframes with TREADY: model one acceptance
		// slot every 256 clk_aud cycles (96 kHz subframes = 48 kHz stereo).
		bool slot = ((aud_cycles % 256) == 0);
		d->tready = slot && (bp ? ((aud_cycles % 768) != 0) : true);
		step(false);
	}
}

struct Dec { int16_t l, r; };
static std::vector<Dec> decode(size_t from, size_t to, bool check_proto) {
	std::vector<Dec> out;
	int blk = -1; // position in block
	int parity_err = 0, pre_err = 0, tid_err = 0, cs_err = 0, cad_err = 0;
	uint64_t last_left = 0;
	Dec cur{};
	size_t idx = 0;
	while (from < to && words[from].tid != 0) from++;
	for (size_t i = from; i < to; i++, idx++) {
		uint32_t w = words[i].d;
		int pre = w & 0xF;
		int tid = words[i].tid;
		bool left = (idx % 2) == 0;
		int p = __builtin_parity(w & 0x7FFFFFF0) ; // bits 30:4
		if (((w >> 31) & 1) != (unsigned)p) parity_err++;
		int16_t s = (int16_t)((w >> 12) & 0xFFFF);
		int c = (w >> 30) & 1;
		if (((w >> 28) & 3) != 0) pre_err++;
		if (left) {
			if (tid != 0) tid_err++;
			if (pre == 1) { if (blk != -1 && blk != 0) pre_err++; blk = 0; }
			else if (pre != 2) pre_err++;
			if (blk >= 0) { int exp = (blk == 25) ? 1 : 0; if (c != exp) cs_err++; }
			if (last_left && words[i].aud_cyc - last_left != 512 && !words[i].stall) {
				// cadence checked separately when no backpressure
			}
			last_left = words[i].aud_cyc;
			cur.l = s;
		} else {
			if (tid != 1) tid_err++;
			if (pre != 3) pre_err++;
			if (blk >= 0) { int exp = (blk == 25) ? 1 : 0; if (c != exp) cs_err++; blk = (blk + 1) % 192; }
			cur.r = s;
			out.push_back(cur);
		}
	}
	if (check_proto) {
		CHECK(parity_err == 0, "parity errors %d", parity_err);
		CHECK(pre_err == 0, "preamble/block errors %d", pre_err);
		CHECK(tid_err == 0, "tid errors %d", tid_err);
		CHECK(cs_err == 0, "channel status errors %d", cs_err);
		printf("  proto: words=%zu parity_err=%d pre_err=%d tid_err=%d cs_err=%d\n", to - from, parity_err, pre_err, tid_err, cs_err);
	}
	return out;
}

static void stats(const char *tag, const std::vector<Dec> &v) {
	double sl = 0, sr = 0; int pl = 0, pr = 0;
	size_t start = v.size() > 400 ? 200 : 0;
	size_t n = 0;
	for (size_t i = start; i < v.size(); i++) { sl += (double)v[i].l * v[i].l; sr += (double)v[i].r * v[i].r; pl = std::max(pl, abs((int)v[i].l)); pr = std::max(pr, abs((int)v[i].r)); n++; }
	printf("  %s: L rms=%.1f peak=%d | R rms=%.1f peak=%d (n=%zu)\n", tag, sqrt(sl / n), pl, sqrt(sr / n), pr, n);
}
static double rms_l(const std::vector<Dec> &v) { double s = 0; size_t n = 0; for (size_t i = 200; i < v.size(); i++) { s += (double)v[i].l * v[i].l; n++; } return sqrt(s / n); }
static double rms_r(const std::vector<Dec> &v) { double s = 0; size_t n = 0; for (size_t i = 200; i < v.size(); i++) { s += (double)v[i].r * v[i].r; n++; } return sqrt(s / n); }

int main(int argc, char **argv) {
	Verilated::commandArgs(argc, argv);
	d = new Vtb_dp_audio;
	d->rst_sys = 1; d->clk_sys = 0; d->clk_aud = 0; d->tready = 1; d->peak_clr = 0; d->pcm_fifo_clr = 0; d->pcm_fifo_pop = 0;
	for (int i = 0; i < 20; i++) step(false);
	d->rst_sys = 0;
	for (int i = 0; i < 20; i++) step(false);

	size_t a, b;
	// 1. split, only cab0
	a = words.size(); run(1500, true, false, 0, 0, 0, false); b = words.size();
	auto s1 = decode(a, b, true); stats("split cab0 only", s1);
	printf("  peaks: cab0=%u cab1=%u frames=%u drops=%u\n", d->peak0, d->peak1, d->frames, d->drops);
	CHECK(rms_l(s1) > 1000, "cab0 tone missing on Left (%.1f)", rms_l(s1));
	CHECK(rms_r(s1) < 1.0, "Right not silent with only cab0 (%.1f)", rms_r(s1));
	CHECK(d->peak0 > 1000 && d->peak1 == 0, "peak regs wrong %u %u", d->peak0, d->peak1);

	// cadence: left-to-left spacing 512 clk_aud
	int cad_bad = 0; uint64_t prev = 0; int cnt = 0;
	for (size_t i = a; i < b; i++) if (words[i].tid == 0) { if (prev && words[i].aud_cyc - prev != 512) cad_bad++; prev = words[i].aud_cyc; cnt++; }
	printf("  cadence: %d left subframes, spacing!=512: %d\n", cnt, cad_bad);
	CHECK(cad_bad == 0, "48 kHz cadence broken");
	CHECK(cnt > 1490 && cnt < 1510, "frame count %d for 1500", cnt);

	// 2. split, only cab1
	d->peak_clr = 1; step(false); d->peak_clr = 0;
	a = words.size(); run(1500, false, true, 0, 0, 0, false); b = words.size();
	auto s2 = decode(a, b, true); stats("split cab1 only", s2);
	printf("  peaks: cab0=%u cab1=%u\n", d->peak0, d->peak1);
	CHECK(rms_r(s2) > 500, "cab1 tone missing on Right (%.1f)", rms_r(s2));
	CHECK(rms_l(s2) < 1.0, "Left not silent with only cab1 (%.1f)", rms_l(s2));

	// 3. split both
	a = words.size(); run(1500, true, true, 0, 0, 0, false); b = words.size();
	auto s3 = decode(a, b, true); stats("split both", s3);
	CHECK(fabs(rms_l(s3) - rms_l(s1)) < 0.02 * rms_l(s1) + 1, "Left differs when cab1 active");
	CHECK(fabs(rms_r(s3) - rms_r(s2)) < 0.02 * rms_r(s2) + 1, "Right differs when cab0 active");

	// 4. blended both
	a = words.size(); run(1500, true, true, 1, 0, 0, false); b = words.size();
	auto s4 = decode(a, b, true); stats("blend both", s4);
	CHECK(rms_l(s4) > 500 && rms_r(s4) > 500, "blend missing audio");

	// 5. blended, only cab0 -> both channels carry cab0
	a = words.size(); run(1500, true, false, 1, 0, 0, false); b = words.size();
	auto s5 = decode(a, b, true); stats("blend cab0 only", s5);
	CHECK(rms_l(s5) > 500 && rms_r(s5) > 500, "blend cab0 only should appear on both channels");
	CHECK(fabs(rms_l(s5) - 0.5 * rms_l(s1)) < 0.03 * rms_l(s1) + 2, "blend level not half (%.1f vs %.1f)", rms_l(s5), rms_l(s1));

	// 6. mute
	a = words.size(); run(800, true, true, 0, 1, 0, false); b = words.size();
	auto s6 = decode(a, b, true); stats("mute", s6);
	CHECK(rms_l(s6) < 1 && rms_r(s6) < 1, "mute not silent");

	// 7. test tones: measure zero crossings -> frequency
	a = words.size(); run(2000, false, false, 0, 0, 1, false); b = words.size();
	auto s7 = decode(a, b, true); stats("test tones", s7);
	int zl = 0, zr = 0;
	for (size_t i = 301; i < s7.size(); i++) { if ((s7[i].l < 0) != (s7[i-1].l < 0)) zl++; if ((s7[i].r < 0) != (s7[i-1].r < 0)) zr++; }
	double secs = (s7.size() - 301) / 48000.0;
	printf("  test tone freq: L %.1f Hz, R %.1f Hz\n", zl / 2 / secs, zr / 2 / secs);
	// rising-edge periods (zero-crossing counts are skewed by FIR settling)
	auto period = [&](bool left) { int prev = -1, cnt = 0, sum = 0; for (size_t i = 301; i < s7.size(); i++) { int a0 = left ? s7[i-1].l : s7[i-1].r, a1 = left ? s7[i].l : s7[i].r; if (a0 < 0 && a1 >= 0) { if (prev >= 0) { sum += (int)i - prev; cnt++; } prev = (int)i; } } return cnt ? (double)sum / cnt : 0; };
	double pl = period(true), pr = period(false);
	printf("  test tone periods: L %.2f samples (%.1f Hz), R %.2f samples (%.1f Hz)\n", pl, 48000 / pl, pr, 48000 / pr);
	CHECK(fabs(pl - 48) < 0.5, "left test tone not 1 kHz");
	CHECK(fabs(pr - 96) < 0.5, "right test tone not 500 Hz");

	// 8. backpressure
	uint8_t drops_before = d->drops;
	a = words.size(); run(1000, true, true, 0, 0, 0, true); b = words.size();
	auto s8 = decode(a, b, true); stats("backpressure", s8);
	printf("  backpressure: drops %u -> %u stalls=%u\n", drops_before, d->drops, d->stalls);

	// 9. 2048-frame 48 kHz PCM FIFO verification (clear, test tones, burst pop, overflow)
	d->pcm_fifo_clr = 1; step(false); d->pcm_fifo_clr = 0; step(false);
	CHECK(d->pcm_fifo_empty == 1 && d->pcm_fifo_count == 0, "FIFO not empty after clr (%u)", d->pcm_fifo_count);
	run(600, false, false, 0, 0, 1, false); // 600 frames of L=1kHz / R=500Hz test tones
	printf("  pcm_fifo after 600 frames: count=%u empty=%u full=%u ovf=%u\n",
	       d->pcm_fifo_count, d->pcm_fifo_empty, d->pcm_fifo_full, d->pcm_fifo_ovf);
	CHECK(d->pcm_fifo_count >= 598 && d->pcm_fifo_count <= 602, "FIFO count wrong: %u", d->pcm_fifo_count);
	std::vector<Dec> fp;
	uint32_t n_avail = d->pcm_fifo_count;
	for (uint32_t i = 0; i < n_avail; i++) {
		uint32_t w = d->pcm_fifo_dout;
		int16_t sl = (int16_t)(w & 0xFFFF);
		int16_t sr = (int16_t)((w >> 16) & 0xFFFF);
		fp.push_back({sl, sr});
		d->pcm_fifo_pop = 1; step(false);
		d->pcm_fifo_pop = 0; step(false); // 2-cycle AXI-Lite read spacing
	}
	// 600*2 = 1200 clk_sys cycles elapsed during drain, so 1 new 48 kHz tick (every 1024 cyc) arrived
	CHECK(d->pcm_fifo_count <= 2, "FIFO count unexpected after draining %u (rem=%u)", n_avail, d->pcm_fifo_count);
	while (!d->pcm_fifo_empty) { d->pcm_fifo_pop = 1; step(false); d->pcm_fifo_pop = 0; step(false); }
	CHECK(d->pcm_fifo_empty == 1 && d->pcm_fifo_count == 0, "FIFO not empty after final drain");
	auto period_vec = [&](const std::vector<Dec>& v, bool left) {
		int prev = -1, cnt = 0, sum = 0;
		for (size_t i = 20; i < v.size(); i++) {
			int a0 = left ? v[i-1].l : v[i-1].r, a1 = left ? v[i].l : v[i].r;
			if (a0 < 0 && a1 >= 0) { if (prev >= 0) { sum += (int)i - prev; cnt++; } prev = (int)i; }
		}
		return cnt ? (double)sum / cnt : 0.0;
	};
	double fpl = period_vec(fp, true), fpr = period_vec(fp, false);
	printf("  pcm_fifo tone periods: L=%.2f (%.1f Hz) R=%.2f (%.1f Hz) rmsL=%.1f rmsR=%.1f\n",
	       fpl, fpl ? 48000.0/fpl : 0.0, fpr, fpr ? 48000.0/fpr : 0.0, rms_l(fp), rms_r(fp));
	CHECK(fabs(fpl - 48.0) < 0.5, "FIFO L test tone not 1 kHz (%.2f)", fpl);
	CHECK(fabs(fpr - 96.0) < 0.5, "FIFO R test tone not 500 Hz (%.2f)", fpr);
	CHECK(rms_l(fp) > 5000 && rms_r(fp) > 5000, "FIFO tone RMS too low");

	// Overflow test: run 2100 frames without popping
	d->pcm_fifo_clr = 1; step(false); d->pcm_fifo_clr = 0;
	run(2100, false, false, 0, 0, 1, false);
	printf("  pcm_fifo overflow test: count=%u full=%u ovf=%u\n", d->pcm_fifo_count, d->pcm_fifo_full, d->pcm_fifo_ovf);
	CHECK(d->pcm_fifo_full == 1 && d->pcm_fifo_count == 2048 && d->pcm_fifo_ovf >= 50, "FIFO overflow check failed");

	printf(fails ? "RESULT: %d FAILURES\n" : "RESULT: ALL TESTS PASSED\n", fails);
	return fails ? 1 : 0;
}
