// Peak / RMS of a float WAV written by the dump recorder (per channel, dBFS)
#include <cmath>
#include <cstring>
#include <cstdio>
#include <vector>
#include <cstdint>
int main(int argc, char** argv) {
    if (argc < 2) return 2;
    FILE* f = fopen(argv[1], "rb"); if (!f) return 2;
    std::vector<unsigned char> b; unsigned char buf[65536]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) b.insert(b.end(), buf, buf + n);
    fclose(f);
    size_t p = 12; const float* d = nullptr; size_t cnt = 0;
    while (p + 8 <= b.size()) {
        uint32_t sz = *(uint32_t*)&b[p + 4];
        if (!memcmp(&b[p], "data", 4)) { d = (const float*)&b[p + 8]; cnt = (b.size() - p - 8 < sz ? b.size() - p - 8 : sz) / 4; break; }
        p += 8 + sz + (sz & 1);
    }
    if (!d) return 3;
    double s[2] = {0, 0}, pk[2] = {0, 0}; size_t fr = cnt / 2;
    // also the quietest 1-second window (the real floor)
    for (size_t i = 0; i < fr; ++i) for (int c = 0; c < 2; ++c) { double v = d[i * 2 + c]; s[c] += v * v; if (fabs(v) > pk[c]) pk[c] = fabs(v); }
    auto db = [](double x) { return x > 1e-9 ? 20 * log10(x) : -180.0; };
    printf("frames %zu\n", fr);
    for (int c = 0; c < 2; ++c) printf("%c: peak %.1f dBFS  rms %.1f dBFS\n", c ? 'R' : 'L', db(pk[c]), db(sqrt(s[c] / (fr ? fr : 1))));
    // per-second peak max over the quietest second
    double best[2] = {1e9, 1e9};
    for (size_t w = 0; w + 48000 <= fr; w += 48000) for (int c = 0; c < 2; ++c) { double m = 0; for (size_t i = w; i < w + 48000; ++i) m = fabs(d[i * 2 + c]) > m ? fabs(d[i * 2 + c]) : m; if (m < best[c]) best[c] = m; }
    printf("quietest second peak: L %.1f  R %.1f dBFS\n", db(best[0]), db(best[1]));
}
