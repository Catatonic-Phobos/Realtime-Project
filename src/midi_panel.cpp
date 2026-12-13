#define NOMINMAX
#include <algorithm>
#include <cwchar>
#include <windows.h>
#include "midi_panel.h"
#include "display_panel.h"
#include "i18n.h"

using namespace Gdiplus;

namespace {

constexpr int kIn = MidiEngine::NUM_INPUTS;
constexpr int kOut = MidiEngine::NUM_OUTPUTS;
constexpr int kVisible = 3;            // strips on screen per group; the rest scrolls
constexpr int kLegacyIn = 6;           // layout of the 1.5.6 registry format
constexpr int kLegacyOut = 3;
constexpr uint64_t kLedHoldMs = 120;

// Side 0 = MIDI IN group (left), side 1 = MIDI OUT group (right)
int g_count[2] = { 3, 3 };             // strips that exist
int g_scroll[2] = { 0, 0 };            // first visible strip
int g_drag = -1;                       // side whose scroll thumb is being dragged
int g_dragGrab = 0;

constexpr int Cap(int side) { return side == 0 ? kIn : kOut; }

struct Strip {
    RECT panel;
    RECT deviceBtn;
    POINT jack;
    RECT muteBtn;
};

struct ScrollBar {
    bool visible = false;
    RECT bar{}, left{}, right{}, track{}, thumb{};
};

struct Geo {
    Strip strip[2][kVisible];
    int n[2] = { 0, 0 };               // visible strips per side
    RECT box[2];
    ScrollBar sb[2];
    RECT btn[4];                       // IN add/remove, OUT add/remove
    RECT visor;                        // free space between the groups
};

void ClampScroll(int side) {
    g_scroll[side] = std::clamp(g_scroll[side], 0, std::max(0, g_count[side] - kVisible));
}

Geo Compute(const RECT& area, float s) {
    Geo g;
    const int marginX = (int)(20 * s);
    const int width = area.right - area.left;
    const int visorW = width * 30 / 100;
    const int stripW = (width - 2 * marginX - visorW) / (2 * kVisible);
    const int sbH = std::max(12, (int)(14 * s));
    const int top = area.top + (int)(12 * s);
    const int bottom = area.bottom - (int)(10 * s) - sbH - (int)(12 * s);
    const int pad = (int)(8 * s);

    for (int side = 0; side < 2; ++side) {
        ClampScroll(side);
        const int n = std::clamp(g_count[side], 1, kVisible);
        g.n[side] = n;
        // IN group hugs the left edge, OUT group the right edge
        const int left = side == 0 ? area.left + marginX : area.right - marginX - n * stripW;
        for (int k = 0; k < n; ++k) {
            const int x = left + k * stripW;
            const int w = stripW - pad;
            Strip& st = g.strip[side][k];
            st.panel = { x, top, x + w, bottom };
            st.deviceBtn = { x + pad, top + (int)(30 * s), x + w - pad, top + (int)(60 * s) };
            st.jack = { x + w / 2, st.deviceBtn.bottom + (int)(22 * s) };
            st.muteBtn = { x + pad, bottom - (int)(32 * s), x + w - pad, bottom - (int)(8 * s) };
        }
        RECT box = g.strip[side][0].panel;
        box.right = g.strip[side][n - 1].panel.right;
        InflateRect(&box, (int)(10 * s), (int)(8 * s));
        g.box[side] = box;

        // [+][-] on the top-right corner, like the audio mixer
        const int bw = std::max(18, (int)(20 * s)), bh = std::max(14, (int)(16 * s));
        const int bp = (int)(4 * s);
        RECT rem = { box.right - bw - bp, box.top - bh / 2, box.right - bp, box.top + bh / 2 };
        RECT add = rem;
        OffsetRect(&add, -(bw + bp), 0);
        g.btn[side * 2] = add;
        g.btn[side * 2 + 1] = rem;

        ScrollBar& sb = g.sb[side];
        sb.visible = g_count[side] > kVisible;
        sb.bar = { box.left, box.bottom + (int)(6 * s), box.right, box.bottom + (int)(6 * s) + sbH };
        sb.left = { sb.bar.left, sb.bar.top, sb.bar.left + sbH, sb.bar.bottom };
        sb.right = { sb.bar.right - sbH, sb.bar.top, sb.bar.right, sb.bar.bottom };
        sb.track = { sb.left.right + 2, sb.bar.top, sb.right.left - 2, sb.bar.bottom };
        const int trackW = sb.track.right - sb.track.left;
        const int maxScroll = std::max(0, g_count[side] - kVisible);
        const int thumbW = std::min(trackW, std::max(sbH * 2, trackW * kVisible / std::max(1, g_count[side])));
        const int tx = maxScroll ? sb.track.left + (trackW - thumbW) * g_scroll[side] / maxScroll
                                 : sb.track.left;
        sb.thumb = { tx, sb.track.top, tx + thumbW, sb.track.bottom };
    }
    g.visor = { g.box[0].right + (int)(10 * s), top, g.box[1].left - (int)(10 * s), bottom };
    return g;
}

// ---------------------------------------------------------------------------
// Routes shown as rows inside the strips: an IN strip lists the OUTs it feeds,
// an OUT strip lists the INs it receives. Both are views of the same route.

struct RouteRow {
    int side;           // strip's side
    int idx;            // strip's index
    int other;          // index on the opposite side
    RECT row, label, mode, add, remove;
    int in() const { return side == 0 ? idx : other; }
    int out() const { return side == 0 ? other : idx; }
};
struct MoreLabel { RECT r; int hidden; };

bool Routed(const MidiEngine& midi, int side, int idx, int other) {
    return side == 0 ? midi.IsRouted(idx, other) : midi.IsRouted(other, idx);
}

void BuildRows(const MidiEngine& midi, const Geo& geo, float s,
               std::vector<RouteRow>& rows, std::vector<MoreLabel>& more) {
    for (int side = 0; side < 2; ++side) {
        for (int k = 0; k < geo.n[side]; ++k) {
            const int idx = g_scroll[side] + k;
            if (idx >= g_count[side]) continue;
            const Strip& st = geo.strip[side][k];
            std::vector<int> others;
            for (int o = 0; o < g_count[1 - side]; ++o)
                if (Routed(midi, side, idx, o)) others.push_back(o);
            const int total = (int)others.size();
            if (!total) continue;

            // Stacked on top of MUTE, growing upwards as routes are added
            const int top = st.jack.y + (int)(17 * s);
            const int bottom = st.muteBtn.top - (int)(4 * s);
            const int avail = bottom - top;
            const int maxRows = std::max(1, avail / std::max(10, (int)(14 * s)));
            const int shown = total > maxRows ? std::max(1, maxRows - 1) : total;
            const bool hasMore = total > shown;
            const int slots = shown + (hasMore ? 1 : 0);
            const int rowH = std::min((int)(22 * s), avail / slots);
            const int left = st.panel.left + (int)(5 * s);
            const int right = st.panel.right - (int)(5 * s);
            int y = bottom - rowH * slots;
            for (int r = 0; r < shown; ++r) {
                RouteRow row = { side, idx, others[r] };
                const int b = y + rowH - 2;
                const int btn = (int)(18 * s);
                const int modeL = left + (int)(44 * s);
                const bool filtered = midi.IsRouteFiltered(row.in(), row.out());
                row.row = { left, y, right, b };
                row.label = { left, y, modeL, b };
                row.mode = { modeL, y, right, b };      // toggles MIDI ALL / channel list
                if (filtered) {
                    row.remove = { right - btn, y, right, b };
                    row.add = { row.remove.left - btn - 2, y, row.remove.left - 2, b };
                    row.mode.right = row.add.left - 2;
                }
                rows.push_back(row);
                y += rowH;
            }
            if (hasMore) more.push_back({ { left, y, right, y + rowH - 2 }, total - shown });
        }
    }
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

// "+" lists the channels the route does not pass yet, "-" the ones it does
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
    if (midi.GetNetworkState(netPort) == MidiEngine::NetState::PortBusy) label += std::wstring(L" ") + TR(T_UdpBusy);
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

// The jack of a strip: pick which strip of the other side to connect to
void ShowConnectMenu(HWND hwnd, MidiEngine& midi, int side, int idx, POINT screenPt) {
    SyncMenuThemeColors();
    g_menuItems.clear();
    HMENU menu = CreatePopupMenu();
    for (int o = 0; o < g_count[1 - side]; ++o) {
        if (Routed(midi, side, idx, o)) continue;
        g_menuItems.push_back({ std::wstring(side == 0 ? L"OUT " : L"IN ") + std::to_wstring(o + 1) +
                                L" - " + StripLabel(midi, side == 1, o), false, false, false });
        AppendMenuW(menu, MF_OWNERDRAW, (UINT_PTR)(1000 + o), (LPCWSTR)(intptr_t)(g_menuItems.size() - 1));
    }
    if (!g_menuItems.empty()) {
        const int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN,
                                       screenPt.x, screenPt.y, 0, hwnd, nullptr);
        if (cmd >= 1000) {
            const int o = cmd - 1000;
            if (side == 0) midi.SetRoute(idx, o, true);
            else midi.SetRoute(o, idx, true);
        }
    }
    DestroyMenu(menu);
    g_menuItems.clear();
}

// Adds a strip (taking the first local port not used yet) or drops the last one
void ChangeStripCount(MidiEngine& midi, int side, bool add) {
    int& count = g_count[side];
    if (add) {
        if (count >= Cap(side)) return;
        const int idx = count++;
        g_scroll[side] = std::max(0, count - kVisible);   // show the new strip
        const auto devs = side == 0 ? MidiEngine::ListInputDevices() : MidiEngine::ListOutputDevices();
        for (const std::wstring& d : devs) {
            bool used = false;
            for (int k = 0; k < idx && !used; ++k)
                used = side == 0 ? (midi.GetInputSource(k).type == MidiEngine::SourceType::Device &&
                                    midi.GetInputSource(k).device == d)
                                 : midi.GetOutputDevice(k) == d;
            if (d.empty() || used) continue;
            if (side == 0) midi.SetInputDevice(idx, d);
            else midi.SetOutputDevice(idx, d);
            break;
        }
    } else {
        if (count <= 1) return;
        const int idx = --count;
        if (side == 0) {
            midi.SetInputNone(idx);
            for (int o = 0; o < kOut; ++o) midi.SetRoute(idx, o, false);
        } else {
            midi.SetOutputDevice(idx, L"");
            for (int i = 0; i < kIn; ++i) midi.SetRoute(i, idx, false);
        }
        ClampScroll(side);
    }
    SaveMidiState(midi);
}

Color RouteColor(int in, const ThemePalette& pal) {
    const Color base[6] = {
        Color(255, 235, 87, 87), pal.cableIn2, Color(255, 242, 201, 76),
        Color(255, 39, 174, 96), Color(255, 47, 128, 237), pal.cableIn6
    };
    return base[in % 6];
}

// ---------------------------------------------------------------------------
// Registry state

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

void PutDword(HKEY key, const std::wstring& name, DWORD v) {
    RegSetValueExW(key, name.c_str(), 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), sizeof(v));
}

