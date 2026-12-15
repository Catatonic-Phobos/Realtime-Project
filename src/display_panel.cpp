#define NOMINMAX
#include "display_panel.h"
#include "tuner.h"
#include "ui_common.h"
#include "version.h"
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <string>
#include <vector>

using namespace Gdiplus;

namespace {

constexpr int kMaxW = 320, kMaxH = 160;
int W = 160, H = 64;                     // the LCD's own resolution; follows the area
enum Tone : uint8_t { OFF = 0, DIM = 1, ON = 2 };

// ---- Home page text (version is added automatically; keep lines under ~26 chars)
const wchar_t* const kHomeName = L"REALTIMEProject";
const wchar_t* const kHomeBy = L"by {Catatonic/Phobos}";

// ---- 5x7 font, ASCII 0x20..0x5F, one byte per column (bit 0 = top row) -----
const uint8_t kFont[96][5] = {
    {0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x5F,0x00,0x00},{0x00,0x07,0x00,0x07,0x00},{0x14,0x7F,0x14,0x7F,0x14},
    {0x24,0x2A,0x7F,0x2A,0x12},{0x23,0x13,0x08,0x64,0x62},{0x36,0x49,0x55,0x22,0x50},{0x00,0x05,0x03,0x00,0x00},
    {0x00,0x1C,0x22,0x41,0x00},{0x00,0x41,0x22,0x1C,0x00},{0x14,0x08,0x3E,0x08,0x14},{0x08,0x08,0x3E,0x08,0x08},
    {0x00,0x50,0x30,0x00,0x00},{0x08,0x08,0x08,0x08,0x08},{0x00,0x60,0x60,0x00,0x00},{0x20,0x10,0x08,0x04,0x02},
    {0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},{0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},
    {0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36},{0x06,0x49,0x49,0x29,0x1E},{0x00,0x36,0x36,0x00,0x00},{0x00,0x56,0x36,0x00,0x00},
    {0x08,0x14,0x22,0x41,0x00},{0x14,0x14,0x14,0x14,0x14},{0x00,0x41,0x22,0x14,0x08},{0x02,0x01,0x51,0x09,0x06},
    {0x32,0x49,0x79,0x41,0x3E},{0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x09,0x01},{0x3E,0x41,0x49,0x49,0x7A},
    {0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},{0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},
    {0x7F,0x40,0x40,0x40,0x40},{0x7F,0x02,0x0C,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},{0x46,0x49,0x49,0x49,0x31},
    {0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},{0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},
    {0x63,0x14,0x08,0x14,0x63},{0x07,0x08,0x70,0x08,0x07},{0x61,0x51,0x49,0x45,0x43},{0x00,0x7F,0x41,0x41,0x00},
    {0x02,0x04,0x08,0x10,0x20},{0x00,0x41,0x41,0x7F,0x00},{0x04,0x02,0x01,0x02,0x04},{0x40,0x40,0x40,0x40,0x40},
    {0x00,0x01,0x02,0x04,0x00},{0x20,0x54,0x54,0x54,0x78},{0x7F,0x48,0x44,0x44,0x38},{0x38,0x44,0x44,0x44,0x20},
    {0x38,0x44,0x44,0x48,0x7F},{0x38,0x54,0x54,0x54,0x18},{0x08,0x7E,0x09,0x01,0x02},{0x08,0x14,0x54,0x54,0x3C},
    {0x7F,0x08,0x04,0x04,0x78},{0x00,0x44,0x7D,0x40,0x00},{0x20,0x40,0x44,0x3D,0x00},{0x7F,0x10,0x28,0x44,0x00},
    {0x00,0x41,0x7F,0x40,0x00},{0x7C,0x04,0x18,0x04,0x78},{0x7C,0x08,0x04,0x04,0x78},{0x38,0x44,0x44,0x44,0x38},
    {0x7C,0x14,0x14,0x14,0x08},{0x08,0x14,0x14,0x18,0x7C},{0x7C,0x08,0x04,0x04,0x08},{0x48,0x54,0x54,0x54,0x20},
    {0x04,0x3F,0x44,0x40,0x20},{0x3C,0x40,0x40,0x20,0x7C},{0x1C,0x20,0x40,0x20,0x1C},{0x3C,0x40,0x30,0x40,0x3C},
    {0x44,0x28,0x10,0x28,0x44},{0x0C,0x50,0x50,0x50,0x3C},{0x44,0x64,0x54,0x4C,0x44},{0x00,0x08,0x36,0x41,0x00},
    {0x00,0x00,0x7F,0x00,0x00},{0x00,0x41,0x36,0x08,0x00},{0x08,0x04,0x08,0x10,0x08},{0x00,0x00,0x00,0x00,0x00},
};

// ---- Framebuffer -----------------------------------------------------------
uint8_t g_fb[kMaxW * kMaxH];

void Px(int x, int y, Tone t) {
    if (x >= 0 && y >= 0 && x < W && y < H) g_fb[y * W + x] = t;
}
void FillR(int x, int y, int w, int h, Tone t) {
    for (int j = 0; j < h; ++j) for (int i = 0; i < w; ++i) Px(x + i, y + j, t);
}
void FrameR(int x, int y, int w, int h, Tone t) {
    for (int i = 0; i < w; ++i) { Px(x + i, y, t); Px(x + i, y + h - 1, t); }
    for (int j = 0; j < h; ++j) { Px(x, y + j, t); Px(x + w - 1, y + j, t); }
}
int TextW(const std::wstring& s, int sc = 1) { return s.empty() ? 0 : (int)s.size() * 6 * sc - sc; }
void Text(int x, int y, const std::wstring& s, Tone t, int sc = 1) {
    for (wchar_t c : s) {
        int gi = (c >= 32 && c < 128) ? c - 32 : '?' - 32;
        for (int col = 0; col < 5; ++col)
            for (int row = 0; row < 7; ++row)
                if (kFont[gi][col] & (1 << row)) FillR(x + col * sc, y + row * sc, sc, sc, t);
        x += 6 * sc;
    }
}
void TextC(int cx, int y, const std::wstring& s, Tone t, int sc = 1) { Text(cx - TextW(s, sc) / 2, y, s, t, sc); }
void TextR(int rx, int y, const std::wstring& s, Tone t) { Text(rx - TextW(s), y, s, t); }
std::wstring Clip(const std::wstring& s, size_t n) { return s.size() <= n ? s : s.substr(0, n); }

struct Btn { int x, y, w, h; };
bool In(const Btn& b, int x, int y) { return x >= b.x && y >= b.y && x < b.x + b.w && y < b.y + b.h; }
void DrawBtn(const Btn& b, const wchar_t* label, bool active, bool dim = false) {
    if (active) {   // bright block, dark bold text
        FillR(b.x, b.y, b.w, b.h, ON);
        const int ty = b.y + (b.h - 7) / 2;
        TextC(b.x + b.w / 2, ty, label, OFF);
        TextC(b.x + b.w / 2 + 1, ty, label, OFF);
    } else { FrameR(b.x, b.y, b.w, b.h, dim ? DIM : ON); TextC(b.x + b.w / 2, b.y + (b.h - 7) / 2, label, dim ? DIM : ON); }
}

// ---- State -----------------------------------------------------------------
enum Page { PAGE_HOME = 0, PAGE_DEVICE = 1, PAGE_EQ = 2, PAGE_VIBE = 3 };
struct Selection { int kind = -1; int idx = 0; };   // 0 audio IN, 1 audio OUT, 2 midi IN, 3 midi OUT

WasapiEngine* g_audio = nullptr;
MidiEngine* g_midi = nullptr;
Page g_page = PAGE_HOME;
Selection g_sel;
int g_tunerCh = -1;                  // -1 off, 0 = L, 1 = R
TunerReading g_tune;
ULONGLONG g_tuneAt = 0, g_tuneValidAt = 0, g_tapMoveAt = 0;
size_t g_lastTapPos = 0;
float g_centsSmooth = 0.0f;
int g_lastNote = -999;
std::vector<float> g_tapBuf;
std::wstring g_flash;
ULONGLONG g_flashUntil = 0;

std::wstring g_nameCache;
Selection g_nameFor;
ULONGLONG g_nameAt = 0;

// layout hit boxes (LCD coordinates)
Btn kSoft[4], kTunerBtn[2], kEqBtn, kEqOn, kEqFlat, kVibe[2], kKnob[3];
int g_knob = -1, g_knobStep0 = 0, g_knobY0 = 0;   // OUT VIBE knob being dragged
int g_cx0 = 22, g_cx1 = 156, g_cy0 = 12, g_cy1 = 40;   // EQ curve area (exclusive end)
int g_eqBand = 0;                                       // selected band
int g_eqDrag = -1;                                      // band being dragged
int g_ex = 0;   // spare rows beyond the 64 the layout was drawn for

void TunerOff() {
    g_tunerCh = -1;
    g_tune = TunerReading();
    if (g_audio) g_audio->SetTap(-1, 0, 0);
}

void StartTuner(int ch) {
    if (!g_audio || g_sel.kind < 0 || g_sel.kind > 1) return;
    g_tunerCh = ch;
    g_tune = TunerReading();
    g_lastNote = -999;
    g_lastTapPos = 0;
    g_tapMoveAt = GetTickCount64();
    g_audio->SetTap(g_sel.kind, g_sel.idx, ch);
}

// Windows names endpoints "DEVICE (DRIVER NAME)"; the display shows only DEVICE
std::wstring Ascii(const std::wstring& s) {
    std::wstring name = s;
    const size_t p = name.find(L" (");
    if (p != std::wstring::npos && p > 0) name.erase(p);
    while (!name.empty() && name.back() == L' ') name.pop_back();
    std::wstring o;
    for (wchar_t c : name) o += (c < 128 ? c : L'?');
    return o;
}

std::wstring StripTitle() {
    switch (g_sel.kind) {
        case 0: return (g_audio && g_sel.idx == g_audio->ReturnIndex()) ? L"RETURN" : L"IN " + std::to_wstring(g_sel.idx + 1);
        case 1: return L"OUT " + std::to_wstring(g_sel.idx + 1);
        case 2: return L"MIDI IN " + std::to_wstring(g_sel.idx + 1);
        case 3: return L"MIDI OUT " + std::to_wstring(g_sel.idx + 1);
    }
    return L"";
}

std::wstring DeviceName() {
    if (g_sel.kind == 0 || g_sel.kind == 1) {
        if (!g_audio) return L"";
        const bool isIn = g_sel.kind == 0;
        int di = isIn ? g_audio->GetInputChannel(g_sel.idx).inputDeviceIndex
                      : g_audio->GetOutputChannel(g_sel.idx).outputDeviceIndex;
        // The Return strip captures the loopback of a render endpoint
        const bool useOut = !isIn || g_sel.idx == g_audio->ReturnIndex();
        auto devs = useOut ? g_audio->GetOutputDevices() : g_audio->GetInputDevices();
        if (di < 0 || di >= (int)devs.size()) return L"NO DEVICE";
        return Ascii(devs[di].name);
    }
    if (!g_midi) return L"";
    if (g_sel.kind == 2) {
        MidiEngine::Source s = g_midi->GetInputSource(g_sel.idx);
        if (s.type == MidiEngine::SourceType::Network) return L"NETWORK RTP-MIDI " + std::to_wstring(s.netPort + 1);
        if (s.type == MidiEngine::SourceType::Device) return Ascii(s.device);
        return L"NOT CONNECTED";
    }
    std::wstring o = g_midi->GetOutputDevice(g_sel.idx);
    return o.empty() ? L"NOT CONNECTED" : Ascii(o);
}

Tone ToneFor(float f) { return f > 0 ? ON : DIM; }

void DrawMeter(int x, int y, int w, int h, float peak) {
    FrameR(x, y, w, h, DIM);
    float db = peak > 1e-5f ? 20.0f * std::log10(peak) : -90.0f;
    float f = std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);
    const int fill = (int)((w - 2) * f);
    FillR(x + 1, y + 1, fill, h - 2, ON);
    // -12 dB and -3 dB ticks
    for (float tdb : { -12.0f, -3.0f }) {
        const int tx = x + 1 + (int)((w - 2) * (tdb + 60.0f) / 60.0f);
        Px(tx, y + h - 1, ON);
    }
}

