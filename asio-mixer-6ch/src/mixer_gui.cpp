#define NOMINMAX
#include "mixer_gui.h"
#include <gdiplus.h>
#include <commdlg.h>
#include <algorithm>
#include <fstream>
#include <sstream>
#include <string>

using namespace Gdiplus;

static WasapiEngine* g_engine = nullptr;
static int g_draggingFaderStrip = -1; // 0..5 = IN, 6..8 = OUT
static int g_draggingFaderSide = 0;   // 0 = L, 1 = R
static int g_selectedInputForPatch = -1; // 0..5 when user clicks an IN jack
static const RECT g_saveBtnRect = { 940, 12, 1040, 38 };
static const RECT g_loadBtnRect = { 1050, 12, 1160, 38 };

struct StripLayout {
    RECT panel;
    RECT deviceBtn;
    POINT jackCenter;
    RECT faderTrackL;
    RECT faderTrackR;
    RECT muteBtnL;
    RECT muteBtnR;
};

static void ComputeLayout(const RECT& rc, StripLayout outStrips[10]) {
    int width = rc.right - rc.left;
    int height = rc.bottom - rc.top;
    int totalStrips = WasapiEngine::NUM_INPUTS + WasapiEngine::NUM_OUTPUTS; // 7 + 3 = 10
    int gapBetweenGroups = 24;
    int stripW = (width - 40 - gapBetweenGroups) / totalStrips;
    int stripTop = 50;
    int stripH = height - 70;

    for (int i = 0; i < totalStrips; ++i) {
        int extraX = (i >= WasapiEngine::NUM_INPUTS) ? gapBetweenGroups : 0;
        int x = 20 + i * stripW + extraX;
        int w = stripW - 8;

        StripLayout& s = outStrips[i];
        s.panel = { x, stripTop, x + w, stripTop + stripH };
        s.deviceBtn = { x + 8, stripTop + 34, x + w - 8, stripTop + 62 };
        s.jackCenter = { x + w / 2, stripTop + 90 };
        int leftX = x + w / 3;
        int rightX = x + (2 * w) / 3;
        s.faderTrackL = { leftX - 4, stripTop + 135, leftX + 4, stripTop + stripH - 60 };
        s.faderTrackR = { rightX - 4, stripTop + 135, rightX + 4, stripTop + stripH - 60 };
        s.muteBtnL = { leftX - 18, stripTop + stripH - 40, leftX + 18, stripTop + stripH - 14 };
        s.muteBtnR = { rightX - 18, stripTop + stripH - 40, rightX + 18, stripTop + stripH - 14 };
    }
}

static std::wstring TruncateName(const std::wstring& name, size_t maxLen = 14) {
    if (name.size() <= maxLen) return name;
    return name.substr(0, maxLen - 2) + L"..";
}

