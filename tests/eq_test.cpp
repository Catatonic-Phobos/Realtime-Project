// Checks the EQ against its own analytic response and for bypass behaviour.
#define NOMINMAX
#include "eq.h"
#include <cstdio>
#include <vector>

static int fails = 0;
static void Check(bool ok, const char* what) { if (!ok) { printf("FAIL: %s\n", what); ++fails; } }

static double MeasureDb(const EqParams& p, double hz, double fs) {
    EqState st; st.Update(p, fs);
    const size_t n = (size_t)fs;                      // 1 s
    std::vector<float> x(n * 2);
    for (size_t i = 0; i < n; ++i) x[i * 2] = x[i * 2 + 1] = (float)(0.25 * std::sin(2 * 3.14159265358979 * hz * i / fs));
    st.Process(x.data(), n);
    double e = 0, e0 = 0;
    for (size_t i = n / 2; i < n; ++i) { e += (double)x[i * 2] * x[i * 2]; e0 += 0.0625 * std::sin(2 * 3.14159265358979 * hz * i / fs) * std::sin(2 * 3.14159265358979 * hz * i / fs); }
    return 10.0 * std::log10(e / e0);
}

int main() {
    const double fs = 48000;
    EqParams p; p.on = true;
    // flat: identical samples
    {
        EqState st; st.Update(p, fs);
        std::vector<float> x(2048), y;
        for (size_t i = 0; i < x.size(); ++i) x[i] = (float)std::sin(i * 0.05);
        y = x; st.Process(y.data(), 1024);
        Check(x == y, "flat EQ leaves samples untouched");
    }
    p.gain[1] = 6.0f; p.freq[1] = 1000.0f; p.q[1] = 1.0f;
    Check(std::fabs(MeasureDb(p, 1000, fs) - 6.0) < 0.2, "peak +6 dB at its centre");
    Check(std::fabs(MeasureDb(p, 1000, fs) - EqResponseDb(p, 1000, fs)) < 0.2, "measured == analytic (peak)");
    Check(std::fabs(MeasureDb(p, 60, fs)) < 0.5, "peak leaves far bass alone");
    // the Anti-Equalizer centres, each measured at its own frequency
    {
        const double centres[kEqBands] = { 33, 66, 333, 666, 1111, 3333, 6666, 11111 };
        for (int b = 0; b < kEqBands; ++b) {
            EqParams q; q.on = true; q.gain[b] = (b % 2) ? 7.0f : -9.0f;
            Check(std::fabs(q.freq[b] - centres[b]) < 0.5, "default centre frequency");
            const double m = MeasureDb(q, centres[b], fs);
            Check(std::fabs(m - q.gain[b]) < 0.4, "band gain at its own centre");
            Check(std::fabs(m - EqResponseDb(q, centres[b], fs)) < 0.3, "measured == analytic");
        }
        EqParams q; q.on = true; q.gain[3] = 6.0f;               // 666 Hz must not move 66 Hz or 6666 Hz
        Check(std::fabs(MeasureDb(q, 66, fs)) < 0.7, "band 666 leaves 66 Hz alone");
        Check(std::fabs(MeasureDb(q, 6666, fs)) < 0.7, "band 666 leaves 6666 Hz alone");
    }
    p = EqParams(); p.on = true;
    // off: Update reports inactive
    p.on = false; EqState off; off.Update(p, fs);
    Check(!off.Active(), "EQ off is inactive");
    printf(fails ? "eq tests FAILED\n" : "eq: all checks passed\n");
    return fails ? 1 : 0;
}