DWORD GetDword(HKEY key, const std::wstring& name) {
    DWORD v = 0, cb = sizeof(v);
    if (RegQueryValueExW(key, name.c_str(), nullptr, nullptr, reinterpret_cast<BYTE*>(&v), &cb) != ERROR_SUCCESS) return 0;
    return v;
}

std::wstring Num(const wchar_t* prefix, int n) { return prefix + std::to_wstring(n); }
std::wstring Pair(const wchar_t* prefix, int in, int out) {
    return prefix + std::to_wstring(in + 1) + L"_" + std::to_wstring(out + 1);
}

// Local MIDI ports of this computer fill the empty strips by themselves and
// get routed to every output that is not the same device (no feedback loops).
void AutoFillLocalPorts(MidiEngine& midi) {
    const auto inDevs = MidiEngine::ListInputDevices();
    const auto outDevs = MidiEngine::ListOutputDevices();
    std::vector<std::wstring> usedIn, usedOut;
    for (int i = 0; i < g_count[0]; ++i) {
        const MidiEngine::Source s = midi.GetInputSource(i);
        if (s.type == MidiEngine::SourceType::Device) usedIn.push_back(s.device);
    }
    for (int o = 0; o < g_count[1]; ++o) usedOut.push_back(midi.GetOutputDevice(o));
    auto has = [](const std::vector<std::wstring>& v, const std::wstring& n) {
        return std::find(v.begin(), v.end(), n) != v.end();
    };

    std::vector<int> newIn, newOut;
    size_t next = 0;
    for (int i = 0; i < g_count[0] && next < inDevs.size(); ++i) {
        if (midi.GetInputSource(i).type != MidiEngine::SourceType::None) continue;
        while (next < inDevs.size() && (inDevs[next].empty() || has(usedIn, inDevs[next]))) ++next;
        if (next >= inDevs.size()) break;
        midi.SetInputDevice(i, inDevs[next]);
        usedIn.push_back(inDevs[next]);
        newIn.push_back(i);
    }
    next = 0;
    for (int o = 0; o < g_count[1] && next < outDevs.size(); ++o) {
        if (!midi.GetOutputDevice(o).empty()) continue;
        while (next < outDevs.size() && (outDevs[next].empty() || has(usedOut, outDevs[next]))) ++next;
        if (next >= outDevs.size()) break;
        midi.SetOutputDevice(o, outDevs[next]);
        usedOut.push_back(outDevs[next]);
        newOut.push_back(o);
    }
    for (int i : newIn)
        for (int o = 0; o < g_count[1]; ++o) {
            const std::wstring out = midi.GetOutputDevice(o);
            if (!out.empty() && out != midi.GetInputSource(i).device) midi.SetRoute(i, o, true);
        }
    for (int o : newOut)
        for (int i = 0; i < g_count[0]; ++i) {
            const MidiEngine::Source s = midi.GetInputSource(i);
            if (s.type == MidiEngine::SourceType::Device && s.device != midi.GetOutputDevice(o))
                midi.SetRoute(i, o, true);
        }
}

