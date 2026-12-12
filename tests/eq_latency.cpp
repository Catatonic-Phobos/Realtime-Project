// Two bell sounds through the strip EQ, off and on: measures the delay between
// input and output (cross-correlation, sample accurate), the filter's group
// delay at the bell pitches, and the CPU cost per audio block.
#define NOMINMAX
#include "eq.h"
#include <chrono>
#include <complex>
#include <cstdio>
#include <vector>

static const double kPi = 3.14159265358979323846;

// Strong curve on every band, so the EQ really works
static EqParams BusyEq() {
    EqParams p; p.on = true;
    const float g[kEqBands] = { 6, -6, 6, -6, 6, -6, 6, -6 };
    for (int b = 0; b < kEqBands; ++b) p.gain[b] = g[b];
    return p;
}

// Bell: a struck tone that decays (two partials, like a small bell)
static void Bell(std::vector<float>& x, double fs, double f0, size_t start, double amp) {
    for (size_t i = start; i < x.size(); ++i) {
        const double t = (double)(i - start) / fs;
        const double env = std::exp(-t * 6.0);
        const double s = std::sin(2 * kPi * f0 * t) + 0.5 * std::sin(2 * kPi * f0 * 2.76 * t);
        x[i] += (float)(amp * env * s);
    }
}

static int BestLag(const std::vector<float>& a, const std::vector<float>& b, int maxLag) {
    int best = 0; double bv = -1e300;
    for (int lag = -maxLag; lag <= maxLag; ++lag) {
        double s = 0;
        for (size_t i = (size_t)maxLag; i + maxLag < a.size(); ++i) s += (double)a[i] * b[i + lag];
        if (s > bv) { bv = s; best = lag; }
    }
    return best;
}

// Phase of the whole chain at f (radians), for the group delay
static double ChainPhase(const EqParams& p, double f, double fs) {
    const double w = 2 * kPi * f / fs;
    std::complex<double> z1 = std::polar(1.0, -w), z2 = std::polar(1.0, -2 * w), h(1, 0);
    for (int b = 0; b < kEqBands; ++b) {
        const EqCoef c = EqDesign(p, b, fs);
        h *= (c.b0 + c.b1 * z1 + c.b2 * z2) / (1.0 + c.a1 * z1 + c.a2 * z2);
    }
    return std::arg(h);
}

int main() {
    const double fs = 48000;
    const size_t n = (size_t)fs;                    // 1 s
    std::vector<float> in(n * 2, 0.0f);
    {
        std::vector<float> m(n, 0.0f);
        Bell(m, fs, 440.0, 2000, 0.30);             // bell 1: A4
        Bell(m, fs, 1250.0, 22000, 0.25);           // bell 2: later, higher
        for (size_t i = 0; i < n; ++i) in[i * 2] = in[i * 2 + 1] = m[i];
    }

    // EQ off: the engine skips Process(); the buffer is the input itself
    EqParams off; off.on = false;
    EqState sOff; sOff.Update(off, fs);
    std::vector<float> outOff = in;
    if (sOff.Active()) sOff.Process(outOff.data(), n);

    // EQ on, in 480-frame blocks (the engine's typical block)
    const EqParams on = BusyEq();
    EqState sOn;
    std::vector<float> outOn = in;
    for (size_t pos = 0; pos < n; pos += 480) {
        const size_t len = std::min<size_t>(480, n - pos);
        sOn.Update(on, fs);
        if (sOn.Active()) sOn.Process(outOn.data() + pos * 2, len);
    }

    std::vector<float> mi(n), mOff(n), mOn(n);
    for (size_t i = 0; i < n; ++i) { mi[i] = in[i * 2]; mOff[i] = outOff[i * 2]; mOn[i] = outOn[i * 2]; }

    double dOff = 0, dOn = 0;
    for (size_t i = 0; i < n; ++i) { dOff = std::max(dOff, (double)std::fabs(mOff[i] - mi[i])); dOn = std::max(dOn, (double)std::fabs(mOn[i] - mi[i])); }
    printf("two bells: 440 Hz at 2000 smp and 1250 Hz at 22000 smp (48 kHz)\n\n");
    printf("EQ OFF  delay vs input: %+d samples (%+.3f ms), max difference %.6f  -> %s\n",
           BestLag(mi, mOff, 200), BestLag(mi, mOff, 200) * 1000.0 / fs, dOff, dOff == 0.0 ? "bit-exact" : "changed");
    printf("EQ ON   delay vs input: %+d samples (%+.3f ms), max difference %.3f (the EQ at work)\n\n",
           BestLag(mi, mOn, 200), BestLag(mi, mOn, 200) * 1000.0 / fs, dOn);

    printf("group delay of the whole 8-band chain with +-6 dB on every band:\n");
    for (double f : { 33.0, 66.0, 333.0, 440.0, 666.0, 1250.0, 3333.0, 6666.0, 11111.0 }) {
        const double h = 0.01 * f;
        double dp = ChainPhase(on, f + h, fs) - ChainPhase(on, f - h, fs);
        if (dp > kPi) dp -= 2 * kPi; if (dp < -kPi) dp += 2 * kPi;
        const double gd = -dp / (2 * kPi * 2 * h);   // seconds
        printf("  %7.0f Hz : %+7.3f ms\n", f, gd * 1000.0);
    }

    // CPU cost: 480-frame stereo blocks, 8 bands
    {
        std::vector<float> blk(480 * 2);
        for (size_t i = 0; i < blk.size(); ++i) blk[i] = (float)std::sin(i * 0.01);
        EqState s; s.Update(on, fs);
        const int reps = 20000;
        const auto t0 = std::chrono::steady_clock::now();
        for (int r = 0; r < reps; ++r) { s.Process(blk.data(), 480); blk[0] += 1e-9f; }
        const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / reps;
        printf("\nCPU: %.1f us per 480-frame block (block lasts 10000 us) = %.3f%% of one core, per strip\n", us, us / 100.0);
    }
    return 0;
}
