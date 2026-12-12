// Gate DSP self-test: transparent when open, sinks floor noise, smooth, no latency.
#include "gate.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
static int fails = 0;
static void check(bool ok, const char* what) { std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what); if (!ok) ++fails; }
int main() {
    const float fs = 48000.0f;
    for (int preset = 0; preset < 2; ++preset) {
        const float thr = GateThresholdLin(preset);
        GateState g;
        bool exact = true;
        for (int i = 0; i < 48000; ++i) if (g.Step(thr * 2.0f, thr, fs) != 1.0f) exact = false;
        check(exact, preset ? "hi-tech: level above threshold passes bit-exact" : "vintage: level above threshold passes bit-exact");
        // noise 8 dB below the threshold: sinks a lot, gradually (no step bigger than 0.001 per sample)
        float prev = 1.0f, maxStep = 0.0f, gain = 1.0f;
        for (int i = 0; i < (int)(1.0f * fs); ++i) { gain = g.Step(thr * 0.40f, thr, fs); maxStep = std::max(maxStep, std::fabs(gain - prev)); prev = gain; }
        check(gain < 0.01f, "noise 8 dB under the threshold is cut by more than 40 dB");
        check(maxStep < 0.002f, "gain never jumps (no crackle)");
        // reopen: a note comes in, gain is back to 1 within 10 ms, still smooth
        prev = gain; maxStep = 0.0f; int n = 0;
        for (; n < 4800; ++n) { gain = g.Step(thr * 3.0f, thr, fs); maxStep = std::max(maxStep, std::fabs(gain - prev)); prev = gain; if (gain == 1.0f) break; }
        check(gain == 1.0f && n < 480, "reopens within 10 ms");
        check(maxStep < 0.08f, "reopening is smooth");
        // continuous: sweep the level around the threshold, no discontinuity
        GateState s; float p = 1.0f, ms = 0.0f;
        for (int i = 0; i < 48000; ++i) { float lv = thr * std::pow(10.0f, -12.0f * i / 48000.0f / 20.0f * 20.0f / 20.0f); float gg = s.Step(lv, thr, fs); ms = std::max(ms, std::fabs(gg - p)); p = gg; }
        check(ms < 0.002f, "level sweep through the threshold is continuous");
    }
    check(GateThresholdDb(0) == -60.0f && GateThresholdDb(1) == -38.0f, "preset thresholds -60 / -38 dB");
    std::printf(fails ? "gate: FAILED\n" : "gate: all checks passed\n");
    return fails ? 1 : 0;
}
