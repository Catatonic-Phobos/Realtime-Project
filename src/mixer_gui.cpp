#define NOMINMAX
#include "mixer_gui.h"
#include "debug_log.h"
#include "update_check.h"
#include "version.h"
#include "i18n.h"
#include <shlobj.h>
#include <shellapi.h>
#include <timeapi.h>
#include <gdiplus.h>
#include <commdlg.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace Gdiplus;

static WasapiEngine* g_engine = nullptr;
// Panel is single-instance: two concurrent ShowMixerWindow calls race GDI+
// startup/shutdown against a live paint loop and crash the process.
static std::atomic<int> g_panelAlive{0};
static int g_draggingFaderStrip = -1; // 0..6 = IN/RETURN, 7..10 = OUT, 11 = MASTER
static int g_draggingFaderSide = 0;   // 0 = L, 1 = R
static int g_selectedInputForPatch = -1; // 0..5 when user clicks an IN jack
static int g_hoverDeviceStrip = -1;  // strip whose device button is hovered; full name shows in the header
static bool g_trackMouseLeave = false;

// ---- Skin (persisted in HKCU\Software\Patchbay) ----
// One switch drives both the palette and the bat caps: 0 = Default, 1 = Ratpajama.
enum SkinId { SKIN_CLASSIC = 0, SKIN_RATPAJAMA = 1 };
static int g_skin = SKIN_CLASSIC;

// Swappable colors: everything the Ratpajama theme recolors lives here.
struct ThemePalette {
    Color accent;            // header bar/line, RETURN+MASTER borders, menu dot
    Color panelTint;         // RETURN/MASTER panel background
    Color masterBadge;       // MASTER badge fill
    Color masterBadgeBorder;
    Color cableReturn;       // RETURN strip cable
    Color cableIn6;          // IN 6 cable (purple in the default theme)
    Color outBtnBorder;      // OUT device button border (orange in default)
    Color monoActive;        // MONO toggle active fill (orange in default)
    Color dawFill;           // DAW button fill (gold-orange in default)
    Color cableIn2;          // IN 2 cable (orange in default)
};

static ThemePalette CurrentPalette() {
    if (g_skin == SKIN_RATPAJAMA) {
        // Red replaces purple; heliotrope (DF73FF) with transparency replaces orange.
        return {
            Color(255, 232, 58, 58),
            Color(255, 86, 28, 34),
            Color(255, 128, 32, 40),
            Color(255, 245, 120, 130),
            Color(255, 255, 92, 110),
            Color(255, 200, 40, 60),
            Color(200, 223, 115, 255),
            Color(170, 223, 115, 255),
            Color(150, 223, 115, 255),
            Color(190, 223, 115, 255),
        };
    }
    return {
        Color(255, 155, 81, 224),
        Color(255, 62, 34, 82),
        Color(255, 95, 45, 130),
        Color(255, 190, 130, 245),
        Color(255, 185, 95, 255),
        Color(255, 155, 81, 224),
        Color(255, 210, 110, 70),
        Color(255, 230, 150, 40),
        Color(255, 220, 170, 40),
        Color(255, 242, 153, 74),
    };
}

static void LoadUiPrefs() {
    LoadLangPref();
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Patchbay", 0, KEY_READ, &k) == ERROR_SUCCESS) {
        DWORD v = 0, cb = sizeof(v);
        if (RegQueryValueExW(k, L"Skin", nullptr, nullptr, (LPBYTE)&v, &cb) == ERROR_SUCCESS && v <= 1)
            g_skin = (int)v;
        else if (RegQueryValueExW(k, L"Theme", nullptr, nullptr, (LPBYTE)&v, &cb) == ERROR_SUCCESS && v <= 1)
            g_skin = (int)v; // pre-1.2 key: Theme and Skin used to be separate toggles
        RegCloseKey(k);
    }
}

static void SaveUiPref(const wchar_t* name, int value) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Patchbay", 0, nullptr,
                        0, KEY_SET_VALUE, nullptr, &k, nullptr) == ERROR_SUCCESS) {
        DWORD v = (DWORD)value;
        RegSetValueExW(k, name, 0, REG_DWORD, (const BYTE*)&v, sizeof(v));
        RegCloseKey(k);
    }
}

// ---- Top menu bar (File / Settings / Theme / Skin / Help) ----
constexpr int kMenuBarCount = 4;
static const wchar_t* kMenuTitles[kMenuBarCount] = { L"File", L"Settings", L"Skin", L"Help" };
static RECT g_menuBtnRects[kMenuBarCount];
static int g_menuHover = -1;  // menu title under the cursor
static int g_menuOpen = -1;   // menu title whose popup is open

// Feedback channel for the File > Update check (runs on a worker thread).
struct UpdateUiResult {
    bool done = false;
    bool online = false;
    bool haveRemote = false;
    bool newer = false;
    int remote[3] = { 0, 0, 0 };
};
static UpdateUiResult g_updateUiResult;
constexpr UINT WM_APP_UPDATE_RESULT = WM_APP + 5;

// Active strip counts (runtime-configurable; default 6 IN + Return / 4 OUT).
// The engine may be null before the first window is created: fall back to
// the defaults so layout helpers stay total.
static int IN_COUNT()  { return g_engine ? g_engine->NumInputs()  : WasapiEngine::DEFAULT_INPUTS; }
static int OUT_COUNT() { return g_engine ? g_engine->NumOutputs() : WasapiEngine::DEFAULT_OUTPUTS; }
static int RETURN_STRIP() { return IN_COUNT() - 1; }
static int MASTER_STRIP() { return IN_COUNT() + OUT_COUNT(); }
static int TOTAL_STRIPS() { return MASTER_STRIP() + 1; }

// +/− strip buttons live on the group boxes; rects are refreshed every frame.
static RECT g_addInBtn = {}, g_remInBtn = {}, g_addOutBtn = {}, g_remOutBtn = {};
// 0 none, 1 in+, 2 in-, 3 out+, 4 out-
static int g_hoverAddBtn = 0;

struct StripLayout {
    RECT panel;
    RECT deviceBtn;
    RECT pairBtn;    // channel-pair selector (hidden when the endpoint is stereo)
    POINT jackCenter;
    RECT faderTrackL;
    RECT faderTrackR;
    RECT muteBtnL;
    RECT muteBtnR;
    RECT monitorBtn; // tri-state monitor button (input strips only)
    RECT monoToggle; // static MONO/STEREO channel fold (input strips only)
};

constexpr int kMaxGuiStrips = WasapiEngine::MAX_INPUTS + WasapiEngine::MAX_OUTPUTS + 1;

// Header metrics: the header owns its height; Save/Load live in the File
// menu now, so the header only scales title, menu bar and hint.
struct HeaderMetrics {
    float scale;  // element scale derived from strip width
    int height;   // header band height in px
};

// 1.0 at ~1500px wide windows; clamped so text and controls never become
// unreadable in small windows or bloated in full screen.
static float ElementScale(int width) {
    float rawStripW = (width - 40 - 60) / (float)TOTAL_STRIPS();
    return std::clamp(rawStripW / 112.0f, 0.78f, 1.35f);
}

static HeaderMetrics ComputeHeader(const RECT& rc) {
    HeaderMetrics hm;
    hm.scale = ElementScale(rc.right - rc.left);
    hm.height = std::clamp((int)(66 * hm.scale), 58, 78);
    return hm;
}

static void ComputeLayout(const RECT& rc, const HeaderMetrics& hm, StripLayout outStrips[kMaxGuiStrips]) {
    int width = rc.right - rc.left;
    int height = rc.bottom - rc.top;
    float s = hm.scale;
    const int numIn = IN_COUNT();
    const int numOut = OUT_COUNT();
    const int totalStrips = numIn + numOut + 1;
    int gapBetweenGroups = (int)(30 * s);
    int marginX = (int)(20 * s);
    int stripW = (width - 2 * marginX - 2 * gapBetweenGroups) / totalStrips;
    int stripTop = hm.height + (int)(12 * s);
    int stripH = height - stripTop - (int)(14 * s);

    for (int i = 0; i < totalStrips; ++i) {
        int extraX = ((i >= numIn) ? gapBetweenGroups : 0)
                   + ((i == numIn + numOut) ? gapBetweenGroups : 0);
        int x = marginX + i * stripW + extraX;
        int w = stripW - (int)(8 * s);

        StripLayout& st = outStrips[i];
        st.panel = { x, stripTop, x + w, stripTop + stripH };
        int pad = (int)(8 * s);
        st.deviceBtn = { x + pad, stripTop + (int)(30 * s), x + w - pad, stripTop + (int)(60 * s) };
        // Channel-pair selector sits between the device button and the jack
        st.pairBtn = { st.deviceBtn.left, st.deviceBtn.bottom + (int)(2 * s),
                       st.deviceBtn.right, st.deviceBtn.bottom + (int)(15 * s) };
        st.jackCenter = { x + w / 2, st.deviceBtn.bottom + (int)(28 * s) };
        int leftX = x + w / 3;
        int rightX = x + (2 * w) / 3;
        int btnW = (int)(20 * s);
        st.monitorBtn = { leftX - btnW, stripTop + stripH - (int)(38 * s), rightX + btnW, stripTop + stripH - (int)(10 * s) };
        st.monoToggle = { leftX - btnW, st.monitorBtn.top - (int)(22 * s), rightX + btnW, st.monitorBtn.top - (int)(6 * s) };
        int faderTop = st.jackCenter.y + (int)(28 * s);
        int faderBottom = st.monoToggle.top - (int)(14 * s);
        if (faderBottom - faderTop < (int)(80 * s)) faderBottom = faderTop + (int)(80 * s);
        st.faderTrackL = { leftX - (int)(4 * s), faderTop, leftX + (int)(4 * s), faderBottom };
        st.faderTrackR = { rightX - (int)(4 * s), faderTop, rightX + (int)(4 * s), faderBottom };
        st.muteBtnL = { leftX - btnW, st.monitorBtn.top, leftX + btnW, st.monitorBtn.bottom };
        st.muteBtnR = { rightX - btnW, st.monitorBtn.top, rightX + btnW, st.monitorBtn.bottom };
    }
}

// Bounding box of a strip group (used for the group panel and the +/− buttons)
static RECT GroupBoxRect(const StripLayout* strips, int first, int count, float s) {
    RECT box = strips[first].panel;
    for (int i = 1; i < count; ++i) {
        box.left = std::min(box.left, strips[first + i].panel.left);
        box.right = std::max(box.right, strips[first + i].panel.right);
    }
    box.top = strips[first].panel.top;
    box.bottom = strips[first].panel.bottom;
    InflateRect(&box, (int)(10 * s), (int)(8 * s));
    return box;
}

// Fonts are costly to build at 30 FPS; keep one set alive and rebuild only
// when the element scale changes (i.e. on resize).
struct GuiFonts {
    Font* title = nullptr;
    Font* strip = nullptr;
    Font* body = nullptr;
    Font* btn = nullptr;
    float scale = -1.0f;

    void Ensure(float s) {
        if (title && fabsf(s - scale) < 0.02f) return;
        delete title; delete strip; delete body; delete btn;
        FontFamily family(L"Segoe UI");
        title = new Font(&family, 26.0f * s, FontStyleBold, UnitPixel);
        strip = new Font(&family, 13.0f * s, FontStyleBold, UnitPixel);
        body = new Font(&family, 10.0f * s, FontStyleRegular, UnitPixel);
        btn   = new Font(&family, 11.0f * s, FontStyleBold, UnitPixel);
        scale = s;
    }
};
static GuiFonts g_fonts;

// Full (untruncated) device name for a strip; empty when there is nothing to show.
static std::wstring DeviceFullName(int stripIdx) {
    if (!g_engine || stripIdx == MASTER_STRIP()) return L"";
    const int numIn = IN_COUNT();
    bool isInput = (stripIdx < numIn);
    int idx = isInput ? stripIdx : stripIdx - numIn;
    if (isInput) {
        int devIdx = g_engine->GetInputChannel(idx).inputDeviceIndex;
        const auto& devs = (idx == RETURN_STRIP())
            ? g_engine->GetOutputDevices() : g_engine->GetInputDevices();
        if (devIdx >= 0 && devIdx < (int)devs.size()) return devs[devIdx].name;
        return (idx == RETURN_STRIP()) ? TR(T_ChooseReturn) : TR(T_ChooseIn);
    }
    int devIdx = g_engine->GetOutputChannel(idx).outputDeviceIndex;
    const auto& devs = g_engine->GetOutputDevices();
    if (devIdx >= 0 && devIdx < (int)devs.size()) return devs[devIdx].name;
    return TR(T_ChooseOut);
}

// Channel pairs an endpoint offers (mix-format probe; >= 1)
static int DevicePairCount(bool isInput, int devIdx) {
    if (!g_engine || devIdx < 0) return 1;
    const auto& devs = isInput ? g_engine->GetInputDevices() : g_engine->GetOutputDevices();
    if (devIdx >= (int)devs.size()) return 1;
    return std::max(1, devs[devIdx].channels / 2);
}

