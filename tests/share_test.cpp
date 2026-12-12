// Two output strips on the same endpoint: both must end up open, and when one lets go the
// other must go back to exclusive. Reproduces "second strip on the Behringer is silent".
#include <windows.h>
#include <cstdio>
#include "wasapi_engine.h"

static int g_fail = 0;
static void Check(bool ok, const char* what) { printf("  %s: %s\n", ok ? "ok  " : "FAIL", what); if (!ok) ++g_fail; }

int main() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    WasapiEngine& e = WasapiEngine::Instance(); e.SetAutoStrips(false); e.RefreshDevices(); e.SetExclusive(true);
    auto outs = e.GetOutputDevices(); int hp = -1, nv = -1;
    for (size_t i = 0; i < outs.size(); ++i) { if (outs[i].name.find(L"Headphones") != std::wstring::npos) hp = (int)i; if (outs[i].name.find(L"NVIDIA") != std::wstring::npos) nv = (int)i; }
    if (hp < 0 || nv < 0) { printf("devices not found\n"); return 2; }
    for (int i = 0; i < e.NumInputs(); ++i) e.GetInputChannel(i).inputDeviceIndex = -1;
    for (int o = 0; o < e.NumOutputs(); ++o) e.GetOutputChannel(o).outputDeviceIndex = -1;
    e.GetOutputChannel(0).outputDeviceIndex = hp; e.GetOutputChannel(1).outputDeviceIndex = nv;
    if (!e.Start(48000, 480)) return 3;
    Sleep(1500);
    printf("start: OUT1 Headphones, OUT2 NVIDIA\n");
    Check(e.OpenStreams() == 2 && e.ExclusiveStreams() == 2, "both open, both exclusive");
    printf("OUT3 now also on Headphones\n");
    e.GetOutputChannel(2).outputDeviceIndex = hp; Sleep(1500);
    Check(e.OpenStreams() == 3, "all three strips open (the old bug left OUT3 without a stream)");
    Check(e.ExclusiveStreams() == 1, "only NVIDIA stays exclusive; the two Headphones strips share");
    printf("OUT1 lets go of Headphones\n");
    e.GetOutputChannel(0).outputDeviceIndex = -1; Sleep(1500);
    Check(e.OpenStreams() == 2, "two streams open");
    Check(e.ExclusiveStreams() == 2, "OUT3 goes back to exclusive on Headphones");
    printf("OUT1 comes back on Headphones, OUT3 lets go\n");
    e.GetOutputChannel(0).outputDeviceIndex = hp; e.GetOutputChannel(2).outputDeviceIndex = -1; Sleep(1500);
    Check(e.OpenStreams() == 2 && e.ExclusiveStreams() == 2, "OUT1 exclusive again");
    e.Stop();
    printf(g_fail ? "FAILED\n" : "share test: all checks passed\n");
    return g_fail ? 1 : 0;
}
