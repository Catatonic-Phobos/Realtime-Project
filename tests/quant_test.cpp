// 16-bit output conversion: truncation (old) vs rounding with TPDF dither (new)
// on a quiet 1 kHz tone, which is what a bitcrusher-like sound looks like.
#define NOMINMAX
#include "exclusive_stream.h"
#include <cmath>
#include <cstdio>
#include <vector>

static const double kPi = 3.14159265358979323846;

static double Goertzel(const std::vector<float>& x, double hz, double fs) {
    const double w = 2 * kPi * hz / fs, c = 2 * std::cos(w);
    double s1 = 0, s2 = 0;
    for (float v : x) { const double s = v + c * s1 - s2; s2 = s1; s1 = s; }
    return std::sqrt(std::max(0.0, s1 * s1 + s2 * s2 - c * s1 * s2)) / (x.size() / 2.0);
}

int main() {
    const double fs = 48000;
    const size_t n = 48000;
    for (double amp : { 0.05, 0.01, 0.002 }) {
        std::vector<float> in(n * 2);
        for (size_t i = 0; i < n; ++i) in[i * 2] = in[i * 2 + 1] = (float)(amp * std::sin(2 * kPi * 1000.0 * i / fs));

        std::vector<int16_t> oldQ(n * 2), newQ(n * 2);
        for (size_t i = 0; i < n * 2; ++i) oldQ[i] = int16_t(in[i] * 32767.0f);          // previous code
        excl::FromFloat(in.data(), excl::Fmt::S16, n * 2, (BYTE*)newQ.data());           // current code

        auto analyse = [&](const std::vector<int16_t>& q, const char* name) {
            std::vector<float> l(n);
            double err = 0;
            for (size_t i = 0; i < n; ++i) { l[i] = q[i * 2] / 32768.0f; const double d = l[i] - in[i * 2]; err += d * d; }
            const double fund = Goertzel(l, 1000.0, fs);
            double harm = 0;
            for (int h = 2; h <= 12; ++h) { const double g = Goertzel(l, 1000.0 * h, fs); harm += g * g; }
            const double thd = 20 * std::log10(std::sqrt(harm) / fund);
            printf("  %-22s harmonics %6.1f dB below the tone, error %6.1f dBFS rms\n", name, -thd, 10 * std::log10(err / n));
            return -thd;
        };
        printf("tone at %.1f dBFS peak:\n", 20 * std::log10(amp));
        const double a = analyse(oldQ, "truncate (old)");
        const double b = analyse(newQ, "round + TPDF dither");
        if (amp == 0.01 && b < a) printf("  FAIL: dither made harmonics worse\n");
    }
    // digital silence must stay silent
    std::vector<float> z(1000, 0.0f);
    std::vector<int16_t> q(1000, 1);
    excl::FromFloat(z.data(), excl::Fmt::S16, 1000, (BYTE*)q.data());
    bool silent = true;
    for (int16_t v : q) silent = silent && v == 0;
    printf("digital silence stays zero: %s\n", silent ? "yes" : "NO");
    return silent ? 0 : 1;
}
