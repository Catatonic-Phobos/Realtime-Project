#define NOMINMAX
#include <algorithm>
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
int g_shownIn = kIn;          // strips on screen (the "+"/"-" buttons change them)
int g_shownOut = kOut;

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
        // IN group hugs the left edge, OUT group the right edge
        const int x = i < kIn ? area.left + marginX + i * stripW
                              : area.right - marginX - (g_shownOut - (i - kIn)) * stripW;
        const int w = stripW - pad;
        Strip& st = strips[i];
        st.panel = { x, top, x + w, bottom };
        st.deviceBtn = { x + pad, top + (int)(30 * s), x + w - pad, top + (int)(60 * s) };
        st.jack = { x + w / 2, st.deviceBtn.bottom + (int)(22 * s) };
        st.muteBtn = { x + pad, bottom - (int)(32 * s), x + w - pad, bottom - (int)(8 * s) };
    }
}

RECT GroupBox(const Strip* strips, int first, int count, float s) {
    if (count < 1) count = 1;
    RECT box = strips[first].panel;
    box.right = strips[first + count - 1].panel.right;
    InflateRect(&box, (int)(10 * s), (int)(8 * s));
    return box;
}

// [+][-] on the top-right corner of each group box, like the audio mixer:
// b[0],b[1] = IN add/remove, b[2],b[3] = OUT add/remove
void GroupButtons(const Strip* strips, float s, RECT b[4]) {
    const int bw = std::max(18, (int)(20 * s)), bh = std::max(14, (int)(16 * s));
    const int pad = (int)(4 * s);
    for (int g = 0; g < 2; ++g) {
        const RECT box = g == 0 ? GroupBox(strips, 0, g_shownIn, s)
                                : GroupBox(strips, kIn, g_shownOut, s);
        b[g * 2 + 1] = { box.right - bw - pad, box.top - bh / 2, box.right - pad, box.top + bh / 2 };
        b[g * 2] = b[g * 2 + 1];
        OffsetRect(&b[g * 2], -(bw + pad), 0);
    }
}

// Adds a strip (taking the first local port not used yet) or drops the last one
void ChangeStripCount(MidiEngine& midi, bool input, bool add) {
    int& shown = input ? g_shownIn : g_shownOut;
    const int limit = input ? kIn : kOut;
    if (add) {
        if (shown >= limit) return;
        const int idx = shown++;
        const auto devs = input ? MidiEngine::ListInputDevices() : MidiEngine::ListOutputDevices();
        for (const std::wstring& d : devs) {
            bool used = false;
            for (int k = 0; k < limit; ++k)
                used |= input ? (midi.GetInputSource(k).type == MidiEngine::SourceType::Device &&
                                 midi.GetInputSource(k).device == d)
                              : midi.GetOutputDevice(k) == d;
            if (d.empty() || used) continue;
            if (input) midi.SetInputDevice(idx, d);
            else midi.SetOutputDevice(idx, d);
            break;
        }
    } else {
        if (shown <= 1) return;
        const int idx = --shown;
        if (input) {
            midi.SetInputNone(idx);
            if (g_selectedMidiIn == idx) g_selectedMidiIn = -1;
            for (int o = 0; o < kOut; ++o) midi.SetRoute(idx, o, false);
        } else {
            midi.SetOutputDevice(idx, L"");
            for (int i = 0; i < kIn; ++i) midi.SetRoute(i, idx, false);
        }
    }
    SaveMidiState(midi);
}

// One row per cable arriving at an OUT strip
struct RouteRow {
    int in, out;
    RECT row, mode, add, remove;
};