// ---- EQ page helpers -------------------------------------------------------
EqParams* CurEq() {
    if (!g_audio || g_sel.kind < 0 || g_sel.kind > 1) return nullptr;
    return g_sel.kind == 0 ? &g_audio->GetInputChannel(g_sel.idx).eq : &g_audio->GetOutputChannel(g_sel.idx).eq;
}
int EqFreqToX(float f) {
    const double t = std::log(std::max(20.0, (double)f) / 20.0) / std::log(1000.0);
    return g_cx0 + (int)std::lround(std::clamp(t, 0.0, 1.0) * (g_cx1 - g_cx0 - 1));
}
float EqXToFreq(int x) {
    const double t = std::clamp((x - g_cx0) / (double)(g_cx1 - g_cx0 - 1), 0.0, 1.0);
    return (float)(20.0 * std::pow(1000.0, t));
}
int EqGainToY(float g) {
    const double t = 1.0 - (std::clamp(g, -kEqMaxGainDb, kEqMaxGainDb) + kEqMaxGainDb) / (2.0 * kEqMaxGainDb);
    return g_cy0 + (int)std::lround(t * (g_cy1 - g_cy0 - 1));
}
float EqYToGain(int y) {
    const double t = std::clamp((y - g_cy0) / (double)(g_cy1 - g_cy0 - 1), 0.0, 1.0);
    return (float)((1.0 - t) * 2.0 * kEqMaxGainDb - kEqMaxGainDb);
}
// Moves the dragged band's gain to the pointer height (LCD coordinates, the centre
// frequency is fixed); touching a band turns the EQ on
void EqDragTo(int x, int y) {
    EqParams* e = CurEq();
    if (!e || g_eqDrag < 0) return;
    const int b = g_eqDrag;
    float g = std::clamp(EqYToGain(y), -kEqMaxGainDb, kEqMaxGainDb);
    g = std::round(g * 2.0f) / 2.0f;            // 0.5 dB steps, 0 dB is easy to hit
    e->gain[b] = g;
    e->on = true;
}