// Lowest stereo pair of `devIdx` not used by any other strip of this
// direction, so picking a multi-pair endpoint on a second strip lands on
// CH3-4 instead of mirroring CH1-2. Returns 0 for single-pair endpoints or
// when every pair is already taken (the explicit user choice then mirrors).
static int LowestFreePairOfDevice(bool isInput, int devIdx, int skipStrip) {
    if (!g_engine || devIdx < 0) return 0;
    const int pairs = DevicePairCount(isInput, devIdx);
    if (pairs <= 1) return 0;
    for (int p = 0; p < pairs; ++p) {
        bool used = false;
        if (isInput) {
            const int n = g_engine->NumInputs();
            for (int i = 0; i < n - 1; ++i) {   // Return never takes a capture endpoint
                if (i == skipStrip) continue;
                const auto& c = g_engine->GetInputChannel(i);
                if (c.inputDeviceIndex == devIdx && c.channelOffset == p) { used = true; break; }
            }
        } else {
            const int n = g_engine->NumOutputs();
            for (int o = 0; o < n; ++o) {
                if (o == skipStrip) continue;
                const auto& c = g_engine->GetOutputChannel(o);
                if (c.outputDeviceIndex == devIdx && c.channelOffset == p) { used = true; break; }
            }
        }
        if (!used) return p;
    }
    return 0;
}

// Centered text with pixel-accurate ellipsis instead of character-count cuts.
static void DrawStringFit(Graphics& g, const std::wstring& text, const Font& font,
                          const RECT& r, const Brush& brush, int insetX) {
    RectF box((REAL)(r.left + insetX), (REAL)r.top,
              (REAL)std::max(1, (int)r.right - (int)r.left - 2 * insetX), (REAL)(r.bottom - r.top));
    StringFormat sf;
    sf.SetAlignment(StringAlignmentCenter);
    sf.SetLineAlignment(StringAlignmentCenter);
    sf.SetTrimming(StringTrimmingEllipsisCharacter);
    sf.SetFormatFlags(StringFormatFlagsNoWrap);
    g.DrawString(text.c_str(), (INT)text.size(), &font, box, &sf, &brush);
}

// LED-block glyphs: digits for the fader dB scale (3x5) and the header logo
// (5x7 lowercase + '@'). Width comes from strlen(rows[0]).
struct PixelGlyph { wchar_t ch; const char* rows[7]; };
static const PixelGlyph kPixelGlyphs[] = {
    { L'0', { "###", "#.#", "#.#", "#.#", "###", "...", "..." } },
    { L'1', { ".#.", "##.", ".#.", ".#.", "###", "...", "..." } },
    { L'2', { "###", "..#", "###", "#..", "###", "...", "..." } },
    { L'3', { "###", "..#", "###", "..#", "###", "...", "..." } },
    { L'4', { "#.#", "#.#", "###", "..#", "..#", "...", "..." } },
    { L'5', { "###", "#..", "###", "..#", "###", "...", "..." } },
    { L'6', { "###", "#..", "###", "#.#", "###", "...", "..." } },
    { L'7', { "###", "..#", "..#", "..#", "..#", "...", "..." } },
    { L'8', { "###", "#.#", "###", "#.#", "###", "...", "..." } },
    { L'9', { "###", "#.#", "###", "..#", "###", "...", "..." } },
    { L'+', { "...", ".#.", "###", ".#.", "...", "...", "..." } },
    { L'-', { "...", "...", "###", "...", "...", "...", "..." } },
    { L'P', { "####.", "#...#", "#...#", "####.", "#....", "#....", "#...." } },
    { L'a', { ".....", ".....", ".###.", "....#", ".####", "#...#", ".####" } },
    { L't', { ".#...", ".#...", "####.", ".#...", ".#...", ".#...", "..##." } },
    { L'c', { ".....", ".....", ".###.", "#....", "#....", "#....", ".###." } },
    { L'h', { "#....", "#....", "####.", "#...#", "#...#", "#...#", "#...#" } },
    { L'b', { "#....", "#....", "####.", "#...#", "#...#", "#...#", "####." } },
    { L'@', { ".####.", "#....#", "#.##.#", "#.##.#", "#..#.#", ".###.#", "####.." } },
    { L'y', { ".....", ".....", "#...#", "#...#", ".###.", "..##.", "..#.." } },
};

static const PixelGlyph* FindPixelGlyph(wchar_t ch) {
    for (const auto& kg : kPixelGlyphs)
        if (kg.ch == ch) return &kg;
    return nullptr;
}

static int PixelTextWidth(const std::wstring& text, float cellF) {
    const int cell = std::max(1, (int)std::lround(cellF));
    const int charGap = std::max(1, cell - 1);
    int w = 0;
    for (wchar_t ch : text) {
        const PixelGlyph* gl = FindPixelGlyph(ch);
        w += ((gl ? (int)strlen(gl->rows[0]) : 2) * cell) + charGap;
    }
    return (w > 0) ? w - charGap : 0;
}

// cx/cy center the text; unknown chars fall back to a blank cell. With
// baselineAlign (text) row 6 is the baseline; otherwise the ink is centered.
//
// PERF: painting every dot with FillRectangle costs thousands of fills per
// frame (logo + 72 dB marks). Each (text, cell, colors) block is rasterized
// once into a small ARGB bitmap and blitted afterwards; the result is
// pixel-identical because the same integer rects are filled on the bitmap.
struct PixelTextCacheEntry {
    std::wstring text;
    int cell = 0;
    ARGB col = 0, accentCol = 0;
    wchar_t accentCh = 0;
    bool baselineAlign = false;
    Bitmap* bmp = nullptr;
    UINT64 used = 0;
};
static std::vector<PixelTextCacheEntry> g_pixelTextCache;
static UINT64 g_pixelTextClock = 0;

static void RenderPixelTextOnBitmap(Bitmap* bmp, const std::wstring& text,
                                    int cell, ARGB colArgb, ARGB accentArgb,
                                    wchar_t accentCh, int pad) {
    Graphics bg(bmp);
    SolidBrush ink{Color(colArgb)};
    SolidBrush accent{Color(accentArgb)};
    SolidBrush shadow(Color(140, 8, 9, 12));
    const int charGap = std::max(1, cell - 1);
    const int shadowOff = std::max(1, cell / 4);
    for (int pass = 0; pass < 2; ++pass) {
        const SolidBrush& br = (pass == 0) ? shadow : ink;
        const int off = (pass == 0) ? shadowOff : 0;
        int gx = pad;
        for (wchar_t ch : text) {
            const PixelGlyph* gl = FindPixelGlyph(ch);
            if (gl) {
                for (int r = 0; r < 7; ++r) {
                    const int len = (int)strlen(gl->rows[r]);
                    for (int c = 0; c < len; ++c) {
                        if (gl->rows[r][c] != '#') continue;
                        const SolidBrush& fill = (pass == 1 && accentCh && ch == accentCh) ? accent : br;
                        bg.FillRectangle(&fill, gx + c * cell + off, pad + r * cell + off, cell, cell);
                    }
                }
            }
            gx += ((gl ? (int)strlen(gl->rows[0]) : 2) * cell) + charGap;
        }
    }
}

static void DrawPixelText(Graphics& g, const std::wstring& text, int cx, int cy,
                          float cellF, const Color& col,
                          const Color& accentCol = Color(), wchar_t accentCh = 0,
                          bool baselineAlign = false) {
    if (text.empty()) return;
    const int cell = std::max(1, (int)std::lround(cellF));
    int inkTop = 0, inkBot = 6;
    if (!baselineAlign) {
        inkTop = 7; inkBot = -1;
        for (wchar_t ch : text) {
            const PixelGlyph* gl = FindPixelGlyph(ch);
            if (!gl) continue;
            for (int r = 0; r < 7; ++r)
                if (strchr(gl->rows[r], '#')) {
                    inkTop = std::min(inkTop, r);
                    inkBot = std::max(inkBot, r);
                }
        }
        if (inkBot < inkTop) return;
    }
    const int totalW = PixelTextWidth(text, cellF);
    const int blockH = baselineAlign ? 7 * cell : (inkBot - inkTop + 1) * cell;
    const int y0 = cy - blockH / 2 - (baselineAlign ? 0 : inkTop * cell);
    const int x0 = cx - totalW / 2;
    const ARGB colArgb = col.GetValue();
    const ARGB accentArgb = accentCol.GetValue();
    const int shadowOff = std::max(1, cell / 4);
    const int pad = 1 + shadowOff;

    PixelTextCacheEntry* hit = nullptr;
    size_t oldestIdx = 0;
    UINT64 oldest = UINT64_MAX;
    for (size_t i = 0; i < g_pixelTextCache.size(); ++i) {
        PixelTextCacheEntry& e = g_pixelTextCache[i];
        if (e.text == text && e.cell == cell && e.col == colArgb &&
            e.accentCol == accentArgb && e.accentCh == accentCh &&
            e.baselineAlign == baselineAlign) {
            hit = &e;
            break;
        }
        if (e.used < oldest) {
            oldest = e.used;
            oldestIdx = i;
        }
    }
    if (!hit) {
        Bitmap* bmp = new Bitmap(totalW + 2 * pad, blockH + 2 * pad, PixelFormat32bppARGB);
        RenderPixelTextOnBitmap(bmp, text, cell, colArgb, accentArgb, accentCh, pad);
        PixelTextCacheEntry e;
        e.text = text;
        e.cell = cell;
        e.col = colArgb;
        e.accentCol = accentArgb;
        e.accentCh = accentCh;
        e.baselineAlign = baselineAlign;
        e.bmp = bmp;
        e.used = ++g_pixelTextClock;
        if (g_pixelTextCache.size() >= 48) {
            delete g_pixelTextCache[oldestIdx].bmp;
            g_pixelTextCache[oldestIdx] = e;
        } else {
            g_pixelTextCache.push_back(e);
        }
        hit = &g_pixelTextCache.back();
    }
    hit->used = ++g_pixelTextClock;
    g.DrawImage(hit->bmp, x0 - pad, y0 - pad);
}

// Ratpajama skin: bat silhouette used as the fader cap. The outline is the
// right half (x: 0 = center, 1 = wing tip; y: 0 = top, 1 = bottom), mirrored.
static void DrawBat(Graphics& g, const RECT& r, const Color& fill) {
    static const float half[][2] = {
        { 0.000f, 0.145f }, // head top (dip between the ears)
        { 0.028f, 0.055f }, // inner ear edge
        { 0.068f, 0.000f }, // ear tip
        { 0.128f, 0.118f }, // outer ear base
        { 0.165f, 0.330f }, // shoulder
        { 0.360f, 0.130f }, // wing leading edge
        { 1.000f, 0.030f }, // wing tip
        { 0.910f, 0.290f }, // outer edge
        { 0.800f, 0.520f }, // wing bottom corner
        { 0.560f, 0.410f }, // scallop valley
        { 0.465f, 0.585f }, // scallop point
        { 0.290f, 0.480f }, // scallop valley
        { 0.215f, 0.710f }, // inner bottom point
        { 0.055f, 0.775f }, // body bottom
        { 0.000f, 1.000f }, // tail tip
    };
    const int halfCount = (int)(sizeof(half) / sizeof(half[0]));
    const int total = halfCount * 2 - 1; // mirrored without duplicating the center line
    PointF pts[64];
    float cx = (r.left + r.right) / 2.0f;
    float cy = (float)r.top;
    float sx = (r.right - r.left) / 2.0f;
    float sy = (float)(r.bottom - r.top);
    for (int i = 0; i < halfCount; ++i)
        pts[i] = PointF(cx + half[i][0] * sx, cy + half[i][1] * sy);
    for (int i = halfCount; i < total; ++i)
        pts[i] = PointF(cx - half[total - i][0] * sx, cy + half[total - i][1] * sy);

    GraphicsPath p;
    p.AddPolygon(pts, total);
    SolidBrush body(fill);
    g.FillPath(&body, &p);
    Pen outline(Color(255, 20, 22, 27), 1.2f);
    g.DrawPath(&outline, &p);

    // Eyes (white dots) when there is room for them
    float eyeR = 0.045f * sy;
    if (eyeR >= 1.0f) {
        SolidBrush eye(Color(255, 245, 247, 250));
        g.FillEllipse(&eye, cx - 0.093f * sx - eyeR, cy + 0.235f * sy - eyeR, eyeR * 2, eyeR * 2);
        g.FillEllipse(&eye, cx + 0.093f * sx - eyeR, cy + 0.235f * sy - eyeR, eyeR * 2, eyeR * 2);
    }
}

// PERF: each strip's chrome (panel, title, buttons, tracks, jack) changes
// rarely; it is rasterized once into a per-strip bitmap and blitted every
// frame. Only the meters, fader caps and dB digits redraw dynamically. The
// signature covers everything the chrome depends on.
struct StripLayerCache {
    Bitmap* bmp = nullptr;
    UINT64 sig = 0;
    int w = 0, h = 0;
};
static StripLayerCache g_stripLayers[kMaxGuiStrips];

