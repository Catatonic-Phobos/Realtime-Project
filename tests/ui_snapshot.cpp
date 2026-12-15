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
    midi.SetRoute(40, 50, true);          // high indices, reached by scrolling
    midi.SetRoute(7, 4, true);
    midi.SetRoute(7, 1, true);
    MidiPanelSetViewForTest(8, 5, 0, 0);
    SetMixerMidiEngine(&midi);
    g_menuHover = -1;
    g_selectedInputForPatch = -1;
    const struct { const wchar_t* name; bool audio, mid; int skin, w, h; } views[] = {
        { L"both", true, true, 0, 1400, 800 }, { L"both_small", true, true, 1, 1130, 540 },
        { L"midi", false, true, 0, 1400, 700 }, { L"hd", true, true, 0, 1920, 1010 }, { L"audio", true, false, 0, 1400, 700 },
    };
    g_showAudio = true; g_showMidi = true; g_skin = 0;
    {
        wchar_t p0[MAX_PATH];
        swprintf_s(p0, L"%s\\view_scroll0.bmp", argv[1]);
        Render(e, 1920, 1010, p0);
    }
    {   // display pages: HOME, then DEVICE on an audio strip and on a MIDI strip
        wchar_t p1[MAX_PATH];
        DisplaySetPageForTest(0);
        swprintf_s(p1, L"%s\\view_display_home.bmp", argv[1]);
        Render(e, 1920, 1010, p1);
        DisplaySelectAudio(true, 1);
        swprintf_s(p1, L"%s\\view_display_audio.bmp", argv[1]);
        Render(e, 1920, 1010, p1);
        DisplaySelectMidi(true, 0);
        swprintf_s(p1, L"%s\\view_display_midi.bmp", argv[1]);
        Render(e, 1920, 1010, p1);
        {   // EQ page with a shaped curve
            EqParams& q = e.GetInputChannel(1).eq;
            q.on = true;
            const float g[kEqBands] = { 5.0f, 3.0f, -6.0f, -8.0f, -2.0f, 4.0f, 7.5f, 2.0f };
            for (int b = 0; b < kEqBands; ++b) q.gain[b] = g[b];
            DisplaySelectAudio(true, 1);
            DisplaySetPageForTest(2);
            swprintf_s(p1, L"%s\\view_display_eq.bmp", argv[1]);
            Render(e, 1920, 1010, p1);
            q = EqParams();
        }
        {   // VIBE page, Hi-Tech selected
            e.GetInputChannel(1).gate.preset = 1;
            DisplaySelectAudio(true, 1);
            DisplaySetPageForTest(3);
            swprintf_s(p1, L"%s\\view_display_vibe.bmp", argv[1]);
            Render(e, 1920, 1010, p1);
            e.GetInputChannel(1).gate = GateParams();
        }
        {   // VIBE page of an OUT strip: compressor / limiter
            DynParams& dp = e.GetOutputChannel(1).dyn;
            dp.threshDb = -12.0f; dp.ratioIdx = 7; dp.autoMakeup = true;
            e.GetOutputChannel(1).grDb = -7.5f;
            DisplaySelectAudio(false, 1);
            DisplaySetPageForTest(3);
            swprintf_s(p1, L"%s\\view_display_vibe_out.bmp", argv[1]);
            Render(e, 1920, 1010, p1);
            dp = DynParams();
        }
        {   // padlock on OUT 2 locked, OUT 1 open
            DisplaySetPageForTest(0);
            e.GetOutputChannel(1).faderLock = true;
            swprintf_s(p1, L"%s\\view_lock.bmp", argv[1]);
            Render(e, 1920, 1010, p1);
            e.GetOutputChannel(1).faderLock = false;
        }
        DisplaySetPageForTest(0);
    }
    MidiPanelSetViewForTest(8, 5, 5, 2);   // scrolled to the end of both groups
    for (const auto& v : views) {
        g_showAudio = v.audio; g_showMidi = v.mid; g_skin = v.skin;
        wchar_t path[MAX_PATH];
        swprintf_s(path, L"%s\\view_%s.bmp", argv[1], v.name);
        Render(e, v.w, v.h, path);
    }
    for (int l = 0; l < kLangCount; ++l) {   // menu bar in every language, smallest window
        g_lang = l; g_showAudio = true; g_showMidi = true; g_skin = 0;
        wchar_t path[MAX_PATH];
        swprintf_s(path, L"%s\\lang_%d.bmp", argv[1], l);
        Render(e, 1130, 540, path);
    }
    g_lang = 0;
    {   // the layout of a small rig: 2 IN + Return, 3 OUT; padlock locked on OUT 2
        while (e.NumInputs() > 3) e.RemoveInputStrip(e.NumInputs() - 2);
        while (e.NumOutputs() > 3) e.RemoveOutputStrip(e.NumOutputs() - 1);
        g_showAudio = true; g_showMidi = true; g_skin = 0;
        e.GetOutputChannel(1).faderLock = true;
        wchar_t path[MAX_PATH];
        swprintf_s(path, L"%s\\view_small_rig.bmp", argv[1]);
        Render(e, 1920, 1010, path);
    }
    return 0;
}