// ---- Pages -----------------------------------------------------------------
// Spreads the rows of a page over the spare height of a taller display
void Layout() {
    g_ex = std::max(0, H - 64);
    for (int k = 0; k < 4; ++k) kSoft[k] = { k * W / 4, H - 9, (k + 1) * W / 4 - k * W / 4, 9 };   // full width
    kVibe[0] = { 6, 11 + g_ex / 4, W - 12, 18 };
    kVibe[1] = { 6, 31 + g_ex * 3 / 4, W - 12, 18 };
    for (int k = 0; k < 3; ++k) kKnob[k] = { k * W / 3, 9, (k + 1) * W / 3 - k * W / 3, 36 + g_ex / 2 };
    kEqOn = { W - 34, 0, 32, 9 };
    kEqFlat = { W - 72, 0, 36, 9 };
    g_cx0 = 22; g_cx1 = W - 4; g_cy0 = 12; g_cy1 = H - 24;
    const int bx = W - 48;
    kTunerBtn[0] = { bx, 20 + g_ex / 5, 46, 10 };
    kTunerBtn[1] = { bx, 31 + 2 * g_ex / 5, 46, 10 };
    kEqBtn = { bx, 42 + 3 * g_ex / 5, 46, 11 };
}

void PageHome() {
    const std::wstring ver = std::wstring(L"V ") + PATCHBAY_VERSION_W;
    const std::wstring name = kHomeName, by = kHomeBy;
    const int rule = std::max(TextW(name), TextW(by)) + 8;
    const int total = 14 + 7 + 1 + 8 + 7 + 6 + 7;     // version, gaps, rule, name, by
    int y = std::max(2, (H - 10 - total) / 2);
    TextC(W / 2, y, ver, ON, 2);       y += 14 + 7;
    FillR((W - rule) / 2, y, rule, 1, DIM); y += 1 + 8;
    TextC(W / 2, y, name, ON);         y += 7 + 6;
    TextC(W / 2, y, by, DIM);
}

