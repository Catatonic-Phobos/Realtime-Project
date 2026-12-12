// Checks the tuner's pitch detector on synthetic tones.
#define NOMINMAX
#include "tuner.h"
#include <cmath>
#include <cstdio>
#include <vector>

static int fails = 0;
static unsigned g_rate = 0;
static TunerReading g_last;
static void Check(bool ok, const char* what) { if (!ok) { printf("FAIL: %s (rate %u: valid=%d hz=%.2f note=%d cents=%.1f)\n", what, g_rate, g_last.valid, g_last.hz, g_last.midiNote, g_last.cents); ++fails; } }

static TunerReading Tone(double hz, unsigned rate, double harmonic2 = 0.0) {
    const size_t n = TunerSamplesNeeded(rate);
    std::vector<float> x(n);
    for (size_t i = 0; i < n; ++i) {
        const double t = (double)i / rate;
        x[i] = (float)(0.4 * std::sin(2 * 3.14159265358979 * hz * t) +
                       harmonic2 * std::sin(2 * 3.14159265358979 * 2 * hz * t));
    }
    g_rate = rate; return g_last = TunerAnalyze(x.data(), n, rate);
}

int main() {
    for (unsigned rate : { 44100u, 48000u, 96000u, 192000u }) {
        TunerReading a = Tone(440.0, rate);
        Check(a.valid && a.midiNote == 69 && std::fabs(a.cents) < 2, "A4 440 Hz");
        TunerReading e = Tone(82.41, rate, 0.3);     // low E guitar with a strong 2nd harmonic
        Check(e.valid && e.midiNote == 40 && std::fabs(e.cents) < 3, "E2 82.41 Hz");
        TunerReading b = Tone(32.70, rate);          // low C1... bass range
        Check(b.valid && b.midiNote == 24 && std::fabs(b.cents) < 5, "C1 32.7 Hz");
        TunerReading a0 = Tone(27.50, rate);           // A0, below a standard 5-string B0
        Check(a0.valid && a0.midiNote == 21 && std::fabs(a0.cents) < 4, "A0 27.5 Hz");
        TunerReading f0 = Tone(23.12, rate, 0.3);      // F#0, drop tunings
        Check(f0.valid && f0.midiNote == 18 && std::fabs(f0.cents) < 6, "F#0 23.12 Hz");
        TunerReading s = Tone(440.0 * std::pow(2.0, 20.0 / 1200.0), rate);   // +20 cents
        Check(s.valid && s.midiNote == 69 && s.cents > 17 && s.cents < 23, "A4 +20 cents");
        TunerReading f = Tone(329.63 * std::pow(2.0, -30.0 / 1200.0), rate); // E4 -30 cents
        Check(f.valid && f.midiNote == 64 && f.cents < -26 && f.cents > -34, "E4 -30 cents");
    }
    std::vector<float> silence(TunerSamplesNeeded(48000), 0.0f);
    Check(!TunerAnalyze(silence.data(), silence.size(), 48000).valid, "silence is not a note");
    printf(fails ? "tuner tests FAILED\n" : "tuner: all checks passed\n");
    return fails ? 1 : 0;
}
