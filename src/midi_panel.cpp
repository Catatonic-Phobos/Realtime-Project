#define NOMINMAX
#include <windows.h>
#include "midi_panel.h"
#include "i18n.h"

using namespace Gdiplus;

namespace {

constexpr int kIn = MidiEngine::NUM_INPUTS;
constexpr int kOut = MidiEngine::NUM_OUTPUTS;
constexpr int kStrips = kIn + kOut;
constexpr uint64_t kLedHoldMs = 120;

int g_selectedMidiIn = -1;   // IN jack waiting for its OUT

struct Strip {
    RECT panel;
    RECT deviceBtn;
    POINT jack;
    RECT muteBtn;
};

// Same margins and group gap as the audio mixer so both panels line up
void Layout(const RECT& area, float s, Strip strips[kStrips]) {
    const int gap = (int)(30 * s);
    const int marginX = (int)(20 * s);
    const int stripW = (area.right - area.left - 2 * marginX - gap) / kStrips;
    const int top = area.top + (int)(12 * s);
    const int bottom = area.bottom - (int)(10 * s);
    const int pad = (int)(8 * s);

    for (int i = 0; i < kStrips; ++i) {
        const int x = area.left + marginX + i * stripW + (i >= kIn ? gap : 0);
        const int w = stripW - pad;
        Strip& st = strips[i];
        st.panel = { x, top, x + w, bottom };
        st.deviceBtn = { x + pad, top + (int)(30 * s), x + w - pad, top + (int)(60 * s) };
        st.jack = { x + w / 2, st.deviceBtn.bottom + (int)(22 * s) };
        st.muteBtn = { x + pad, bottom - (int)(32 * s), x + w - pad, bottom - (int)(8 * s) };
    }
}

RECT GroupBox(const Strip* strips, int first, int count, float s) {
    RECT box = strips[first].panel;
    box.right = strips[first + count - 1].panel.right;
    InflateRect(&box, (int)(10 * s), (int)(8 * s));
    return box;
}

std::wstring NetLabel(const MidiEngine& midi, int netPort) {
    std::wstring label = L"RTP-MIDI " + std::to_wstring(midi.GetNetworkPort(netPort));
    if (midi.GetNetworkState(netPort) == MidiEngine::NetState::PortBusy) label += L" (UDP busy)";
    return label;
}

std::wstring StripLabel(const MidiEngine& midi, bool isInput, int idx) {
    if (isInput) {
        const MidiEngine::Source src = midi.GetInputSource(idx);
        if (src.type == MidiEngine::SourceType::Network) return NetLabel(midi, src.netPort);
        if (src.type == MidiEngine::SourceType::Device) return src.device;
        return TR(T_ChooseIn);
    }
    const std::wstring name = midi.GetOutputDevice(idx);
    return name.empty() ? std::wstring(TR(T_ChooseOut)) : name;
}

void ShowSourceMenu(HWND hwnd, MidiEngine& midi, bool isInput, int idx, POINT screenPt) {
    SyncMenuThemeColors();
    const std::vector<std::wstring> devices =
        isInput ? MidiEngine::ListInputDevices() : MidiEngine::ListOutputDevices();
    const MidiEngine::Source src = isInput ? midi.GetInputSource(idx) : MidiEngine::Source{};
    const std::wstring current = isInput ? src.device : midi.GetOutputDevice(idx);
    const bool none = isInput ? src.type == MidiEngine::SourceType::None : current.empty();

    g_menuItems.clear();
    HMENU menu = CreatePopupMenu();
    auto add = [&](const std::wstring& text, int cmd, bool checked) {
        g_menuItems.push_back({ text, checked, false, false });
        AppendMenuW(menu, MF_OWNERDRAW, (UINT_PTR)cmd, (LPCWSTR)(intptr_t)(g_menuItems.size() - 1));
    };
    add(TR(T_None), 1, none);
    if (isInput)
        for (int p = 0; p < MidiEngine::NUM_NET_PORTS; ++p)
            add(NetLabel(midi, p), 10 + p,
                src.type == MidiEngine::SourceType::Network && src.netPort == p);
    for (size_t i = 0; i < devices.size(); ++i)
        add(devices[i], 100 + (int)i, !current.empty() && devices[i] == current);

    const int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN,
                                   screenPt.x, screenPt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
    g_menuItems.clear();

    if (cmd == 1) {
        if (isInput) midi.SetInputNone(idx);
        else midi.SetOutputDevice(idx, L"");
    } else if (isInput && cmd >= 10 && cmd < 10 + MidiEngine::NUM_NET_PORTS) {
        midi.SetInputNetwork(idx, cmd - 10);
    } else if (cmd >= 100 && cmd - 100 < (int)devices.size()) {
        if (isInput) midi.SetInputDevice(idx, devices[cmd - 100]);
        else midi.SetOutputDevice(idx, devices[cmd - 100]);
    }
}

constexpr wchar_t kStateKey[] = L"Software\\Patchbay\\Midi";

void PutString(HKEY key, const std::wstring& name, const std::wstring& value) {
    RegSetValueExW(key, name.c_str(), 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                   (DWORD)((value.size() + 1) * sizeof(wchar_t)));
}

std::wstring GetString(HKEY key, const std::wstring& name) {
    wchar_t buf[128] = {};
    DWORD cb = sizeof(buf) - sizeof(wchar_t), type = 0;
    if (RegQueryValueExW(key, name.c_str(), nullptr, &type, reinterpret_cast<BYTE*>(buf), &cb) != ERROR_SUCCESS ||
        type != REG_SZ) return L"";
    return buf;
}

void PutDword(HKEY key, const wchar_t* name, DWORD v) {
    RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), sizeof(v));
}