void PageDevice(ULONGLONG now) {
    if (g_sel.kind < 0) {
        TextC(W / 2, (H - 10) / 2 - 8, L"CLICK ANY STRIP", ON);
        TextC(W / 2, (H - 10) / 2 + 4, L"TO SEE ITS DETAILS", DIM);
        return;
    }
    const bool audio = g_sel.kind <= 1;
    Text(2, 1, StripTitle(), ON);
    if (audio && g_audio) {
        const bool ex = g_audio->StripExclusive(g_sel.kind == 0, g_sel.idx);
        TextR(W - 2, 1, std::wstring(ex ? L"EXCLUSIVE " : L"SHARED ") + std::to_wstring(g_audio->SampleRate() / 1000) + L"K", DIM);
    }
    FillR(0, 9, W, 1, DIM);

    if (g_nameFor.kind != g_sel.kind || g_nameFor.idx != g_sel.idx || now - g_nameAt > 500) {
        g_nameCache = DeviceName();
        g_nameFor = g_sel;
        g_nameAt = now;
    }
    Text(2, 12, Clip(g_nameCache, 26), ON);

    if (!audio) {
        // MIDI strip: routes and last activity
        std::wstring list;
        int total = 0;
        if (g_midi) {
            const int n = MidiEngine::NUM_INPUTS;
            for (int o = 0; o < n; ++o) {
                const bool r = g_sel.kind == 2 ? g_midi->IsRouted(g_sel.idx, o) : g_midi->IsRouted(o, g_sel.idx);
                if (!r) continue;
                ++total;
                if (list.size() < 17) list += (list.empty() ? L"" : L" ") + std::to_wstring(o + 1);
            }
        }
        const int m = g_ex / 4;
        Text(2, 24 + m, g_sel.kind == 2 ? L"FEEDS OUT:" : L"FED BY IN:", DIM);
        Text(2, 33 + m, total ? Clip(list, 24) + (total > 8 ? L"..." : L"") : std::wstring(L"NONE"), total ? ON : DIM);
        if (g_midi) {
            const bool muted = g_sel.kind == 2 ? g_midi->IsInputMuted(g_sel.idx) : g_midi->IsOutputMuted(g_sel.idx);
            const uint64_t tick = g_sel.kind == 2 ? g_midi->InputActivityTick(g_sel.idx) : g_midi->OutputActivityTick(g_sel.idx);
            std::wstring act = L"NO ACTIVITY YET";
            if (tick) {
                const double sec = (double)(now - tick) / 1000.0;
                wchar_t b[32];
                if (sec < 60.0) swprintf(b, 32, L"LAST MSG %.1fS AGO", sec);
                else swprintf(b, 32, L"LAST MSG %dM AGO", (int)(sec / 60.0));
                act = b;
            }
            Text(2, 44 + g_ex / 2, act, tick && now - tick < 1000 ? ON : DIM);
            if (muted) TextR(W - 2, 44 + g_ex / 2, L"MUTED", ON);
        }
        return;
    }

    // Audio strip: L / R meters with a TUNER button each
    float pk[2] = { 0, 0 };
    if (g_audio) {
        if (g_sel.kind == 0) { pk[0] = g_audio->GetInputChannel(g_sel.idx).peakL; pk[1] = g_audio->GetInputChannel(g_sel.idx).peakR; }
        else { pk[0] = g_audio->GetOutputChannel(g_sel.idx).peakL; pk[1] = g_audio->GetOutputChannel(g_sel.idx).peakR; }
    }
    for (int c = 0; c < 2; ++c) {
        const Btn& b = kTunerBtn[c];
        Text(2, b.y + 2, c ? L"R" : L"L", ON);
        DrawMeter(10, b.y + 1, b.x - 14, b.h - 2, pk[c]);
        DrawBtn(b, L"TUNER", g_tunerCh == c);
    }
    {
        const EqParams* e = CurEq();
        DrawBtn(kEqBtn, L"EQ", e && e->on);
    }

    // Tuner read-out
    if (g_tunerCh >= 0) {
        if (g_audio && now - g_tuneAt >= 80) {
            g_tuneAt = now;
            const unsigned rate = g_audio->SampleRate();
            const size_t need = TunerSamplesNeeded(rate);
            const size_t pos = g_audio->TapPosition();
            if (pos != g_lastTapPos) { g_lastTapPos = pos; g_tapMoveAt = now; }
            if (now - g_tapMoveAt < 200) {
                g_tapBuf.resize(need);
                if (g_audio->ReadTap(g_tapBuf.data(), need)) {
                    TunerReading r = TunerAnalyze(g_tapBuf.data(), need, rate);
                    if (r.valid) {
                        // Smooth the needle only while the note stays the same
                        if (r.midiNote == g_lastNote) g_centsSmooth = g_centsSmooth * 0.6f + r.cents * 0.4f;
                        else g_centsSmooth = r.cents;
                        g_lastNote = r.midiNote;
                        g_tune = r;
                        g_tune.cents = g_centsSmooth;
                        g_tuneValidAt = now;
                    }
                }
            }
        }
        if (now - g_tuneValidAt > 700) g_tune.valid = false;

        if (g_tune.valid) {
            std::wstring note = std::wstring(TunerNoteName(g_tune.midiNote)) + std::to_wstring(TunerOctave(g_tune.midiNote));
            const int ty = kEqBtn.y;
            Text(2, ty, note, ON, 2);
            wchar_t b[32];
            swprintf(b, 32, L"%.1fHZ", g_tune.hz);
            const std::wstring hz = b;
            Text(44, ty - 1, hz, ON);
            const int c = (int)std::lround(g_tune.cents);
            swprintf(b, 32, L"%+dC", c);
            Text(44 + TextW(hz) + 8, ty - 1, b, std::abs(c) <= 5 ? ON : DIM);
            // needle: -50 .. +50 cents
            const int bx = 44, bw = kEqBtn.x - 8 - bx, mid = bx + bw / 2;
            FillR(bx, ty + 9, bw, 1, DIM);
            Px(bx, ty + 8, DIM); Px(bx + bw - 1, ty + 8, DIM);
            FillR(mid, ty + 6, 1, 6, ON);
            const int mx = std::clamp(mid + (int)std::lround(g_tune.cents / 50.0f * (bw / 2)), bx, bx + bw - 3);
            FillR(mx, ty + 6, 3, 6, ON);
        } else {
            Text(2, kEqBtn.y + 2, L"PLAY A NOTE", DIM);
        }
    } else {
        Text(2, kEqBtn.y + 2, L"TAP TUNER TO TUNE", DIM);
    }
}

