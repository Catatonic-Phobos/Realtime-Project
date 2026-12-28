#define NOMINMAX
#include "mixer_gui.h"
#include "ui_common.h"
#include "midi_panel.h"
#include "display_panel.h"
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

// ---- Top menu bar (File / Settings / Theme / Skin / Help) ----
constexpr int kMenuBarCount = 4;
static const int kMenuTitles[kMenuBarCount] = { T_MenuFile, T_MenuSettings, T_MenuSkin, T_MenuHelp };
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

// ---- Panels: AUDIO and MIDI (persisted in HKCU\Software\Patchbay) ----
// Without a MIDI engine (preview, tests) the window is the plain audio mixer.
static MidiEngine* g_midi = nullptr;
static bool g_showAudio = true;
static bool g_showMidi = false;
static RECT g_viewAudioBtn = {}, g_viewMidiBtn = {};

static bool AudioVisible() { return !g_midi || g_showAudio; }
static bool MidiVisible()  { return g_midi && g_showMidi; }

static void LoadViewPrefs() {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Patchbay", 0, KEY_READ, &k) != ERROR_SUCCESS) return;
    DWORD v = 0, cb = sizeof(v);
    if (RegQueryValueExW(k, L"ShowAudio", nullptr, nullptr, (LPBYTE)&v, &cb) == ERROR_SUCCESS) g_showAudio = v != 0;
    cb = sizeof(v);
    if (RegQueryValueExW(k, L"ShowMidi", nullptr, nullptr, (LPBYTE)&v, &cb) == ERROR_SUCCESS) g_showMidi = v != 0;
    RegCloseKey(k);
    if (!g_showAudio && !g_showMidi) g_showAudio = true;
}

void SetMixerMidiEngine(MidiEngine* midi) { g_midi = midi; }

struct StripLayout {
    RECT panel;
    RECT deviceBtn;
    RECT pairBtn;    // channel-pair selector (hidden when the endpoint is stereo)
    POINT jackCenter;
    RECT faderTrackL;
    RECT faderTrackR;
    RECT muteBtnL;
    RECT muteBtnR;
    RECT lockBtn;    // padlock between M-L and M-R (OUT strips): links the two faders
    RECT monitorBtn; // tri-state monitor button (input strips only)
    RECT monoToggle; // static MONO/STEREO channel fold (input strips only)
    RECT streamBtn;  // MASTER: immediate OUT-to-stream selection
};

constexpr int kMaxGuiStrips = WasapiEngine::MAX_INPUTS + WasapiEngine::MAX_OUTPUTS + 1;

// Header metrics: the header owns its height; Save/Load live in the File
// menu now, so the header only scales title, menu bar and hint.
struct HeaderMetrics {
    float scale;  // element scale derived from strip width
    int height;   // header band height in px
    int audioTop; // where the mixer starts (below the MIDI panel, if both are on)
};

// Height budget in scale units: header + MIDI panel (when both panels show) + AUDIO strips.
constexpr float kHeaderUnits = 66.0f;
constexpr float kMidiUnits = 230.0f;
constexpr float kAudioUnits = 320.0f;

// 1.0 at ~1500px wide windows; clamped so text and controls never become
// unreadable in small windows or bloated in full screen. The height also limits
// it, so the stacked panels always fit the window (1920x1080 included).
static float ElementScale(int width, int height, bool both) {
    float rawStripW = (width - 40 - 60) / (float)TOTAL_STRIPS();
    const float units = kHeaderUnits + (both ? kMidiUnits : 0.0f) + kAudioUnits;
    const float byHeight = height / units;
    return std::clamp((std::min)(rawStripW / 112.0f, byHeight), 0.78f, 1.35f);
}

static HeaderMetrics ComputeHeader(const RECT& rc) {
    HeaderMetrics hm;
    const bool both = MidiVisible() && AudioVisible();
    hm.scale = ElementScale(rc.right - rc.left, rc.bottom - rc.top, both);
    hm.height = std::clamp((int)(kHeaderUnits * hm.scale), 58, 78);
    hm.audioTop = hm.height;
    if (both) {
        // MIDI gets what its routes need; AUDIO keeps the rest (never less than its strips)
        const int rest = (rc.bottom - rc.top) - hm.height;
        const int midiH = (int)(kMidiUnits * hm.scale);
        const int maxMidi = std::max(0, rest - (int)(kAudioUnits * hm.scale));
        hm.audioTop += std::min(midiH, maxMidi);
    }
    return hm;
}

static RECT MidiArea(const RECT& rc, const HeaderMetrics& hm) {
    return { 0, hm.height, rc.right, AudioVisible() ? hm.audioTop : rc.bottom };
}