static void DrawMixer(HDC hdc, const RECT& rc) {
    Graphics g(hdc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);

    int width = rc.right - rc.left;
    int height = rc.bottom - rc.top;

    SolidBrush bgBrush(Color(255, 22, 24, 28));
    g.FillRectangle(&bgBrush, 0, 0, width, height);

    HeaderMetrics hm = ComputeHeader(rc);
    g_fonts.Ensure(hm.scale);
    // The big GDI title font was retired when the logo went dot-matrix.
    Font& stripFont = *g_fonts.strip;
    Font& smallFont = *g_fonts.body;
    Font& btnFont = *g_fonts.btn;

    SolidBrush textWhite(Color(255, 232, 236, 242));
    SolidBrush textDim(Color(255, 150, 160, 175));

    auto drawRoundRect = [&](Graphics& gg, const RECT& r, int rad, const Brush* fill, const Pen* pen) {
        // PERF: one reusable path (Reset) instead of allocating ~90
        // GraphicsPath objects per frame.
        static GraphicsPath p; // GUI is single-threaded
        p.Reset();
        p.AddArc(r.left, r.top, rad, rad, 180, 90);
        p.AddArc(r.right - rad, r.top, rad, rad, 270, 90);
        p.AddArc(r.right - rad, r.bottom - rad, rad, rad, 0, 90);
        p.AddArc(r.left, r.bottom - rad, rad, rad, 90, 90);
        p.CloseFigure();
        if (fill) gg.FillPath(fill, &p);
        if (pen) gg.DrawPath(pen, &p);
    };

    // Header band: accent bar + big title, top menu bar, right-anchored hint
    ThemePalette pal = CurrentPalette();
    SolidBrush headerBrush(Color(255, 33, 37, 46));
    g.FillRectangle(&headerBrush, 0, 0, width, hm.height);
    {
        LinearGradientBrush accentLine(Point(0, hm.height - 2), Point(width, hm.height - 2),
                                       pal.accent, Color(255, 72, 66, 84));
        g.FillRectangle(&accentLine, 0, hm.height - 2, width, 2);
    }
    int barW = std::max(4, (int)(5 * hm.scale));
    int barH = (int)(28 * hm.scale);
    SolidBrush accentBrush(pal.accent);
    g.FillRectangle(&accentBrush, (int)(22 * hm.scale), (hm.height - barH) / 2, barW, barH);

    int titleX = (int)(22 * hm.scale) + barW + (int)(14 * hm.scale);
    REAL logoW = 0;
    {
        // Dot-matrix logo; the '@' picks up the skin accent color.
        const float logoCell = 4.6f * hm.scale;
        logoW = (REAL)PixelTextWidth(L"Patchb@y", logoCell);
        DrawPixelText(g, L"Patchb@y", titleX + (int)(logoW / 2), hm.height / 2,
                      logoCell, Color(255, 240, 244, 250), pal.accent, L'@', true);
    }

    // Menu bar titles sit right of the app title; popup rects are stored for
    // hit-testing in WM_LBUTTONDOWN / WM_MOUSEMOVE.
    {
        REAL mx = titleX + logoW + (REAL)(int)(26 * hm.scale);
        REAL menuBtnH = (REAL)(int)(24 * hm.scale);
        REAL menuY = ((REAL)hm.height - menuBtnH) / 2;
        // PERF: MeasureString for the fixed menu titles, cached per scale.
        static REAL cachedW[kMenuBarCount] = {};
        static float cachedScale = 0.0f;
        if (cachedScale != hm.scale) {
            for (int i = 0; i < kMenuBarCount; ++i) {
                RectF measured;
                g.MeasureString(kMenuTitles[i], -1, &btnFont, PointF(0, 0), &measured);
                cachedW[i] = measured.Width;
            }
            cachedScale = hm.scale;
        }
        for (int i = 0; i < kMenuBarCount; ++i) {
            REAL w = cachedW[i] + (REAL)(int)(18 * hm.scale);
            g_menuBtnRects[i] = { (int)mx, (int)menuY, (int)(mx + w), (int)(menuY + menuBtnH) };

            bool active = (i == g_menuOpen) || (i == g_menuHover);
            if (active) {
                SolidBrush hl(active && i == g_menuOpen ? Color(255, 58, 64, 78) : Color(255, 46, 51, 64));
                drawRoundRect(g, g_menuBtnRects[i], std::max(3, (int)(5 * hm.scale)), &hl, nullptr);
            }
            RectF titleBox((REAL)g_menuBtnRects[i].left, (REAL)g_menuBtnRects[i].top,
                           w, menuBtnH);
            StringFormat sfMenu;
            sfMenu.SetAlignment(StringAlignmentCenter);
            sfMenu.SetLineAlignment(StringAlignmentCenter);
            SolidBrush menuTextBrush(active ? Color(255, 240, 244, 250) : Color(255, 196, 202, 214));
            g.DrawString(kMenuTitles[i], -1, &btnFont, titleBox, &sfMenu, &menuTextBrush);
            mx += w + (REAL)(int)(2 * hm.scale);
        }
    }

    // Hint doubles as a tooltip: hovering a device button shows its full name,
    // hovering the strip +/− buttons explains what they do.
    std::wstring hintText = TR(T_HintFader0db);
    if (g_hoverDeviceStrip >= 0 && g_engine) {
        std::wstring devName = DeviceFullName(g_hoverDeviceStrip);
        if (!devName.empty()) hintText = devName;
    }
    switch (g_hoverAddBtn) {
        case 1: hintText = TR(T_AddStrip); break;
        case 2: hintText = TR(T_RemoveStrip); break;
        case 3: hintText = TR(T_AddOutStrip); break;
        case 4: hintText = TR(T_RemoveOutStrip); break;
        case 5: hintText = TR(T_AddAllStrips); break;
        case 6: hintText = TR(T_AddAllOutStrips); break;
    }
    {
        REAL hintW = (REAL)(int)(300 * hm.scale);
        RectF hintBox((REAL)width - hintW - (REAL)(int)(18 * hm.scale), 0, hintW, (REAL)hm.height);
        StringFormat sfHint;
        sfHint.SetLineAlignment(StringAlignmentCenter);
        sfHint.SetTrimming(StringTrimmingEllipsisCharacter);
        sfHint.SetFormatFlags(StringFormatFlagsNoWrap);
        g.DrawString(hintText.c_str(), (INT)hintText.size(), &smallFont, hintBox, &sfHint, &textDim);
    }

    const int numIn = IN_COUNT();
    const int numOut = OUT_COUNT();
    const int totalStrips = TOTAL_STRIPS();

    StripLayout strips[kMaxGuiStrips];
    ComputeLayout(rc, hm, strips);

    // Group containers (<div>-style panels): [IN..RETURN] and [OUT..MASTER],
    // plus the +/− strip buttons on their top edges.
    auto drawGroupBox = [&](int first, int count) {
        RECT box = GroupBoxRect(strips, first, count, hm.scale);

        const int r = std::max(6, (int)(10 * hm.scale));
        GraphicsPath path;
        path.AddArc(box.left, box.top, r, r, 180, 90);
        path.AddArc(box.right - r, box.top, r, r, 270, 90);
        path.AddArc(box.right - r, box.bottom - r, r, r, 0, 90);
        path.AddArc(box.left, box.bottom - r, r, r, 90, 90);
        path.CloseFigure();

        SolidBrush groupBrush(Color(255, 28, 32, 39));
        Pen groupPen(Color(255, 62, 70, 84), 1.2f);
        g.FillPath(&groupBrush, &path);
        g.DrawPath(&groupPen, &path);
    };
    drawGroupBox(0, numIn);
    drawGroupBox(numIn, numOut + 1);

    // +/− strip buttons: [+][-] on the top-right corner of each group box.
    // Left click = one strip, right click on "+" = all remaining pairs.
    auto drawStripBtn = [&](const RECT& r, const wchar_t* label) {
        SolidBrush bg(Color(255, 44, 49, 60));
        Pen border(Color(255, 78, 86, 100), 1.0f);
        drawRoundRect(g, r, std::max(3, (int)(4 * hm.scale)), &bg, &border);
        RectF box((REAL)r.left, (REAL)r.top, (REAL)(r.right - r.left), (REAL)(r.bottom - r.top));
        StringFormat sf;
        sf.SetAlignment(StringAlignmentCenter);
        sf.SetLineAlignment(StringAlignmentCenter);
        g.DrawString(label, -1, &btnFont, box, &sf, &textWhite);
    };
    {
        RECT inBox = GroupBoxRect(strips, 0, numIn, hm.scale);
        RECT outBox = GroupBoxRect(strips, numIn, numOut + 1, hm.scale);
        int bw = std::max(18, (int)(20 * hm.scale));
        int bh = std::max(14, (int)(16 * hm.scale));
        g_remInBtn = { inBox.right - bw - (int)(4 * hm.scale), inBox.top - bh / 2,
                       inBox.right - (int)(4 * hm.scale), inBox.top + bh / 2 };
        g_addInBtn = g_remInBtn;
        OffsetRect(&g_addInBtn, -(bw + (int)(4 * hm.scale)), 0);
        g_remOutBtn = { outBox.right - bw - (int)(4 * hm.scale), outBox.top - bh / 2,
                        outBox.right - (int)(4 * hm.scale), outBox.top + bh / 2 };
        g_addOutBtn = g_remOutBtn;
        OffsetRect(&g_addOutBtn, -(bw + (int)(4 * hm.scale)), 0);
        drawStripBtn(g_addInBtn, L"+");
        drawStripBtn(g_remInBtn, L"-");
        drawStripBtn(g_addOutBtn, L"+");
        drawStripBtn(g_remOutBtn, L"-");
    }

    Color cableColors[WasapiEngine::MAX_INPUTS];
    {
        const Color base[6] = {
            Color(255, 235, 87, 87),
            pal.cableIn2,
            Color(255, 242, 201, 76),
            Color(255, 39, 174, 96),
            Color(255, 47, 128, 237),
            pal.cableIn6
        };
        for (int i = 0; i < numIn; ++i) {
            if (i == numIn - 1) cableColors[i] = pal.cableReturn; // Audio Return (CABLE)
            else cableColors[i] = base[i % 6];                    // added strips cycle the palette
        }
    }

    for (int i = 0; i < totalStrips; ++i) {
        bool isInput = (i < numIn);
        bool isReturn = (i == numIn - 1);
        bool isMasterOut = (i == MASTER_STRIP());
        bool isPurple = (isReturn || isMasterOut);
        int idx = isInput ? i : (i - numIn);
        const StripLayout& st = strips[i];
        float s = hm.scale;
        int w = st.panel.right - st.panel.left;
        int h = st.panel.bottom - st.panel.top;

        // Engine state first: the fader caps, meters and the layer signature
        // all depend on it.
        float gainL = 0.8f, gainR = 0.8f;
        bool mutedL = false, mutedR = false;
        float peakL = 0.0f, peakR = 0.0f;
        if (g_engine) {
            if (isMasterOut) {
                gainL = gainR = g_engine->GetMasterGain();
                mutedL = mutedR = g_engine->IsMasterMuted();
                for (int o = 0; o < numOut; ++o) {
                    peakL = std::max(peakL, g_engine->GetOutputChannel(o).peakL);
                    peakR = std::max(peakR, g_engine->GetOutputChannel(o).peakR);
                }
            } else if (isInput) {
                const auto& ch = g_engine->GetInputChannel(idx);
                gainL = ch.gainL; gainR = ch.gainR;
                mutedL = mutedR = (ch.monitor == MonitorState::Off);
                peakL = ch.peakL; peakR = ch.peakR;
            } else {
                const auto& ch = g_engine->GetOutputChannel(idx);
                gainL = ch.gainL; gainR = ch.gainR;
                mutedL = ch.mutedL; mutedR = ch.mutedR;
                peakL = ch.peakL; peakR = ch.peakR;
            }
        }

        // Title (also feeds the layer signature)
        wchar_t title[24];
        if (isReturn) swprintf_s(title, L"RETURN");
        else if (isInput) swprintf_s(title, L"IN %d", idx + 1);
        else if (isMasterOut) swprintf_s(title, L"MASTER");
        else swprintf_s(title, L"OUT %d", idx + 1);
        std::wstring devLabel = isMasterOut ? std::wstring() : DeviceFullName(i);
        const bool mono = (isInput && g_engine) && g_engine->GetInputChannel(idx).monoFold;
        const int monVal = (isInput && g_engine) ? (int)g_engine->GetInputChannel(idx).monitor : 0;
        const bool selectedJack = (isInput && g_selectedInputForPatch == idx);
        // Channel-pair selector state (feeds the static layer signature)
        int pairCount = 1;
        int curOffset = 0;
        if (!isMasterOut && g_engine) {
            if (isInput) {
                const auto& ch = g_engine->GetInputChannel(idx);
                curOffset = ch.channelOffset;
                int devIdx = ch.inputDeviceIndex;
                const auto& devs = isReturn ? g_engine->GetOutputDevices() : g_engine->GetInputDevices();
                pairCount = (devIdx >= 0 && devIdx < (int)devs.size()) ? std::max(1, devs[devIdx].channels / 2) : 1;
            } else {
                const auto& ch = g_engine->GetOutputChannel(idx);
                curOffset = ch.channelOffset;
                pairCount = DevicePairCount(false, ch.outputDeviceIndex);
            }
        }

        // Static chrome layer: re-rendered only when anything it depends on
        // changes; otherwise just blitted.
        UINT64 sig = 1469598103934665603ULL;
        {
            auto mix = [&sig](UINT64 v) { sig ^= v; sig *= 1099511628211ULL; };
            mix((UINT64)i);
            mix((UINT64)g_skin);
            mix((UINT64)g_lang);
            mix((UINT64)(int)(hm.scale * 1000.0f));
            mix((UINT64)w);
            mix((UINT64)h);
            mix(selectedJack ? 1u : 0u);
            mix(mono ? 1u : 0u);
            mix((UINT64)monVal);
            mix((UINT64)pairCount);
            mix((UINT64)curOffset);
            mix(mutedL ? 1u : 0u);
            mix(mutedR ? 1u : 0u);
            for (wchar_t c : title) mix(c);
            for (wchar_t c : devLabel) mix(c);
        }
        StripLayerCache& layer = g_stripLayers[i];
        if (!layer.bmp || layer.sig != sig || layer.w != w || layer.h != h) {
            delete layer.bmp;
            layer.bmp = new Bitmap(w, h, PixelFormat32bppRGB);
            layer.sig = sig;
            layer.w = w;
            layer.h = h;
            Graphics sg(layer.bmp);
            sg.SetSmoothingMode(SmoothingModeAntiAlias);
            sg.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
            sg.TranslateTransform((REAL)-st.panel.left, (REAL)-st.panel.top);

            // Panel (theme tint for Audio Return & OUT 3 Master)
            Color panelColor = isPurple ? pal.panelTint
                             : (isInput ? Color(255, 35, 39, 46) : Color(255, 42, 37, 46));
            SolidBrush stripBrush(panelColor);
            Pen borderPen(isPurple ? pal.accent : Color(255, 62, 68, 78), 1.0f);
            sg.FillRectangle(&stripBrush, st.panel.left, st.panel.top, w, h);
            sg.DrawRectangle(&borderPen, st.panel.left, st.panel.top, w, h);

            sg.DrawString(title, -1, &stripFont, PointF((REAL)(st.panel.left + (int)(8 * s)), (REAL)(st.panel.top + (int)(6 * s))), &textWhite);

            // Device selector button (Master is not selectable, it's the global Master)
            if (!isMasterOut) {
                SolidBrush devBtnBrush(Color(255, 24, 27, 32));
                Pen devBtnPen(isInput ? Color(255, 70, 130, 220) : pal.outBtnBorder, 1.2f);
                drawRoundRect(sg, st.deviceBtn, std::max(3, (int)(6 * s)), &devBtnBrush, &devBtnPen);
                DrawStringFit(sg, devLabel, smallFont, st.deviceBtn, textWhite, (int)(7 * s));
            } else {
                SolidBrush masterBadge(pal.masterBadge);
                Pen masterPen(pal.masterBadgeBorder, 1.0f);
                drawRoundRect(sg, st.deviceBtn, std::max(3, (int)(6 * s)), &masterBadge, &masterPen);
                DrawStringFit(sg, L"MASTER", btnFont, st.deviceBtn, textWhite, (int)(6 * s));
            }

            // Channel-pair selector: only for endpoints with more than one
            // stereo pair (e.g. an 8-channel capture stream). Click cycles 1-2 / 3-4 / ...
            if (!isMasterOut && pairCount > 1) {
                wchar_t ptxt[16];
                swprintf_s(ptxt, L"%d-%d", curOffset * 2 + 1, curOffset * 2 + 2);
                SolidBrush pairBg(Color(255, 24, 27, 32));
                Pen pairPen(Color(255, 120, 126, 140), 1.0f);
                drawRoundRect(sg, st.pairBtn, std::max(2, (int)(4 * s)), &pairBg, &pairPen);
                DrawStringFit(sg, ptxt, smallFont, st.pairBtn, textWhite, (int)(3 * s));
            }

            // Jack socket
            int jackR = std::max(7, (int)(11 * s));
            SolidBrush jackOuter(Color(255, 16, 18, 22));
            Pen jackRing(selectedJack ? Color(255, 255, 215, 0) : Color(255, 165, 175, 190), selectedJack ? 3.0f : 2.0f);
            sg.FillEllipse(&jackOuter, st.jackCenter.x - jackR, st.jackCenter.y - jackR, jackR * 2, jackR * 2);
            sg.DrawEllipse(&jackRing, st.jackCenter.x - jackR, st.jackCenter.y - jackR, jackR * 2, jackR * 2);

            // Dual Faders (L / R): tracks + channel letters
            int trackW = std::max(5, (int)(8 * s));
            SolidBrush trackBrush(Color(255, 14, 15, 18));
            sg.FillRectangle(&trackBrush, st.faderTrackL.left, st.faderTrackL.top, trackW, st.faderTrackL.bottom - st.faderTrackL.top);
            sg.FillRectangle(&trackBrush, st.faderTrackR.left, st.faderTrackR.top, trackW, st.faderTrackR.bottom - st.faderTrackR.top);

            RECT lblL = { st.faderTrackL.left - (int)(8 * s), st.faderTrackL.top - (int)(20 * s),
                          st.faderTrackL.right + (int)(8 * s), st.faderTrackL.top - (int)(5 * s) };
            RECT lblR = { st.faderTrackR.left - (int)(8 * s), st.faderTrackR.top - (int)(20 * s),
                          st.faderTrackR.right + (int)(8 * s), st.faderTrackR.top - (int)(5 * s) };
            DrawStringFit(sg, L"L", smallFont, lblL, textDim, 0);
            DrawStringFit(sg, L"R", smallFont, lblR, textDim, 0);

            // Monitor button (input strips): tri-state MON / DAW / MUTE
            if (isInput && !isMasterOut) {
                SolidBrush monoBrush(mono ? pal.monoActive : Color(255, 55, 60, 68));
                drawRoundRect(sg, st.monoToggle, std::max(2, (int)(4 * s)), &monoBrush, nullptr);
                DrawStringFit(sg, mono ? L"MONO" : L"STEREO", btnFont, st.monoToggle, textWhite, (int)(4 * s));

                const wchar_t* label = L"MON";
                Color bg(255, 60, 180, 75);
                if (g_engine) {
                    MonitorState m = (MonitorState)monVal;
                    if (m == MonitorState::DawOnly) { label = L"DAW"; bg = pal.dawFill; }
                    else if (m == MonitorState::Off) { label = L"MUTE"; bg = Color(255, 215, 55, 55); }
                }
                SolidBrush monBrush(bg);
                drawRoundRect(sg, st.monitorBtn, std::max(3, (int)(5 * s)), &monBrush, nullptr);
                DrawStringFit(sg, label, btnFont, st.monitorBtn, textWhite, (int)(4 * s));
            } else if (isMasterOut) {
                // Single MUTE button spanning both faders (Master has one mute)
                bool muted = mutedL; // master mute mirrors into both
                SolidBrush muteBrush(muted ? Color(255, 215, 55, 55) : Color(255, 55, 60, 68));
                drawRoundRect(sg, st.monitorBtn, std::max(3, (int)(5 * s)), &muteBrush, nullptr);
                DrawStringFit(sg, L"MUTE", btnFont, st.monitorBtn, textWhite, (int)(4 * s));
            } else {
                SolidBrush muteBrushL(mutedL ? Color(255, 215, 55, 55) : Color(255, 55, 60, 68));
                SolidBrush muteBrushR(mutedR ? Color(255, 215, 55, 55) : Color(255, 55, 60, 68));
                int muteRad = std::max(3, (int)(5 * s));
                drawRoundRect(sg, st.muteBtnL, muteRad, &muteBrushL, nullptr);
                drawRoundRect(sg, st.muteBtnR, muteRad, &muteBrushR, nullptr);
                DrawStringFit(sg, L"M-L", btnFont, st.muteBtnL, textWhite, (int)(3 * s));
                DrawStringFit(sg, L"M-R", btnFont, st.muteBtnR, textWhite, (int)(3 * s));
            }
        }
        g.DrawImage(layer.bmp, st.panel.left, st.panel.top);

        const int trackW = std::max(5, (int)(8 * s));
        int faderH = st.faderTrackL.bottom - st.faderTrackL.top;
        int knobYL = st.faderTrackL.top + (int)((1.0f - gainL) * faderH);
        int knobYR = st.faderTrackR.top + (int)((1.0f - gainR) * faderH);

        // dB scale markings between L and R faders are drawn after the peak
        // meters (see DrawPixelText call below) so the digits sit on top.

        // Fader caps: classic knob, or the Ratpajama bat silhouette.
        // Bat rects are computed here but painted after the peak meters (below),
        // so the meter bars never cross their wings.
        int capW = (int)(26 * s);
        int capH = std::max(8, (int)(12 * s));
        RECT batL = { 0, 0, 0, 0 }, batR = { 0, 0, 0, 0 };

        if (g_skin == SKIN_RATPAJAMA) {
            int batW = capW + (int)(8 * s);
            int batH = std::max(10, (int)(batW / 1.45f));
            batL = { st.faderTrackL.left + trackW / 2 - batW / 2, knobYL - batH / 2,
                     st.faderTrackL.left + trackW / 2 + batW / 2, knobYL - batH / 2 + batH };
            batR = { st.faderTrackR.left + trackW / 2 - batW / 2, knobYR - batH / 2,
                     st.faderTrackR.left + trackW / 2 + batW / 2, knobYR - batH / 2 + batH };
        } else {
            // Fader-cap tile: black rounded tile with the two-cup motif
            // (cups open outward, grip bars grouped in the center). Hugs its
            // track on purpose so the dB digits channel between the L and R
            // faders stays clear.
            const float kw = 20.0f * s, kh = 24.0f * s;
            const int knobRad = std::max(2, (int)(3.5f * s + 0.5f));
            // Light fader button: negative of the classic black tile
            // (light body, dark motif) so the cap pops on the dark track.
            SolidBrush tileBody(Color(255, 247, 246, 244));
            SolidBrush motif(Color(255, 20, 17, 11));
            Pen tileRim(Color(255, 191, 185, 171), 1.0f);
            auto drawKnob = [&](const RECT& track, int knobY) {
                const float kx = track.left + trackW / 2.0f - kw / 2.0f;
                const float ky = knobY - kh / 2.0f;
                RECT kr = { (int)(kx + 0.5f), (int)(ky + 0.5f),
                            (int)(kx + kw + 0.5f), (int)(ky + kh + 0.5f) };
                drawRoundRect(g, kr, knobRad, &tileBody, &tileRim);
                const float cxm = kx + kw / 2.0f;
                auto cup = [&](float yTop, float yBot, bool opensUp) {
                    const float wTop = (opensUp ? 12.0f : 7.0f) * s;
                    const float wBot = (opensUp ? 7.0f : 12.0f) * s;
                    PointF pts[4] = {
                        PointF(cxm - wTop / 2, ky + yTop * s),
                        PointF(cxm + wTop / 2, ky + yTop * s),
                        PointF(cxm + wBot / 2, ky + yBot * s),
                        PointF(cxm - wBot / 2, ky + yBot * s)
                    };
                    g.FillPolygon(&motif, pts, 4);
                };
                cup(2.6f, 5.6f, true);
                for (float by : { 6.6f, 9.2f, 13.2f, 15.8f })
                    g.FillRectangle(&motif, cxm - 4.5f * s, ky + by * s, 9.0f * s, 1.6f * s);
                cup(18.4f, 21.4f, false);
            };
            drawKnob(st.faderTrackL, knobYL);
            drawKnob(st.faderTrackR, knobYR);
        }

        // Vertical LED Peak Meters (L / R) right next to each fader track
        auto drawVertMeter = [&](int mx, int my, int mw, int mh, float level) {
            SolidBrush meterBg(Color(255, 14, 15, 18));
            g.FillRectangle(&meterBg, mx, my, mw, mh);
            int fillH = (int)(std::clamp(level, 0.0f, 1.0f) * mh);
            if (fillH > 0) {
                Color c = (level > 0.85f) ? Color(255, 235, 65, 65)
                        : (level > 0.6f)  ? Color(255, 240, 195, 50)
                                          : Color(255, 45, 200, 100);
                SolidBrush meterFill(c);
                g.FillRectangle(&meterFill, mx, my + (mh - fillH), mw, fillH);
            }
        };
        drawVertMeter(st.faderTrackL.right + (int)(6 * s), st.faderTrackL.top, std::max(4, (int)(5 * s)), faderH, peakL);
        drawVertMeter(st.faderTrackR.right + (int)(6 * s), st.faderTrackR.top, std::max(4, (int)(5 * s)), faderH, peakR);

        // Bat caps on top of everything (meters included)
        if (g_skin == SKIN_RATPAJAMA) {
            DrawBat(g, batL, Color(255, 215, 220, 230));
            DrawBat(g, batR, Color(255, 215, 220, 230));
        }

        // dB scale digits, LED-block style: painted last so they sit on top of
        // the VU meters and of the fader caps passing under them. Bottom mark
        // is -60 dB (the fader floor). Green over the purple tracks of the
        // classic skin, white over the red tracks of Ratpajama.
        {
            struct DbMark { float norm; const wchar_t* label; };
            static const DbMark marks[] = {
                { 1.0f, L"+6" }, { 0.8f, L"0" }, { 0.6f, L"-6" },
                { 0.4f, L"-12" }, { 0.2f, L"-24" }, { 0.0f, L"-60" }
            };
            const int scaleX = (st.faderTrackL.right + st.faderTrackR.left) / 2;
            const Color scaleCol = (g_skin == SKIN_RATPAJAMA)
                ? Color(242, 220, 226, 234)   // white
                : Color(242, 96, 225, 130);   // LED green
            for (const auto& m : marks) {
                int ty = st.faderTrackL.top + (int)((1.0f - m.norm) * faderH);
                DrawPixelText(g, m.label, scaleX, ty, 2.1f * s, scaleCol);
            }
        }
    }

    // Draw patch cables from IN strips to OUT strips (multi-output)
    if (g_engine) {
        for (int inCh = 0; inCh < numIn; ++inCh) {
            for (int outCh = 0; outCh < numOut; ++outCh) {
                if (g_engine->GetInputChannel(inCh).routedTo[outCh]) {
                    POINT pStart = strips[inCh].jackCenter;
                    POINT pEnd = strips[numIn + outCh].jackCenter;

                    Pen cablePen(cableColors[inCh], 3.5f);
                    cablePen.SetStartCap(LineCapRound);
                    cablePen.SetEndCap(LineCapRound);

                    PointF p1((REAL)pStart.x, (REAL)pStart.y);
                    PointF c1((REAL)pStart.x, (REAL)(pStart.y + 45));
                    PointF c2((REAL)pEnd.x, (REAL)(pEnd.y + 45));
                    PointF p2((REAL)pEnd.x, (REAL)pEnd.y);
                    g.DrawBezier(&cablePen, p1, c1, c2, p2);
                }
            }
        }
    }
}

