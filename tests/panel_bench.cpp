// Engine + the real panel window (60 fps redraw) + MIDI engine, as in the tray.
// usage: panel_bench <seconds> [monitor 0|1|2 for strip 0 after load] [window 0|1] [midi 0|1]
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include "wasapi_engine.h"
#include "midi_engine.h"
#include "mixer_gui.h"

int main(int argc, char** argv) {
    const int secs = argc > 1 ? atoi(argv[1]) : 15;
    const int mon = argc > 2 ? atoi(argv[2]) : -1;
    const int win = argc > 3 ? atoi(argv[3]) : 1;
    const int useMidi = argc > 4 ? atoi(argv[4]) : 1;
    setvbuf(stdout, nullptr, _IONBF, 0);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    WasapiEngine& e = WasapiEngine::Instance();
    e.Start(48000, 256);
    static MidiEngine midi;
    if (useMidi) midi.Start();
    SetMixerMidiEngine(&midi);
    std::thread panel;
    if (win) panel = std::thread([&] { ShowMixerWindow(nullptr, &e); });
    Sleep(4000);
    if (mon >= 0) e.GetInputChannel(0).monitor = (MonitorState)mon;
    Sleep(1500);
    const unsigned long long g0 = e.InputGlitches(0);
    Sleep(secs * 1000);
    printf("window=%d midi=%d monitor=%d: in0 discontinuities in %d s = %llu, in count %d, excl streams %d\n",
           win, useMidi, mon, secs, e.InputGlitches(0) - g0, e.NumInputs(), e.ExclusiveStreams());
    if (win) {
        HWND h = nullptr;
        while ((h = FindWindowExW(nullptr, h, L"AsioMixer6ChWindow", nullptr))) {
            DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
            if (pid == GetCurrentProcessId()) PostMessageW(h, WM_CLOSE, 0, 0);
        }
        panel.join();
    }
    ExitProcess(0);
}