std::vector<RouteRow> RouteRows(const MidiEngine& midi, const Strip strips[kStrips], float s) {
    std::vector<RouteRow> rows;
    for (int out = 0; out < g_shownOut; ++out) {
        const Strip& st = strips[kIn + out];
        int count = 0;
        for (int in = 0; in < g_shownIn; ++in) count += midi.IsRouted(in, out);
        if (!count) continue;
        // Stacked on top of MUTE, growing upwards as cables are added
        const int top = st.jack.y + (int)(17 * s);
        const int bottom = st.muteBtn.top - (int)(4 * s);
        const int rowH = std::min((int)(22 * s), (bottom - top) / count);
        const int left = st.panel.left + (int)(5 * s);
        const int right = st.panel.right - (int)(5 * s);
        int y = bottom - rowH * count;
        for (int in = 0; in < g_shownIn; ++in) {
            if (!midi.IsRouted(in, out)) continue;
            RouteRow r = { in, out };
            const int b = y + rowH - 2;
            const int btn = (int)(18 * s);
            const int modeL = left + (int)(40 * s);
            const bool filtered = midi.IsRouteFiltered(in, out);
            r.row = { left, y, right, b };
            r.mode = { modeL, y, right, b };  // toggles MIDI ALL / channel list
            if (filtered) {
                r.remove = { right - btn, y, right, b };
                r.add = { r.remove.left - btn - 2, y, r.remove.left - 2, b };
                r.mode.right = r.add.left - 2;
            }
            rows.push_back(r);
            y += rowH;
        }
    }
    return rows;
}

// "1-4, 10"
std::wstring ChannelText(uint16_t mask) {
    std::wstring text;
    for (int c = 0; c < 16; ++c) {
        if (!(mask & (1u << c))) continue;
        int last = c;
        while (last < 15 && (mask & (1u << (last + 1)))) ++last;
        if (!text.empty()) text += L", ";
        text += std::to_wstring(c + 1);
        if (last > c) text += (last == c + 1 ? L", " : L"-") + std::to_wstring(last + 1);
        c = last;
    }
    return text.empty() ? std::wstring(L"-") : text;
}

// "+" lists the channels the cable does not pass yet, "-" the ones it does
void ShowChannelMenu(HWND hwnd, MidiEngine& midi, int in, int out, bool adding, POINT screenPt) {
    SyncMenuThemeColors();
    const uint16_t mask = midi.GetRouteChannels(in, out);
    g_menuItems.clear();
    HMENU menu = CreatePopupMenu();
    for (int c = 0; c < 16; ++c) {
        if (((mask >> c) & 1) == (adding ? 1 : 0)) continue;
        g_menuItems.push_back({ L"CH " + std::to_wstring(c + 1), false, false, false });
        AppendMenuW(menu, MF_OWNERDRAW, (UINT_PTR)(c + 1), (LPCWSTR)(intptr_t)(g_menuItems.size() - 1));
    }
    if (!g_menuItems.empty()) {
        const int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN,
                                       screenPt.x, screenPt.y, 0, hwnd, nullptr);
        if (cmd >= 1 && cmd <= 16) midi.SetRouteChannels(in, out, uint16_t(mask ^ (1u << (cmd - 1))));
    }
    DestroyMenu(menu);
    g_menuItems.clear();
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

std::wstring FilterName(int in, int out) {
    return L"Filter" + std::to_wstring(in + 1) + L"_" + std::to_wstring(out + 1);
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
        for (int o = 0; o < kOut; ++o) {
            if (midi.IsRouted(i, o)) routes |= 1u << (i * kOut + o);
            PutDword(key, FilterName(i, o).c_str(),
                     midi.GetRouteChannels(i, o) | (midi.IsRouteFiltered(i, o) ? 0x10000u : 0u));
        }
    }
    for (int o = 0; o < kOut; ++o) {
        PutString(key, L"Out" + std::to_wstring(o + 1), midi.GetOutputDevice(o));
        if (midi.IsOutputMuted(o)) outMute |= 1u << o;
    }
    PutDword(key, L"ShownIn", g_shownIn);
    PutDword(key, L"ShownOut", g_shownOut);
    PutDword(key, L"Routes", routes);
    PutDword(key, L"InMute", inMute);
    PutDword(key, L"OutMute", outMute);
    RegCloseKey(key);
}

