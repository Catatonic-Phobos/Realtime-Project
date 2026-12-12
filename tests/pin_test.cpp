// IN 1 / OUT 1 are fixed to the VB-Audio Virtual Cable endpoints. Does not open any stream.
#include <windows.h>
#include <cstdio>
#include "wasapi_engine.h"
static int g_fail = 0;
static void Check(bool ok, const char* w) { printf("  %s: %s\n", ok ? "ok  " : "FAIL", w); if (!ok) ++g_fail; }
int main() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    WasapiEngine& e = WasapiEngine::Instance(); e.SetAutoStrips(false);
    e.GetInputChannel(0).inputDeviceIndex = -1; e.GetOutputChannel(0).outputDeviceIndex = -1;
    e.RefreshDevices();
    auto ins = e.GetInputDevices(), outs = e.GetOutputDevices();
    const int i0 = e.GetInputChannel(0).inputDeviceIndex, o0 = e.GetOutputChannel(0).outputDeviceIndex;
    wprintf(L"IN 1 -> %s\nOUT 1 -> %s\n", i0 >= 0 ? ins[i0].name.c_str() : L"(none)", o0 >= 0 ? outs[o0].name.c_str() : L"(none)");
    Check(i0 >= 0 && ins[i0].name.find(L"VB-Audio Virtual Cable") != std::wstring::npos, "IN 1 is the VB-Cable capture");
    Check(o0 >= 0 && outs[o0].name.find(L"VB-Audio Virtual Cable") != std::wstring::npos, "OUT 1 is the VB-Cable render");
    Check(e.StripPinned(true, 0) && e.StripPinned(false, 0), "strip 0 reported as pinned");
    Check(!e.StripPinned(true, 1) && !e.StripPinned(false, 1), "other strips are free");
    e.GetInputChannel(1).inputDeviceIndex = -1; e.RefreshDevices();
    Check(e.GetInputChannel(0).inputDeviceIndex == i0, "stays after another refresh");
    printf(g_fail ? "FAILED\n" : "pin test: all checks passed\n"); return g_fail ? 1 : 0;
}
