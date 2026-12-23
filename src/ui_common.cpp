#define NOMINMAX
#include <windows.h>
#include <shlobj.h>
#include "ui_common.h"
#include "i18n.h"
#include "wasapi_engine.h"
#include <cstdint>
#include <cstring>

using namespace Gdiplus;

int g_skin = SKIN_CLASSIC;

ThemePalette CurrentPalette() {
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

void LoadUiPrefs() {
    LoadLangPref();
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Patchbay", 0, KEY_READ, &k) == ERROR_SUCCESS) {
        DWORD v = 0, cb = sizeof(v);
        if (RegQueryValueExW(k, L"Skin", nullptr, nullptr, (LPBYTE)&v, &cb) == ERROR_SUCCESS && v <= 1)
            g_skin = (int)v;
        else if (RegQueryValueExW(k, L"Theme", nullptr, nullptr, (LPBYTE)&v, &cb) == ERROR_SUCCESS && v <= 1)
            g_skin = (int)v; // pre-1.2 key: Theme and Skin used to be separate toggles
        // Advanced audio settings (applied to engine on next Start)
        if (RegQueryValueExW(k, L"InBufferMs10", nullptr, nullptr, (LPBYTE)&v, &cb) == ERROR_SUCCESS)
            WasapiEngine::Instance().SetInBufferMs10((int)v);
        if (RegQueryValueExW(k, L"OutBufferMs10", nullptr, nullptr, (LPBYTE)&v, &cb) == ERROR_SUCCESS)
            WasapiEngine::Instance().SetOutBufferMs10((int)v);
        if (RegQueryValueExW(k, L"MasterSampleRate", nullptr, nullptr, (LPBYTE)&v, &cb) == ERROR_SUCCESS)
            WasapiEngine::Instance().SetMasterSampleRate(v);
        RegCloseKey(k);
    }
}

void SaveUiPref(const wchar_t* name, int value) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Patchbay", 0, nullptr,
                        0, KEY_SET_VALUE, nullptr, &k, nullptr) == ERROR_SUCCESS) {
        DWORD v = (DWORD)value;
        RegSetValueExW(k, name, 0, REG_DWORD, (const BYTE*)&v, sizeof(v));
        RegCloseKey(k);
    }
}

// Centered text with pixel-accurate ellipsis instead of character-count cuts.
void DrawStringFit(Graphics& g, const std::wstring& text, const Font& font,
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

int PixelTextWidth(const std::wstring& text, float cellF) {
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

void DrawPixelText(Graphics& g, const std::wstring& text, int cx, int cy,
                          float cellF, const Color& col,
                          const Color& accentCol, wchar_t accentCh,
                          bool baselineAlign) {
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

void ClearPixelTextCache() {
    for (auto& e : g_pixelTextCache) delete e.bmp;
    g_pixelTextCache.clear();
}

// Ratpajama skin: bat silhouette used as the fader cap. The outline is the
// right half (x: 0 = center, 1 = wing tip; y: 0 = top, 1 = bottom), mirrored.
void DrawBat(Graphics& g, const RECT& r, const Color& fill) {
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

void DrawRoundRect(Graphics& g, const RECT& r, int rad, const Brush* fill, const Pen* pen) {
    // A local path: a cached one would outlive GdiplusShutdown and crash the
    // next time the panel opens.
    GraphicsPath p;
    p.AddArc(r.left, r.top, rad, rad, 180, 90);
    p.AddArc(r.right - rad, r.top, rad, rad, 270, 90);
    p.AddArc(r.right - rad, r.bottom - rad, rad, rad, 0, 90);
    p.AddArc(r.left, r.bottom - rad, rad, rad, 90, 90);
    p.CloseFigure();
    if (fill) g.FillPath(fill, &p);
    if (pen) g.DrawPath(pen, &p);
}

void DrawGroupPanel(Graphics& g, const RECT& box, float scale) {
    const int r = std::max(6, (int)(10 * scale));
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
}

void DrawSmallButton(Graphics& g, const RECT& r, const wchar_t* label,
                     const Font& font, const Brush& text, float scale) {
    SolidBrush bg(Color(255, 44, 49, 60));
    Pen border(Color(255, 78, 86, 100), 1.0f);
    DrawRoundRect(g, r, std::max(3, (int)(4 * scale)), &bg, &border);
    RectF box((REAL)r.left, (REAL)r.top, (REAL)(r.right - r.left), (REAL)(r.bottom - r.top));
    StringFormat sf;
    sf.SetAlignment(StringAlignmentCenter);
    sf.SetLineAlignment(StringAlignmentCenter);
    g.DrawString(label, -1, &font, box, &sf, &text);
}

void DrawJack(Graphics& g, POINT center, int radius, const Color& fill,
              const Color& ring, float ringWidth) {
    SolidBrush outer(fill);
    Pen pen(ring, ringWidth);
    g.FillEllipse(&outer, center.x - radius, center.y - radius, radius * 2, radius * 2);
    g.DrawEllipse(&pen, center.x - radius, center.y - radius, radius * 2, radius * 2);
}

void DrawCable(Graphics& g, POINT from, POINT to, const Color& color) {
    Pen pen(color, 3.5f);
    pen.SetStartCap(LineCapRound);
    pen.SetEndCap(LineCapRound);
    g.DrawBezier(&pen, PointF((REAL)from.x, (REAL)from.y),
                 PointF((REAL)from.x, (REAL)(from.y + 45)),
                 PointF((REAL)to.x, (REAL)(to.y + 45)),
                 PointF((REAL)to.x, (REAL)to.y));
}

// ---- Menus ----

std::vector<MenuItem> g_menuItems;

// Menu chrome follows the theme accent so dropdowns match the mixer.
COLORREF g_menuDotColor = RGB(155, 81, 224);
COLORREF g_menuHoverColor = RGB(86, 60, 130);
void SyncMenuThemeColors() {
    ThemePalette pal = CurrentPalette();
    g_menuDotColor = RGB((int)pal.accent.GetR(), (int)pal.accent.GetG(), (int)pal.accent.GetB());
    g_menuHoverColor = g_skin == SKIN_RATPAJAMA ? RGB(128, 38, 46) : RGB(86, 60, 130);
}

HFONT GetMenuFont() {
    static HFONT f = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    return f;
}

LRESULT HandleMenuMeasure(HWND hwnd, WPARAM wParam, LPARAM lParam) {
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

void HandleMenuDraw(WPARAM wParam, LPARAM lParam) {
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
