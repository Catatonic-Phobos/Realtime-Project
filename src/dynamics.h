#pragma once
// Compressor / limiter for the OUT strips (VIBE page of the display), in the spirit of
// REAPER's ReaLimit "constant gain": the make-up follows the threshold so that a
// full-scale input always leaves at full scale. The more it compresses, the more the
// quiet material is raised and the peaks stay put, so the maximum volume does not change.
//   THRESHOLD  0 dB = OFF (exact pass-through), down to -30 dB
//   RATIO      1.5:1 ... 20:1, INF = limiter
//   MAKEUP     AUTO (constant gain) or a fixed value from -12 to +12 dB
// Pure DSP, no look-ahead (no added latency): the gain is a smooth function of the
// level (soft knee, smoothed in dB), so it never snaps. A limiter without look-ahead
// can let a very fast peak through for a fraction of a millisecond; the output stage
// still clamps at full scale.
#include <algorithm>
#include <cmath>

struct DynParams {
    float threshDb = 0.0f;      // 0 = off
    int ratioIdx = 3;           // index into kDynRatios (4:1)
    bool autoMakeup = true;     // constant gain
    float makeupDb = 0.0f;      // used when autoMakeup is false
};

constexpr int kDynRatioCount = 8;
inline float DynRatio(int idx) {
    static const float r[kDynRatioCount] = { 1.5f, 2.0f, 3.0f, 4.0f, 6.0f, 10.0f, 20.0f, 1e9f };
    return r[std::clamp(idx, 0, kDynRatioCount - 1)];
}
inline bool DynIsLimiter(const DynParams& p) { return p.ratioIdx >= kDynRatioCount - 1; }
inline bool DynActive(const DynParams& p) { return p.threshDb < -0.05f; }

// Gain (dB, <= 0) of the static curve for an input level in dBFS, soft knee `knee` dB wide.
inline float DynCurveDb(float xDb, float thrDb, float ratio, float knee = 6.0f) {
    const float over = xDb - thrDb, inv = 1.0f / ratio;
    if (2.0f * over < -knee) return 0.0f;
    if (2.0f * over <= knee) { const float t = over + knee * 0.5f; return (inv - 1.0f) * t * t / (2.0f * knee); }
    return (thrDb + over * inv) - xDb;
}

// Make-up that brings a full-scale input back to full scale
inline float DynAutoMakeupDb(const DynParams& p) { return -DynCurveDb(0.0f, p.threshDb, DynRatio(p.ratioIdx)); }
inline float DynMakeupDb(const DynParams& p) { return p.autoMakeup ? DynAutoMakeupDb(p) : p.makeupDb; }

struct DynState {
    float grDb = 0.0f;       // smoothed gain reduction (<= 0), for the meter
    float mkDb = 0.0f;       // smoothed make-up actually applied

    // Interleaved stereo, in place. The detector is linked (max of L and R).
    void Process(float* st, int frames, const DynParams& p, float fs) {
        const bool on = DynActive(p);
        if (!on && std::fabs(grDb) < 0.005f && std::fabs(mkDb) < 0.005f) { grDb = mkDb = 0.0f; return; }
        const float ratio = DynRatio(p.ratioIdx);
        const bool lim = DynIsLimiter(p);
        const float aA = 1.0f - std::exp(-1.0f / ((lim ? 0.00015f : 0.0015f) * fs));
        const float aR = 1.0f - std::exp(-1.0f / ((lim ? 0.080f : 0.120f) * fs));
        const float aM = 1.0f - std::exp(-1.0f / (0.020f * fs));
        const float mkTarget = on ? DynMakeupDb(p) : 0.0f;
        for (int f = 0; f < frames; ++f) {
            const float lv = (std::max)(std::fabs(st[f * 2]), std::fabs(st[f * 2 + 1]));
            const float xDb = 20.0f * std::log10((std::max)(lv, 1e-6f));
            const float target = on ? DynCurveDb(xDb, p.threshDb, ratio) : 0.0f;
            grDb += (target - grDb) * (target < grDb ? aA : aR);
            mkDb += (mkTarget - mkDb) * aM;
            const float g = std::pow(10.0f, (grDb + mkDb) / 20.0f);
            st[f * 2] *= g;
            st[f * 2 + 1] *= g;
        }
    }
};