void PageEq() {
    EqParams* ep = CurEq();
    if (!ep) { TextC(W / 2, (H - 10) / 2 - 3, L"SELECT AN AUDIO STRIP", DIM); return; }
    const EqParams& e = *ep;
    const double fs = g_audio ? (double)g_audio->SampleRate() : 48000.0;
    Text(2, 1, StripTitle() + L" EQ", ON);
    DrawBtn(kEqFlat, L"FLAT", false, false);
    DrawBtn(kEqOn, e.on ? L"ON" : L"OFF", e.on, !e.on);

    const int cw = g_cx1 - g_cx0, ch = g_cy1 - g_cy0;
    FrameR(g_cx0 - 1, g_cy0 - 1, cw + 2, ch + 2, DIM);
    // grid: 0 dB and 100 Hz / 1 kHz / 10 kHz, dotted
    const int y0 = EqGainToY(0.0f);
    for (int x = g_cx0; x < g_cx1; x += 3) Px(x, y0, DIM);
    for (float f : { 100.0f, 1000.0f, 10000.0f }) {
        const int gx = EqFreqToX(f);
        for (int y = g_cy0; y < g_cy1; y += 3) Px(gx, y, DIM);
    }
    Text(2, g_cy0 - 2, L"+15", DIM);
    Text(8, y0 - 3, L"0", DIM);
    Text(2, g_cy1 - 6, L"-15", DIM);

    // response curve
    const Tone line = e.on ? ON : DIM;
    int prev = -1;
    for (int x = 0; x < cw; ++x) {
        const int y = std::clamp(EqGainToY(EqResponseDb(e, EqXToFreq(g_cx0 + x), fs)), g_cy0, g_cy1 - 1);
        if (prev < 0) prev = y;
        for (int yy = std::min(prev, y); yy <= std::max(prev, y); ++yy) Px(g_cx0 + x, yy, line);
        prev = y;
    }
    // band handles
    static const wchar_t* const tag[kEqBands] = { L"1", L"2", L"3", L"4", L"5", L"6", L"7", L"8" };
    for (int b = 0; b < kEqBands; ++b) {
        const int px = EqFreqToX(e.freq[b]), py = std::clamp(EqGainToY(e.gain[b]), g_cy0 + 2, g_cy1 - 3);
        FillR(px - 2, py - 2, 5, 5, b == g_eqBand ? ON : OFF);
        if (b != g_eqBand) FrameR(px - 2, py - 2, 5, 5, line);
        const int ly = py - 11 >= g_cy0 - 1 ? py - 10 : py + 4;
        TextC(px, ly, tag[b], b == g_eqBand ? ON : DIM);
    }
    // readout of the selected band
    wchar_t fb[24], gb[24];
    swprintf(fb, 24, L"%.0fHZ", e.freq[g_eqBand]);
    swprintf(gb, 24, L"%+.1fDB", e.gain[g_eqBand]);
    wchar_t qb[16];
    swprintf(qb, 16, L"Q%.1f", e.q[g_eqBand]);
    Text(2, H - 20, std::wstring(fb) + L" " + gb + L" " + qb, ON);
    TextR(W - 2, H - 20, L"WHEEL=Q", DIM);
}