// Local MIDI ports of this computer fill the empty strips by themselves and
// get cabled to every output that is not the same device (no feedback loops).
static void AutoFillLocalPorts(MidiEngine& midi) {
    const auto inDevs = MidiEngine::ListInputDevices();
    const auto outDevs = MidiEngine::ListOutputDevices();
    std::vector<std::wstring> usedIn, usedOut;
    for (int i = 0; i < kIn; ++i) {
        const MidiEngine::Source s = midi.GetInputSource(i);
        if (s.type == MidiEngine::SourceType::Device) usedIn.push_back(s.device);
    }
    for (int o = 0; o < kOut; ++o) usedOut.push_back(midi.GetOutputDevice(o));
    auto has = [](const std::vector<std::wstring>& v, const std::wstring& n) {
        return std::find(v.begin(), v.end(), n) != v.end();
    };

    std::vector<int> newIn;
    size_t next = 0;
    for (int i = 0; i < g_shownIn && next < inDevs.size(); ++i) {
        if (midi.GetInputSource(i).type != MidiEngine::SourceType::None) continue;
        while (next < inDevs.size() && (inDevs[next].empty() || has(usedIn, inDevs[next]))) ++next;
        if (next >= inDevs.size()) break;
        midi.SetInputDevice(i, inDevs[next]);
        usedIn.push_back(inDevs[next]);
        newIn.push_back(i);
    }
    std::vector<int> newOut;
    next = 0;
    for (int o = 0; o < g_shownOut && next < outDevs.size(); ++o) {
        if (!midi.GetOutputDevice(o).empty()) continue;
        while (next < outDevs.size() && (outDevs[next].empty() || has(usedOut, outDevs[next]))) ++next;
        if (next >= outDevs.size()) break;
        midi.SetOutputDevice(o, outDevs[next]);
        usedOut.push_back(outDevs[next]);
        newOut.push_back(o);
    }
    for (int i : newIn)
        for (int o = 0; o < kOut; ++o) {
            const std::wstring out = midi.GetOutputDevice(o);
            if (!out.empty() && out != midi.GetInputSource(i).device) midi.SetRoute(i, o, true);
        }
    for (int o : newOut)
        for (int i = 0; i < kIn; ++i) {
            const MidiEngine::Source s = midi.GetInputSource(i);
            if (s.type == MidiEngine::SourceType::Device && s.device != midi.GetOutputDevice(o))
                midi.SetRoute(i, o, true);
        }
}

// Shows only the strips that have something on them (at least 2 IN, 1 OUT)
static void ShrinkToUsed(const MidiEngine& midi) {
    int in = 2, out = 1;
    for (int i = 0; i < kIn; ++i)
        if (midi.GetInputSource(i).type != MidiEngine::SourceType::None) in = std::max(in, i + 1);
    for (int o = 0; o < kOut; ++o)
        if (!midi.GetOutputDevice(o).empty()) out = std::max(out, o + 1);
    g_shownIn = in;
    g_shownOut = out;
}

void LoadMidiState(MidiEngine& midi) {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kStateKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        // First run: the two network lines on IN 1 and IN 2, then the local ports
        midi.SetInputNetwork(0, 0);
        midi.SetInputNetwork(1, 1);
        g_shownIn = kIn; g_shownOut = kOut;
        AutoFillLocalPorts(midi);
        ShrinkToUsed(midi);
        return;
    }
    const DWORD shownIn = GetDword(key, L"ShownIn"), shownOut = GetDword(key, L"ShownOut");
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
        for (int o = 0; o < kOut; ++o) {
            const DWORD filter = GetDword(key, FilterName(i, o).c_str()); // 0 = MIDI ALL
            midi.SetRouteChannels(i, o, uint16_t(filter));
            midi.SetRouteFiltered(i, o, (filter & 0x10000u) != 0);
            midi.SetRoute(i, o, (routes >> (i * kOut + o)) & 1);
        }
    }
    RegCloseKey(key);
    if (shownIn >= 1 && shownIn <= (DWORD)kIn && shownOut >= 1 && shownOut <= (DWORD)kOut) {
        g_shownIn = (int)shownIn;      // saved layout
        g_shownOut = (int)shownOut;
    } else {                           // saved by an older version: no counts yet
        ShrinkToUsed(midi);
    }
    AutoFillLocalPorts(midi);
}