static void ComputeLayout(const RECT& rc, const HeaderMetrics& hm, StripLayout outStrips[kMaxGuiStrips]) {
    int width = rc.right - rc.left;
    int height = rc.bottom - rc.top;
    if (!AudioVisible()) {
        // Hidden mixer: nothing may be hit by the mouse
        for (int i = 0; i < kMaxGuiStrips; ++i) {
            outStrips[i] = StripLayout{};
            outStrips[i].jackCenter = { -1000, -1000 };
        }
        return;
    }
    float s = hm.scale;
    const int numIn = IN_COUNT();
    const int numOut = OUT_COUNT();
    const int totalStrips = numIn + numOut + 1;
    int gapBetweenGroups = (int)(30 * s);
    int marginX = (int)(20 * s);
    int stripW = (width - 2 * marginX - 2 * gapBetweenGroups) / totalStrips;
    int stripTop = hm.audioTop + (int)(12 * s);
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
        st.streamBtn = i == numIn + numOut ? st.deviceBtn : RECT{};
        st.faderTrackL = { leftX - (int)(4 * s), faderTop, leftX + (int)(4 * s), faderBottom };
        st.faderTrackR = { rightX - (int)(4 * s), faderTop, rightX + (int)(4 * s), faderBottom };
        st.muteBtnL = { leftX - btnW, st.monitorBtn.top, leftX + btnW, st.monitorBtn.bottom };
        st.muteBtnR = { rightX - btnW, st.monitorBtn.top, rightX + btnW, st.monitorBtn.bottom };
        {   // small padlock centred between M-L and M-R; above them when the strip is too narrow
            const int gap = st.muteBtnR.left - st.muteBtnL.right;
            const bool between = gap >= (int)(16 * s);
            const int sz = between ? (std::min)((int)(24 * s), gap - 2) : (int)(24 * s);
            const int cxm = (st.muteBtnL.right + st.muteBtnR.left) / 2;
            const int cym = (st.monitorBtn.top + st.monitorBtn.bottom) / 2;
            if (between) st.lockBtn = { cxm - sz / 2, cym - sz / 2, cxm + sz / 2, cym + sz / 2 };
            else st.lockBtn = { cxm - sz / 2, st.monitorBtn.top - sz - (int)(4 * s), cxm + sz / 2, st.monitorBtn.top - (int)(4 * s) };
        }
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

// Full (untruncated) device name for a strip; empty when there is nothing to show.
static std::wstring MasterStreamLabel() {
    if (!g_engine) return L"STREAM";
    std::wstring selected;
    for (int o = 0; o < g_engine->NumOutputs(); ++o) {
        if (!g_engine->GetOutputChannel(o).toMaster) continue;
        if (!selected.empty()) selected += L", ";
        selected += L"OUT " + std::to_wstring(o + 1);
    }
    return selected.empty() ? L"STREAM" : L"STREAM > " + selected;
}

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

static GuiFonts g_fonts;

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
        static int cachedLang = -1;
        if (cachedScale != hm.scale || cachedLang != g_lang) {
            cachedLang = g_lang;
            for (int i = 0; i < kMenuBarCount; ++i) {
                RectF measured;
                g.MeasureString(TR(kMenuTitles[i]), -1, &btnFont, PointF(0, 0), &measured);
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
                DrawRoundRect(g, g_menuBtnRects[i], std::max(3, (int)(5 * hm.scale)), &hl, nullptr);
            }
            RectF titleBox((REAL)g_menuBtnRects[i].left, (REAL)g_menuBtnRects[i].top,
                           w, menuBtnH);
            StringFormat sfMenu;
            sfMenu.SetAlignment(StringAlignmentCenter);
            sfMenu.SetLineAlignment(StringAlignmentCenter);
            SolidBrush menuTextBrush(active ? Color(255, 240, 244, 250) : Color(255, 196, 202, 214));
            g.DrawString(TR(kMenuTitles[i]), -1, &btnFont, titleBox, &sfMenu, &menuTextBrush);
            mx += w + (REAL)(int)(2 * hm.scale);
        }

        if (g_midi) {
            mx += (REAL)(int)(18 * hm.scale);
            auto toggle = [&](RECT& r, const wchar_t* label, bool on) {
                const int bw = (int)(62 * hm.scale);
                r = { (int)mx, (int)menuY, (int)mx + bw, (int)(menuY + menuBtnH) };
                SolidBrush fill(on ? pal.masterBadge : Color(255, 44, 49, 60));
                Pen border(on ? pal.masterBadgeBorder : Color(255, 78, 86, 100), 1.0f);
                DrawRoundRect(g, r, std::max(3, (int)(5 * hm.scale)), &fill, &border);
                DrawStringFit(g, label, btnFont, r, on ? textWhite : textDim, 0);
                mx += (REAL)(bw + (int)(6 * hm.scale));
            };
            toggle(g_viewAudioBtn, L"AUDIO", g_showAudio);
            toggle(g_viewMidiBtn, L"MIDI", g_showMidi);

            // RTP-MIDI status: one dot per network port
            mx += (REAL)(int)(8 * hm.scale);
            RECT lbl = { (int)mx, (int)menuY, (int)mx + (int)(28 * hm.scale), (int)(menuY + menuBtnH) };
            DrawStringFit(g, L"RTP", smallFont, lbl, textDim, 0);
            const int dot = std::max(6, (int)(8 * hm.scale));
            int dx = lbl.right + (int)(4 * hm.scale);
            for (int p = 0; p < MidiEngine::NUM_NET_PORTS; ++p) {
                const MidiEngine::NetState st = g_midi->GetNetworkState(p);
                SolidBrush fill(st == MidiEngine::NetState::Connected ? Color(255, 46, 200, 100)
                              : st == MidiEngine::NetState::PortBusy ? Color(255, 215, 55, 55)
                              : Color(255, 90, 96, 108));
                g.FillEllipse(&fill, dx, hm.height / 2 - dot / 2, dot, dot);
                dx += dot + (int)(5 * hm.scale);
            }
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

    DisplaySetEngines(g_engine, g_midi);
    if (MidiVisible())
        DrawMidiPanel(g, MidiArea(rc, hm), hm.scale, *g_midi, { &stripFont, &smallFont, &btnFont });
    if (!AudioVisible()) {
        g_addInBtn = g_remInBtn = g_addOutBtn = g_remOutBtn = {};
        return;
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

        DrawGroupPanel(g, box, hm.scale);
    };
    drawGroupBox(0, numIn);
    drawGroupBox(numIn, numOut + 1);

    // +/− strip buttons: [+][-] on the top-right corner of each group box.
    // Left click = one strip, right click on "+" = all remaining pairs.
    auto drawStripBtn = [&](const RECT& r, const wchar_t* label) {
        DrawSmallButton(g, r, label, btnFont, textWhite, hm.scale);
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
        bool mutedL = false, mutedR = false, lockOn = false;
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
                lockOn = ch.faderLock;
                peakL = ch.peakL; peakR = ch.peakR;
            }
        }

        // Title (also feeds the layer signature)
        wchar_t title[24];
        if (isReturn) swprintf_s(title, L"RETURN");
        else if (isInput) swprintf_s(title, L"IN %d", idx + 1);
        else if (isMasterOut) swprintf_s(title, L"MASTER");
        else swprintf_s(title, L"OUT %d", idx + 1);
        std::wstring devLabel = isMasterOut ? L"" : DeviceFullName(i);
        std::wstring streamLabel = isMasterOut ? MasterStreamLabel() : L"";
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
            mix(lockOn ? 1u : 0u);   // the padlock is part of the cached chrome
            for (wchar_t c : title) mix(c);
            for (wchar_t c : devLabel) mix(c);
            for (wchar_t c : streamLabel) mix(c);
            mix(g_engine ? g_engine->NumOutputs() : 0);
            if (g_engine) for (int o = 0; o < g_engine->NumOutputs(); ++o)
                mix(g_engine->GetOutputChannel(o).toMaster ? 1u : 0u);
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
                DrawRoundRect(sg, st.deviceBtn, std::max(3, (int)(6 * s)), &devBtnBrush, &devBtnPen);
                DrawStringFit(sg, devLabel, smallFont, st.deviceBtn, textWhite, (int)(7 * s));
            } else {
                SolidBrush masterBadge(pal.masterBadge);
                Pen masterPen(pal.masterBadgeBorder, 1.0f);
                DrawRoundRect(sg, st.streamBtn, std::max(3, (int)(6 * s)), &masterBadge, &masterPen);
                DrawStringFit(sg, streamLabel, btnFont, st.streamBtn, textWhite, (int)(6 * s));
            }

            // Channel-pair selector: only for endpoints with more than one
            // stereo pair (e.g. an 8-channel capture stream). Click cycles 1-2 / 3-4 / ...
            if (!isMasterOut && pairCount > 1) {
                wchar_t ptxt[16];
                swprintf_s(ptxt, L"%d-%d", curOffset * 2 + 1, curOffset * 2 + 2);
                SolidBrush pairBg(Color(255, 24, 27, 32));
                Pen pairPen(Color(255, 120, 126, 140), 1.0f);
                DrawRoundRect(sg, st.pairBtn, std::max(2, (int)(4 * s)), &pairBg, &pairPen);
                DrawStringFit(sg, ptxt, smallFont, st.pairBtn, textWhite, (int)(3 * s));
            }

            // Jack socket (the MASTER uses STREAM in this position instead)
            if (!isMasterOut)
                DrawJack(sg, st.jackCenter, std::max(7, (int)(11 * s)), Color(255, 16, 18, 22),
                         selectedJack ? Color(255, 255, 215, 0) : Color(255, 165, 175, 190),
                         selectedJack ? 3.0f : 2.0f);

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
                DrawRoundRect(sg, st.monoToggle, std::max(2, (int)(4 * s)), &monoBrush, nullptr);
                DrawStringFit(sg, mono ? L"MONO" : L"STEREO", btnFont, st.monoToggle, textWhite, (int)(4 * s));

                const wchar_t* label = L"MON";
                Color bg(255, 60, 180, 75);
                if (g_engine) {
                    MonitorState m = (MonitorState)monVal;
                    if (m == MonitorState::DawOnly) { label = L"DAW"; bg = pal.dawFill; }
                    else if (m == MonitorState::Off) { label = L"MUTE"; bg = Color(255, 215, 55, 55); }
                }
                SolidBrush monBrush(bg);
                DrawRoundRect(sg, st.monitorBtn, std::max(3, (int)(5 * s)), &monBrush, nullptr);
                DrawStringFit(sg, label, btnFont, st.monitorBtn, textWhite, (int)(4 * s));
            } else if (isMasterOut) {
                // Single MUTE button spanning both faders (Master has one mute)
                bool muted = mutedL; // master mute mirrors into both
                SolidBrush muteBrush(muted ? Color(255, 215, 55, 55) : Color(255, 55, 60, 68));
                DrawRoundRect(sg, st.monitorBtn, std::max(3, (int)(5 * s)), &muteBrush, nullptr);
                DrawStringFit(sg, L"MUTE", btnFont, st.monitorBtn, textWhite, (int)(4 * s));
            } else {
                SolidBrush muteBrushL(mutedL ? Color(255, 215, 55, 55) : Color(255, 55, 60, 68));
                SolidBrush muteBrushR(mutedR ? Color(255, 215, 55, 55) : Color(255, 55, 60, 68));
                int muteRad = std::max(3, (int)(5 * s));
                DrawRoundRect(sg, st.muteBtnL, muteRad, &muteBrushL, nullptr);
                DrawRoundRect(sg, st.muteBtnR, muteRad, &muteBrushR, nullptr);
                DrawStringFit(sg, L"M-L", btnFont, st.muteBtnL, textWhite, (int)(3 * s));
                DrawStringFit(sg, L"M-R", btnFont, st.muteBtnR, textWhite, (int)(3 * s));
                if (!isInput) {   // padlock: closed and lit = faders linked
                    const RECT& b = st.lockBtn;
                    const float sz = (float)(std::min)(b.right - b.left, b.bottom - b.top);
                    const float cx = (b.left + b.right) * 0.5f, cy = (b.top + b.bottom) * 0.5f;
                    SolidBrush plate(lockOn ? Color(255, 120, 72, 190) : Color(255, 55, 60, 68));
                    DrawRoundRect(sg, b, std::max(2, (int)(4 * s)), &plate, nullptr);
                    const Color ink = lockOn ? Color(255, 250, 246, 255) : Color(255, 175, 180, 190);
                    SolidBrush inkBrush(ink);
                    Pen shackle(ink, (std::max)(1.6f, sz * 0.11f));
                    shackle.SetStartCap(LineCapRound);
                    shackle.SetEndCap(LineCapRound);
                    const float bodyW = sz * 0.58f, bodyH = sz * 0.40f;
                    const float bodyTop = cy - sz * 0.02f, bodyL = cx - bodyW / 2;
                    const float arcW = sz * 0.36f, arcH = sz * 0.40f;
                    const float lift = lockOn ? 0.0f : sz * 0.13f;           // open: shackle raised
                    const float arcTop = bodyTop - arcH * 0.5f - sz * 0.10f - lift;
                    const float armL = cx - arcW / 2, armR = cx + arcW / 2, armY = arcTop + arcH * 0.5f;
                    sg.DrawArc(&shackle, armL, arcTop, arcW, arcH, 180.0f, 180.0f);
                    sg.DrawLine(&shackle, armL, armY, armL, bodyTop);
                    if (lockOn) sg.DrawLine(&shackle, armR, armY, armR, bodyTop);
                    else sg.DrawLine(&shackle, armR, armY, armR, armY + sz * 0.06f);
                    sg.FillRectangle(&inkBrush, bodyL, bodyTop, bodyW, bodyH);
                    SolidBrush hole(lockOn ? Color(255, 120, 72, 190) : Color(255, 55, 60, 68));
                    const float hd = sz * 0.12f;
                    sg.FillEllipse(&hole, cx - hd / 2, bodyTop + bodyH * 0.5f - hd / 2, hd, hd);
                }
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
                DrawRoundRect(g, kr, knobRad, &tileBody, &tileRim);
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
            // The printed scale is in dB (+6 / 0 / -6 / -12 / -24 / -60 at 100 / 80 /
            // 60 / 40 / 20 / 0 % of the height), so the bar has to be drawn in dB
            // too. A linear fill made a -20 dBFS signal read as "-40".
            float norm = 0.0f;
            if (level > 0.001f) {
                const float db = std::min(20.0f * std::log10(level), 6.0f);
                if (db >= 0.0f)        norm = 0.8f + db / 6.0f * 0.2f;
                else if (db >= -6.0f)  norm = 0.6f + (db + 6.0f) / 6.0f * 0.2f;
                else if (db >= -12.0f) norm = 0.4f + (db + 12.0f) / 6.0f * 0.2f;
                else if (db >= -24.0f) norm = 0.2f + (db + 24.0f) / 12.0f * 0.2f;
                else                   norm = std::max(0.0f, (db + 60.0f) / 36.0f * 0.2f);
            }
            int fillH = (int)(std::clamp(norm, 0.0f, 1.0f) * mh);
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
                // Fixed 7-row cell centred on the mark: ink-centred text would shift
                // "0", "-6", "-60" etc. by different amounts.
                DrawPixelText(g, m.label, scaleX, ty, 2.1f * s, scaleCol,
                              Color(), 0, true);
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

                    DrawCable(g, pStart, pEnd, cableColors[inCh]);
                }
            }
        }
    }
}