// Show only the strips that have something on them (at least 3 per group)
void ShrinkToUsed(const MidiEngine& midi) {
    int in = kVisible, out = kVisible;
    for (int i = 0; i < kIn; ++i)
        if (midi.GetInputSource(i).type != MidiEngine::SourceType::None) in = std::max(in, i + 1);
    for (int o = 0; o < kOut; ++o)
        if (!midi.GetOutputDevice(o).empty()) out = std::max(out, o + 1);
    g_count[0] = in;
    g_count[1] = out;
}

} // namespace

void SaveMidiState(const MidiEngine& midi) {
    RegDeleteTreeW(HKEY_CURRENT_USER, kStateKey);   // routes are written from scratch
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kStateKey, 0, nullptr, 0, KEY_SET_VALUE,
                        nullptr, &key, nullptr) != ERROR_SUCCESS) return;
    PutDword(key, L"CountIn", g_count[0]);
    PutDword(key, L"CountOut", g_count[1]);
    for (int i = 0; i < g_count[0]; ++i) {
        const MidiEngine::Source src = midi.GetInputSource(i);
        std::wstring v;
        if (src.type == MidiEngine::SourceType::Network) v = L"net:" + std::to_wstring(src.netPort);
        else if (src.type == MidiEngine::SourceType::Device) v = L"dev:" + src.device;
        PutString(key, Num(L"In", i + 1), v);
        if (midi.IsInputMuted(i)) PutDword(key, Num(L"InMute", i + 1), 1);
    }
    for (int o = 0; o < g_count[1]; ++o) {
        PutString(key, Num(L"Out", o + 1), midi.GetOutputDevice(o));
        if (midi.IsOutputMuted(o)) PutDword(key, Num(L"OutMute", o + 1), 1);
    }
    for (int i = 0; i < g_count[0]; ++i)
        for (int o = 0; o < g_count[1]; ++o) {
            if (!midi.IsRouted(i, o)) continue;
            PutDword(key, Pair(L"Route", i, o), 1);
            const bool filtered = midi.IsRouteFiltered(i, o);
            const DWORD mask = midi.GetRouteChannels(i, o);
            if (filtered || mask) PutDword(key, Pair(L"Filter", i, o), mask | (filtered ? 0x10000u : 0u));
        }
    RegCloseKey(key);
}