// Dark owner-drawn menu state; WM_MEASUREITEM/WM_DRAWITEM read these
// while TrackPopupMenu's modal loop runs on the mixer window. Used by both
// the device dropdowns and the top menu bar.
struct MenuItem {
    std::wstring text;
    bool checked = false;   // purple/accent dot on the left
    bool separator = false; // painted as a thin line, cannot be selected
    bool disabled = false;  // gray text, skipped by keyboard navigation
};
static std::vector<MenuItem> g_menuItems;

// Menu chrome follows the theme accent so dropdowns match the mixer.
static COLORREF g_menuDotColor = RGB(155, 81, 224);
static COLORREF g_menuHoverColor = RGB(86, 60, 130);
static void SyncMenuThemeColors() {
    ThemePalette pal = CurrentPalette();
    g_menuDotColor = RGB((int)pal.accent.GetR(), (int)pal.accent.GetG(), (int)pal.accent.GetB());
    g_menuHoverColor = g_skin == SKIN_RATPAJAMA ? RGB(128, 38, 46) : RGB(86, 60, 130);
}

static HFONT GetMenuFont() {
    static HFONT f = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    return f;
}

static LRESULT HandleMenuMeasure(HWND hwnd, WPARAM wParam, LPARAM lParam) {
    MEASUREITEMSTRUCT* mis = (MEASUREITEMSTRUCT*)lParam;
    if (mis->CtlType != ODT_MENU) return FALSE;
    int item = (int)(intptr_t)mis->itemData;
    if (item >= 0 && item < (int)g_menuItems.size() && g_menuItems[item].separator) {
        mis->itemWidth = 10;
        mis->itemHeight = 9;
        return TRUE;
    }
    const wchar_t* text = (item >= 0 && item < (int)g_menuItems.size()) ? g_menuItems[item].text.c_str() : L"";
    HDC hdc = GetDC(hwnd);
    RECT rc = { 0, 0, 0, 0 };
    HGDIOBJ old = SelectObject(hdc, GetMenuFont());
    DrawTextW(hdc, text, -1, &rc, DT_CALCRECT | DT_SINGLELINE);
    SelectObject(hdc, old);
    ReleaseDC(hwnd, hdc);
    mis->itemWidth = rc.right + 52; // room for the marker dot + padding
    mis->itemHeight = (UINT)std::max(26, (int)rc.bottom + 10);
    return TRUE;
}

