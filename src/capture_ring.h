#pragma once
#include <algorithm>
#include <vector>
#include "wasapi_engine.h"

// Simple stereo float32 ring buffer with independent read cursors per output
struct StereoRingBuffer {
    std::vector<float> data;
    size_t capacityFrames = 0;
    size_t writePos = 0;
    size_t readPos[WasapiEngine::MAX_OUTPUTS] = {0};
    size_t countFrames[WasapiEngine::MAX_OUTPUTS] = {0};
    bool primed[WasapiEngine::MAX_OUTPUTS] = {};
    size_t underruns = 0;
    // Clock follower, one per output (used with prime > 0): the capture device and
    // the output run on their own crystals, so the ring is read at a ratio that
    // keeps its fill constant (cubic interpolation, no skipped or repeated blocks).
    double frac[WasapiEngine::MAX_OUTPUTS] = {};
    double fill[WasapiEngine::MAX_OUTPUTS] = {};     // smoothed fill, frames
    double trim[WasapiEngine::MAX_OUTPUTS] = {};     // learned clock offset

    void Init(size_t frames) {
        capacityFrames = frames;
        data.assign(frames * 2, 0.0f);
        writePos = 0;
        for (int o = 0; o < WasapiEngine::MAX_OUTPUTS; ++o) {
            readPos[o] = 0;
            countFrames[o] = 0;
            primed[o] = false;
            frac[o] = fill[o] = trim[o] = 0.0;
        }
        underruns = 0;
    }

    void Push(const float* src, size_t frames) {
        for (size_t i = 0; i < frames; ++i) {
            for (int o = 0; o < WasapiEngine::MAX_OUTPUTS; ++o) {
                if (countFrames[o] == capacityFrames) {
                    readPos[o] = (readPos[o] + 1) % capacityFrames;
                    --countFrames[o];
                }
                ++countFrames[o];
            }
            data[writePos * 2] = src[i * 2];
            data[writePos * 2 + 1] = src[i * 2 + 1];
            writePos = (writePos + 1) % capacityFrames;
        }
    }

    // prime > 0: jitter buffer for outputs that pull tiny blocks (WASAPI
    // Exclusive). Reading starts once `prime` frames are queued and, if the
    // queue runs dry, waits to refill instead of mixing in scattered gaps.
    void ReadFollowing(int o, float* dst, size_t frames, size_t target) {
        const double dt = (double)frames / 48000.0;
        fill[o] += ((double)countFrames[o] - fill[o]) * (dt / (0.5 + dt));
        const double err = fill[o] - (double)target;
        constexpr double kP = 5e-6, kMax = 0.003;   // 0.3% is about 5 cents
        trim[o] = std::clamp(trim[o] + kP * err * dt / 8.0, -kMax, kMax);
        const double ratio = 1.0 + std::clamp(kP * err + trim[o], -kMax, kMax);
        size_t used = 0;
        for (size_t i = 0; i < frames; ++i) {
            const size_t p1 = readPos[o];
            const size_t p0 = (p1 + capacityFrames - 1) % capacityFrames;
            const size_t p2 = (p1 + 1) % capacityFrames;
            const size_t p3 = (p1 + 2) % capacityFrames;
            const float t = (float)frac[o];
            for (int ch = 0; ch < 2; ++ch) {   // Catmull-Rom
                const float y0 = data[p0 * 2 + ch], y1 = data[p1 * 2 + ch];
                const float y2 = data[p2 * 2 + ch], y3 = data[p3 * 2 + ch];
                dst[i * 2 + ch] = y1 + 0.5f * t * ((y2 - y0) + t * ((2.0f * y0 - 5.0f * y1 + 4.0f * y2 - y3)
                                  + t * (3.0f * (y1 - y2) + y3 - y0)));
            }
            frac[o] += ratio;
            while (frac[o] >= 1.0 && used + 3 < countFrames[o]) {
                frac[o] -= 1.0;
                readPos[o] = (readPos[o] + 1) % capacityFrames;
                ++used;
            }
        }
        countFrames[o] -= used;
    }

    void ReadForOutput(int outIdx, float* dst, size_t frames, size_t prime = 0) {
        if (prime) {
            bool silent = false;
            if (!primed[outIdx]) {
                if (countFrames[outIdx] >= prime) {
                    primed[outIdx] = true;
                    fill[outIdx] = (double)prime;
                    frac[outIdx] = 0.0;
                } else silent = true;
            } else if (countFrames[outIdx] < frames + 4) {
                primed[outIdx] = false;
                ++underruns;
                silent = true;
            }
            if (silent) { std::fill_n(dst, frames * 2, 0.0f); return; }
            if (countFrames[outIdx] > prime * 4) {   // a stall, not drift: bound the latency
                const size_t drop = countFrames[outIdx] - prime * 2;
                readPos[outIdx] = (readPos[outIdx] + drop) % capacityFrames;
                countFrames[outIdx] -= drop;
                fill[outIdx] = (double)countFrames[outIdx];
            }
            ReadFollowing(outIdx, dst, frames, prime);
            return;
        }
        size_t avail = (std::min)(frames, countFrames[outIdx]);
        for (size_t i = 0; i < avail; ++i) {
            dst[i * 2] = data[readPos[outIdx] * 2];
            dst[i * 2 + 1] = data[readPos[outIdx] * 2 + 1];
            readPos[outIdx] = (readPos[outIdx] + 1) % capacityFrames;
        }
        countFrames[outIdx] -= avail;
        for (size_t i = avail; i < frames; ++i) {
            dst[i * 2] = 0.0f;
            dst[i * 2 + 1] = 0.0f;
        }
    }
};