GateParams* CurGate() {
    if (!g_audio || g_sel.kind != 0) return nullptr;
    return &g_audio->GetInputChannel(g_sel.idx).gate;
}

void DrawVibeBlock(const Btn& b, const wchar_t* name, const wchar_t* sub, bool active) {
    if (active) {
        FillR(b.x, b.y, b.w, b.h, ON);
        TextC(b.x + b.w / 2, b.y + 2, name, OFF);
        TextC(b.x + b.w / 2, b.y + 10, sub, OFF);
    } else {
        FrameR(b.x, b.y, b.w, b.h, DIM);
        TextC(b.x + b.w / 2, b.y + 2, name, ON);
        TextC(b.x + b.w / 2, b.y + 10, sub, DIM);
    }
}

DynParams* CurDyn() {
    if (!g_audio || g_sel.kind != 1) return nullptr;
    return &g_audio->GetOutputChannel(g_sel.idx).dyn;
}

// Knob positions are whole steps: RATIO 0..7, THRESHOLD 0..60 (0 = OFF, 0.5 dB each),
// MAKEUP 0..48 (0 = AUTO, then -12..+12 dB in 0.5 dB steps)
int KnobMax(int k) { return k == 0 ? kDynRatioCount - 1 : k == 1 ? 60 : 49; }
int KnobGet(int k, const DynParams& p) {
    if (k == 0) return p.ratioIdx;
    if (k == 1) return (int)std::lround(-p.threshDb * 2.0f);
    return p.autoMakeup ? 0 : 1 + (int)std::lround((p.makeupDb + 12.0f) * 2.0f);
}
void KnobSet(int k, DynParams& p, int s) {
    s = std::clamp(s, 0, KnobMax(k));
    if (k == 0) p.ratioIdx = s;
    else if (k == 1) p.threshDb = -0.5f * (float)s;
    else { p.autoMakeup = (s == 0); if (s > 0) p.makeupDb = -12.0f + 0.5f * (float)(s - 1); }
}

void DrawKnob(int cx, int cy, int r, float n) {
    for (int a = 0; a < 360; a += 6) {
        const float t = a * 3.14159265f / 180.0f;
        Px(cx + (int)std::lround(r * std::cos(t)), cy + (int)std::lround(r * std::sin(t)), DIM);
    }
    const float ang = (-225.0f + 270.0f * n) * 3.14159265f / 180.0f;   // from lower left, clockwise
    for (int i = 0; i <= r - 1; ++i)
        Px(cx + (int)std::lround(i * std::cos(ang)), cy + (int)std::lround(i * std::sin(ang)), ON);
    Px(cx, cy, ON);
}

void PageDyn(DynParams& dp) {
    Text(2, 1, StripTitle() + L" VIBE", ON);
    const wchar_t* names[3] = { L"RATIO", L"THRESH", L"MAKEUP" };
    const int cy = 20 + g_ex / 4 + 8;
    for (int k = 0; k < 3; ++k) {
        const Btn& b = kKnob[k];
        const int cx = b.x + b.w / 2, s = KnobGet(k, dp);
        TextC(cx, 10, names[k], (k == g_knob) ? ON : DIM);
        DrawKnob(cx, cy, 8, (float)s / (float)KnobMax(k));
        wchar_t v[24];
        if (k == 0) { if (DynIsLimiter(dp)) wcscpy_s(v, L"AUTO"); else swprintf(v, 24, L"%g:1", DynRatio(dp.ratioIdx)); }
        else if (k == 1) { if (!DynActive(dp)) wcscpy_s(v, L"OFF"); else swprintf(v, 24, L"%.1fDB", dp.threshDb); }
        else { if (dp.autoMakeup) wcscpy_s(v, L"AUTO"); else swprintf(v, 24, L"%+.1fDB", dp.makeupDb); }
        TextC(cx, cy + 11, v, ON);
    }
    // gain reduction meter and the make-up in force
    const float gr = g_audio ? -g_audio->GetOutputChannel(g_sel.idx).grDb : 0.0f;
    const int by = H - 18, bw = W - 12;
    FrameR(6, by, bw, 6, DIM);
    const int fill = (int)std::lround(std::clamp(gr / 24.0f, 0.0f, 1.0f) * (bw - 2));
    FillR(7, by + 1, fill, 4, ON);
    wchar_t m[40];
    swprintf(m, 40, L"GR -%.1f  MK %+.1fDB", gr, DynActive(dp) ? DynMakeupDb(dp) : 0.0f);
    TextC(W / 2, by - 8, m, DIM);
}

