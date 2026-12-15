// Feeds CaptureRing from a clock that differs from the output clock and checks
// that the follower keeps up: no underruns, no jumps, fill near the target.
#include "../src/capture_ring.h"
#include <cmath>
#include <cstdio>

static bool Run(double ppm) {
    constexpr size_t kBlock = 144, kPacket = 144, kPrime = 576;
    StereoRingBuffer ring;
    ring.Init(9600);
    std::vector<float> in(kPacket * 2), out(kBlock * 2);
    double inPhase = 0.0, due = 0.0;
    const double step = 2.0 * 3.14159265358979 * 997.0 / 48000.0;
    float prev = 0.0f, maxStep = 0.0f;
    size_t lateUnder = 0;
    const int blocks = 48000 * 120 / (int)kBlock;   // two minutes
    for (int b = 0; b < blocks; ++b) {
        due += kBlock * (1.0 + ppm * 1e-6);
        while (due >= kPacket) {
            for (size_t f = 0; f < kPacket; ++f) { in[f * 2] = in[f * 2 + 1] = (float)(0.5 * std::sin(inPhase)); inPhase += step; }
            ring.Push(in.data(), kPacket);
            due -= kPacket;
        }
        const size_t before = ring.underruns;
        ring.ReadForOutput(0, out.data(), kBlock, kPrime);
        if (b > blocks / 4) {
            lateUnder += ring.underruns - before;
            for (size_t f = 0; f < kBlock; ++f) { maxStep = (std::max)(maxStep, std::fabs(out[f * 2] - prev)); prev = out[f * 2]; }
        } else prev = out[(kBlock - 1) * 2];
    }
    // a 997 Hz sine at 0.5 moves at most ~0.066 per sample
    const bool ok = lateUnder == 0 && maxStep < 0.08f && std::fabs(ring.fill[0] - kPrime) < 200.0;
    std::printf("%s: %+6.0f ppm  underruns %zu  max step %.3f  fill %.0f\n", ok ? "ok  " : "FAIL", ppm, lateUnder, maxStep, ring.fill[0]);
    return ok;
}

int main() {
    bool ok = true;
    for (double ppm : { 0.0, 50.0, -50.0, 500.0, -500.0, 1500.0, -1500.0 }) ok = Run(ppm) && ok;
    std::puts(ok ? "all checks passed" : "CHECKS FAILED");
    return ok ? 0 : 1;
}
