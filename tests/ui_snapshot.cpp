// Renders the mixer off-screen (both skins, three sizes) so a refactor of the
// drawing code can be proven pixel-identical:
//   ui_snapshot <outDir>      writes one .bmp per case and prints its hash
// The engine is never started and nothing is written to the registry.
#include "../src/mixer_gui.cpp"

#include <cstdio>

static UINT64 Render(WasapiEngine& engine, int w, int h, const wchar_t* path) {
    BITMAPINFO bi = {};
    bi.bmiHeader = { sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB };
    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(dc, bmp);
    RECT rc = { 0, 0, w, h };
    DrawMixer(dc, rc);
    GdiFlush();

    UINT64 hash = 1469598103934665603ULL;
    const auto* p = static_cast<const unsigned char*>(bits);
    for (size_t i = 0; i < (size_t)w * h * 4; ++i) { hash ^= p[i]; hash *= 1099511628211ULL; }

    BITMAPFILEHEADER fh = {};
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(fh) + sizeof(BITMAPINFOHEADER);
    fh.bfSize = fh.bfOffBits + w * h * 4;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"wb") == 0 && f) {
        fwrite(&fh, sizeof(fh), 1, f);
        fwrite(&bi.bmiHeader, sizeof(BITMAPINFOHEADER), 1, f);
        fwrite(bits, 4, (size_t)w * h, f);
        fclose(f);
    }
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    return hash;
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) { printf("usage: ui_snapshot <outDir>\n"); return 2; }
    CreateDirectoryW(argv[1], nullptr);

    GdiplusStartupInput in;
    ULONG_PTR token = 0;
    GdiplusStartup(&token, &in, nullptr);

    WasapiEngine& e = WasapiEngine::Instance();
    g_engine = &e;
    // A fixed state that touches every drawing branch
    e.GetInputChannel(0).routedTo[0] = true;
    e.GetInputChannel(1).routedTo[1] = true;
    e.GetInputChannel(e.ReturnIndex()).routedTo[1] = true;
    e.GetInputChannel(1).monitor = MonitorState::DawOnly;
    e.GetInputChannel(2).monitor = MonitorState::Off;
    e.GetInputChannel(2).monoFold = true;
    e.GetInputChannel(0).peakL = 0.5f;
    e.GetInputChannel(0).peakR = 0.9f;
    e.GetOutputChannel(0).peakL = 0.7f;
    e.GetOutputChannel(1).mutedL = true;
    e.SetMasterMuted(false);
    e.SetMasterGain(0.6f);
    g_selectedInputForPatch = 3;
    g_menuHover = 1;

    const int sizes[][2] = { { 1920, 700 }, { 1400, 700 }, { 1000, 560 } };
    for (int skin = 0; skin < 2; ++skin) {
        g_skin = skin;
        for (const auto& s : sizes) {
            wchar_t path[MAX_PATH];
            swprintf_s(path, L"%s\\skin%d_%dx%d.bmp", argv[1], skin, s[0], s[1]);
            printf("skin%d %dx%d %016llx\n", skin, s[0], s[1], Render(e, s[0], s[1], path));
        }
    }

    // Unified window (MIDI engine configured but not started)
    MidiEngine midi;
    midi.SetInputNetwork(0, 0);
    midi.SetInputNetwork(1, 1);
    midi.SetOutputDevice(0, L"AKAI Wolf");
    midi.SetOutputDevice(1, L"MINI 25 PRO");
    midi.SetRoute(0, 0, true);
    midi.SetRoute(1, 1, true);
    midi.SetInputMuted(2, true);
    midi.SetRoute(1, 0, true);
    midi.SetRouteChannels(0, 0, (1u << 0) | (1u << 9));
    midi.SetRouteFiltered(0, 0, true);
    for (int i = 0; i < 6; ++i) midi.SetRoute(i, 2, true);
    midi.SetRouteChannels(5, 2, 0x5555);
    midi.SetRouteFiltered(5, 2, true);
    SetMixerMidiEngine(&midi);
    g_menuHover = -1;
    g_selectedInputForPatch = -1;
    const struct { const wchar_t* name; bool audio, mid; int skin, w, h; } views[] = {
        { L"both", true, true, 0, 1400, 800 }, { L"both_small", true, true, 1, 1130, 540 },
        { L"midi", false, true, 0, 1400, 700 }, { L"hd", true, true, 0, 1920, 1010 }, { L"audio", true, false, 0, 1400, 700 },
    };
    for (const auto& v : views) {
        g_showAudio = v.audio; g_showMidi = v.mid; g_skin = v.skin;
        wchar_t path[MAX_PATH];
        swprintf_s(path, L"%s\\view_%s.bmp", argv[1], v.name);
        Render(e, v.w, v.h, path);
    }
    return 0;
}