void LoadMidiState(MidiEngine& midi) {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kStateKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        // First run: the two network lines on IN 1 and IN 2, then the local ports
        midi.SetInputNetwork(0, 0);
        midi.SetInputNetwork(1, 1);
        g_count[0] = kIn; g_count[1] = kOut;
        AutoFillLocalPorts(midi);
        ShrinkToUsed(midi);
        return;
    }
    auto setSource = [&](int i, const std::wstring& v) {
        if (v.rfind(L"net:", 0) == 0 && v.size() > 4) midi.SetInputNetwork(i, v[4] - L'0');
        else if (v.rfind(L"dev:", 0) == 0) midi.SetInputDevice(i, v.substr(4));
    };

    const DWORD countIn = GetDword(key, L"CountIn"), countOut = GetDword(key, L"CountOut");
    if (countIn >= 1 && countOut >= 1) {
        g_count[0] = (int)std::min<DWORD>(countIn, kIn);
        g_count[1] = (int)std::min<DWORD>(countOut, kOut);
        for (int i = 0; i < g_count[0]; ++i) {
            setSource(i, GetString(key, Num(L"In", i + 1)));
            midi.SetInputMuted(i, GetDword(key, Num(L"InMute", i + 1)) != 0);
        }
        for (int o = 0; o < g_count[1]; ++o) {
            midi.SetOutputDevice(o, GetString(key, Num(L"Out", o + 1)));
            midi.SetOutputMuted(o, GetDword(key, Num(L"OutMute", o + 1)) != 0);
        }
        // Route{in}_{out} and Filter{in}_{out}, 1-based; only routed pairs are stored
        struct Item { int in, out; DWORD v; };
        std::vector<Item> routes, filters;
        for (DWORD idx = 0;; ++idx) {
            wchar_t name[64];
            DWORD len = 64, type = 0, data = 0, cb = sizeof(data);
            const LONG r = RegEnumValueW(key, idx, name, &len, nullptr, &type,
                                         reinterpret_cast<BYTE*>(&data), &cb);
            if (r == ERROR_NO_MORE_ITEMS) break;
            if (r != ERROR_SUCCESS || type != REG_DWORD) continue;
            int a = 0, b = 0;
            if (swscanf_s(name, L"Route%d_%d", &a, &b) == 2) routes.push_back({ a - 1, b - 1, data });
            else if (swscanf_s(name, L"Filter%d_%d", &a, &b) == 2) filters.push_back({ a - 1, b - 1, data });
        }
        RegCloseKey(key);
        for (const Item& f : filters) {
            if (f.in < 0 || f.in >= kIn || f.out < 0 || f.out >= kOut) continue;
            midi.SetRouteChannels(f.in, f.out, uint16_t(f.v));
            midi.SetRouteFiltered(f.in, f.out, (f.v & 0x10000u) != 0);
        }
        for (const Item& r : routes)
            if (r.in >= 0 && r.in < kIn && r.out >= 0 && r.out < kOut) midi.SetRoute(r.in, r.out, r.v != 0);
    } else {
        // 1.5.6 format: In1..In6, Out1..Out3, bit masks for routes and mutes
        const DWORD routes = GetDword(key, L"Routes");
        const DWORD inMute = GetDword(key, L"InMute");
        const DWORD outMute = GetDword(key, L"OutMute");
        for (int i = 0; i < kLegacyIn; ++i) {
            setSource(i, GetString(key, Num(L"In", i + 1)));
            midi.SetInputMuted(i, (inMute >> i) & 1);
        }
        for (int o = 0; o < kLegacyOut; ++o) {
            midi.SetOutputDevice(o, GetString(key, Num(L"Out", o + 1)));
            midi.SetOutputMuted(o, (outMute >> o) & 1);
        }
        for (int i = 0; i < kLegacyIn; ++i)
            for (int o = 0; o < kLegacyOut; ++o) {
                const DWORD filter = GetDword(key, Pair(L"Filter", i, o)); // 0 = MIDI ALL
                midi.SetRouteChannels(i, o, uint16_t(filter));
                midi.SetRouteFiltered(i, o, (filter & 0x10000u) != 0);
                midi.SetRoute(i, o, (routes >> (i * kLegacyOut + o)) & 1);
            }
        RegCloseKey(key);
        ShrinkToUsed(midi);
    }
    AutoFillLocalPorts(midi);
}