DWORD GetDword(HKEY key, const wchar_t* name) {
    DWORD v = 0, cb = sizeof(v);
    if (RegQueryValueExW(key, name, nullptr, nullptr, reinterpret_cast<BYTE*>(&v), &cb) != ERROR_SUCCESS) return 0;
    return v;
}

} // namespace

void SaveMidiState(const MidiEngine& midi) {
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kStateKey, 0, nullptr, 0, KEY_SET_VALUE,
                        nullptr, &key, nullptr) != ERROR_SUCCESS) return;
    DWORD routes = 0, inMute = 0, outMute = 0;
    for (int i = 0; i < kIn; ++i) {
        const MidiEngine::Source src = midi.GetInputSource(i);
        std::wstring v;
        if (src.type == MidiEngine::SourceType::Network) v = L"net:" + std::to_wstring(src.netPort);
        else if (src.type == MidiEngine::SourceType::Device) v = L"dev:" + src.device;
        PutString(key, L"In" + std::to_wstring(i + 1), v);
        if (midi.IsInputMuted(i)) inMute |= 1u << i;
        for (int o = 0; o < kOut; ++o)
            if (midi.IsRouted(i, o)) routes |= 1u << (i * kOut + o);
    }
    for (int o = 0; o < kOut; ++o) {
        PutString(key, L"Out" + std::to_wstring(o + 1), midi.GetOutputDevice(o));
        if (midi.IsOutputMuted(o)) outMute |= 1u << o;
    }
    PutDword(key, L"Routes", routes);
    PutDword(key, L"InMute", inMute);
    PutDword(key, L"OutMute", outMute);
    RegCloseKey(key);
}

void LoadMidiState(MidiEngine& midi) {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kStateKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        // First run: the two network lines on IN 1 and IN 2
        midi.SetInputNetwork(0, 0);
        midi.SetInputNetwork(1, 1);
        return;
    }
    const DWORD routes = GetDword(key, L"Routes");
    const DWORD inMute = GetDword(key, L"InMute");
    const DWORD outMute = GetDword(key, L"OutMute");
    for (int i = 0; i < kIn; ++i) {
        const std::wstring v = GetString(key, L"In" + std::to_wstring(i + 1));
        if (v.rfind(L"net:", 0) == 0 && v.size() > 4) midi.SetInputNetwork(i, v[4] - L'0');
        else if (v.rfind(L"dev:", 0) == 0) midi.SetInputDevice(i, v.substr(4));
    }
    for (int o = 0; o < kOut; ++o) {
        midi.SetOutputDevice(o, GetString(key, L"Out" + std::to_wstring(o + 1)));
        midi.SetOutputMuted(o, (outMute >> o) & 1);
    }
    for (int i = 0; i < kIn; ++i) {
        midi.SetInputMuted(i, (inMute >> i) & 1);
        for (int o = 0; o < kOut; ++o) midi.SetRoute(i, o, (routes >> (i * kOut + o)) & 1);
    }
    RegCloseKey(key);
}

