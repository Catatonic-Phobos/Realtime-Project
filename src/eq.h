#pragma once
// Eight-band graphic EQ on the Anti-Equalizer centres (33, 66, 333, 666, 1111,
// 3333, 6666 and 11111 Hz), each a peaking RBJ biquad. Zero look-ahead: no added latency, only the phase shift any analog
// EQ has. A band at 0 dB costs nothing, and a strip with the EQ off skips this
// code entirely (bit-exact bypass).
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

constexpr int kEqBands = 8;
constexpr float kEqMaxGainDb = 15.0f;

struct EqParams {
    bool on = false;
    float freq[kEqBands] = { 33.0f, 66.0f, 333.0f, 666.0f, 1111.0f, 3333.0f, 6666.0f, 11111.0f };   // Hz
    float gain[kEqBands] = {};                                      // dB
    float q[kEqBands]    = { 1.1f, 1.1f, 1.1f, 1.1f, 1.1f, 1.1f, 1.1f, 1.1f };
};

// The centres are fixed (graphic EQ); min == max keeps loaded files honest
inline float EqFreqMin(int b) { return EqParams().freq[b]; }
inline float EqFreqMax(int b) { return EqParams().freq[b]; }
inline bool EqIsShelf(int) { return false; }

struct EqCoef { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };

inline EqCoef EqDesign(const EqParams& p, int band, double fs) {
    EqCoef c;
    const double gdb = p.gain[band];
    if (std::fabs(gdb) < 0.01) return c;                       // flat: identity
    const double A = std::pow(10.0, gdb / 40.0);
    const double w0 = 2.0 * 3.14159265358979323846 * (std::min<double>)(p.freq[band], fs * 0.45) / fs;
    const double cs = std::cos(w0), sn = std::sin(w0);
    const double alpha = sn / (2.0 * (std::max)(0.1, (double)p.q[band]));
    double b0, b1, b2, a0, a1, a2;
    if (!EqIsShelf(band)) {                                     // peaking
        b0 = 1 + alpha * A;  b1 = -2 * cs;  b2 = 1 - alpha * A;
        a0 = 1 + alpha / A;  a1 = -2 * cs;  a2 = 1 - alpha / A;
    } else {
        const double sA = 2.0 * std::sqrt(A) * alpha;
        if (band == 0) {                                        // low shelf
            b0 = A * ((A + 1) - (A - 1) * cs + sA);
            b1 = 2 * A * ((A - 1) - (A + 1) * cs);
            b2 = A * ((A + 1) - (A - 1) * cs - sA);
            a0 = (A + 1) + (A - 1) * cs + sA;
            a1 = -2 * ((A - 1) + (A + 1) * cs);
            a2 = (A + 1) + (A - 1) * cs - sA;
        } else {                                                // high shelf
            b0 = A * ((A + 1) + (A - 1) * cs + sA);
            b1 = -2 * A * ((A - 1) + (A + 1) * cs);
            b2 = A * ((A + 1) + (A - 1) * cs - sA);
            a0 = (A + 1) - (A - 1) * cs + sA;
            a1 = 2 * ((A - 1) - (A + 1) * cs);
            a2 = (A + 1) - (A - 1) * cs - sA;
        }
    }
    c.b0 = b0 / a0; c.b1 = b1 / a0; c.b2 = b2 / a0; c.a1 = a1 / a0; c.a2 = a2 / a0;
    return c;
}

// Magnitude of the whole chain at `f` Hz, in dB (for the display's curve)
inline float EqResponseDb(const EqParams& p, double f, double fs) {
    const double w = 2.0 * 3.14159265358979323846 * f / fs;
    const double c1 = std::cos(w), s1 = std::sin(w), c2 = std::cos(2 * w), s2 = std::sin(2 * w);
    double db = 0.0;
    for (int b = 0; b < kEqBands; ++b) {
        if (std::fabs(p.gain[b]) < 0.01f) continue;
        const EqCoef c = EqDesign(p, b, fs);
        const double nr = c.b0 + c.b1 * c1 + c.b2 * c2, ni = -(c.b1 * s1 + c.b2 * s2);
        const double dr = 1.0 + c.a1 * c1 + c.a2 * c2, di = -(c.a1 * s1 + c.a2 * s2);
        db += 10.0 * std::log10((nr * nr + ni * ni) / (dr * dr + di * di));
    }
    return (float)db;
}

// Audio-thread state of one strip's EQ
struct EqState {
    EqParams cached;
    EqCoef c[kEqBands];
    bool used[kEqBands] = {};
    bool wasOn = false;
    double z[2][kEqBands][2] = {};

    // Cheap enough to call every block; recomputes only on a change.
    void Update(const EqParams& p, double fs) {
        if (!p.on) { wasOn = false; return; }
        if (!wasOn) { std::memset(z, 0, sizeof(z)); wasOn = true; cached.on = false; }
        for (int b = 0; b < kEqBands; ++b) {
            if (cached.freq[b] != p.freq[b] || cached.gain[b] != p.gain[b] || cached.q[b] != p.q[b] || !cached.on) {
                cached.freq[b] = p.freq[b]; cached.gain[b] = p.gain[b]; cached.q[b] = p.q[b];
                c[b] = EqDesign(p, b, fs);
                used[b] = std::fabs(p.gain[b]) >= 0.01f;
            }
        }
        cached.on = true;
    }
    bool Active() const { return wasOn; }

    // Interleaved stereo, in place (transposed direct form II)
    void Process(float* st, size_t frames) {
        for (int b = 0; b < kEqBands; ++b) {
            if (!used[b]) continue;
            const EqCoef& k = c[b];
            for (int ch = 0; ch < 2; ++ch) {
                double z1 = z[ch][b][0], z2 = z[ch][b][1];
                for (size_t i = 0; i < frames; ++i) {
                    const double x = st[i * 2 + ch];
                    const double y = k.b0 * x + z1;
                    z1 = k.b1 * x - k.a1 * y + z2;
                    z2 = k.b2 * x - k.a2 * y;
                    st[i * 2 + ch] = (float)y;
                }
                z[ch][b][0] = z1; z[ch][b][1] = z2;
            }
        }
    }
};