void DrawMidiPanel(Graphics& g, const RECT& area, float s, MidiEngine& midi,
                   const MidiPanelFonts& fonts) {
    const Geo geo = Compute(area, s);
    const ThemePalette pal = CurrentPalette();
    SolidBrush textWhite(Color(255, 232, 236, 242));
    DrawDisplay(g, geo.visor, s);

    DrawGroupPanel(g, geo.box[0], s);
    DrawGroupPanel(g, geo.box[1], s);
    {
        const wchar_t* label[4] = { L"+", L"-", L"+", L"-" };
        for (int k = 0; k < 4; ++k) DrawSmallButton(g, geo.btn[k], label[k], *fonts.btn, textWhite, s);
    }

    const uint64_t now = GetTickCount64();
    for (int side = 0; side < 2; ++side) {
        const bool isInput = side == 0;
        for (int k = 0; k < geo.n[side]; ++k) {
            const int idx = g_scroll[side] + k;
            if (idx >= g_count[side]) continue;
            const Strip& st = geo.strip[side][k];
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

            // The jack is the activity LED; click it to add a route
            const uint64_t tick = isInput ? midi.InputActivityTick(idx) : midi.OutputActivityTick(idx);
            const bool lit = tick && now - tick < kLedHoldMs;
            DrawJack(g, st.jack, std::max(7, (int)(11 * s)),
                     lit ? Color(255, 46, 200, 100) : Color(255, 16, 18, 22),
                     lit ? Color(255, 120, 255, 170) : Color(255, 165, 175, 190), 2.0f);

            const bool muted = isInput ? midi.IsInputMuted(idx) : midi.IsOutputMuted(idx);
            SolidBrush muteFill(muted ? Color(255, 215, 55, 55) : Color(255, 55, 60, 68));
            DrawRoundRect(g, st.muteBtn, std::max(3, (int)(5 * s)), &muteFill, nullptr);
            DrawStringFit(g, L"MUTE", *fonts.btn, st.muteBtn, textWhite, (int)(4 * s));
        }

        const ScrollBar& sb = geo.sb[side];
        if (!sb.visible) continue;
        const int radius = std::max(2, (int)(4 * s));
        SolidBrush trackFill(Color(255, 24, 27, 32)), thumbFill(Color(255, 232, 236, 242));
        SolidBrush arrowFill(Color(255, 55, 60, 68));
        DrawRoundRect(g, sb.track, radius, &trackFill, nullptr);
        DrawRoundRect(g, sb.thumb, radius, &thumbFill, nullptr);
        DrawRoundRect(g, sb.left, radius, &arrowFill, nullptr);
        DrawRoundRect(g, sb.right, radius, &arrowFill, nullptr);
        DrawStringFit(g, L"<", *fonts.btn, sb.left, textWhite, 1);
        DrawStringFit(g, L">", *fonts.btn, sb.right, textWhite, 1);
    }

    std::vector<RouteRow> rows;
    std::vector<MoreLabel> more;
    BuildRows(midi, geo, s, rows, more);
    for (const RouteRow& r : rows) {
        const int radius = std::max(2, (int)(4 * s));
        SolidBrush rowFill(Color(255, 24, 27, 32));
        SolidBrush btnFill(Color(255, 55, 60, 68));
        Pen routePen(RouteColor(r.in(), pal), 1.2f);
        DrawRoundRect(g, r.row, radius, &rowFill, &routePen);
        DrawStringFit(g, (r.side == 0 ? L"OUT " : L"IN ") + std::to_wstring(r.other + 1), *fonts.body,
                      r.label, textWhite, (int)(2 * s));
        DrawRoundRect(g, r.mode, radius, &btnFill, nullptr);
        if (!midi.IsRouteFiltered(r.in(), r.out())) {
            DrawStringFit(g, L"MIDI ALL", *fonts.btn, r.mode, textWhite, (int)(2 * s));
            continue;
        }
        DrawStringFit(g, L"CH " + ChannelText(midi.GetRouteChannels(r.in(), r.out())), *fonts.body,
                      r.mode, textWhite, 1);
        DrawRoundRect(g, r.add, radius, &btnFill, nullptr);
        DrawStringFit(g, L"+", *fonts.btn, r.add, textWhite, 1);
        DrawRoundRect(g, r.remove, radius, &btnFill, nullptr);
        DrawStringFit(g, L"\x2212", *fonts.btn, r.remove, textWhite, 1);
    }
    for (const MoreLabel& m : more)
        DrawStringFit(g, L"+" + std::to_wstring(m.hidden), *fonts.btn, m.r, textWhite, 1);
}