static void HandleMenuDraw(WPARAM wParam, LPARAM lParam) {
    DRAWITEMSTRUCT* dis = (DRAWITEMSTRUCT*)lParam;
    if (dis->CtlType != ODT_MENU) return;
    int item = (int)(intptr_t)dis->itemData;
    bool valid = item >= 0 && item < (int)g_menuItems.size();
    MenuItem it = valid ? g_menuItems[item] : MenuItem{};
    bool hover = (dis->itemState & ODS_SELECTED) != 0 && !it.separator && !it.disabled;

    HBRUSH bg = CreateSolidBrush(hover ? g_menuHoverColor : RGB(34, 38, 46));
    FillRect(dis->hDC, &dis->rcItem, bg);
    DeleteObject(bg);

    if (it.separator) {
        int cy = (dis->rcItem.top + dis->rcItem.bottom) / 2;
        RECT line = { dis->rcItem.left + 10, cy, dis->rcItem.right - 10, cy + 1 };
        HBRUSH lineBrush = CreateSolidBrush(RGB(58, 64, 76));
        FillRect(dis->hDC, &line, lineBrush);
        DeleteObject(lineBrush);
        return;
    }

    if (it.checked) {
        int cy = (dis->rcItem.top + dis->rcItem.bottom) / 2;
        RECT dot = { dis->rcItem.left + 12, cy - 4, dis->rcItem.left + 20, cy + 4 };
        HBRUSH dotBrush = CreateSolidBrush(g_menuDotColor);
        FillRect(dis->hDC, &dot, dotBrush);
        DeleteObject(dotBrush);
    }

    SetBkMode(dis->hDC, TRANSPARENT);
    SetTextColor(dis->hDC, it.disabled ? RGB(120, 126, 136)
                     : hover ? RGB(244, 246, 250) : RGB(208, 214, 224));
    RECT tr = dis->rcItem;
    tr.left += 34;
    tr.right -= 12;
    HGDIOBJ old = SelectObject(dis->hDC, GetMenuFont());
    DrawTextW(dis->hDC, it.text.c_str(), -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    SelectObject(dis->hDC, old);
}

static void ShowDeviceMenu(HWND hwnd, bool isInput, int channelIdx, POINT screenPt) {
    if (!g_engine) return;
    SyncMenuThemeColors();
    g_engine->RefreshDevices();

    // The Return strip captures the loopback of an OUTPUT device
    const bool menuShowsOutputs = !isInput || (channelIdx == RETURN_STRIP());
    HMENU hMenu = CreatePopupMenu();
    const auto& devices = menuShowsOutputs ? g_engine->GetOutputDevices() : g_engine->GetInputDevices();

    // Items are owner-drawn; fill g_menuItems BEFORE building the menu.
    // Endpoints with more than one stereo pair show their channel count.
    g_menuItems.clear();
    g_menuItems.push_back({ TR(T_None) });
    for (size_t i = 0; i < devices.size(); ++i) {
        std::wstring label = devices[i].name;
        int pairs = std::max(1, devices[i].channels / 2);
        if (pairs > 1) label += L"  [" + std::to_wstring(pairs) + L" ch]";
        g_menuItems.push_back({ label });
    }

    int curDev = isInput ? g_engine->GetInputChannel(channelIdx).inputDeviceIndex
                         : g_engine->GetOutputChannel(channelIdx).outputDeviceIndex;
    int curItem = (curDev >= 0 && curDev < (int)devices.size()) ? curDev + 1 : 0;
    if (curItem >= 0 && curItem < (int)g_menuItems.size()) g_menuItems[curItem].checked = true;

    AppendMenuW(hMenu, MF_OWNERDRAW, 1, (LPCWSTR)(intptr_t)0);
    for (size_t i = 0; i < devices.size(); ++i) {
        AppendMenuW(hMenu, MF_OWNERDRAW, 100 + (int)i, (LPCWSTR)(intptr_t)(i + 1));
    }

    int cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN,
                             screenPt.x, screenPt.y, 0, hwnd, nullptr);
    DestroyMenu(hMenu);
    g_menuItems.clear();

    if (cmd == 1) {
        if (isInput) { g_engine->GetInputChannel(channelIdx).inputDeviceIndex = -1;
                       g_engine->GetInputChannel(channelIdx).channelOffset = 0; }
        else { g_engine->GetOutputChannel(channelIdx).outputDeviceIndex = -1;
               g_engine->GetOutputChannel(channelIdx).channelOffset = 0; }
        InvalidateRect(hwnd, nullptr, FALSE);
    } else if (cmd >= 100) {
        int devIdx = cmd - 100;
        // A multi-pair endpoint auto-assigns its lowest free stereo pair so
        // two strips on the same 18i8 land on CH1-2 and CH3-4. The Return
        // strip stays on pair 0 (matches its pair selector being hidden).
        if (isInput) {
            auto& ch = g_engine->GetInputChannel(channelIdx);
            ch.inputDeviceIndex = devIdx;
            ch.channelOffset = (channelIdx == RETURN_STRIP()) ? 0
                               : LowestFreePairOfDevice(true, devIdx, channelIdx);
        } else {
            auto& ch = g_engine->GetOutputChannel(channelIdx);
            ch.outputDeviceIndex = devIdx;
            ch.channelOffset = LowestFreePairOfDevice(false, devIdx, channelIdx);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }
}

static bool PtInCircle(POINT pt, POINT center, int radius) {
    int dx = pt.x - center.x;
    int dy = pt.y - center.y;
    return (dx * dx + dy * dy) <= (radius * radius);
}

// ---- Strip management (multi-channel interface support) ----

// Find the first (deviceIndex, pair) combination not used by any strip of
// this direction, so "+ " auto-assigns the next free endpoint pair.
static bool FindFreeEndpointPair(bool isInput, int* outDevIdx, int* outOffset) {
    if (!g_engine) return false;
    const auto& devs = isInput ? g_engine->GetInputDevices() : g_engine->GetOutputDevices();
    for (size_t d = 0; d < devs.size(); ++d) {
        int pairs = std::max(1, devs[d].channels / 2);
        for (int p = 0; p < pairs; ++p) {
            bool used = false;
            if (isInput) {
                const int n = g_engine->NumInputs();
                for (int i = 0; i < n - 1; ++i) {   // Return never takes a capture endpoint
                    const auto& c = g_engine->GetInputChannel(i);
                    if (c.inputDeviceIndex == (int)d && c.channelOffset == p) { used = true; break; }
                }
            } else {
                const int n = g_engine->NumOutputs();
                for (int o = 0; o < n; ++o) {
                    const auto& c = g_engine->GetOutputChannel(o);
                    if (c.outputDeviceIndex == (int)d && c.channelOffset == p) { used = true; break; }
                }
            }
            if (!used) { *outDevIdx = (int)d; *outOffset = p; return true; }
        }
    }
    return false;
}

static void AddStripWithAutoDevice(bool isInput) {
    if (!g_engine) return;
    int devIdx = -1, offset = 0;
    FindFreeEndpointPair(isInput, &devIdx, &offset);
    if (isInput) {
        int idx = g_engine->AddInputStrip();
        if (idx >= 0 && devIdx >= 0) {
            auto& ch = g_engine->GetInputChannel(idx);
            ch.inputDeviceIndex = devIdx;
            ch.channelOffset = offset;
        }
    } else {
        int idx = g_engine->AddOutputStrip();
        if (idx >= 0 && devIdx >= 0) {
            auto& ch = g_engine->GetOutputChannel(idx);
            ch.outputDeviceIndex = devIdx;
            ch.channelOffset = offset;
        }
    }
}

static void RemoveLastStrip(bool isInput) {
    if (!g_engine) return;
    if (isInput) g_engine->RemoveInputStrip(g_engine->NumInputs() - 2);
    else g_engine->RemoveOutputStrip(g_engine->NumOutputs() - 1);
}

// Right-click on "+": one strip per remaining endpoint pair of every device
static void AddAllStrips(bool isInput) {
    if (!g_engine) return;
    for (;;) {
        int devIdx = -1, offset = 0;
        if (!FindFreeEndpointPair(isInput, &devIdx, &offset)) break;
        int idx = isInput ? g_engine->AddInputStrip() : g_engine->AddOutputStrip();
        if (idx < 0) break; // cap reached
        if (isInput) {
            g_engine->GetInputChannel(idx).inputDeviceIndex = devIdx;
            g_engine->GetInputChannel(idx).channelOffset = offset;
        } else {
            g_engine->GetOutputChannel(idx).outputDeviceIndex = devIdx;
            g_engine->GetOutputChannel(idx).channelOffset = offset;
        }
    }
}

// ---- Settings actions ----

static void SaveRoutesDialog(HWND hwnd);   // defined with the config file code
static void LoadRoutesDialog(HWND hwnd);

static bool AutostartEnabled() {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                      0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return false;
    wchar_t path[MAX_PATH] = { 0 };
    DWORD cb = sizeof(path);
    LONG r = RegQueryValueExW(k, L"PatchbayTray", nullptr, nullptr, (LPBYTE)path, &cb);
    RegCloseKey(k);
    return r == ERROR_SUCCESS && path[0] != 0;
}

static void ToggleAutostart() {
    const wchar_t* runKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    bool enabled = AutostartEnabled();
    SaveUiPref(L"AutoStart", enabled ? 0 : 1);
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, runKey, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
    if (enabled) {
        RegDeleteValueW(k, L"PatchbayTray");
    } else {
        wchar_t exe[MAX_PATH] = { 0 };
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring quoted = L"\"" + std::wstring(exe) + L"\"";
        RegSetValueExW(k, L"PatchbayTray", 0, REG_SZ, (const BYTE*)quoted.c_str(),
                       (DWORD)((quoted.size() + 1) * sizeof(wchar_t)));
    }
    RegCloseKey(k);
}

static void OpenSoundControlPanel() {
    ShellExecuteW(nullptr, L"open", L"control.exe", L"mmsys.cpl", nullptr, SW_SHOWNORMAL);
}

static void ExitApplication(HWND hwnd) {
    // Close the tray host (message-only window) and this panel; both message
    // loops end and the process finishes its normal cleanup path.
    HWND tray = FindWindowW(L"PatchbayTrayMsgWnd", nullptr);
    if (tray) PostMessageW(tray, WM_CLOSE, 0, 0);
    DestroyWindow(hwnd);
}

static void PanicRestart() {
    // Kill the whole host process and relaunch it fresh: engine, IPC server
    // and the ASIO bridge all come back clean. The spawned cmd survives our
    // death because it is a separate process; the 2s wait lets the single-
    // instance mutex be released before the new tray starts.
    wchar_t exe[MAX_PATH] = { 0 };
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring args = L"/c taskkill /f /pid " + std::to_wstring(GetCurrentProcessId())
                      + L" & timeout /t 2 /nobreak >nul & start \"\" \"" + std::wstring(exe) + L"\"";
    ShellExecuteW(nullptr, L"open", L"cmd.exe", args.c_str(), nullptr, SW_HIDE);
}

static void TriggerUpdateCheck(HWND hwnd) {
    g_updateUiResult = {};
    std::thread([hwnd]() {
        UpdateCheckInfo info = CheckForUpdateSync(true);
        g_updateUiResult.done = true;
        g_updateUiResult.online = info.online;
        g_updateUiResult.haveRemote = info.haveRemote;
        g_updateUiResult.newer = info.newer;
        g_updateUiResult.remote[0] = info.remote[0];
        g_updateUiResult.remote[1] = info.remote[1];
        g_updateUiResult.remote[2] = info.remote[2];
        PostMessageW(hwnd, WM_APP_UPDATE_RESULT, 0, 0);
    }).detach();
}

static void ShowUpdateResultMessageBox(HWND hwnd) {
    const UpdateUiResult& r = g_updateUiResult;
    if (!r.done) return;
    if (r.newer) {
        wchar_t local[32];
        swprintf_s(local, L"%d.%d.%d", PATCHBAY_VERSION_A, PATCHBAY_VERSION_B, PATCHBAY_VERSION_C);
        wchar_t msg[192];
        swprintf_s(msg, TR(T_UpdNew), r.remote[0], r.remote[1], r.remote[2], local);
        int choice = MessageBoxW(hwnd, msg, TR(T_UpdTitle),
                                 MB_YESNO | MB_ICONINFORMATION);
        if (choice == IDYES) {
            // Same one-click self-update as the tray balloon: downloads the
            // setup and runs it silently; the tray restarts at the end.
            BeginSelfUpdate(nullptr, r.remote);
        }
    } else if (r.haveRemote) {
        MessageBoxW(hwnd, TR(T_UpdLatest), TR(T_UpdTitle), MB_OK | MB_ICONINFORMATION);
    } else {
        MessageBoxW(hwnd, TR(T_UpdFail), TR(T_UpdTitle), MB_OK | MB_ICONWARNING);
    }
}

// ---- Menu bar popups ----

static void HandleMenuCommand(HWND hwnd, int cmd) {
    switch (cmd) {
        case 1001: SaveRoutesDialog(hwnd); break;               // File > Save Config
        case 1002: LoadRoutesDialog(hwnd); break;               // File > Load Config
        case 1003: TriggerUpdateCheck(hwnd); return;            // File > Update
        case 1004: ExitApplication(hwnd); return;               // File > Exit
        case 1101: OpenSoundControlPanel(); break;              // Settings > Rename Soundcards
        case 1102: ToggleAutostart(); break;                    // Settings > Start with Windows
        case 1103: PanicRestart(); return;                      // Settings > Panic / Restart
        case 1301: if (g_skin != SKIN_CLASSIC)   { g_skin = SKIN_CLASSIC;   SaveUiPref(L"Skin", SKIN_CLASSIC); } break;
        case 1302: if (g_skin != SKIN_RATPAJAMA) { g_skin = SKIN_RATPAJAMA; SaveUiPref(L"Skin", SKIN_RATPAJAMA); } break;
        default:
            if (cmd >= 1500 && cmd < 1500 + kLangCount) {          // Settings > Language
                if (g_lang != cmd - 1500) { g_lang = cmd - 1500; SaveUiPref(L"Language", g_lang); }
                break;
            }
            return; // dismissed, Help, separators
    }
    InvalidateRect(hwnd, nullptr, FALSE);
}

static void ShowMenuBarMenu(HWND hwnd, int menuIdx) {
    SyncMenuThemeColors();
    g_menuItems.clear();
    HMENU hMenu = CreatePopupMenu();
    auto add = [&](const wchar_t* text, int cmd, bool checked = false, bool disabled = false) {
        g_menuItems.push_back({ text, checked, false, disabled });
        UINT flags = MF_OWNERDRAW;
        if (disabled) flags |= MF_GRAYED;
        AppendMenuW(hMenu, flags, (UINT_PTR)cmd, (LPCWSTR)(intptr_t)(g_menuItems.size() - 1));
    };
    auto sep = [&]() {
        g_menuItems.push_back({ L"", false, true, false });
        AppendMenuW(hMenu, MF_OWNERDRAW | MF_GRAYED, (UINT_PTR)999,
                    (LPCWSTR)(intptr_t)(g_menuItems.size() - 1));
    };

    switch (menuIdx) {
        case 0: // File
            add(L"Save Config", 1001);
            add(L"Load Config", 1002);
            add(L"Update", 1003);
            sep();
            add(L"Exit", 1004);
            break;
        case 1: { // Settings
            add(L"Rename Soundcards", 1101);
            add(L"Start with Windows", 1102, AutostartEnabled());
            sep();
            // Language submenu: native names, checkmark marks the active one.
            // Parent row is owner-drawn through the same g_menuItems index.
            HMENU hLang = CreatePopupMenu();
            g_menuItems.push_back({ TR(T_Language), false, false, false });
            AppendMenuW(hMenu, MF_OWNERDRAW | MF_POPUP, (UINT_PTR)hLang,
                        (LPCWSTR)(intptr_t)(g_menuItems.size() - 1));
            for (int i = 0; i < kLangCount; ++i) {
                g_menuItems.push_back({ kLangNames[i], g_lang == i, false, false });
                AppendMenuW(hLang, MF_OWNERDRAW, (UINT_PTR)(1500 + i),
                            (LPCWSTR)(intptr_t)(g_menuItems.size() - 1));
            }
            sep();
            add(L"Panic / Restart", 1103);
            break;
        }
        case 2: // Skin
            add(L"Default", 1301, g_skin == SKIN_CLASSIC);
            add(L"Ratpajama", 1302, g_skin == SKIN_RATPAJAMA);
            break;
        case 3: // Help (placeholder for now)
            add(TR(T_ComingSoon), 1401, false, true);
            break;
    }

    POINT pt = { g_menuBtnRects[menuIdx].left, g_menuBtnRects[menuIdx].bottom + 2 };
    ClientToScreen(hwnd, &pt);
    g_menuOpen = menuIdx;
    InvalidateRect(hwnd, nullptr, FALSE);
    UpdateWindow(hwnd); // paint the open-menu highlight before the modal loop

    int cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN,
                             pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(hMenu);
    g_menuItems.clear();
    g_menuOpen = -1;
    InvalidateRect(hwnd, nullptr, FALSE);
    HandleMenuCommand(hwnd, cmd);
}


static std::wstring GetLastPatchConfigPath() {
    // Fixed per-user location so the pointer file works no matter which
    // process (tray, DAW) opens the panel or loads the patch.
    wchar_t appData[MAX_PATH] = {0};
    if (!SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData)) {
        GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH);
    }
    std::wstring dir = std::wstring(appData) + L"\\Patchbay";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\last_patch.txt";
}