void PageVibe() {
    if (DynParams* dp = CurDyn()) { PageDyn(*dp); return; }
    Text(2, 1, StripTitle() + L" VIBE", ON);
    GateParams* gp = CurGate();
    if (!gp) { TextC(W / 2, H / 2 - 5, L"VIBE: IN/OUT STRIPS ONLY", DIM); return; }
    DrawVibeBlock(kVibe[0], L"Old/IS/KOOl", L"VINTAGE STUDIO -60DB", gp->preset == (int)Vibe::Vintage);
    DrawVibeBlock(kVibe[1], L"H1-SocietY", L"HI-TECH STUDIO -38DB", gp->preset == (int)Vibe::HiTech);
}

void Render(ULONGLONG now) {
    std::fill(std::begin(g_fb), std::end(g_fb), (uint8_t)OFF);
    Layout();
    if (g_page == PAGE_HOME) PageHome();
    else if (g_page == PAGE_EQ) PageEq();
    else if (g_page == PAGE_VIBE) PageVibe();
    else PageDevice(now);
    // Softkeys
    FillR(0, H - 10, W, 1, DIM);
    DrawBtn(kSoft[0], L"HOME", g_page == PAGE_HOME, g_page != PAGE_HOME);
    DrawBtn(kSoft[1], L"DEVICE", g_page == PAGE_DEVICE, g_page != PAGE_DEVICE);
    DrawBtn(kSoft[2], L"EQ", g_page == PAGE_EQ, g_page != PAGE_EQ);
    DrawBtn(kSoft[3], L"VIBE", g_page == PAGE_VIBE, g_page != PAGE_VIBE);
}

struct View { int f, ox, oy; };
// The LCD grid follows the area: pixels stay square, the screen fills the
// bezel, and the layout (written for 160x64) spreads over any extra rows.
bool ViewFor(const RECT& r, View& v) {
    const int pad = 6;
    const int aw = (r.right - r.left) - 2 * pad, ah = (r.bottom - r.top) - 2 * pad;
    int f = std::clamp(aw / 165, 1, 4);
    while (f > 1 && ah / f < 64) --f;
    W = std::min(aw / f, kMaxW);
    H = std::min(ah / f, kMaxH);
    if (W < 150 || H < 60) return false;
    v.f = f;
    v.ox = r.left + ((r.right - r.left) - W * f) / 2;
    v.oy = r.top + ((r.bottom - r.top) - H * f) / 2;
    return true;
}

}  // namespace

void DisplaySetEngines(WasapiEngine* audio, MidiEngine* midi) { g_audio = audio; g_midi = midi; }

void DisplaySelectAudio(bool isInput, int idx) {
    const bool same = g_sel.kind == (isInput ? 0 : 1) && g_sel.idx == idx;
    if (!same) { TunerOff(); g_sel = { isInput ? 0 : 1, idx }; }
    if (g_page != PAGE_EQ && g_page != PAGE_VIBE) g_page = PAGE_DEVICE;   // EQ and VIBE follow the clicked strip
}

void DisplaySelectMidi(bool isInput, int idx) {
    TunerOff();
    g_sel = { isInput ? 2 : 3, idx };
    g_eqDrag = -1;
    g_page = PAGE_DEVICE;   // MIDI strips have no EQ
}

void DisplaySetPageForTest(int page) { g_page = page == 3 ? PAGE_VIBE : page == 2 ? PAGE_EQ : page ? PAGE_DEVICE : PAGE_HOME; }

void DrawDisplay(Graphics& g, const RECT& area, float scale) {
    View v{};
    if (!ViewFor(area, v)) return;
    const ULONGLONG now = GetTickCount64();
    Render(now);

    // Bezel
    SolidBrush bezel(Color(255, 18, 18, 20));
    Pen bezelPen(Color(255, 70, 70, 76), 1.0f);
    DrawRoundRect(g, area, (int)(8 * scale), &bezel, &bezelPen);

    Bitmap bmp(W * v.f, H * v.f, PixelFormat32bppARGB);
    BitmapData bd;
    Rect all(0, 0, W * v.f, H * v.f);
    if (bmp.LockBits(&all, ImageLockModeWrite, PixelFormat32bppARGB, &bd) != Ok) return;
    const uint32_t col[3] = { 0xFF0D241C, 0xFF2F8A5E, 0xFF8CFFB4 };
    const uint32_t gap = 0xFF07140F;
    const bool grid = v.f >= 3;
    for (int y = 0; y < H * v.f; ++y) {
        uint32_t* row = (uint32_t*)((uint8_t*)bd.Scan0 + (size_t)y * bd.Stride);
        const int py = y / v.f, cy = y % v.f;
        for (int x = 0; x < W * v.f; ++x) {
            const int px = x / v.f, cx = x % v.f;
            row[x] = (grid && (cx == v.f - 1 || cy == v.f - 1)) ? gap : col[g_fb[py * W + px]];
        }
    }
    bmp.UnlockBits(&bd);
    g.SetInterpolationMode(InterpolationModeNearestNeighbor);
    g.DrawImage(&bmp, v.ox, v.oy, W * v.f, H * v.f);
}

