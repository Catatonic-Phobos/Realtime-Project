// Same layout as the user's screen: IN1 SAMPLER(VB), IN2 FENDER, IN3 MACKIE, RETURN(VB WINDOWS);
// OUT1 WINDOWS(VB), OUT2 Speaker(NVIDIA), OUT3 Headphones(Behringer). Route IN3 -> OUT3, MON.
#include <windows.h>
#include <cstdio>
#include "wasapi_engine.h"
int main() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    WasapiEngine& e = WasapiEngine::Instance(); e.SetAutoStrips(false); e.RefreshDevices(); e.SetExclusive(true);
    auto ins = e.GetInputDevices(), outs = e.GetOutputDevices();
    auto findIn = [&](const wchar_t* s) { for (size_t i = 0; i < ins.size(); ++i) if (ins[i].name.find(s) != std::wstring::npos) return (int)i; return -1; };
    auto findOut = [&](const wchar_t* s) { for (size_t i = 0; i < outs.size(); ++i) if (outs[i].name.find(s) != std::wstring::npos) return (int)i; return -1; };
    const int sampler = findIn(L"SAMPLER"), fender = findIn(L"FENDER"), mackie = findIn(L"MACKIE");
    const int vbOut = findOut(L"WINDOWS"), nv = findOut(L"NVIDIA"), hp = findOut(L"Headphones");
    printf("sampler %d fender %d mackie %d | vb %d nvidia %d headphones %d\n", sampler, fender, mackie, vbOut, nv, hp);
    for (int i = 0; i < e.NumInputs(); ++i) e.GetInputChannel(i).inputDeviceIndex = -1;
    for (int o = 0; o < e.NumOutputs(); ++o) e.GetOutputChannel(o).outputDeviceIndex = -1;
    const int ret = e.ReturnIndex(); printf("return strip index %d, strips in %d out %d\n", ret, e.NumInputs(), e.NumOutputs());
    e.GetInputChannel(0).inputDeviceIndex = sampler; e.GetInputChannel(0).monitor = MonitorState::Off;
    e.GetInputChannel(1).inputDeviceIndex = fender;  e.GetInputChannel(1).monitor = MonitorState::On;
    e.GetInputChannel(2).inputDeviceIndex = mackie;  e.GetInputChannel(2).monitor = MonitorState::On;
    e.GetInputChannel(ret).inputDeviceIndex = vbOut; e.GetInputChannel(ret).monitor = MonitorState::On;
    e.GetOutputChannel(0).outputDeviceIndex = vbOut; e.GetOutputChannel(1).outputDeviceIndex = nv; e.GetOutputChannel(2).outputDeviceIndex = hp;
    e.GetInputChannel(2).routedTo[2] = true;
    e.GetOutputChannel(1).mutedL = e.GetOutputChannel(1).mutedR = true;
    if (!e.Start(48000, 480)) return 3;
    Sleep(1500);
    printf("open streams %d, exclusive %d | IN3 excl %d, OUT3 excl %d\n", e.OpenStreams(), e.ExclusiveStreams(), (int)e.StripExclusive(true, 2), (int)e.StripExclusive(false, 2));
    for (int s = 1; s <= 8; ++s) { Sleep(1000);
        printf("  t=%d  IN3 peak %.4f %.4f | OUT3 peak %.4f %.4f  glitches in3=%llu\n", s, e.GetInputChannel(2).peakL, e.GetInputChannel(2).peakR,
               e.GetOutputChannel(2).peakL, e.GetOutputChannel(2).peakR, e.InputGlitches(2)); }
    e.Stop(); return 0;
}