void MidiPanelClick(HWND hwnd, POINT pt, const RECT& area, float s, MidiEngine& midi) {
    const Geo geo = Compute(area, s);
    if (DisplayClick(pt, geo.visor)) return;

    for (int k = 0; k < 4; ++k)
        if (PtInRect(&geo.btn[k], pt)) {
            ChangeStripCount(midi, k / 2, k % 2 == 0);
            return;
        }

    for (int side = 0; side < 2; ++side) {
        const ScrollBar& sb = geo.sb[side];
        if (!sb.visible || !PtInRect(&sb.bar, pt)) continue;
        if (PtInRect(&sb.left, pt)) g_scroll[side]--;
        else if (PtInRect(&sb.right, pt)) g_scroll[side]++;
        else if (PtInRect(&sb.thumb, pt)) { g_drag = side; g_dragGrab = pt.x - sb.thumb.left; }
        else if (PtInRect(&sb.track, pt)) g_scroll[side] += pt.x < sb.thumb.left ? -kVisible : kVisible;
        ClampScroll(side);
        return;
    }

    std::vector<RouteRow> rows;
    std::vector<MoreLabel> more;
    BuildRows(midi, geo, s, rows, more);
    for (const RouteRow& r : rows) {
        if (!PtInRect(&r.row, pt)) continue;
        const bool filtered = midi.IsRouteFiltered(r.in(), r.out());
        if (PtInRect(&r.label, pt)) {
            midi.SetRoute(r.in(), r.out(), false);          // click the name: disconnect
        } else if (PtInRect(&r.mode, pt)) {
            // Leaving MIDI ALL with an empty list starts at channel 1
            if (!filtered && !midi.GetRouteChannels(r.in(), r.out())) midi.SetRouteChannels(r.in(), r.out(), 1);
            midi.SetRouteFiltered(r.in(), r.out(), !filtered);
        } else if (filtered && (PtInRect(&r.add, pt) || PtInRect(&r.remove, pt))) {
            const bool adding = PtInRect(&r.add, pt) != FALSE;
            POINT screenPt = { adding ? r.add.left : r.remove.left, r.row.bottom };
            ClientToScreen(hwnd, &screenPt);
            ShowChannelMenu(hwnd, midi, r.in(), r.out(), adding, screenPt);
        }
        return;
    }

    const int jackR = std::max(10, (int)(14 * s));
    for (int side = 0; side < 2; ++side) {
        for (int k = 0; k < geo.n[side]; ++k) {
            const int idx = g_scroll[side] + k;
            if (idx >= g_count[side]) continue;
            const Strip& st = geo.strip[side][k];
            const bool isInput = side == 0;
            if (PtInRect(&st.panel, pt)) DisplaySelectMidi(isInput, idx);

            if (PtInRect(&st.deviceBtn, pt)) {
                POINT screenPt = { st.deviceBtn.left, st.deviceBtn.bottom };
                ClientToScreen(hwnd, &screenPt);
                ShowSourceMenu(hwnd, midi, isInput, idx, screenPt);
                return;
            }
            const int dx = pt.x - st.jack.x, dy = pt.y - st.jack.y;
            if (dx * dx + dy * dy <= jackR * jackR) {
                POINT screenPt = { st.jack.x, st.jack.y + jackR };
                ClientToScreen(hwnd, &screenPt);
                ShowConnectMenu(hwnd, midi, side, idx, screenPt);
                return;
            }
            if (PtInRect(&st.muteBtn, pt)) {
                if (isInput) midi.SetInputMuted(idx, !midi.IsInputMuted(idx));
                else midi.SetOutputMuted(idx, !midi.IsOutputMuted(idx));
                return;
            }
        }
    }
}