static void SaveLastPatchPath(const wchar_t* filePath) {
    std::wofstream f(GetLastPatchConfigPath());
    if (f.is_open()) f << filePath;
}

static bool LoadRoutesFromFile(WasapiEngine* engine, const wchar_t* filePath) {
    if (!engine) { dbglog::Writef("LoadRoutesFromFile: null engine"); return false; }
    std::wifstream in(filePath);
    if (!in.is_open()) {
        dbglog::Writef("LoadRoutesFromFile: cannot open %ls", filePath);
        return false;
    }
    dbglog::Writef("LoadRoutesFromFile: loading %ls", filePath);

    engine->RefreshDevices();
    // Device IDs are stable across enumeration changes; indices are not.
    auto inputs = engine->GetInputDevices();
    auto outputs = engine->GetOutputDevices();
    auto findIdxById = [](const std::vector<AudioDeviceInfo>& list, const std::wstring& id) -> int {
        for (size_t i = 0; i < list.size(); ++i) if (list[i].id == id) return (int)i;
        return -1;
    };

    // v2 files start with a "PATCHBAY 2" header and a STRIPS line; anything
    // else is a v1 file (6 IN + Return / 4 OUT, no channel offsets).
    std::wstring firstLine;
    std::getline(in, firstLine);
    std::wistringstream headIss(firstLine);
    std::wstring headTag;
    int fileVer = 1;
    headIss >> headTag >> fileVer;
    const bool isV2 = (headTag == L"PATCHBAY" && fileVer >= 2);

    if (isV2) {
        // STRIPS line decides the active strip counts
        std::wstring line;
        if (!std::getline(in, line)) return false;
        std::wistringstream ss(line);
        std::wstring tag;
        int wantIn = 0, wantOut = 0;
        ss >> tag >> wantIn >> wantOut;
        if (tag != L"STRIPS" || wantIn < 2 || wantIn > WasapiEngine::MAX_INPUTS ||
            wantOut < 1 || wantOut > WasapiEngine::MAX_OUTPUTS) {
            dbglog::Writef("LoadRoutesFromFile: bad STRIPS line");
            return false;
        }
        while (engine->NumInputs() < wantIn) if (engine->AddInputStrip() < 0) break;
        while (engine->NumInputs() > wantIn) engine->RemoveInputStrip(engine->NumInputs() - 2);
        while (engine->NumOutputs() < wantOut) if (engine->AddOutputStrip() < 0) break;
        while (engine->NumOutputs() > wantOut) engine->RemoveOutputStrip(engine->NumOutputs() - 1);

        const int nOut = engine->NumOutputs();
        while (std::getline(in, line)) {
            std::wistringstream iss(line);
            std::wstring type;
            int idx = 0;
            iss >> type >> idx;
            if (type == L"IN" && idx >= 0 && idx < engine->NumInputs()) {
                auto& ch = engine->GetInputChannel(idx);
                int routes[WasapiEngine::MAX_OUTPUTS] = {0};
                int mL = 0, mR = 0;
                iss >> ch.inputDeviceIndex;
                for (int r = 0; r < nOut; ++r) iss >> routes[r];
                iss >> ch.gainL >> ch.gainR >> mL >> mR;
                for (int r = 0; r < nOut; ++r) ch.routedTo[r] = (routes[r] != 0);
                ch.mutedL = (mL != 0); ch.mutedR = (mR != 0);
                std::wstring tag2, devId;
                if (iss >> tag2 && tag2 == L"MON") {
                    int mon = 2;
                    iss >> mon;
                    ch.monitor = (MonitorState)std::clamp(mon, 0, 2);
                    std::wstring t2;
                    if (iss >> t2 && t2 == L"FOLD") {
                        int fold = 0;
                        iss >> fold;
                        ch.monoFold = (fold != 0);
                        if (iss >> t2 && t2 == L"OFF") {
                            iss >> ch.channelOffset;   // v2: stereo pair inside the endpoint
                        } else {
                            devId = t2;
                        }
                    } else {
                        devId = t2;
                    }
                }
                ch.mutedL = ch.mutedR = (ch.monitor == MonitorState::Off);
                if (iss >> devId && !devId.empty()) {
                    const auto& list = (idx == engine->ReturnIndex()) ? outputs : inputs;
                    int byId = findIdxById(list, devId);
                    if (byId >= 0) ch.inputDeviceIndex = byId;
                    else { ch.inputDeviceIndex = -1; dbglog::Writef("LoadRoutesFromFile: v2 IN %d id %ls not found -> None", idx, devId.c_str()); }
                }
            } else if (type == L"OUT" && idx >= 0 && idx < engine->NumOutputs()) {
                auto& ch = engine->GetOutputChannel(idx);
                int mL = 0, mR = 0;
                iss >> ch.outputDeviceIndex >> ch.gainL >> ch.gainR >> mL >> mR;
                ch.mutedL = (mL != 0); ch.mutedR = (mR != 0);
                std::wstring tag2, devId;
                if (iss >> tag2 && tag2 == L"OFF") {
                    iss >> ch.channelOffset;
                } else {
                    devId = tag2;
                }
                if (iss >> devId && !devId.empty()) {
                    int byId = findIdxById(outputs, devId);
                    if (byId >= 0) ch.outputDeviceIndex = byId;
                    else { ch.outputDeviceIndex = -1; dbglog::Writef("LoadRoutesFromFile: v2 OUT %d id %ls not found -> None", idx, devId.c_str()); }
                }
            } else if (type == L"MASTER") {
                float mg = 0.8f; int mm = 0;
                iss >> mg >> mm;
                engine->SetMasterGain(mg);
                engine->SetMasterMuted(mm != 0);
            }
        }
        return true;
    }

    // ---- v1 (and older) files ----
    // Normalize counts back to the v1 layout so indices line up.
    while (engine->NumInputs() < WasapiEngine::DEFAULT_INPUTS) if (engine->AddInputStrip() < 0) break;
    while (engine->NumInputs() > WasapiEngine::DEFAULT_INPUTS) engine->RemoveInputStrip(engine->NumInputs() - 2);
    while (engine->NumOutputs() < WasapiEngine::DEFAULT_OUTPUTS) if (engine->AddOutputStrip() < 0) break;
    while (engine->NumOutputs() > WasapiEngine::DEFAULT_OUTPUTS) engine->RemoveOutputStrip(engine->NumOutputs() - 1);

    std::wstring line;
    while (std::getline(in, line)) {
        std::wistringstream iss(line);
        std::wstring type;
        int idx = 0;
        iss >> type >> idx;
        if (type == L"IN" && idx >= 0 && idx < engine->NumInputs()) {
            auto& ch = engine->GetInputChannel(idx);
            int routes[WasapiEngine::DEFAULT_OUTPUTS] = {0};
            int mL = 0, mR = 0;
            iss >> ch.inputDeviceIndex;
            for (int r = 0; r < WasapiEngine::DEFAULT_OUTPUTS; ++r) iss >> routes[r];
            iss.clear(); // Tolerate old files that saved fewer route slots
            iss >> ch.gainL >> ch.gainR >> mL >> mR;
            for (int r = 0; r < WasapiEngine::DEFAULT_OUTPUTS; ++r) ch.routedTo[r] = (routes[r] != 0);
            ch.mutedL = (mL != 0); ch.mutedR = (mR != 0);
            // Optional MON tag (tri-state monitor); old files fall back to mute-derived state
            std::wstring tag;
            std::wstring devId;
            if (iss >> tag && tag == L"MON") {
                int mon = 2;
                iss >> mon;
                ch.monitor = (MonitorState)std::clamp(mon, 0, 2);
                std::wstring t2;
                if (iss >> t2 && t2 == L"FOLD") {
                    int fold = 0;
                    iss >> fold;
                    ch.monoFold = (fold != 0);
                    iss >> devId; // optional device id after FOLD
                } else {
                    devId = t2;
                }
            } else {
                ch.monitor = (mL && mR) ? MonitorState::Off : MonitorState::On;
                devId = tag; // token already read; it is the device id (or empty)
            }
            ch.mutedL = ch.mutedR = (ch.monitor == MonitorState::Off);
            if (!devId.empty()) {
                const auto& list = (idx == engine->ReturnIndex()) ? outputs : inputs;
                int byId = findIdxById(list, devId);
                if (byId >= 0 && byId != ch.inputDeviceIndex) {
                    dbglog::Writef("LoadRoutesFromFile: IN %d index %d -> %d (device id match)", idx, ch.inputDeviceIndex, byId);
                    ch.inputDeviceIndex = byId;
                } else if (byId < 0) {
                    // Endpoint no longer exists (unplugged / simulated device
                    // removed): None instead of a stale index that would bind
                    // the strip to whatever now occupies that slot.
                    dbglog::Writef("LoadRoutesFromFile: IN %d device id not found (%ls) -> None", idx, devId.c_str());
                    ch.inputDeviceIndex = -1;
                }
            }
        } else if (type == L"OUT" && idx >= 0 && idx < engine->NumOutputs()) {
            auto& ch = engine->GetOutputChannel(idx);
            int mL = 0, mR = 0;
            iss >> ch.outputDeviceIndex >> ch.gainL >> ch.gainR >> mL >> mR;
            ch.mutedL = (mL != 0); ch.mutedR = (mR != 0);
            std::wstring devId;
            if (iss >> devId && !devId.empty()) {
                int byId = findIdxById(outputs, devId);
                if (byId >= 0 && byId != ch.outputDeviceIndex) {
                    dbglog::Writef("LoadRoutesFromFile: OUT %d index %d -> %d (device id match)", idx, ch.outputDeviceIndex, byId);
                    ch.outputDeviceIndex = byId;
                } else if (byId < 0) {
                    dbglog::Writef("LoadRoutesFromFile: OUT %d device id not found (%ls), keeping index %d", idx, devId.c_str(), ch.outputDeviceIndex);
                }
            }
        } else if (type == L"MASTER") {
            float mg = 0.8f; int mm = 0;
            iss >> mg >> mm;
            engine->SetMasterGain(mg);
            engine->SetMasterMuted(mm != 0);
        }
    }
    return true;
}

