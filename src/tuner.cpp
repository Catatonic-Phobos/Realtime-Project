#define NOMINMAX
#include "tuner.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace {
constexpr int kWindow = 2048;     // analysis window (decimated samples): >2 periods of the lowest note
constexpr int kTauMax = 1300;     // lowest pitch ~18 Hz at 24 kHz (below a 5-string bass B0)
constexpr unsigned kTargetRate = 24000;

int Decimation(unsigned sampleRate) { return std::max(1, (int)std::lround(sampleRate / (double)kTargetRate)); }
}

size_t TunerSamplesNeeded(unsigned sampleRate) {
    return (size_t)(kWindow + kTauMax + 8) * Decimation(sampleRate);
}

TunerReading TunerAnalyze(const float* x, size_t n, unsigned sampleRate) {
    TunerReading out;
    const int k = Decimation(sampleRate);
    const int need = kWindow + kTauMax + 8;
    if (!x || n < (size_t)need * k) return out;

    // Box-filter decimation to ~24 kHz (also a cheap anti-alias)
    std::vector<float> d(need);
    const float* src = x + (n - (size_t)need * k);
    double energy = 0.0;
    for (int i = 0; i < need; ++i) {
        float acc = 0.0f;
        for (int j = 0; j < k; ++j) acc += src[(size_t)i * k + j];
        d[i] = acc / k;
        energy += (double)d[i] * d[i];
    }
    if (std::sqrt(energy / need) < 0.004) return out;   // silence / noise floor

    // YIN: difference function and cumulative mean normalisation
    std::vector<float> diff(kTauMax + 1, 0.0f);
    for (int tau = 1; tau <= kTauMax; ++tau) {
        double sum = 0.0;
        for (int j = 0; j < kWindow; ++j) {
            const double dd = (double)d[j] - d[j + tau];
            sum += dd * dd;
        }
        diff[tau] = (float)sum;
    }
    std::vector<float> cm(kTauMax + 1, 1.0f);
    double running = 0.0;
    for (int tau = 1; tau <= kTauMax; ++tau) {
        running += diff[tau];
        cm[tau] = running > 0.0 ? (float)(diff[tau] * tau / running) : 1.0f;
    }

    int best = -1;
    for (int tau = 20; tau < kTauMax; ++tau) {          // 20 -> ~1.2 kHz ceiling
        if (cm[tau] < 0.15f) {
            while (tau + 1 < kTauMax && cm[tau + 1] < cm[tau]) ++tau;
            best = tau;
            break;
        }
    }
    if (best < 0) return out;

    // Parabolic refinement
    float t = (float)best;
    if (best > 1 && best < kTauMax) {
        const float a = cm[best - 1], b = cm[best], c = cm[best + 1];
        const float den = a - 2.0f * b + c;
        if (std::fabs(den) > 1e-9f) t += 0.5f * (a - c) / den;
    }
    const float hz = (float)sampleRate / (float)k / t;
    if (hz < 18.0f || hz > 1500.0f) return out;

    const double midi = 69.0 + 12.0 * std::log2((double)hz / 440.0);
    const int note = (int)std::lround(midi);
    out.valid = true;
    out.hz = hz;
    out.midiNote = note;
    out.cents = (float)((midi - note) * 100.0);
    return out;
}

const wchar_t* TunerNoteName(int midiNote) {
    static const wchar_t* names[12] = { L"C", L"C#", L"D", L"D#", L"E", L"F",
                                        L"F#", L"G", L"G#", L"A", L"A#", L"B" };
    return names[((midiNote % 12) + 12) % 12];
}

int TunerOctave(int midiNote) { return midiNote / 12 - 1; }