void DrawMidiPanel(Graphics& g, const RECT& area, float s, MidiEngine& midi,
                   const MidiPanelFonts& fonts) {
    Strip strips[kStrips];
    Layout(area, s, strips);
    const ThemePalette pal = CurrentPalette();
    SolidBrush textWhite(Color(255, 232, 236, 242));

    DrawGroupPanel(g, GroupBox(strips, 0, g_shownIn, s), s);
    DrawGroupPanel(g, GroupBox(strips, kIn, g_shownOut, s), s);
    {
        RECT b[4];
        GroupButtons(strips, s, b);
        const wchar_t* label[4] = { L"+", L"-", L"+", L"-" };
        for (int k = 0; k < 4; ++k) DrawSmallButton(g, b[k], label[k], *fonts.btn, textWhite, s);
    }

    const uint64_t now = GetTickCount64();
    for (int i = 0; i < kStrips; ++i) {
        const bool isInput = i < kIn;
        const int idx = isInput ? i : i - kIn;
        if (idx >= (isInput ? g_shownIn : g_shownOut)) continue;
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
    for (int in = 0; in < g_shownIn; ++in)
        for (int out = 0; out < g_shownOut; ++out)
            if (midi.IsRouted(in, out))
                DrawCable(g, strips[in].jack, strips[kIn + out].jack, base[in]);

    for (const RouteRow& r : RouteRows(midi, strips, s)) {
        const int radius = std::max(2, (int)(4 * s));
        SolidBrush rowFill(Color(255, 24, 27, 32));
        SolidBrush btnFill(Color(255, 55, 60, 68));
        Pen cablePen(base[r.in], 1.2f);
        DrawRoundRect(g, r.row, radius, &rowFill, &cablePen);
        RECT name = { r.row.left, r.row.top, r.mode.left, r.row.bottom };
        DrawStringFit(g, L"IN " + std::to_wstring(r.in + 1), *fonts.body, name, textWhite, (int)(2 * s));
        DrawRoundRect(g, r.mode, radius, &btnFill, nullptr);
        if (!midi.IsRouteFiltered(r.in, r.out)) {
            DrawStringFit(g, L"MIDI ALL", *fonts.btn, r.mode, textWhite, (int)(2 * s));
            continue;
        }
        DrawStringFit(g, L"CH " + ChannelText(midi.GetRouteChannels(r.in, r.out)), *fonts.body, r.mode,
                      textWhite, 1);
        DrawRoundRect(g, r.add, radius, &btnFill, nullptr);
        DrawStringFit(g, L"+", *fonts.btn, r.add, textWhite, 1);
        DrawRoundRect(g, r.remove, radius, &btnFill, nullptr);
        DrawStringFit(g, L"\x2212", *fonts.btn, r.remove, textWhite, 1);
    }
}

void MidiPanelClick(HWND hwnd, POINT pt, const RECT& area, float s, MidiEngine& midi) {
    Strip strips[kStrips];
    Layout(area, s, strips);
    {
        RECT b[4];
        GroupButtons(strips, s, b);
        for (int k = 0; k < 4; ++k)
            if (PtInRect(&b[k], pt)) {
                ChangeStripCount(midi, k < 2, k % 2 == 0);
                return;
            }
    }
    for (const RouteRow& r : RouteRows(midi, strips, s)) {
        if (!PtInRect(&r.row, pt)) continue;
        const bool filtered = midi.IsRouteFiltered(r.in, r.out);
        if (PtInRect(&r.mode, pt)) {
            // Leaving MIDI ALL with an empty list starts at channel 1
            if (!filtered && !midi.GetRouteChannels(r.in, r.out)) midi.SetRouteChannels(r.in, r.out, 1);
            midi.SetRouteFiltered(r.in, r.out, !filtered);
        } else if (filtered && (PtInRect(&r.add, pt) || PtInRect(&r.remove, pt))) {
            const bool adding = PtInRect(&r.add, pt) != FALSE;
            POINT screenPt = { adding ? r.add.left : r.remove.left, r.row.bottom };
            ClientToScreen(hwnd, &screenPt);
            ShowChannelMenu(hwnd, midi, r.in, r.out, adding, screenPt);
        }
        return;
    }
    for (int i = 0; i < kStrips; ++i) {
        const bool isInput = i < kIn;
        const int idx = isInput ? i : i - kIn;
        if (idx >= (isInput ? g_shownIn : g_shownOut)) continue;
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
