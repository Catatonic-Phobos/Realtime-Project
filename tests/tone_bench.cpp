// Real engine, simple tone: a 440 Hz / 110 Hz tone is played to the VB-Cable "WINDOWS" render endpoint,
// the engine's RETURN strip loops it back and routes it to ONE output at a time.
// usage: tone_bench <secs per phase> <amp>     phases: A = OUT 1 (Headphones), B = OUT 2 (NVIDIA)
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <avrt.h>
#include <cstdio>
#include <cmath>
#include <atomic>
#include <thread>
#include <vector>
#include "wasapi_engine.h"

static std::atomic<bool> g_stop{false};
static void ToneThread(const std::wstring& id, double amp) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* en = nullptr; CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en);
    IMMDevice* d = nullptr; if (FAILED(en->GetDevice(id.c_str(), &d))) { printf("tone: GetDevice failed\n"); return; }
    IAudioClient* c = nullptr; d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&c);
    WAVEFORMATEX w = {}; w.wFormatTag = WAVE_FORMAT_IEEE_FLOAT; w.nChannels = 2; w.nSamplesPerSec = 48000; w.wBitsPerSample = 32; w.nBlockAlign = 8; w.nAvgBytesPerSec = 48000 * 8;
    HRESULT hr = c->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, 2000000, 0, &w, nullptr);
    if (FAILED(hr)) { printf("tone: init failed 0x%08X\n", (unsigned)hr); return; }
    UINT32 bf = 0; c->GetBufferSize(&bf); IAudioRenderClient* r = nullptr; c->GetService(__uuidof(IAudioRenderClient), (void**)&r);
    c->Start(); double ph = 0; const DWORD t0 = GetTickCount();
    while (!g_stop) {
        UINT32 pad = 0; c->GetCurrentPadding(&pad); UINT32 n = bf - pad;
        if (n > 480) { BYTE* p; if (SUCCEEDED(r->GetBuffer(n, &p))) { float* f = (float*)p; const double hz = ((GetTickCount() - t0) / 1000) % 12 < 8 ? 440 : 110;
            for (UINT32 i = 0; i < n; ++i) { ph += 6.283185307179586 * hz / 48000.0; float s = (float)(amp * sin(ph)); f[i * 2] = f[i * 2 + 1] = s; } r->ReleaseBuffer(n, 0); } }
        Sleep(5);
    }
    c->Stop();
}

int main(int argc, char** argv) {
    const int secs = argc > 1 ? atoi(argv[1]) : 12; const double amp = argc > 2 ? atof(argv[2]) : 0.06;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    WasapiEngine& e = WasapiEngine::Instance(); e.SetAutoStrips(false); e.RefreshDevices();
    auto outs = e.GetOutputDevices(); int hp = -1, nv = -1, vb = -1;
    for (size_t i = 0; i < outs.size(); ++i) { if (outs[i].name.find(L"Headphones") != std::wstring::npos) hp = (int)i; if (outs[i].name.find(L"NVIDIA") != std::wstring::npos) nv = (int)i; if (outs[i].name.find(L"WINDOWS") != std::wstring::npos) vb = (int)i; }
    printf("headphones %d nvidia %d vb %d\n", hp, nv, vb); if (hp < 0 || nv < 0 || vb < 0) return 2;
    e.SetExclusive(true);
    for (int i = 0; i < e.NumInputs(); ++i) e.GetInputChannel(i).inputDeviceIndex = -1;
    for (int o = 0; o < e.NumOutputs(); ++o) e.GetOutputChannel(o).outputDeviceIndex = -1;
    InputChannelConfig& ret = e.GetInputChannel(e.ReturnIndex()); ret.inputDeviceIndex = vb; ret.monitor = MonitorState::On; ret.gainL = ret.gainR = 0.8f;
    e.GetOutputChannel(0).outputDeviceIndex = hp; e.GetOutputChannel(1).outputDeviceIndex = nv;
    for (int o = 0; o < 2; ++o) { e.GetOutputChannel(o).gainL = e.GetOutputChannel(o).gainR = 0.8f; }
    e.SetMasterGain(1.0f);
    std::thread tone(ToneThread, outs[vb].id, amp);
    if (!e.Start(48000, 480)) { printf("start failed\n"); return 3; }
    Sleep(1500);
    const int only = argc > 3 ? atoi(argv[3]) : -1;
    for (int ph = 0; ph < 2; ++ph) { if (only >= 0 && ph != only) continue;
        for (int o = 0; o < 2; ++o) ret.routedTo[o] = (o == ph);
        printf("PHASE %c: tone through the engine to %s for %d s\n", 'A' + ph, ph == 0 ? "OUT 1 (U-Phoria headphones)" : "OUT 2 (NVIDIA)", secs); fflush(stdout);
        for (int s = 0; s < secs; ++s) { Sleep(1000); }
        printf("  OUT peaks: %.3f %.3f | %.3f %.3f\n", e.GetOutputChannel(0).peakL, e.GetOutputChannel(0).peakR, e.GetOutputChannel(1).peakL, e.GetOutputChannel(1).peakR);
    }
    g_stop = true; tone.join(); e.Stop(); return 0;
}
