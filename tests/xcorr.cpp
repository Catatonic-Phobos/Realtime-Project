// Looks for a delayed copy of OUT1 inside the raw IN0 capture (analog loop through the mixer).
// usage: xcorr in0.wav out1.wav
#include <cstdio>
#include <cmath>
#include <vector>
#include <cstdint>
static bool Load(const char* p, std::vector<float>& m) {
    FILE* f = fopen(p, "rb"); if (!f) return false;
    fseek(f, 44, SEEK_SET); float s[2];
    while (fread(s, 4, 2, f) == 2) m.push_back(0.5f * (s[0] + s[1]));
    fclose(f); return true;
}
int main(int argc, char** argv) {
    std::vector<float> a, o;
    if (argc < 3 || !Load(argv[1], a) || !Load(argv[2], o)) return 1;
    const size_t N = std::min(a.size(), o.size());
    // window of 1 s with the most output energy
    size_t best = 0; double be = -1;
    for (size_t s = 0; s + 48000 <= N; s += 4800) { double e = 0; for (size_t i = s; i < s + 48000; i += 4) e += o[i] * o[i]; if (e > be) { be = e; best = s; } }
    const size_t W = 48000, maxLag = 7200;   // up to 150 ms
    double eo = 0; for (size_t i = 0; i < W; ++i) eo += o[best + i] * o[best + i];
    double bestC = 0; int bestLag = 0;
    for (size_t lag = 0; lag <= maxLag && best + lag + W <= N; lag += 1) {
        double c = 0, ea = 0;
        for (size_t i = 0; i < W; i += 2) { c += o[best + i] * a[best + lag + i]; ea += a[best + lag + i] * a[best + lag + i]; }
        const double r = c / (std::sqrt(eo / 2 * ea) + 1e-12);
        if (std::fabs(r) > std::fabs(bestC)) { bestC = r; bestLag = (int)lag; }
    }
    { // every local peak above 0.5, to tell a single echo from a periodic tone
        std::vector<double> rr; for (size_t lag = 0; lag <= maxLag && best + lag + W <= N; ++lag) { double c = 0, ea = 0; for (size_t i = 0; i < W; i += 2) { c += o[best + i] * a[best + lag + i]; ea += a[best + lag + i] * a[best + lag + i]; } rr.push_back(c / (std::sqrt(eo / 2 * ea) + 1e-12)); }
        printf("  peaks > 0.5 (lag ms : corr):"); int shown = 0; for (size_t k = 1; k + 1 < rr.size() && shown < 14; ++k) if (rr[k] > 0.5 && rr[k] >= rr[k-1] && rr[k] >= rr[k+1]) { printf(" %.1f:%.2f", k / 48.0, rr[k]); ++shown; } printf("\n"); }
    printf("window at %.1fs: out energy rms %.4f; best lag %d samples (%.1f ms), correlation %.3f\n", best / 48000.0, std::sqrt(eo / W), bestLag, bestLag / 48.0, bestC);
}