bool MidiPanelDragging() { return g_drag >= 0 || DisplayDragging(); }

void MidiPanelDrag(POINT pt, const RECT& area, float s) {
    const Geo geo = Compute(area, s);
    if (DisplayDragging()) { DisplayDrag(pt, geo.visor); return; }
    if (g_drag < 0) return;
    const ScrollBar& sb = geo.sb[g_drag];
    const int trackW = sb.track.right - sb.track.left;
    const int thumbW = sb.thumb.right - sb.thumb.left;
    const int range = trackW - thumbW;
    const int maxScroll = std::max(0, g_count[g_drag] - kVisible);
    if (range <= 0 || !maxScroll) return;
    const int x = std::clamp((int)(pt.x - g_dragGrab - sb.track.left), 0, range);
    g_scroll[g_drag] = (x * maxScroll + range / 2) / range;
    ClampScroll(g_drag);
}

void MidiPanelEndDrag() { g_drag = -1; DisplayEndDrag(); }

bool MidiPanelWheel(POINT pt, const RECT& area, float s, int wheelDelta) {
    const Geo geo = Compute(area, s);
    if (DisplayWheel(pt, geo.visor, wheelDelta)) return true;
    for (int side = 0; side < 2; ++side) {
        RECT zone = geo.box[side];
        zone.bottom = geo.sb[side].bar.bottom;
        if (!PtInRect(&zone, pt)) continue;
        g_scroll[side] += wheelDelta > 0 ? -1 : 1;
        ClampScroll(side);
        return true;
    }
    return false;
}

void MidiPanelSetViewForTest(int countIn, int countOut, int scrollIn, int scrollOut) {
    g_count[0] = std::clamp(countIn, 1, kIn);
    g_count[1] = std::clamp(countOut, 1, kOut);
    g_scroll[0] = scrollIn;
    g_scroll[1] = scrollOut;
}