static void SaveRoutesDialog(HWND hwnd) {
    if (!g_engine) return;
    wchar_t filePath[MAX_PATH] = L"rotas.patchbay";
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = L"Patchbay Files (*.patchbay)\0*.patchbay\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = filePath;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"patchbay";
    ofn.Flags = OFN_OVERWRITEPROMPT;
    if (!GetSaveFileNameW(&ofn)) return;

    std::wofstream out(filePath);
    if (!out.is_open()) return;

    auto inputs = g_engine->GetInputDevices();
    auto outputs = g_engine->GetOutputDevices();
    auto idFor = [](const std::vector<AudioDeviceInfo>& list, int devIdx) -> std::wstring {
        if (devIdx < 0 || devIdx >= (int)list.size()) return L"";
        return list[devIdx].id;
    };

    const int nIn = g_engine->NumInputs();
    const int nOut = g_engine->NumOutputs();
    // v2 header: file version + active strip counts
    out << L"PATCHBAY 2\n";
    out << L"STRIPS " << nIn << L" " << nOut << L"\n";
    for (int i = 0; i < nIn; ++i) {
        const auto& ch = g_engine->GetInputChannel(i);
        out << L"IN " << i << L" " << ch.inputDeviceIndex << L" ";
        for (int r = 0; r < nOut; ++r) {
            out << (ch.routedTo[r] ? 1 : 0) << L" ";
        }
        bool inMuted = (ch.monitor == MonitorState::Off);
        out << ch.gainL << L" " << ch.gainR << L" " << (inMuted ? 1 : 0) << L" " << (inMuted ? 1 : 0)
            << L" MON " << (int)ch.monitor << L" FOLD " << (ch.monoFold ? 1 : 0)
            << L" OFF " << ch.channelOffset;
        // The Return strip's index refers to the OUTPUT (render) device list
        std::wstring devId = (i == g_engine->ReturnIndex())
            ? idFor(outputs, ch.inputDeviceIndex) : idFor(inputs, ch.inputDeviceIndex);
        if (!devId.empty()) out << L" " << devId;
        out << L"\n";
    }
    for (int o = 0; o < nOut; ++o) {
        const auto& ch = g_engine->GetOutputChannel(o);
        out << L"OUT " << o << L" " << ch.outputDeviceIndex << L" "
            << ch.gainL << L" " << ch.gainR << L" " << (ch.mutedL ? 1 : 0) << L" " << (ch.mutedR ? 1 : 0)
            << L" OFF " << ch.channelOffset;
        std::wstring devId = idFor(outputs, ch.outputDeviceIndex);
        if (!devId.empty()) out << L" " << devId;
        out << L"\n";
    }
    out << L"MASTER 0 " << g_engine->GetMasterGain() << L" " << (g_engine->IsMasterMuted() ? 1 : 0) << L"\n";
    SaveLastPatchPath(filePath);
}

static void LoadRoutesDialog(HWND hwnd) {
    if (!g_engine) return;
    wchar_t filePath[MAX_PATH] = L"";
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = L"Patchbay Files (*.patchbay)\0*.patchbay\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = filePath;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST;
    if (!GetOpenFileNameW(&ofn)) return;

    if (LoadRoutesFromFile(g_engine, filePath)) {
        SaveLastPatchPath(filePath);
        InvalidateRect(hwnd, nullptr, FALSE);
    }
}

bool LoadLastPatchIfAny(WasapiEngine* engine) {
    static bool g_routesLoaded = false;
    if (g_routesLoaded || !engine) return false;
    g_routesLoaded = true;
    std::wstring cfgPath = GetLastPatchConfigPath();
    dbglog::Writef("LoadLastPatchIfAny: cfg=%ls", cfgPath.c_str());
    std::wifstream cfg(cfgPath);
    std::wstring lastPath;
    if (cfg.is_open() && std::getline(cfg, lastPath) && !lastPath.empty()) {
        bool ok = LoadRoutesFromFile(engine, lastPath.c_str());
        dbglog::Writef("LoadLastPatchIfAny: LoadRoutesFromFile(%ls) -> %d", lastPath.c_str(), (int)ok);
        return ok;
    }
    dbglog::Writef("LoadLastPatchIfAny: no last_patch.txt or empty");
    return false;
}