bool DisplayClick(POINT pt, const RECT& area) {
    if (!PtInRect(&area, pt)) return false;
    View v{};
    if (!ViewFor(area, v)) return true;
    Layout();
    const int x = (pt.x - v.ox) / v.f, y = (pt.y - v.oy) / v.f;
    if (pt.x < v.ox || pt.y < v.oy || x >= W || y >= H) return true;   // bezel
    const ULONGLONG now = GetTickCount64();

    if (In(kSoft[0], x, y)) { TunerOff(); g_page = PAGE_HOME; return true; }
    if (In(kSoft[1], x, y)) { g_page = PAGE_DEVICE; return true; }
    if (In(kSoft[2], x, y)) { if (CurEq()) g_page = PAGE_EQ; return true; }
    if (In(kSoft[3], x, y)) { g_page = PAGE_VIBE; return true; }
    if (g_page == PAGE_VIBE) {
        if (DynParams* dp = CurDyn()) {
            for (int k = 0; k < 3; ++k)
                if (In(kKnob[k], x, y)) { g_knob = k; g_knobStep0 = KnobGet(k, *dp); g_knobY0 = y; }
        }
        if (GateParams* gp = CurGate()) {
            if (In(kVibe[0], x, y)) gp->preset = (int)Vibe::Vintage;
            else if (In(kVibe[1], x, y)) gp->preset = (int)Vibe::HiTech;
        }
        return true;
    }
    if (g_page == PAGE_EQ && CurEq()) {
        EqParams& e = *CurEq();
        if (In(kEqOn, x, y)) { e.on = !e.on; return true; }
        if (In(kEqFlat, x, y)) { for (int b = 0; b < kEqBands; ++b) { e.gain[b] = 0.0f; } return true; }
        if (x >= g_cx0 && x < g_cx1 && y >= g_cy0 - 2 && y <= g_cy1 + 1) {
            int best = 0, bd = 1 << 30;
            for (int b = 0; b < kEqBands; ++b) {   // nearest centre frequency
                const int dx = std::abs(x - EqFreqToX(e.freq[b]));
                if (dx < bd) { bd = dx; best = b; }
            }
            g_eqBand = best;
            g_eqDrag = best;
            EqDragTo(x, y);
        }
        return true;
    }
    if (g_page == PAGE_DEVICE && g_sel.kind >= 0 && g_sel.kind <= 1) {
        for (int c = 0; c < 2; ++c)
            if (In(kTunerBtn[c], x, y)) {
                if (g_tunerCh == c) TunerOff(); else StartTuner(c);
                return true;
            }
        if (In(kEqBtn, x, y)) { g_page = PAGE_EQ; return true; }
    }
    return true;
}

bool DisplayDragging() { return g_eqDrag >= 0 || g_knob >= 0; }

void DisplayDrag(POINT pt, const RECT& area) {
    View v{};
    if (g_knob >= 0) {
        DynParams* dp = CurDyn();
        if (!dp || !ViewFor(area, v)) return;
        const int y = (pt.y - v.oy) / v.f;
        // whole LCD height covers the range of the knob: 1 pixel = 1 step (RATIO 4 px)
        KnobSet(g_knob, *dp, g_knobStep0 + (g_knobY0 - y) / (g_knob == 0 ? 4 : 1));
        return;
    }
    if (g_eqDrag < 0) return;
    if (!ViewFor(area, v)) return;
    Layout();
    EqDragTo((pt.x - v.ox) / v.f, (pt.y - v.oy) / v.f);
}

void DisplayEndDrag() { g_eqDrag = -1; g_knob = -1; }

bool DisplayWheel(POINT pt, const RECT& area, int wheelDelta) {
    if (g_page == PAGE_VIBE && PtInRect(&area, pt)) {
        DynParams* dp = CurDyn();
        View v{};
        if (!dp || !ViewFor(area, v)) return false;
        Layout();
        const int x = (pt.x - v.ox) / v.f, y = (pt.y - v.oy) / v.f;
        for (int k = 0; k < 3; ++k)
            if (In(kKnob[k], x, y)) {
                const int steps = wheelDelta / WHEEL_DELTA;
                KnobSet(k, *dp, KnobGet(k, *dp) + steps * (k == 1 ? 2 : 1));
                return true;
            }
        return true;
    }
    if (g_page != PAGE_EQ || !PtInRect(&area, pt)) return false;
    EqParams* e = CurEq();
    if (!e) return false;
    const int steps = wheelDelta / WHEEL_DELTA;
    if (!steps) return true;
    e->q[g_eqBand] = std::clamp(e->q[g_eqBand] * std::pow(1.15f, (float)steps), 0.3f, 8.0f);
    return true;
}
