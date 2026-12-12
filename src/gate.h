#pragma once
// Noise gate for the IN strips, chosen with the display's VIBE page.
//   Vintage Studio  (Old/IS/KOOl) : -60 dBFS, practically transparent
//   Hi-Tech Studio  (H1-SocietY)  : -38 dBFS, floor noise sinks below the threshold
// Pure DSP, zero look-ahead (no added latency). It is a downward expander driven by a
// smooth peak envelope, not an on/off switch: the gain is a continuous function of the
// level, so it never snaps. At or above the threshold the gain is exactly 1.0
// (bit-exact pass-through). Below it the gain falls along a soft knee into a steep
// 1:10 slope, so floor noise ends up 20-50 dB down. No extra fade stage: the tail
// closes with the envelope (120 ms release), the electro-mechanical, Mellotron-like feel.
#include <algorithm>
#include <cmath>

enum class Vibe : int { Vintage = 0, HiTech = 1 };

struct GateParams {
    int preset = (int)Vibe::Vintage;
};

inline float GateThresholdDb(int preset) { return preset == (int)Vibe::HiTech ? -38.0f : -60.0f; }
inline float GateThresholdLin(int preset) { return std::pow(10.0f, GateThresholdDb(preset) / 20.0f); }

struct GateState {
    float env = 1.0f;   // starts "loud": no fade-in on the first block
    float gain = 1.0f;

    static constexpr float kKneeDb = 4.0f;     // soft knee just below the threshold
    static constexpr float kSlope = 9.0f;      // 1:10 expansion (dB of cut per dB below)

    // One sample. `level` is the pre-fader peak of the pair, `thrLin` the threshold.
    float Step(float level, float thrLin, float fs) {
        const float aA = 1.0f - std::exp(-1.0f / (0.002f * fs));   // 2 ms attack
        const float aR = 1.0f - std::exp(-1.0f / (0.120f * fs));   // 120 ms release
        env += (level - env) * (level > env ? aA : aR);
        if (env < 1e-7f) env = 1e-7f;
        if (env >= thrLin) { gain = 1.0f; return gain; }
        const float x = 20.0f * std::log10(env / thrLin);          // dB below the threshold (< 0)
        const float gDb = (x > -kKneeDb) ? -kSlope * x * x / (2.0f * kKneeDb)   // soft knee
                                         : kSlope * (x + kKneeDb * 0.5f);        // steep slope
        gain = std::pow(10.0f, (std::max)(gDb, -90.0f) / 20.0f);
        return gain;
    }
};
