// Headless engine bench: input 0 = MACKIE capture, output 0 = Headphones.
// usage: engine_bench <monitor 0|1|2> <seconds> [exclusive 0|1]
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include "wasapi_engine.h"

int main(int argc, char** argv) {
    const int mon = argc > 1 ? atoi(argv[1]) : 2;
    const int secs = argc > 2 ? atoi(argv[2]) : 12;
    const int excl = argc > 3 ? atoi(argv[3]) : 1;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    WasapiEngine& e = WasapiEngine::Instance();
    e.SetAutoStrips(false);
    e.RefreshDevices();
    auto ins = e.GetInputDevices(), outs = e.GetOutputDevices();
    int mi = -1, ho = -1;
    for (size_t i = 0; i < ins.size(); ++i) if (ins[i].name.find(L"MACKIE") != std::wstring::npos) mi = (int)i;
    for (size_t i = 0; i < outs.size(); ++i) if (outs[i].name.find(L"Headphones") != std::wstring::npos) ho = (int)i;
    printf("MACKIE in idx %d, Headphones out idx %d, monitor=%d exclusive=%d\n", mi, ho, mon, excl);
    if (mi < 0 || ho < 0) return 2;
    e.SetExclusive(excl != 0);
    for (int i = 0; i < e.NumInputs(); ++i) { e.GetInputChannel(i).inputDeviceIndex = -1; }
    for (int o = 0; o < e.NumOutputs(); ++o) { e.GetOutputChannel(o).outputDeviceIndex = -1; }
    InputChannelConfig& in = e.GetInputChannel(0);
    in.inputDeviceIndex = mi; in.monitor = (MonitorState)mon; in.routedTo[0] = true;
    e.GetOutputChannel(0).outputDeviceIndex = ho;
    const int full = argc > 4 ? atoi(argv[4]) : 0;   // 1 = also Fender, Return(VB WINDOWS), NVIDIA out
    if (full) {
        int fi = -1, vb = -1, nv = -1;
        for (size_t i = 0; i < ins.size(); ++i) if (ins[i].name.find(L"FENDER") != std::wstring::npos) fi = (int)i;
        for (size_t i = 0; i < outs.size(); ++i) { if (outs[i].name.find(L"WINDOWS") != std::wstring::npos) vb = (int)i; if (outs[i].name.find(L"NVIDIA") != std::wstring::npos) nv = (int)i; }
        printf("fender %d, return(vb) %d, nvidia out %d\n", fi, vb, nv);
        InputChannelConfig& f = e.GetInputChannel(1); f.inputDeviceIndex = fi; f.monitor = (MonitorState)(argc > 5 ? atoi(argv[5]) : 1); f.routedTo[0] = true; f.routedTo[1] = true; in.routedTo[1] = true;
        InputChannelConfig& r = e.GetInputChannel(e.ReturnIndex()); r.inputDeviceIndex = vb; r.monitor = MonitorState::Off;
        e.GetOutputChannel(1).outputDeviceIndex = nv;
    }
    if (!e.Start(48000, 480)) { printf("start failed\n"); return 3; }
    Sleep(1500);
    const unsigned long long g0 = e.InputGlitches(0);
    printf("  per second  IN0 peak L/R  |  OUT0 peak L/R\n");
    const int sw = argc > 6 ? atoi(argv[6]) : -1;   // at this second flip IN0 to On while running
    for (int s = 0; s < secs; ++s) { Sleep(1000);
        if (s + 1 == sw) { e.GetInputChannel(0).monitor = MonitorState::On; printf("  -- switched to MON --\n"); }
        printf("  t=%2d  %.4f %.4f  |  %.4f %.4f\n", s + 1, e.GetInputChannel(0).peakL, e.GetInputChannel(0).peakR, e.GetOutputChannel(0).peakL, e.GetOutputChannel(0).peakR); }
    // glitch counters are published every 2 s by the engine
    Sleep(2500); printf("in0 discontinuities in %d s: %llu (excl streams %d)\n", secs, e.InputGlitches(0) - g0, e.ExclusiveStreams());
    e.Stop();
    return 0;
}