static LRESULT CALLBACK MixerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            // 15 ms tick + 1 ms system timer resolution: faders and VU meters
            // update at ~60 FPS without the default 15.6 ms scheduler jitter.
            timeBeginPeriod(1);
            SetTimer(hwnd, 1, 15, nullptr); // ~60 FPS meter refresh
            LoadUiPrefs();
            SyncMenuThemeColors();
            LoadLastPatchIfAny(g_engine);
            return 0;
        }
        case WM_APP_UPDATE_RESULT: {
            ShowUpdateResultMessageBox(hwnd);
            return 0;
        }
        case WM_KEYDOWN: {
            if (g_engine) {
                if (wParam == VK_VOLUME_UP) {
                    g_engine->SetMasterGain(std::clamp(g_engine->GetMasterGain() + 0.02f, 0.0f, 1.0f));
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                } else if (wParam == VK_VOLUME_DOWN) {
                    g_engine->SetMasterGain(std::clamp(g_engine->GetMasterGain() - 0.02f, 0.0f, 1.0f));
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                } else if (wParam == VK_VOLUME_MUTE) {
                    g_engine->SetMasterMuted(!g_engine->IsMasterMuted());
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }
            break;
        }
        case WM_APPCOMMAND: {
            if (g_engine) {
                int cmd = GET_APPCOMMAND_LPARAM(lParam);
                if (cmd == APPCOMMAND_VOLUME_UP) {
                    g_engine->SetMasterGain(std::clamp(g_engine->GetMasterGain() + 0.02f, 0.0f, 1.0f));
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return TRUE;
                } else if (cmd == APPCOMMAND_VOLUME_DOWN) {
                    g_engine->SetMasterGain(std::clamp(g_engine->GetMasterGain() - 0.02f, 0.0f, 1.0f));
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return TRUE;
                } else if (cmd == APPCOMMAND_VOLUME_MUTE) {
                    g_engine->SetMasterMuted(!g_engine->IsMasterMuted());
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return TRUE;
                }
            }
            break;
        }
        case WM_TIMER:
            if (wParam == 1) InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_GETMINMAXINFO: {
            // Below ~1130px the 12 strips can no longer render legibly
            MINMAXINFO* mmi = (MINMAXINFO*)lParam;
            mmi->ptMinTrackSize.x = 1130;
            mmi->ptMinTrackSize.y = 540;
            return 0;
        }
        case WM_MEASUREITEM:
            return HandleMenuMeasure(hwnd, wParam, lParam);
        case WM_DRAWITEM:
            HandleMenuDraw(wParam, lParam);
            return TRUE;
        case WM_MOUSELEAVE:
            g_trackMouseLeave = false;
            if (g_hoverDeviceStrip >= 0) {
                g_hoverDeviceStrip = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            if (g_hoverAddBtn != 0) {
                g_hoverAddBtn = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            if (g_menuHover >= 0) {
                g_menuHover = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_ERASEBKGND:
            return 1; // Prevent background erase flicker
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            int w = rc.right - rc.left;
            int h = rc.bottom - rc.top;

            // Persistent back-buffer: recreated only when the client size
            // changes, instead of allocating a compatible bitmap per paint.
            // A 32bpp DIB section (instead of a DDB) is the fast path for
            // GDI+ software rendering.
            static HDC s_memDC = nullptr;
            static HBITMAP s_memBmp = nullptr;
            static HGDIOBJ s_oldBmp = nullptr;
            static int s_bw = 0, s_bh = 0;
            if (!s_memDC) s_memDC = CreateCompatibleDC(hdc);
            if (!s_memBmp || s_bw != w || s_bh != h) {
                if (s_memBmp) {
                    SelectObject(s_memDC, s_oldBmp);
                    DeleteObject(s_memBmp);
                }
                BITMAPINFO bi = {};
                bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                bi.bmiHeader.biWidth = w;
                bi.bmiHeader.biHeight = -h; // top-down
                bi.bmiHeader.biPlanes = 1;
                bi.bmiHeader.biBitCount = 32;
                bi.bmiHeader.biCompression = BI_RGB;
                void* bits = nullptr;
                s_memBmp = CreateDIBSection(hdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
                s_oldBmp = SelectObject(s_memDC, s_memBmp);
                s_bw = w;
                s_bh = h;
            }

            DrawMixer(s_memDC, rc);
            BitBlt(hdc, 0, 0, w, h, s_memDC, 0, 0, SRCCOPY);

            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
            RECT rc;
            GetClientRect(hwnd, &rc);
            StripLayout strips[kMaxGuiStrips];
            ComputeLayout(rc, ComputeHeader(rc), strips);

            for (int i = 0; i < TOTAL_STRIPS(); ++i) {
                const StripLayout& s = strips[i];
                if (PtInRect(&s.panel, pt) && pt.y >= s.faderTrackL.top - 10 && pt.y <= s.faderTrackL.bottom + 10 && g_engine) {
                    int midX = (s.panel.left + s.panel.right) / 2;
                    bool isLeft = (pt.x < midX);
                    if (i == MASTER_STRIP()) {
                        g_engine->SetMasterGain(0.8f);
                    } else if (i < IN_COUNT()) {
                        auto& ch = g_engine->GetInputChannel(i);
                        if (isLeft) ch.gainL = 0.8f; else ch.gainR = 0.8f;
                    } else {
                        auto& ch = g_engine->GetOutputChannel(i - IN_COUNT());
                        if (isLeft) ch.gainL = 0.8f; else ch.gainR = 0.8f;
                    }
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
            RECT rc;
            GetClientRect(hwnd, &rc);
            HeaderMetrics hm = ComputeHeader(rc);

            // Top menu bar: File / Settings / Theme / Skin / Help
            for (int m = 0; m < kMenuBarCount; ++m) {
                if (PtInRect(&g_menuBtnRects[m], pt) && pt.y < hm.height) {
                    ShowMenuBarMenu(hwnd, m);
                    return 0;
                }
            }

            StripLayout strips[kMaxGuiStrips];
            ComputeLayout(rc, hm, strips);

            // +/− strip buttons on the group boxes (shift+click on "+" adds all;
            // plain right-click is handled in WM_RBUTTONDOWN)
            {
                const int numIn = IN_COUNT();
                const int numOut = OUT_COUNT();
                bool overInAdd = PtInRect(&g_addInBtn, pt);
                bool overInRem = PtInRect(&g_remInBtn, pt);
                bool overOutAdd = PtInRect(&g_addOutBtn, pt);
                bool overOutRem = PtInRect(&g_remOutBtn, pt);
                if (overInAdd || overOutAdd) {
                    if (wParam & MK_SHIFT) AddAllStrips(overInAdd);
                    else AddStripWithAutoDevice(overInAdd);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (overInRem && numIn > 2) { RemoveLastStrip(true); InvalidateRect(hwnd, nullptr, FALSE); return 0; }
                if (overOutRem && numOut > 1) { RemoveLastStrip(false); InvalidateRect(hwnd, nullptr, FALSE); return 0; }
            }

            for (int i = 0; i < TOTAL_STRIPS(); ++i) {
                bool isInput = (i < IN_COUNT());
                int idx = isInput ? i : (i - IN_COUNT());
                const StripLayout& s = strips[i];

                if (PtInRect(&s.deviceBtn, pt) && i != MASTER_STRIP()) {
                    POINT screenPt = { s.deviceBtn.left, s.deviceBtn.bottom };
                    ClientToScreen(hwnd, &screenPt);
                    ShowDeviceMenu(hwnd, isInput, idx, screenPt);
                    return 0;
                }
                // Channel-pair cycle (endpoints with more than one stereo pair)
                if (PtInRect(&s.pairBtn, pt) && i != MASTER_STRIP() && g_engine && !(wParam & (MK_SHIFT | MK_CONTROL))) {
                    if (isInput) {
                        auto& ch = g_engine->GetInputChannel(idx);
                        int devIdx = ch.inputDeviceIndex;
                        int pairs = (idx == RETURN_STRIP())
                            ? 1 : DevicePairCount(true, devIdx);
                        if (pairs > 1) {
                            ch.channelOffset = (ch.channelOffset + 1) % pairs;
                            InvalidateRect(hwnd, nullptr, FALSE);
                            return 0;
                        }
                    } else {
                        auto& ch = g_engine->GetOutputChannel(idx);
                        int pairs = DevicePairCount(false, ch.outputDeviceIndex);
                        if (pairs > 1) {
                            ch.channelOffset = (ch.channelOffset + 1) % pairs;
                            InvalidateRect(hwnd, nullptr, FALSE);
                            return 0;
                        }
                    }
                }
                if (PtInCircle(pt, s.jackCenter, 14)) {
                    if (isInput) {
                        g_selectedInputForPatch = (g_selectedInputForPatch == idx) ? -1 : idx;
                    } else if (g_selectedInputForPatch >= 0 && g_engine) {
                        bool& routed = g_engine->GetInputChannel(g_selectedInputForPatch).routedTo[idx];
                        routed = !routed; // Toggle cable ON/OFF
                    }
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (PtInRect(&s.monitorBtn, pt) && i == MASTER_STRIP() && g_engine) {
                    g_engine->SetMasterMuted(!g_engine->IsMasterMuted());
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (PtInRect(&s.monoToggle, pt) && isInput && g_engine) {
                    auto& ch = g_engine->GetInputChannel(idx);
                    ch.monoFold = !ch.monoFold;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (PtInRect(&s.monitorBtn, pt) && isInput && g_engine) {
                    auto& ch = g_engine->GetInputChannel(idx);
                    switch (ch.monitor) {
                        case MonitorState::On: ch.monitor = MonitorState::DawOnly; break;
                        case MonitorState::DawOnly: ch.monitor = MonitorState::Off; break;
                        default: ch.monitor = MonitorState::On; break;
                    }
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (PtInRect(&s.muteBtnL, pt) && g_engine) {
                    if (isInput) g_engine->GetInputChannel(idx).mutedL = !g_engine->GetInputChannel(idx).mutedL;
                    else g_engine->GetOutputChannel(idx).mutedL = !g_engine->GetOutputChannel(idx).mutedL;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (PtInRect(&s.muteBtnR, pt) && g_engine) {
                    if (isInput) g_engine->GetInputChannel(idx).mutedR = !g_engine->GetInputChannel(idx).mutedR;
                    else g_engine->GetOutputChannel(idx).mutedR = !g_engine->GetOutputChannel(idx).mutedR;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (PtInRect(&s.panel, pt)) {
                    g_draggingFaderStrip = i;
                    int midX = (s.panel.left + s.panel.right) / 2;
                    g_draggingFaderSide = (pt.x < midX) ? 0 : 1;
                    SetCapture(hwnd);
                    return 0;
                }
            }
            return 0;
        }
        case WM_RBUTTONDOWN: {
            // Right click on a "+" strip button: add all remaining endpoint pairs
            POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
            if (PtInRect(&g_addInBtn, pt)) { AddAllStrips(true); InvalidateRect(hwnd, nullptr, FALSE); return 0; }
            if (PtInRect(&g_addOutBtn, pt)) { AddAllStrips(false); InvalidateRect(hwnd, nullptr, FALSE); return 0; }
            break;
        }
        case WM_MOUSEMOVE: {
            if (g_draggingFaderStrip < 0) {
                // Hover feedback: full device name appears in the header hint
                POINT hpt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
                if (!g_trackMouseLeave) {
                    TRACKMOUSEEVENT tme = { sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0 };
                    TrackMouseEvent(&tme);
                    g_trackMouseLeave = true;
                }
                RECT hrc;
                GetClientRect(hwnd, &hrc);
                HeaderMetrics hhm = ComputeHeader(hrc);

                // Menu bar hover highlight
                int menuHover = -1;
                for (int m = 0; m < kMenuBarCount; ++m) {
                    if (PtInRect(&g_menuBtnRects[m], hpt) && hpt.y < hhm.height) { menuHover = m; break; }
                }
                if (menuHover != g_menuHover) {
                    g_menuHover = menuHover;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }

                StripLayout hstrips[kMaxGuiStrips];
                ComputeLayout(hrc, hhm, hstrips);
                int hover = -1;
                for (int i = 0; i < TOTAL_STRIPS(); ++i) {
                    if (i != MASTER_STRIP() && PtInRect(&hstrips[i].deviceBtn, hpt)) { hover = i; break; }
                }
                if (hover != g_hoverDeviceStrip) {
                    g_hoverDeviceStrip = hover;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                int addHover = 0;
                if (PtInRect(&g_addInBtn, hpt)) addHover = 1;
                else if (PtInRect(&g_remInBtn, hpt)) addHover = 2;
                else if (PtInRect(&g_addOutBtn, hpt)) addHover = 3;
                else if (PtInRect(&g_remOutBtn, hpt)) addHover = 4;
                if (addHover != g_hoverAddBtn) {
                    g_hoverAddBtn = addHover;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            if (g_draggingFaderStrip >= 0 && g_engine) {
                int my = (short)HIWORD(lParam);
                RECT rc;
                GetClientRect(hwnd, &rc);
                StripLayout strips[kMaxGuiStrips];
                ComputeLayout(rc, ComputeHeader(rc), strips);

                const StripLayout& s = strips[g_draggingFaderStrip];
                int faderH = s.faderTrackL.bottom - s.faderTrackL.top;
                float norm = std::clamp(1.0f - (float)(my - s.faderTrackL.top) / (float)faderH, 0.0f, 1.0f);

                if (g_draggingFaderStrip == MASTER_STRIP()) {
                    g_engine->SetMasterGain(norm);
                } else if (g_draggingFaderStrip < IN_COUNT()) {
                    auto& ch = g_engine->GetInputChannel(g_draggingFaderStrip);
                    if (g_draggingFaderSide == 0) ch.gainL = norm; else ch.gainR = norm;
                } else {
                    auto& ch = g_engine->GetOutputChannel(g_draggingFaderStrip - IN_COUNT());
                    if (g_draggingFaderSide == 0) ch.gainL = norm; else ch.gainR = norm;
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (g_draggingFaderStrip >= 0) {
                g_draggingFaderStrip = -1;
                ReleaseCapture();
            }
            return 0;
        }
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, 1);
            timeEndPeriod(1);
            {
                // The tray process outlives the panel: free the render caches
                // so open/close cycles don't leak GDI objects.
                for (auto& e : g_pixelTextCache) delete e.bmp;
                g_pixelTextCache.clear();
                for (auto& l : g_stripLayers) {
                    delete l.bmp;
                    l = StripLayerCache{};
                }
            }
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void ShowMixerWindow(HWND parent, WasapiEngine* engine) {
    if (g_panelAlive.exchange(1)) {
        // A panel is already open (or being created): foreground it instead
        // of starting a second message loop.
        HWND existing = nullptr;
        for (int i = 0; i < 100 && !existing; ++i) {
            existing = FindWindowW(L"AsioMixer6ChWindow", nullptr);
            if (!existing) Sleep(20);
        }
        if (existing) {
            ShowWindow(existing, SW_RESTORE);
            SetForegroundWindow(existing);
        }
        return;
    }

    g_engine = engine;

    GdiplusStartupInput gdiplusStartupInput;
    ULONG_PTR gdiplusToken = 0;
    GdiplusStartup(&gdiplusToken, &gdiplusStartupInput, nullptr);

    const wchar_t* className = L"AsioMixer6ChWindow";
    WNDCLASSW wc = {};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = MixerWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = className;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassW(&wc);

    HWND hwnd = CreateWindowExW(
        0, className, L"Patchb@y",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 1500, 620,
        parent, nullptr, wc.hInstance, nullptr
    );

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    GdiplusShutdown(gdiplusToken);
    g_panelAlive = 0;
}
