// Plays plain tones on an output endpoint in several WASAPI modes, with no mixer involved.
// Each variant is announced by N short beeps (N = variant number), then 440 Hz and 110 Hz at -20 dBFS.
// usage: out_probe [name substring, default Headphones]
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <avrt.h>
#include <cstdio>
#include <cmath>
#include <string>
#include <vector>
#include "../src/exclusive_stream.h"

struct Gen { double ph = 0; double f = 440, amp = 0.1; uint32_t rng = 1;
    float next() { ph += 6.283185307179586 * f / 48000.0; if (ph > 6.283185307179586) ph -= 6.283185307179586; return (float)(amp * sin(ph)); } };

// mode: 0 exclusive 16-bit poll 3ms x4 no dither; 1 same with dither (as the engine); 2 exclusive event 10 ms;
//       3 shared (auto convert); 4 exclusive poll 10ms x4 dither
static bool Play(IMMDevice* dev, int mode) {
    IAudioClient* c = nullptr; if (FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&c))) return false;
    WAVEFORMATEXTENSIBLE wf = {}; excl::Fmt fmt = excl::Fmt::F32; HRESULT hr;
    bool shared = mode == 3, ev = mode == 2;
    HANDLE hev = nullptr;
    if (shared) {
        WAVEFORMATEX* mix = nullptr; c->GetMixFormat(&mix);
        WAVEFORMATEX w = {}; w.wFormatTag = WAVE_FORMAT_IEEE_FLOAT; w.nChannels = 2; w.nSamplesPerSec = 48000; w.wBitsPerSample = 32;
        w.nBlockAlign = 8; w.nAvgBytesPerSec = 48000 * 8;
        memcpy(&wf, &w, sizeof(w)); fmt = excl::Fmt::F32;
        hr = c->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, 1000000, 0, &w, nullptr);
        CoTaskMemFree(mix);
    } else {
        if (!excl::FindFormat(c, 48000, false, wf, fmt)) { printf("   no exclusive format\n"); c->Release(); return false; }
        REFERENCE_TIME defP = 0, minP = 0; c->GetDevicePeriod(&defP, &minP);
        REFERENCE_TIME p = (mode == 0 || mode == 1) ? (std::max<REFERENCE_TIME>)(minP, 30000) : defP;
        REFERENCE_TIME b = ev ? p : p * 4;
        hr = c->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, ev ? AUDCLNT_STREAMFLAGS_EVENTCALLBACK : 0, b, p, &wf.Format, nullptr);
        if (hr == AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED) { UINT32 fr = 0; c->GetBufferSize(&fr); b = (REFERENCE_TIME)(10000000.0 * fr / 48000 + 0.5); c->Release(); c = nullptr;
            dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&c); hr = c->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, ev ? AUDCLNT_STREAMFLAGS_EVENTCALLBACK : 0, b, b, &wf.Format, nullptr); }
        if (ev && SUCCEEDED(hr)) { hev = CreateEventW(nullptr, FALSE, FALSE, nullptr); c->SetEventHandle(hev); }
    }
    if (FAILED(hr)) { printf("   init failed 0x%08X\n", (unsigned)hr); c->Release(); return false; }
    UINT32 bf = 0; c->GetBufferSize(&bf);
    IAudioRenderClient* r = nullptr; c->GetService(__uuidof(IAudioRenderClient), (void**)&r);
    printf("   %s %s, %d ch, buffer %u frames\n", shared ? "shared" : "exclusive", excl::Name(fmt), wf.Format.nChannels, bf);
    DWORD t = 0; HANDLE h = AvSetMmThreadCharacteristicsW(L"Pro Audio", &t);
    Gen g; std::vector<float> tmp; const int ch = wf.Format.nChannels;
    // prefill silence
    { BYTE* d; if (SUCCEEDED(r->GetBuffer(bf, &d))) r->ReleaseBuffer(bf, AUDCLNT_BUFFERFLAGS_SILENT); }
    c->Start();
    const DWORD t0 = GetTickCount(); unsigned long long frames = 0;
    while (GetTickCount() - t0 < 12500) {
        if (ev) WaitForSingleObject(hev, 100); else Sleep(1);
        UINT32 pad = 0; c->GetCurrentPadding(&pad); UINT32 n = ev ? bf : bf - pad; if (ev && pad) n = bf - pad; if (!n) continue;
        BYTE* d; if (FAILED(r->GetBuffer(n, &d))) continue;
        tmp.assign((size_t)n * ch, 0.0f);
        const double secs = (GetTickCount() - t0) / 1000.0;
        for (UINT32 f = 0; f < n; ++f) {
            float s = 0;
            if (secs < 1.6) { int beepIdx = (int)(secs / 0.3); if (beepIdx < mode + 1 && fmodf((float)secs, 0.3f) < 0.12f) { g.f = 1000; g.amp = 0.06; s = g.next(); } }
            else if (secs < 7.0) { g.f = 440; g.amp = 0.06; s = g.next(); }
            else { g.f = 110; g.amp = 0.06; s = g.next(); }
            for (int k = 0; k < ch; ++k) tmp[(size_t)f * ch + k] = s;
        }
        if (fmt == excl::Fmt::S16 && mode == 0) {      // plain rounding, no dither
            int16_t* o = (int16_t*)d; for (size_t i = 0; i < tmp.size(); ++i) o[i] = (int16_t)lrintf(tmp[i] * 32767.0f);
        } else excl::FromFloat(tmp.data(), fmt, tmp.size(), d);
        r->ReleaseBuffer(n, 0); frames += n;
    }
    c->Stop(); r->Release(); c->Release(); if (h) AvRevertMmThreadCharacteristics(h); if (hev) CloseHandle(hev);
    Sleep(500);
    return true;
}

int main(int argc, char** argv) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED); timeBeginPeriod(1);
    std::wstring want = L"Headphones"; if (argc > 1) want.assign(argv[1], argv[1] + strlen(argv[1]));
    IMMDeviceEnumerator* en = nullptr;
    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en);
    IMMDeviceCollection* col = nullptr; en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &col);
    UINT n = 0; col->GetCount(&n); IMMDevice* dev = nullptr;
    for (UINT i = 0; i < n; ++i) { IMMDevice* d = nullptr; col->Item(i, &d); IPropertyStore* ps = nullptr; d->OpenPropertyStore(STGM_READ, &ps);
        PROPVARIANT v; PropVariantInit(&v); ps->GetValue(PKEY_Device_FriendlyName, &v);
        if (v.pwszVal && std::wstring(v.pwszVal).find(want) != std::wstring::npos && !dev) { dev = d; wprintf(L"Using: %s\n", v.pwszVal); } else d->Release(); PropVariantClear(&v); ps->Release(); }
    if (!dev) { printf("device not found\n"); return 2; }
    const char* names[] = { "1: exclusive 16-bit, 3 ms x4, plain rounding", "2: exclusive 16-bit, 3 ms x4, dither (what Patchb@y does)",
                            "3: exclusive 16-bit, event-driven, device default period", "4: shared mode (Windows mixer)", "5: exclusive 16-bit, 10 ms x4, dither" };
    const int order[] = { 1, 0, 2, 3, 4 };   // start with what Patchb@y does
    for (int k = 0; k < 5; ++k) { int m = order[k]; printf("\nVARIANT %d beeps -> %s\n", m + 1, names[m]); fflush(stdout); Play(dev, m); }
    printf("\ndone\n"); return 0;
}
