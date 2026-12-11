#pragma once
// Look and feel shared by every REALTIMEProject panel (audio mixer and MIDI):
// skins, dot-matrix text, round shapes, jacks, cables and the dark menus.
// Include after <windows.h> with NOMINMAX defined.
#include <windows.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using Gdiplus::Color;

// ---- Skin (persisted in HKCU\Software\Patchbay) ----
// One switch drives both the palette and the bat caps: 0 = Default, 1 = Ratpajama.
enum SkinId { SKIN_CLASSIC = 0, SKIN_RATPAJAMA = 1 };
extern int g_skin;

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

ThemePalette CurrentPalette();
void LoadUiPrefs();
void SaveUiPref(const wchar_t* name, int value);

// Fonts are costly to build at 30 FPS; keep one set alive and rebuild only
// when the element scale changes (i.e. on resize).
struct GuiFonts {
    Gdiplus::Font* title = nullptr;
    Gdiplus::Font* strip = nullptr;
    Gdiplus::Font* body = nullptr;
    Gdiplus::Font* btn = nullptr;
    float scale = -1.0f;

    void Ensure(float s) {
        if (title && fabsf(s - scale) < 0.02f) return;
        delete title; delete strip; delete body; delete btn;
        Gdiplus::FontFamily family(L"Segoe UI");
        title = new Gdiplus::Font(&family, 26.0f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        strip = new Gdiplus::Font(&family, 13.0f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        body = new Gdiplus::Font(&family, 10.0f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        btn   = new Gdiplus::Font(&family, 11.0f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        scale = s;
    }

    // Must run before GdiplusShutdown: fonts do not survive it, and the panel
    // can be reopened in the same process.
    void Release() {
        delete title; delete strip; delete body; delete btn;
        title = strip = body = btn = nullptr;
        scale = -1.0f;
    }
};

void DrawStringFit(Gdiplus::Graphics& g, const std::wstring& text, const Gdiplus::Font& font,
                   const RECT& r, const Gdiplus::Brush& brush, int insetX);
int PixelTextWidth(const std::wstring& text, float cellF);
void DrawPixelText(Gdiplus::Graphics& g, const std::wstring& text, int cx, int cy,
                   float cellF, const Color& col, const Color& accentCol = Color(),
                   wchar_t accentCh = 0, bool baselineAlign = false);
void ClearPixelTextCache();   // free cached bitmaps when a window closes
void DrawBat(Gdiplus::Graphics& g, const RECT& r, const Color& fill);

void DrawRoundRect(Gdiplus::Graphics& g, const RECT& r, int rad,
                   const Gdiplus::Brush* fill, const Gdiplus::Pen* pen);
void DrawGroupPanel(Gdiplus::Graphics& g, const RECT& box, float scale);
void DrawSmallButton(Gdiplus::Graphics& g, const RECT& r, const wchar_t* label,
                     const Gdiplus::Font& font, const Gdiplus::Brush& text, float scale);
void DrawJack(Gdiplus::Graphics& g, POINT center, int radius, const Color& fill,
              const Color& ring, float ringWidth);
void DrawCable(Gdiplus::Graphics& g, POINT from, POINT to, const Color& color);

// ---- Dark owner-drawn popup menus ----
// Fill g_menuItems, append with MF_OWNERDRAW using the item index as data, and
// forward WM_MEASUREITEM / WM_DRAWITEM to the two handlers.
// Dark owner-drawn menu state; WM_MEASUREITEM/WM_DRAWITEM read these
// while TrackPopupMenu's modal loop runs on the mixer window. Used by both
// the device dropdowns and the top menu bar.
struct MenuItem {
    std::wstring text;
    bool checked = false;   // purple/accent dot on the left
    bool separator = false; // painted as a thin line, cannot be selected
    bool disabled = false;  // gray text, skipped by keyboard navigation
};
extern std::vector<MenuItem> g_menuItems;
void SyncMenuThemeColors();
LRESULT HandleMenuMeasure(HWND hwnd, WPARAM wParam, LPARAM lParam);
void HandleMenuDraw(WPARAM wParam, LPARAM lParam);
