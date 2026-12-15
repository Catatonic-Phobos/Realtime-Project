#include "../src/dynamics.h"
#include <cstdio>
#include <vector>

static int fails = 0;
static void Check(bool ok, const char* what, double a = 0, double b = 0) {
    std::printf("%s: %s", ok ? "ok  " : "FAIL", what);
    if (a != 0 || b != 0) std::printf("  (%.3f, expected %.3f)", a, b);
    std::printf("\n");
    if (!ok) ++fails;
}
// 997 Hz sine at `dbfs`, `secs` long; returns the peak (dBFS) of the last 0.5 s after processing
static double Run(DynParams p, double dbfs, double secs = 3.0, double* overshootDb = nullptr) {
    const float fs = 48000.0f;
    DynState s;
    const int n = (int)(secs * fs);
    std::vector<float> x(n * 2);
    const double a = std::pow(10.0, dbfs / 20.0);
    for (int i = 0; i < n; ++i) x[i * 2] = x[i * 2 + 1] = (float)(a * std::sin(2.0 * 3.14159265358979 * 997.0 * i / fs));
    for (int i = 0; i < n; i += 128) s.Process(&x[i * 2], std::min(128, n - i), p, fs);
    double pk = 0, first = 0;
    for (int i = n - (int)(fs / 2); i < n; ++i) pk = std::max(pk, (double)std::fabs(x[i * 2]));
    for (int i = 0; i < (int)(fs * 0.02); ++i) first = std::max(first, (double)std::fabs(x[i * 2]));
    if (overshootDb) *overshootDb = 20.0 * std::log10(first + 1e-9);
    return 20.0 * std::log10(pk + 1e-9);
}

int main() {
    { // off = bit-exact
        DynParams p; DynState s; std::vector<float> x(1024), y;
        for (size_t i = 0; i < x.size(); ++i) x[i] = std::sin(0.01f * i) * 0.7f;
        y = x; s.Process(y.data(), 512, p, 48000.0f);
        Check(y == x, "threshold 0 dB (OFF) passes bit-exact");
    }
    { DynParams p; p.threshDb = -12; p.ratioIdx = 7;
      Check(std::fabs(DynMakeupDb(p) - 12.0f) < 0.01f, "limiter -12 dB: auto make-up = +12 dB", DynMakeupDb(p), 12.0); }
    { DynParams p; p.threshDb = -20; p.ratioIdx = 3;
      Check(std::fabs(DynMakeupDb(p) - 15.0f) < 0.01f, "4:1 at -20 dB: auto make-up = +15 dB", DynMakeupDb(p), 15.0); }
    { DynParams p; p.threshDb = -12; p.ratioIdx = 7; double pk = Run(p, 0.0);
      Check(std::fabs(pk - 0.0) < 0.5, "limiter: 0 dBFS in leaves at 0 dBFS (constant gain)", pk, 0.0); }
    { DynParams p; p.threshDb = -20; p.ratioIdx = 3; double pk = Run(p, 0.0);
      Check(std::fabs(pk - 0.0) < 0.5, "4:1: 0 dBFS in leaves at 0 dBFS", pk, 0.0); }
    { DynParams p; p.threshDb = -12; p.ratioIdx = 7; double pk = Run(p, -40.0);
      Check(std::fabs(pk - (-28.0)) < 0.5, "quiet material below the knee is raised by the make-up", pk, -28.0); }
    { DynParams p; p.threshDb = -12; p.ratioIdx = 3; double pk = Run(p, -6.0);
      // over = 6 dB -> out = -12 + 6/4 = -10.5, plus auto make-up 9 dB
      Check(std::fabs(pk - (-1.5)) < 0.7, "4:1 at -12: -6 dBFS in -> -1.5 dBFS out", pk, -1.5); }
    { DynParams p; p.threshDb = -12; p.ratioIdx = 7; p.autoMakeup = false; p.makeupDb = -3.0f; double pk = Run(p, 0.0);
      Check(std::fabs(pk - (-15.0)) < 0.5, "manual make-up -3 dB: limiter holds -12, output -15", pk, -15.0); }
    { DynParams p; p.threshDb = -12; p.ratioIdx = 7; double over = 0; Run(p, 0.0, 1.0, &over);
      std::printf("info: limiter transient overshoot in the first 20 ms: %+.2f dBFS (output stage clamps at 0)\n", over);
      Check(over < 6.0, "limiter overshoot stays within 6 dB before the clamp", over, 6.0); }
    std::puts(fails ? "CHECKS FAILED" : "all checks passed");
    return fails ? 1 : 0;
}