static void ShowStreamMenu(HWND hwnd, POINT screenPt) {
    if (!g_engine) return;

    for (;;) {
        HMENU hMenu = CreatePopupMenu();
        const int numOut = g_engine->NumOutputs();
        for (int o = 0; o < numOut; ++o) {
            wchar_t label[32];
            swprintf_s(label, L"OUT %d", o + 1);
            UINT flags = MF_STRING | (g_engine->GetOutputChannel(o).toMaster ? MF_CHECKED : MF_UNCHECKED);
            AppendMenuW(hMenu, flags, 100 + o, label);
        }

        int cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN,
                                 screenPt.x, screenPt.y, 0, hwnd, nullptr);
        DestroyMenu(hMenu);
        if (cmd < 100 || cmd >= 100 + numOut) break;

        int outIdx = cmd - 100;
        bool& toMaster = g_engine->GetOutputChannel(outIdx).toMaster;
        toMaster = !toMaster;
        InvalidateRect(hwnd, nullptr, FALSE);
    }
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
    // Virtual cables are offered on the Return strip and on the OUT strips (to feed
    // apps such as browsers or WhatsApp); IN strips never see them (no loop).
    const bool allowCables = !isInput || channelIdx == RETURN_STRIP();
    std::vector<int> shown;
    for (size_t i = 0; i < devices.size(); ++i)
        if (allowCables || !g_engine->IsVirtualDevice(menuShowsOutputs, (int)i)) shown.push_back((int)i);
    for (int i : shown) {
        std::wstring label = devices[i].name;
        int pairs = std::max(1, devices[i].channels / 2);
        if (pairs > 1) label += L"  [" + std::to_wstring(pairs) + L" ch]";
        g_menuItems.push_back({ label });
    }

    int curDev = isInput ? g_engine->GetInputChannel(channelIdx).inputDeviceIndex
                         : g_engine->GetOutputChannel(channelIdx).outputDeviceIndex;
    int curItem = 0;
    for (size_t k = 0; k < shown.size(); ++k)
        if (shown[k] == curDev) curItem = (int)k + 1;
    if (curItem >= 0 && curItem < (int)g_menuItems.size()) g_menuItems[curItem].checked = true;

    AppendMenuW(hMenu, MF_OWNERDRAW, 1, (LPCWSTR)(intptr_t)0);
    for (size_t k = 0; k < shown.size(); ++k) {
        AppendMenuW(hMenu, MF_OWNERDRAW, 100 + shown[k], (LPCWSTR)(intptr_t)(k + 1));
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
        if (g_engine->IsVirtualDevice(!isInput, (int)d)) continue;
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

// ---- Advanced Control dialog -------------------------------------------------
// Plain modal window with child controls created through CreateWindowEx.
// A hand-built DLGTEMPLATE was tried first but failed silently on some systems
// (dialog never appeared), so this uses the far more robust window approach.
struct AdvCtlState {
    HWND parent = nullptr;
    HWND inCombo = nullptr, outCombo = nullptr, srCombo = nullptr;
    std::vector<int> inVals, outVals, srVals;
};

static LRESULT CALLBACK AdvCtlProc(HWND hDlg, UINT msg, WPARAM wp, LPARAM lp) {
    AdvCtlState* st = (AdvCtlState*)GetWindowLongPtrW(hDlg, GWLP_USERDATA);
    switch (msg) {
        case WM_CREATE:
            SetWindowLongPtrW(hDlg, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)lp)->lpCreateParams);
            return 0;
        case WM_COMMAND: {
            if (!st) break;
            const int id = LOWORD(wp);
            if (id == 1) {   // Apply
                const int i = (int)SendMessageW(st->inCombo, CB_GETCURSEL, 0, 0);
                const int o = (int)SendMessageW(st->outCombo, CB_GETCURSEL, 0, 0);
                const int s = (int)SendMessageW(st->srCombo, CB_GETCURSEL, 0, 0);
                const int inMs10  = (i >= 0 && i < (int)st->inVals.size())  ? st->inVals[i]  : 0;
                const int outMs10 = (o >= 0 && o < (int)st->outVals.size()) ? st->outVals[o] : 0;
                const int srV     = (s >= 0 && s < (int)st->srVals.size())  ? st->srVals[s]  : 0;
                if (g_engine && srV > 0) {   // 0 (Auto) is a valid buffer choice
                    g_engine->SetInBufferMs10(inMs10);
                    g_engine->SetOutBufferMs10(outMs10);
                    g_engine->SetMasterSampleRate((uint32_t)srV);
                    SaveUiPref(L"InBufferMs10", inMs10);
                    SaveUiPref(L"OutBufferMs10", outMs10);
                    SaveUiPref(L"MasterSampleRate", srV);
                }
                DestroyWindow(hDlg);
                return 0;
            }
            if (id == 2) { DestroyWindow(hDlg); return 0; }   // Cancel
            if (id == 3) {   // Auto: buffers follow the sample rate again (SR untouched)
                auto sel = [](HWND cb, const std::vector<int>& vals, int v) {
                    for (int k = 0; k < (int)vals.size(); ++k)
                        if (vals[k] == v) { SendMessageW(cb, CB_SETCURSEL, (WPARAM)k, 0); return; }
                };
                sel(st->inCombo, st->inVals, 0);
                sel(st->outCombo, st->outVals, 0);
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            DestroyWindow(hDlg);
            return 0;
    }
    return DefWindowProcW(hDlg, msg, wp, lp);
}

static void ShowAdvancedControlDialog(HWND hwnd) {
    if (!g_engine) return;

    // Option lists (buffer values are tenths of a millisecond; 0 = Auto)
    AdvCtlState state;
    state.parent = hwnd;
    // Buffers are picked in milliseconds (stored as tenths of a ms): 0 = Auto,
    // then 1 ms steps. The frame count is derived from the sample rate on
    // Apply, so the list is rate independent. IN: 0 and 1..10 ms.
    state.inVals.push_back(0);
    for (int ms = 1; ms <= 10; ++ms) state.inVals.push_back(ms * 10);

    // OUT: 0 and 1..30 ms (5 ms = 240 frames @ 48 kHz, the low-latency sweet spot).
    state.outVals.push_back(0);
    for (int ms = 1; ms <= 30; ++ms) state.outVals.push_back(ms * 10);

    state.srVals = { 16000, 22050, 24000, 32000, 44100, 48000,
                     88200, 96000, 176400, 192000, 352800, 320000 };

    // Register the window class once
    static bool s_registered = false;
    if (!s_registered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = AdvCtlProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"PatchbayAdvCtl";
        RegisterClassExW(&wc);
        s_registered = true;
    }

    // Size the frame around the client area and centre it on the mixer
    const int clientW = 372, clientH = 236;
    RECT want = { 0, 0, clientW, clientH };
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    const DWORD exStyle = WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT;
    AdjustWindowRectEx(&want, style, FALSE, exStyle);
    const int W = want.right - want.left, H = want.bottom - want.top;
    RECT pr; GetWindowRect(hwnd, &pr);
    const int X = pr.left + ((pr.right - pr.left) - W) / 2;
    const int Y = pr.top + ((pr.bottom - pr.top) - H) / 2;

    HWND hDlg = CreateWindowExW(exStyle, L"PatchbayAdvCtl", TR(T_AdvancedControl),
                                style | WS_VISIBLE, X, Y, W, H,
                                hwnd, nullptr, GetModuleHandleW(nullptr), &state);
    if (!hDlg) return;

    HFONT font = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    SendMessageW(hDlg, WM_SETFONT, (WPARAM)font, TRUE);

    auto mkLabel = [&](const wchar_t* t, int x, int y, int cw, int ch) {
        HWND h = CreateWindowExW(0, L"STATIC", t, WS_CHILD | WS_VISIBLE | SS_LEFT,
                                 x, y, cw, ch, hDlg, nullptr, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(h, WM_SETFONT, (WPARAM)font, TRUE);
    };
    auto mkCombo = [&](int id, int x, int y, int cw) {
        HWND h = CreateWindowExW(0, L"COMBOBOX", L"",
                                 WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                                 x, y, cw, 240, hDlg, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(h, WM_SETFONT, (WPARAM)font, TRUE);
        return h;
    };
    auto mkButton = [&](const wchar_t* t, int id, int x, int y, int cw, int ch, DWORD extra) {
        HWND h = CreateWindowExW(0, L"BUTTON", t, WS_CHILD | WS_VISIBLE | WS_TABSTOP | extra,
                                 x, y, cw, ch, hDlg, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(h, WM_SETFONT, (WPARAM)font, TRUE);
    };
    auto fill = [&](HWND cb, const std::vector<int>& vals, int cur, bool asMs) {
        int sel = 0;
        for (int k = 0; k < (int)vals.size(); ++k) {
            std::wstring s;
            if (asMs) {
                if (vals[k] == 0) {
                    s = TR(T_AutoDetect);
                } else {
                    const int whole = vals[k] / 10, tenth = vals[k] % 10;
                    s = (tenth == 0) ? (std::to_wstring(whole) + L" ms")
                                     : (std::to_wstring(whole) + L"." + std::to_wstring(tenth) + L" ms");
                }
            } else {
                s = std::to_wstring(vals[k]);
            }
            SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)s.c_str());
            if (vals[k] == cur) sel = k;
        }
        SendMessageW(cb, CB_SETCURSEL, (WPARAM)sel, 0);
    };

    mkLabel(TR(T_INBufferSize), 16, 22, 156, 20);
    state.inCombo = mkCombo(101, 178, 18, 178);
    mkLabel(TR(T_OUTBufferSize), 16, 60, 156, 20);
    state.outCombo = mkCombo(102, 178, 56, 178);
    mkLabel(TR(T_SampleRate), 16, 98, 156, 20);
    state.srCombo = mkCombo(103, 178, 94, 178);

    fill(state.inCombo, state.inVals, g_engine->InBufferMs10(), true);
    fill(state.outCombo, state.outVals, g_engine->OutBufferMs10(), true);
    fill(state.srCombo, state.srVals, (int)g_engine->MasterSampleRate(), false);

    mkButton(TR(T_AutoDetect), 3, 16, 138, 96, 30, 0);
    mkButton(TR(T_Apply), 1, 176, 138, 84, 30, BS_DEFPUSHBUTTON);
    mkButton(TR(T_Cancel), 2, 268, 138, 84, 30, 0);

    mkLabel(TR(T_AdvancedHint), 16, 178, 340, 44);

    // Modal loop: keep the mixer disabled until the dialog closes. The mixer's
    // WM_TIMER messages still dispatch, so the meters keep animating.
    EnableWindow(hwnd, FALSE);
    SetForegroundWindow(hDlg);
    MSG msg;
    while (IsWindow(hDlg) && GetMessageW(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessageW(hDlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(hwnd, TRUE);
    SetForegroundWindow(hwnd);
    if (font) DeleteObject(font);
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
        case 1104: ShowAdvancedControlDialog(hwnd); break;      // Settings > Advanced Control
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
            add(TR(T_SaveConfig), 1001);
            add(TR(T_LoadConfig), 1002);
            add(TR(T_TrayCheck), 1003);
            sep();
            add(TR(T_TrayExit), 1004);
            break;
        case 1: { // Settings
            add(TR(T_RenameCards), 1101);
            add(TR(T_StartWithWindows), 1102, AutostartEnabled());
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
            add(TR(T_AdvancedControl), 1104);
            sep();
            add(TR(T_Panic), 1103);
            break;
        }
        case 2: // Skin
            add(TR(T_SkinDefault), 1301, g_skin == SKIN_CLASSIC);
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
        dbglog::Errorf("LoadRoutesFromFile: cannot open %ls", filePath);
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
            dbglog::Errorf("LoadRoutesFromFile: bad STRIPS line");
            return false;
        }
        while (engine->NumInputs() < wantIn) if (engine->AddInputStrip() < 0) break;
        while (engine->NumInputs() > wantIn) engine->RemoveInputStrip(engine->NumInputs() - 2);
        while (engine->NumOutputs() < wantOut) if (engine->AddOutputStrip() < 0) break;
        while (engine->NumOutputs() > wantOut) engine->RemoveOutputStrip(engine->NumOutputs() - 1);

        const int nOut = engine->NumOutputs();
        // Files without EQ lines mean "no EQ", not "keep what was set before"
        for (int i = 0; i < engine->NumInputs(); ++i) engine->GetInputChannel(i).eq = EqParams();
        for (int o = 0; o < nOut; ++o) engine->GetOutputChannel(o).eq = EqParams();
        for (int i = 0; i < engine->NumInputs(); ++i) engine->GetInputChannel(i).gate = GateParams();
        for (int o = 0; o < nOut; ++o) { engine->GetOutputChannel(o).dyn = DynParams(); engine->GetOutputChannel(o).faderLock = false; engine->GetOutputChannel(o).toMaster = false; }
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
            } else if ((type == L"EQIN" && idx >= 0 && idx < engine->NumInputs()) ||
                       (type == L"EQOUT" && idx >= 0 && idx < engine->NumOutputs())) {
                EqParams e;
                int on = 0;
                iss >> on;
                for (int b = 0; b < kEqBands; ++b) {
                    iss >> e.freq[b] >> e.gain[b] >> e.q[b];
                    e.freq[b] = std::clamp(e.freq[b], EqFreqMin(b), EqFreqMax(b));
                    e.gain[b] = std::clamp(e.gain[b], -kEqMaxGainDb, kEqMaxGainDb);
                    e.q[b] = std::clamp(e.q[b], 0.3f, 8.0f);
                }
                if (iss) {
                    e.on = on != 0;
                    if (type == L"EQIN") engine->GetInputChannel(idx).eq = e;
                    else engine->GetOutputChannel(idx).eq = e;
                }
            } else if (type == L"LOCKOUT" && idx >= 0 && idx < engine->NumOutputs()) {
                int on = 0;
                iss >> on;
                engine->GetOutputChannel(idx).faderLock = on != 0;
            } else if (type == L"TOMASTER" && idx >= 0 && idx < engine->NumOutputs()) {
                int on = 0;
                iss >> on;
                engine->GetOutputChannel(idx).toMaster = on != 0;
            } else if (type == L"DYNOUT" && idx >= 0 && idx < engine->NumOutputs()) {
                DynParams dp;
                int ratio = dp.ratioIdx, autoMk = 1;
                float thr = 0.0f, mk = 0.0f;
                if (iss >> thr >> ratio >> autoMk >> mk) {
                    dp.threshDb = std::clamp(thr, -30.0f, 0.0f);
                    dp.ratioIdx = std::clamp(ratio, 0, kDynRatioCount - 1);
                    dp.autoMakeup = autoMk != 0;
                    dp.makeupDb = std::clamp(mk, -12.0f, 12.0f);
                    engine->GetOutputChannel(idx).dyn = dp;
                }
            } else if (type == L"GATEIN" && idx >= 0 && idx < engine->NumInputs()) {
                int p = 0;
                if (iss >> p) engine->GetInputChannel(idx).gate.preset = std::clamp(p, 0, 1);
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

// Double-NUL terminated filter list in the current language
static std::wstring PatchFileFilter() {
    std::wstring f = TR(T_PatchFiles);
    f += L" (*.patchbay)"; f += L'\0'; f += L"*.patchbay"; f += L'\0';
    f += TR(T_AllFiles);
    f += L" (*.*)"; f += L'\0'; f += L"*.*"; f += L'\0';
    return f;
}

static void SaveRoutesDialog(HWND hwnd) {
    if (!g_engine) return;
    wchar_t filePath[MAX_PATH] = L"rotas.patchbay";
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    const std::wstring filter = PatchFileFilter();
    ofn.lpstrFilter = filter.c_str();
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
    // EQ lines are separate so older versions (which skip unknown lines) still load the file
    auto writeEq = [&](const wchar_t* tag, int idx, const EqParams& e) {
        out << tag << L" " << idx << L" " << (e.on ? 1 : 0);
        for (int b = 0; b < kEqBands; ++b) out << L" " << e.freq[b] << L" " << e.gain[b] << L" " << e.q[b];
        out << L"\n";
    };
    for (int i = 0; i < nIn; ++i) writeEq(L"EQIN", i, g_engine->GetInputChannel(i).eq);
    for (int i = 0; i < nIn; ++i) out << L"GATEIN " << i << L" " << g_engine->GetInputChannel(i).gate.preset << L"\n";
    for (int o = 0; o < nOut; ++o) writeEq(L"EQOUT", o, g_engine->GetOutputChannel(o).eq);
    for (int o = 0; o < nOut; ++o)
        if (g_engine->GetOutputChannel(o).faderLock) out << L"LOCKOUT " << o << L" 1\n";
    for (int o = 0; o < nOut; ++o)
        if (g_engine->GetOutputChannel(o).toMaster) out << L"TOMASTER " << o << L" 1\n";
    for (int o = 0; o < nOut; ++o) {
        const DynParams& dp = g_engine->GetOutputChannel(o).dyn;
        out << L"DYNOUT " << o << L" " << dp.threshDb << L" " << dp.ratioIdx << L" " << (dp.autoMakeup ? 1 : 0) << L" " << dp.makeupDb << L"\n";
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
    const std::wstring filter = PatchFileFilter();
    ofn.lpstrFilter = filter.c_str();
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

// AUDIO / MIDI header buttons. At least one panel always stays on.
static bool HandleViewClick(HWND hwnd, POINT pt) {
    if (!g_midi) return false;
    const bool onAudio = PtInRect(&g_viewAudioBtn, pt) != FALSE;
    if (!onAudio && !PtInRect(&g_viewMidiBtn, pt)) return false;
    if (onAudio) { if (g_showMidi) g_showAudio = !g_showAudio; }
    else         { if (g_showAudio) g_showMidi = !g_showMidi; }
    SaveUiPref(L"ShowAudio", g_showAudio ? 1 : 0);
    SaveUiPref(L"ShowMidi", g_showMidi ? 1 : 0);
    g_selectedInputForPatch = -1;
    g_hoverDeviceStrip = -1;

    // Two stacked panels need room: grow a small, non-maximized window
    RECT wr;
    MONITORINFO mi = { sizeof(mi) };
    if (g_showAudio && g_showMidi && !IsZoomed(hwnd) && GetWindowRect(hwnd, &wr) && wr.bottom - wr.top < 820 &&
        GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
        const int h = std::min<int>(820, mi.rcWork.bottom - mi.rcWork.top);
        const int y = std::max<int>(mi.rcWork.top, std::min<int>(wr.top, mi.rcWork.bottom - h));
        SetWindowPos(hwnd, nullptr, wr.left, y, wr.right - wr.left, h, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    InvalidateRect(hwnd, nullptr, FALSE);
    return true;
}

static bool HandleMidiClick(HWND hwnd, POINT pt) {
    if (!MidiVisible()) return false;
    RECT rc;
    GetClientRect(hwnd, &rc);
    const HeaderMetrics hm = ComputeHeader(rc);
    const RECT area = MidiArea(rc, hm);
    if (!PtInRect(&area, pt)) return false;
    MidiPanelClick(hwnd, pt, area, hm.scale, *g_midi);
    SaveMidiState(*g_midi);
    if (MidiPanelDragging()) SetCapture(hwnd);   // scroll thumb drag
    InvalidateRect(hwnd, nullptr, FALSE);
    return true;
}

// Mouse move / button up / wheel for the MIDI scroll bars
static bool HandleMidiMouse(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (!MidiVisible()) return false;
    RECT rc;
    GetClientRect(hwnd, &rc);
    const HeaderMetrics hm = ComputeHeader(rc);
    const RECT area = MidiArea(rc, hm);
    if (msg == WM_MOUSEWHEEL) {
        POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
        ScreenToClient(hwnd, &pt);
        if (!MidiPanelWheel(pt, area, hm.scale, (short)HIWORD(wParam))) return false;
    } else if (!MidiPanelDragging()) {
        return false;
    } else if (msg == WM_MOUSEMOVE) {
        POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
        MidiPanelDrag(pt, area, hm.scale);
    } else {   // WM_LBUTTONUP
        MidiPanelEndDrag();
        ReleaseCapture();
    }
    InvalidateRect(hwnd, nullptr, FALSE);
    return true;
}

static LRESULT CALLBACK MixerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            // 15 ms tick + 1 ms system timer resolution: faders and VU meters
            // update at ~60 FPS without the default 15.6 ms scheduler jitter.
            timeBeginPeriod(1);
            SetTimer(hwnd, 1, 15, nullptr); // ~60 FPS meter refresh
            LoadUiPrefs();
            LoadViewPrefs();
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
            mmi->ptMinTrackSize.y = (g_showAudio && g_showMidi && g_midi) ? 780 : 540;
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
            if (HandleViewClick(hwnd, pt) || HandleMidiClick(hwnd, pt)) return 0;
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
                        if (ch.faderLock) ch.gainL = ch.gainR = 0.8f;
                        else if (isLeft) ch.gainL = 0.8f; else ch.gainR = 0.8f;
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

            if (HandleViewClick(hwnd, pt) || HandleMidiClick(hwnd, pt)) return 0;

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
                if (i != MASTER_STRIP() && PtInRect(&s.panel, pt)) DisplaySelectAudio(isInput, idx);

                if (PtInRect(&s.deviceBtn, pt) && i != MASTER_STRIP()) {
                    POINT screenPt = { s.deviceBtn.left, s.deviceBtn.bottom };
                    ClientToScreen(hwnd, &screenPt);
                    ShowDeviceMenu(hwnd, isInput, idx, screenPt);
                    return 0;
                }
                if (i == MASTER_STRIP() && PtInRect(&s.streamBtn, pt)) {
                    POINT screenPt = { s.streamBtn.left, s.streamBtn.bottom };
                    ClientToScreen(hwnd, &screenPt);
                    ShowStreamMenu(hwnd, screenPt);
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
                if (i != MASTER_STRIP() && PtInCircle(pt, s.jackCenter, 14)) {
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
                if (!isInput && PtInRect(&s.lockBtn, pt) && g_engine) {
                    auto& ch = g_engine->GetOutputChannel(idx);
                    ch.faderLock = !ch.faderLock;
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
        case WM_MOUSEWHEEL:
            if (HandleMidiMouse(hwnd, msg, wParam, lParam)) return 0;
            break;
        case WM_MOUSEMOVE: {
            if (HandleMidiMouse(hwnd, msg, wParam, lParam)) return 0;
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
                    if (ch.faderLock) {
                        // linked: both move by the same amount, keeping their distance
                        float& dragged = (g_draggingFaderSide == 0) ? ch.gainL : ch.gainR;
                        const float lo = (std::min)(ch.gainL, ch.gainR), hi = (std::max)(ch.gainL, ch.gainR);
                        const float d = std::clamp(norm - dragged, -lo, 1.0f - hi);
                        ch.gainL += d; ch.gainR += d;
                    } else if (g_draggingFaderSide == 0) ch.gainL = norm; else ch.gainR = norm;
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (HandleMidiMouse(hwnd, msg, wParam, lParam)) return 0;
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
                ClearPixelTextCache();
                g_fonts.Release();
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
            if (IsIconic(existing)) ShowWindow(existing, SW_RESTORE); // keeps it maximized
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
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));  // src/tray.rc
    RegisterClassW(&wc);

    LoadViewPrefs(); // so the first window size already fits both panels
    HWND hwnd = CreateWindowExW(
        0, className, L"REALTIMEProject - Patchb@y",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_MAXIMIZE, // always opens full screen
        CW_USEDEFAULT, CW_USEDEFAULT, 1500, (g_showAudio && g_showMidi && g_midi) ? 820 : 620,
        parent, nullptr, wc.hInstance, nullptr
    );
    if (hwnd) ShowWindow(hwnd, SW_SHOWMAXIMIZED); // never starts as a small window

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    GdiplusShutdown(gdiplusToken);
    g_panelAlive = 0;
}