static void DrawMixer(HDC hdc, const RECT& rc) {
    Graphics g(hdc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);

    SolidBrush bgBrush(Color(255, 22, 24, 28));
    g.FillRectangle(&bgBrush, 0, 0, rc.right - rc.left, rc.bottom - rc.top);

    FontFamily fontFamily(L"Segoe UI");
    Font titleFont(&fontFamily, 14, FontStyleBold, UnitPixel);
    Font stripFont(&fontFamily, 12, FontStyleBold, UnitPixel);
    Font smallFont(&fontFamily, 10, FontStyleRegular, UnitPixel);
    Font btnFont(&fontFamily, 10, FontStyleBold, UnitPixel);

    SolidBrush textWhite(Color(255, 232, 236, 242));
    SolidBrush textDim(Color(255, 150, 160, 175));

    g.DrawString(L"Patchbay  •  6 IN / RETURN / MASTER", -1, &titleFont, PointF(20, 14), &textWhite);
    g.DrawString(L"Duplo-clique no fader = 0dB", -1, &smallFont, PointF(340, 17), &textDim);

    // Save / Load buttons
    SolidBrush saveBrush(Color(255, 45, 110, 180));
    SolidBrush loadBrush(Color(255, 60, 68, 80));
    g.FillRectangle(&saveBrush, g_saveBtnRect.left, g_saveBtnRect.top, g_saveBtnRect.right - g_saveBtnRect.left, g_saveBtnRect.bottom - g_saveBtnRect.top);
    g.FillRectangle(&loadBrush, g_loadBtnRect.left, g_loadBtnRect.top, g_loadBtnRect.right - g_loadBtnRect.left, g_loadBtnRect.bottom - g_loadBtnRect.top);
    g.DrawString(L"Salvar Rotas", -1, &btnFont, PointF((REAL)(g_saveBtnRect.left + 16), (REAL)(g_saveBtnRect.top + 6)), &textWhite);
    g.DrawString(L"Carregar Rotas", -1, &btnFont, PointF((REAL)(g_loadBtnRect.left + 14), (REAL)(g_loadBtnRect.top + 6)), &textWhite);

    StripLayout strips[10];
    ComputeLayout(rc, strips);

    Color cableColors[7] = {
        Color(255, 235, 87, 87),
        Color(255, 242, 153, 74),
        Color(255, 242, 201, 76),
        Color(255, 39, 174, 96),
        Color(255, 47, 128, 237),
        Color(255, 155, 81, 224),
        Color(255, 185, 95, 255) // Purple for Audio Return (CABLE)
    };

    for (int i = 0; i < 10; ++i) {
        bool isInput = (i < WasapiEngine::NUM_INPUTS);
        bool isReturn = (i == 6);
        bool isMasterOut = (!isInput && (i - WasapiEngine::NUM_INPUTS) == 2);
        bool isPurple = (isReturn || isMasterOut);
        int idx = isInput ? i : (i - WasapiEngine::NUM_INPUTS);
        const StripLayout& s = strips[i];
        int w = s.panel.right - s.panel.left;
        int h = s.panel.bottom - s.panel.top;

        // Panel (Purple tint for Audio Return & OUT 3 Master)
        Color panelColor = isPurple ? Color(255, 62, 34, 82)
                         : (isInput ? Color(255, 35, 39, 46) : Color(255, 42, 37, 46));
        SolidBrush stripBrush(panelColor);
        Pen borderPen(isPurple ? Color(255, 155, 81, 224) : Color(255, 62, 68, 78), 1.0f);
        g.FillRectangle(&stripBrush, s.panel.left, s.panel.top, w, h);
        g.DrawRectangle(&borderPen, s.panel.left, s.panel.top, w, h);

        // Title
        wchar_t title[24];
        if (isReturn) swprintf_s(title, L"RETURN");
        else if (isInput) swprintf_s(title, L"IN %d", idx + 1);
        else if (idx == 2) swprintf_s(title, L"MASTER");
        else swprintf_s(title, L"OUT %d", idx + 1);
        g.DrawString(title, -1, &stripFont, PointF((REAL)(s.panel.left + 8), (REAL)(s.panel.top + 8)), &textWhite);

        // Device selector button (Master OUT 3 is not selectable, it's the global Master)
        if (!isMasterOut) {
            SolidBrush devBtnBrush(Color(255, 24, 27, 32));
            Pen devBtnPen(isInput ? Color(255, 70, 130, 220) : Color(255, 210, 110, 70), 1.2f);
            g.FillRectangle(&devBtnBrush, s.deviceBtn.left, s.deviceBtn.top, s.deviceBtn.right - s.deviceBtn.left, s.deviceBtn.bottom - s.deviceBtn.top);
            g.DrawRectangle(&devBtnPen, s.deviceBtn.left, s.deviceBtn.top, s.deviceBtn.right - s.deviceBtn.left, s.deviceBtn.bottom - s.deviceBtn.top);

            std::wstring devLabel = isInput ? L"Escolher IN" : L"Escolher OUT";
            if (g_engine) {
                if (isInput) {
                    int devIdx = g_engine->GetInputChannel(idx).inputDeviceIndex;
                    const auto& devs = g_engine->GetInputDevices();
                    if (devIdx >= 0 && devIdx < (int)devs.size()) devLabel = TruncateName(devs[devIdx].name);
                } else {
                    int devIdx = g_engine->GetOutputChannel(idx).outputDeviceIndex;
                    const auto& devs = g_engine->GetOutputDevices();
                    if (devIdx >= 0 && devIdx < (int)devs.size()) devLabel = TruncateName(devs[devIdx].name);
                }
            }
            g.DrawString(devLabel.c_str(), -1, &smallFont, PointF((REAL)(s.deviceBtn.left + 5), (REAL)(s.deviceBtn.top + 7)), &textWhite);
        } else {
            SolidBrush masterBadge(Color(255, 95, 45, 130));
            g.FillRectangle(&masterBadge, s.deviceBtn.left, s.deviceBtn.top, s.deviceBtn.right - s.deviceBtn.left, s.deviceBtn.bottom - s.deviceBtn.top);
            g.DrawString(L"MASTER", -1, &btnFont, PointF((REAL)(s.deviceBtn.left + 22), (REAL)(s.deviceBtn.top + 7)), &textWhite);
        }

        // Jack socket
        SolidBrush jackOuter(Color(255, 16, 18, 22));
        bool selectedJack = (isInput && g_selectedInputForPatch == idx);
        Pen jackRing(selectedJack ? Color(255, 255, 215, 0) : Color(255, 165, 175, 190), selectedJack ? 3.0f : 2.0f);
        g.FillEllipse(&jackOuter, s.jackCenter.x - 11, s.jackCenter.y - 11, 22, 22);
        g.DrawEllipse(&jackRing, s.jackCenter.x - 11, s.jackCenter.y - 11, 22, 22);

        // Dual Faders (L / R)
        SolidBrush trackBrush(Color(255, 14, 15, 18));
        g.FillRectangle(&trackBrush, s.faderTrackL.left, s.faderTrackL.top, 8, s.faderTrackL.bottom - s.faderTrackL.top);
        g.FillRectangle(&trackBrush, s.faderTrackR.left, s.faderTrackR.top, 8, s.faderTrackR.bottom - s.faderTrackR.top);

        g.DrawString(L"L", -1, &smallFont, PointF((REAL)(s.faderTrackL.left), (REAL)(s.faderTrackL.top - 16)), &textDim);
        g.DrawString(L"R", -1, &smallFont, PointF((REAL)(s.faderTrackR.left), (REAL)(s.faderTrackR.top - 16)), &textDim);

        float gainL = 0.8f, gainR = 0.8f;
        bool mutedL = false, mutedR = false;
        float peakL = 0.0f, peakR = 0.0f;
        if (g_engine) {
            if (isMasterOut) {
                gainL = gainR = g_engine->GetMasterGain();
                mutedL = mutedR = g_engine->IsMasterMuted();
                peakL = std::max(g_engine->GetOutputChannel(0).peakL, g_engine->GetOutputChannel(1).peakL);
                peakR = std::max(g_engine->GetOutputChannel(0).peakR, g_engine->GetOutputChannel(1).peakR);
            } else if (isInput) {
                const auto& ch = g_engine->GetInputChannel(idx);
                gainL = ch.gainL; gainR = ch.gainR;
                mutedL = ch.mutedL; mutedR = ch.mutedR;
                peakL = ch.peakL; peakR = ch.peakR;
            } else {
                const auto& ch = g_engine->GetOutputChannel(idx);
                gainL = ch.gainL; gainR = ch.gainR;
                mutedL = ch.mutedL; mutedR = ch.mutedR;
                peakL = ch.peakL; peakR = ch.peakR;
            }
        }
        int faderH = s.faderTrackL.bottom - s.faderTrackL.top;
        int knobYL = s.faderTrackL.top + (int)((1.0f - gainL) * faderH);
        int knobYR = s.faderTrackR.top + (int)((1.0f - gainR) * faderH);

        // dB scale markings between L and R faders
        struct DbMark { float norm; const wchar_t* label; };
        const DbMark marks[] = {
            { 1.0f, L"+6" },
            { 0.8f, L" 0" },
            { 0.6f, L"-6" },
            { 0.4f, L"-12" },
            { 0.2f, L"-24" },
            { 0.0f, L"-∞" }
        };
        int scaleX = (s.faderTrackL.right + s.faderTrackR.left) / 2;
        Pen tickPen(Color(255, 95, 102, 115), 1.0f);
        for (const auto& m : marks) {
            int ty = s.faderTrackL.top + (int)((1.0f - m.norm) * faderH);
            g.DrawLine(&tickPen, scaleX - 8, ty, scaleX + 8, ty);
            g.DrawString(m.label, -1, &smallFont, PointF((REAL)(scaleX - 9), (REAL)(ty - 7)), &textDim);
        }

        // Fader caps
        SolidBrush knobBrush(Color(255, 215, 220, 230));
        Pen centerLine(Color(255, 30, 30, 35), 2.0f);

        g.FillRectangle(&knobBrush, s.faderTrackL.left - 9, knobYL - 6, 26, 12);
        g.DrawLine(&centerLine, s.faderTrackL.left - 7, knobYL, s.faderTrackL.left + 15, knobYL);

        g.FillRectangle(&knobBrush, s.faderTrackR.left - 9, knobYR - 6, 26, 12);
        g.DrawLine(&centerLine, s.faderTrackR.left - 7, knobYR, s.faderTrackR.left + 15, knobYR);

        // Dual Mute buttons (L / R)
        SolidBrush muteBrushL(mutedL ? Color(255, 215, 55, 55) : Color(255, 55, 60, 68));
        SolidBrush muteBrushR(mutedR ? Color(255, 215, 55, 55) : Color(255, 55, 60, 68));
        g.FillRectangle(&muteBrushL, s.muteBtnL.left, s.muteBtnL.top, s.muteBtnL.right - s.muteBtnL.left, s.muteBtnL.bottom - s.muteBtnL.top);
        g.FillRectangle(&muteBrushR, s.muteBtnR.left, s.muteBtnR.top, s.muteBtnR.right - s.muteBtnR.left, s.muteBtnR.bottom - s.muteBtnR.top);
        g.DrawString(L"M-L", -1, &btnFont, PointF((REAL)(s.muteBtnL.left + 8), (REAL)(s.muteBtnL.top + 6)), &textWhite);
        g.DrawString(L"M-R", -1, &btnFont, PointF((REAL)(s.muteBtnR.left + 8), (REAL)(s.muteBtnR.top + 6)), &textWhite);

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
        drawVertMeter(s.faderTrackL.right + 6, s.faderTrackL.top, 5, faderH, peakL);
        drawVertMeter(s.faderTrackR.right + 6, s.faderTrackR.top, 5, faderH, peakR);
    }

    // Draw patch cables from IN 1..6 to OUT 1..3 (multi-output)
    if (g_engine) {
        for (int inCh = 0; inCh < WasapiEngine::NUM_INPUTS; ++inCh) {
            for (int outCh = 0; outCh < WasapiEngine::NUM_OUTPUTS; ++outCh) {
                if (g_engine->GetInputChannel(inCh).routedTo[outCh]) {
                    POINT pStart = strips[inCh].jackCenter;
                    POINT pEnd = strips[WasapiEngine::NUM_INPUTS + outCh].jackCenter;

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

static void ShowDeviceMenu(HWND hwnd, bool isInput, int channelIdx, POINT screenPt) {
    if (!g_engine) return;
    g_engine->RefreshDevices();

    HMENU hMenu = CreatePopupMenu();
    const auto& devices = isInput ? g_engine->GetInputDevices() : g_engine->GetOutputDevices();

    AppendMenuW(hMenu, MF_STRING, 1, L"(Nenhum)");
    for (size_t i = 0; i < devices.size(); ++i) {
        AppendMenuW(hMenu, MF_STRING, 100 + i, devices[i].name.c_str());
    }

    int cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN,
                             screenPt.x, screenPt.y, 0, hwnd, nullptr);
    DestroyMenu(hMenu);

    if (cmd == 1) {
        if (isInput) g_engine->GetInputChannel(channelIdx).inputDeviceIndex = -1;
        else g_engine->GetOutputChannel(channelIdx).outputDeviceIndex = -1;
        InvalidateRect(hwnd, nullptr, FALSE);
    } else if (cmd >= 100) {
        int devIdx = cmd - 100;
        if (isInput) g_engine->GetInputChannel(channelIdx).inputDeviceIndex = devIdx;
        else g_engine->GetOutputChannel(channelIdx).outputDeviceIndex = devIdx;
        InvalidateRect(hwnd, nullptr, FALSE);
    }
}

static bool PtInCircle(POINT pt, POINT center, int radius) {
    int dx = pt.x - center.x;
    int dy = pt.y - center.y;
    return (dx * dx + dy * dy) <= (radius * radius);
}

static std::wstring GetLastPatchConfigPath() {
    wchar_t exePath[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring path(exePath);
    size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos) path = path.substr(0, slash + 1);
    return path + L"last_patch.txt";
}

static void SaveLastPatchPath(const wchar_t* filePath) {
    std::wofstream f(GetLastPatchConfigPath());
    if (f.is_open()) f << filePath;
}

static bool LoadRoutesFromFile(const wchar_t* filePath) {
    if (!g_engine) return false;
    std::wifstream in(filePath);
    if (!in.is_open()) return false;

    g_engine->RefreshDevices();
    std::wstring line;
    while (std::getline(in, line)) {
        std::wistringstream iss(line);
        std::wstring type;
        int idx = 0;
        iss >> type >> idx;
        if (type == L"IN" && idx >= 0 && idx < WasapiEngine::NUM_INPUTS) {
            auto& ch = g_engine->GetInputChannel(idx);
            int r0 = 0, r1 = 0, r2 = 0, mL = 0, mR = 0;
            iss >> ch.inputDeviceIndex >> r0 >> r1 >> r2 >> ch.gainL >> ch.gainR >> mL >> mR;
            ch.routedTo[0] = (r0 != 0); ch.routedTo[1] = (r1 != 0); ch.routedTo[2] = (r2 != 0);
            ch.mutedL = (mL != 0); ch.mutedR = (mR != 0);
        } else if (type == L"OUT" && idx >= 0 && idx < WasapiEngine::NUM_OUTPUTS) {
            auto& ch = g_engine->GetOutputChannel(idx);
            int mL = 0, mR = 0;
            iss >> ch.outputDeviceIndex >> ch.gainL >> ch.gainR >> mL >> mR;
            ch.mutedL = (mL != 0); ch.mutedR = (mR != 0);
        } else if (type == L"MASTER") {
            float mg = 0.8f; int mm = 0;
            iss >> mg >> mm;
            g_engine->SetMasterGain(mg);
            g_engine->SetMasterMuted(mm != 0);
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

    for (int i = 0; i < WasapiEngine::NUM_INPUTS; ++i) {
        const auto& ch = g_engine->GetInputChannel(i);
        out << L"IN " << i << L" " << ch.inputDeviceIndex << L" "
            << (ch.routedTo[0] ? 1 : 0) << L" " << (ch.routedTo[1] ? 1 : 0) << L" " << (ch.routedTo[2] ? 1 : 0) << L" "
            << ch.gainL << L" " << ch.gainR << L" " << (ch.mutedL ? 1 : 0) << L" " << (ch.mutedR ? 1 : 0) << L"\n";
    }
    for (int o = 0; o < WasapiEngine::NUM_OUTPUTS; ++o) {
        const auto& ch = g_engine->GetOutputChannel(o);
        out << L"OUT " << o << L" " << ch.outputDeviceIndex << L" "
            << ch.gainL << L" " << ch.gainR << L" " << (ch.mutedL ? 1 : 0) << L" " << (ch.mutedR ? 1 : 0) << L"\n";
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

    if (LoadRoutesFromFile(filePath)) {
        SaveLastPatchPath(filePath);
        InvalidateRect(hwnd, nullptr, FALSE);
    }
}

static LRESULT CALLBACK MixerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            SetTimer(hwnd, 1, 33, nullptr); // ~30 FPS meter refresh
            std::wifstream cfg(GetLastPatchConfigPath());
            std::wstring lastPath;
            if (cfg.is_open() && std::getline(cfg, lastPath) && !lastPath.empty()) {
                LoadRoutesFromFile(lastPath.c_str());
            }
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
        case WM_ERASEBKGND:
            return 1; // Prevent background erase flicker
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            int w = rc.right - rc.left;
            int h = rc.bottom - rc.top;

            HDC memDC = CreateCompatibleDC(hdc);
            HBITMAP memBmp = CreateCompatibleBitmap(hdc, w, h);
            HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

            DrawMixer(memDC, rc);
            BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);

            SelectObject(memDC, oldBmp);
            DeleteObject(memBmp);
            DeleteDC(memDC);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
            RECT rc;
            GetClientRect(hwnd, &rc);
            StripLayout strips[10];
            ComputeLayout(rc, strips);

            for (int i = 0; i < 10; ++i) {
                const StripLayout& s = strips[i];
                if (PtInRect(&s.panel, pt) && pt.y >= s.faderTrackL.top - 10 && pt.y <= s.faderTrackL.bottom + 10 && g_engine) {
                    int midX = (s.panel.left + s.panel.right) / 2;
                    bool isLeft = (pt.x < midX);
                    if (i == 9) {
                        g_engine->SetMasterGain(0.8f);
                    } else if (i < WasapiEngine::NUM_INPUTS) {
                        auto& ch = g_engine->GetInputChannel(i);
                        if (isLeft) ch.gainL = 0.8f; else ch.gainR = 0.8f;
                    } else {
                        auto& ch = g_engine->GetOutputChannel(i - WasapiEngine::NUM_INPUTS);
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
            if (PtInRect(&g_saveBtnRect, pt)) {
                SaveRoutesDialog(hwnd);
                return 0;
            }
            if (PtInRect(&g_loadBtnRect, pt)) {
                LoadRoutesDialog(hwnd);
                return 0;
            }
            RECT rc;
            GetClientRect(hwnd, &rc);
            StripLayout strips[10];
            ComputeLayout(rc, strips);

            for (int i = 0; i < 10; ++i) {
                bool isInput = (i < WasapiEngine::NUM_INPUTS);
                int idx = isInput ? i : (i - WasapiEngine::NUM_INPUTS);
                const StripLayout& s = strips[i];

                if (PtInRect(&s.deviceBtn, pt) && i != 9) {
                    POINT screenPt = { s.deviceBtn.left, s.deviceBtn.bottom };
                    ClientToScreen(hwnd, &screenPt);
                    ShowDeviceMenu(hwnd, isInput, idx, screenPt);
                    return 0;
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
                if ((PtInRect(&s.muteBtnL, pt) || PtInRect(&s.muteBtnR, pt)) && i == 9 && g_engine) {
                    g_engine->SetMasterMuted(!g_engine->IsMasterMuted());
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
        case WM_MOUSEMOVE: {
            if (g_draggingFaderStrip >= 0 && g_engine) {
                int my = (short)HIWORD(lParam);
                RECT rc;
                GetClientRect(hwnd, &rc);
                StripLayout strips[10];
                ComputeLayout(rc, strips);

                const StripLayout& s = strips[g_draggingFaderStrip];
                int faderH = s.faderTrackL.bottom - s.faderTrackL.top;
                float norm = std::clamp(1.0f - (float)(my - s.faderTrackL.top) / (float)faderH, 0.0f, 1.0f);

                if (g_draggingFaderStrip == 9) {
                    g_engine->SetMasterGain(norm);
                } else if (g_draggingFaderStrip < WasapiEngine::NUM_INPUTS) {
                    auto& ch = g_engine->GetInputChannel(g_draggingFaderStrip);
                    if (g_draggingFaderSide == 0) ch.gainL = norm; else ch.gainR = norm;
                } else {
                    auto& ch = g_engine->GetOutputChannel(g_draggingFaderStrip - WasapiEngine::NUM_INPUTS);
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
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void ShowMixerWindow(HWND parent, WasapiEngine* engine) {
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
        0, className, L"Patchbay",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 1180, 580,
        parent, nullptr, wc.hInstance, nullptr
    );

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    GdiplusShutdown(gdiplusToken);
}