void DrawMidiPanel(Graphics& g, const RECT& area, float s, MidiEngine& midi,
                   const MidiPanelFonts& fonts) {
    Strip strips[kStrips];
    Layout(area, s, strips);
    const ThemePalette pal = CurrentPalette();
    SolidBrush textWhite(Color(255, 232, 236, 242));

    DrawGroupPanel(g, GroupBox(strips, 0, kIn, s), s);
    DrawGroupPanel(g, GroupBox(strips, kIn, kOut, s), s);

    const uint64_t now = GetTickCount64();
    for (int i = 0; i < kStrips; ++i) {
        const bool isInput = i < kIn;
        const int idx = isInput ? i : i - kIn;
        const Strip& st = strips[i];
        const int w = st.panel.right - st.panel.left;
        const int h = st.panel.bottom - st.panel.top;

        SolidBrush panel(isInput ? Color(255, 35, 39, 46) : Color(255, 42, 37, 46));
        Pen border(Color(255, 62, 68, 78), 1.0f);
        g.FillRectangle(&panel, st.panel.left, st.panel.top, w, h);
        g.DrawRectangle(&border, st.panel.left, st.panel.top, w, h);

        wchar_t title[24];
        swprintf_s(title, isInput ? L"MIDI IN %d" : L"MIDI OUT %d", idx + 1);
        g.DrawString(title, -1, fonts.strip,
                     PointF((REAL)(st.panel.left + (int)(8 * s)), (REAL)(st.panel.top + (int)(6 * s))),
                     &textWhite);

        SolidBrush devFill(Color(255, 24, 27, 32));
        Pen devPen(isInput ? Color(255, 70, 130, 220) : pal.outBtnBorder, 1.2f);
        DrawRoundRect(g, st.deviceBtn, std::max(3, (int)(6 * s)), &devFill, &devPen);
        DrawStringFit(g, StripLabel(midi, isInput, idx), *fonts.body, st.deviceBtn,
                      textWhite, (int)(7 * s));

        // The jack itself is the activity LED
        const uint64_t tick = isInput ? midi.InputActivityTick(idx) : midi.OutputActivityTick(idx);
        const bool lit = tick && now - tick < kLedHoldMs;
        const bool selected = isInput && g_selectedMidiIn == idx;
        DrawJack(g, st.jack, std::max(7, (int)(11 * s)),
                 lit ? Color(255, 46, 200, 100) : Color(255, 16, 18, 22),
                 selected ? Color(255, 255, 215, 0)
                          : lit ? Color(255, 120, 255, 170) : Color(255, 165, 175, 190),
                 selected ? 3.0f : 2.0f);

        const bool muted = isInput ? midi.IsInputMuted(idx) : midi.IsOutputMuted(idx);
        SolidBrush muteFill(muted ? Color(255, 215, 55, 55) : Color(255, 55, 60, 68));
        DrawRoundRect(g, st.muteBtn, std::max(3, (int)(5 * s)), &muteFill, nullptr);
        DrawStringFit(g, L"MUTE", *fonts.btn, st.muteBtn, textWhite, (int)(4 * s));
    }

    const Color base[kIn] = {
        Color(255, 235, 87, 87), pal.cableIn2, Color(255, 242, 201, 76),
        Color(255, 39, 174, 96), Color(255, 47, 128, 237), pal.cableIn6
    };
    for (int in = 0; in < kIn; ++in)
        for (int out = 0; out < kOut; ++out)
            if (midi.IsRouted(in, out))
                DrawCable(g, strips[in].jack, strips[kIn + out].jack, base[in]);
}

void MidiPanelClick(HWND hwnd, POINT pt, const RECT& area, float s, MidiEngine& midi) {
    Strip strips[kStrips];
    Layout(area, s, strips);
    for (int i = 0; i < kStrips; ++i) {
        const bool isInput = i < kIn;
        const int idx = isInput ? i : i - kIn;
        const Strip& st = strips[i];

        if (PtInRect(&st.deviceBtn, pt)) {
            POINT screenPt = { st.deviceBtn.left, st.deviceBtn.bottom };
            ClientToScreen(hwnd, &screenPt);
            ShowSourceMenu(hwnd, midi, isInput, idx, screenPt);
            return;
        }
        const int dx = pt.x - st.jack.x, dy = pt.y - st.jack.y;
        if (dx * dx + dy * dy <= 14 * 14) {
            if (isInput) g_selectedMidiIn = (g_selectedMidiIn == idx) ? -1 : idx;
            else if (g_selectedMidiIn >= 0)
                midi.SetRoute(g_selectedMidiIn, idx, !midi.IsRouted(g_selectedMidiIn, idx));
            return;
        }
        if (PtInRect(&st.muteBtn, pt)) {
            if (isInput) midi.SetInputMuted(idx, !midi.IsInputMuted(idx));
            else midi.SetOutputMuted(idx, !midi.IsOutputMuted(idx));
            return;
        }
    }
}
