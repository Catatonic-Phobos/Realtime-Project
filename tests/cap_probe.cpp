// Probe: open a capture endpoint in WASAPI Exclusive with several period /
// buffer / pacing combinations and count DATA_DISCONTINUITY flags.
// usage: cap_probe <name substring>
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <avrt.h>
#include <cstdio>
#include <vector>
#include <cmath>
#include <string>
#include "../src/exclusive_stream.h"

#include <thread>
#include <atomic>
// Optional concurrent render on another endpoint (silence or sine)
static void RenderLoop(IMMDevice* rd, double periodMs, int mult, int mode, std::atomic<bool>* stop, std::atomic<int>* hrOut) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IAudioClient* c = nullptr; rd->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&c);
    WAVEFORMATEXTENSIBLE wf = {}; excl::Fmt fmt;
    if (!excl::FindFormat(c, 48000, false, wf, fmt)) { *hrOut = -1; return; }
    REFERENCE_TIME p = (REFERENCE_TIME)(periodMs * 10000.0), b = p * mult;
    HRESULT hr = c->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, 0, b, p, &wf.Format, nullptr);
    *hrOut = (int)hr; if (FAILED(hr)) return;
    UINT32 bf = 0; c->GetBufferSize(&bf);
    IAudioRenderClient* r = nullptr; c->GetService(__uuidof(IAudioRenderClient), (void**)&r);
    DWORD t = 0; AvSetMmThreadCharacteristicsW(L"Pro Audio", &t);
    std::vector<float> tmp; double ph = 0; c->Start();
    while (!*stop) {
        UINT32 pad = 0; c->GetCurrentPadding(&pad);
        UINT32 n = bf - pad;
        if (n) {
            BYTE* d; if (SUCCEEDED(r->GetBuffer(n, &d))) {
                tmp.assign((size_t)n * wf.Format.nChannels, 0.0f);
                if (mode) for (UINT32 f = 0; f < n; ++f) { float s = 0.1f * (float)sin(ph); ph += 6.2831853 * 440 / 48000; for (int k = 0; k < wf.Format.nChannels; ++k) tmp[f * wf.Format.nChannels + k] = s; }
                excl::FromFloat(tmp.data(), fmt, tmp.size(), d); r->ReleaseBuffer(n, 0);
            }
        }
        Sleep(1);
    }
    c->Stop(); r->Release(); c->Release();
}
static void Run(IMMDevice* dev, double periodMs, int bufPeriods, bool eventMode, int seconds) {
    IAudioClient* c = nullptr;
    if (FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&c))) return;
    WAVEFORMATEXTENSIBLE wf = {}; excl::Fmt fmt;
    if (!excl::FindFormat(c, 48000, true, wf, fmt)) { printf("  no format\n"); c->Release(); return; }
    REFERENCE_TIME defP = 0, minP = 0; c->GetDevicePeriod(&defP, &minP);
    REFERENCE_TIME period = (REFERENCE_TIME)(periodMs * 10000.0);
    if (period < minP) period = minP;
    REFERENCE_TIME buffer = period * bufPeriods;
    DWORD flags = eventMode ? AUDCLNT_STREAMFLAGS_EVENTCALLBACK : 0;
    HRESULT hr = c->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, flags, buffer, period, &wf.Format, nullptr);
    if (hr == AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED) {
        UINT32 fr = 0; c->GetBufferSize(&fr);
        buffer = (REFERENCE_TIME)(10000000.0 * fr / 48000 + 0.5);
        c->Release(); c = nullptr;
        dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&c);
        period = buffer;   // event mode requires period == buffer when aligned
        hr = c->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, flags, buffer, period, &wf.Format, nullptr);
    }
    printf("  period %.1f ms x%d %s -> hr=0x%08lX (min %.2f def %.2f ms, %s %uch)", periodMs, bufPeriods,
           eventMode ? "EVENT" : "POLL ", hr, minP / 10000.0, defP / 10000.0, "fmt", wf.Format.nChannels);
    if (FAILED(hr)) { printf("\n"); c->Release(); return; }
    UINT32 bufFrames = 0; c->GetBufferSize(&bufFrames);
    HANDLE ev = nullptr;
    if (eventMode) { ev = CreateEventW(nullptr, FALSE, FALSE, nullptr); c->SetEventHandle(ev); }
    IAudioCaptureClient* cap = nullptr; c->GetService(__uuidof(IAudioCaptureClient), (void**)&cap);
    DWORD task = 0; HANDLE h = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
    c->Start();
    unsigned long long packets = 0, glitch = 0, frames = 0; float peak = 0;
    const DWORD end = GetTickCount() + seconds * 1000;
    while (GetTickCount() < end) {
        if (eventMode) WaitForSingleObject(ev, 100); else Sleep(1);
        UINT32 len = 0;
        while (SUCCEEDED(cap->GetNextPacketSize(&len)) && len > 0) {
            BYTE* p; UINT32 n; DWORD f;
            if (FAILED(cap->GetBuffer(&p, &n, &f, nullptr, nullptr))) break;
            ++packets; frames += n; if (f & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) ++glitch;
            if (!(f & AUDCLNT_BUFFERFLAGS_SILENT) && fmt == excl::Fmt::S16)
                for (UINT32 i = 0; i < n * wf.Format.nChannels; ++i)
                    peak = (std::max)(peak, std::fabs(((int16_t*)p)[i] / 32768.0f));
            cap->ReleaseBuffer(n);
        }
    }
    c->Stop();
    printf("\n     buffer %u frames, packets %llu, frames/packet %.0f, discontinuities %llu, peak %.3f\n",
           bufFrames, packets, packets ? double(frames) / packets : 0.0, glitch, peak);
    if (h) AvRevertMmThreadCharacteristics(h);
    cap->Release(); c->Release(); if (ev) CloseHandle(ev);
}

#include <deque>
// Monitor loop like the engine: one thread reads capture and feeds render.
static void MonitorTest(IMMDevice* cd, IMMDevice* rd, int prime, int seconds) {
    IAudioClient *cc = nullptr, *rc = nullptr;
    cd->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&cc);
    rd->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&rc);
    WAVEFORMATEXTENSIBLE cw = {}, rw = {}; excl::Fmt cf, rf;
    if (!excl::FindFormat(cc, 48000, true, cw, cf) || !excl::FindFormat(rc, 48000, false, rw, rf)) { printf("no fmt\n"); return; }
    REFERENCE_TIME p = 30000;
    HRESULT h1 = cc->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, 0, p * 4, p, &cw.Format, nullptr);
    HRESULT h2 = rc->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, 0, p * 4, p, &rw.Format, nullptr);
    printf("  monitor loop prime %d: cap hr=0x%08X ch=%d, rend hr=0x%08X ch=%d\n", prime, (unsigned)h1, cw.Format.nChannels, (unsigned)h2, rw.Format.nChannels);
    if (FAILED(h1) || FAILED(h2)) return;
    UINT32 bf = 0; rc->GetBufferSize(&bf);
    IAudioCaptureClient* cap = nullptr; cc->GetService(__uuidof(IAudioCaptureClient), (void**)&cap);
    IAudioRenderClient* rnd = nullptr; rc->GetService(__uuidof(IAudioRenderClient), (void**)&rnd);
    DWORD t = 0; AvSetMmThreadCharacteristicsW(L"Pro Audio", &t);
    std::deque<float> q; bool primed = false; unsigned long long pk = 0, gl = 0, under = 0;
    cc->Start(); rc->Start();
    const DWORD end = GetTickCount() + seconds * 1000;
    std::vector<float> in, out;
    while (GetTickCount() < end) {
        UINT32 len = 0;
        while (SUCCEEDED(cap->GetNextPacketSize(&len)) && len > 0) {
            BYTE* d; UINT32 n; DWORD f; if (FAILED(cap->GetBuffer(&d, &n, &f, nullptr, nullptr))) break;
            ++pk; if (f & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) ++gl;
            in.resize((size_t)n * cw.Format.nChannels); excl::ToFloat(d, cf, in.size(), in.data());
            for (UINT32 i = 0; i < n; ++i) { float l = in[i * cw.Format.nChannels]; q.push_back(l); q.push_back(l); }
            cap->ReleaseBuffer(n);
        }
        UINT32 pad = 0; rc->GetCurrentPadding(&pad); UINT32 av = bf - pad;
        if (pad == 0 && primed) ++under;
        if (!primed && q.size() / 2 >= (size_t)prime) primed = true;
        UINT32 w = primed ? (UINT32)(std::min)((size_t)av, q.size() / 2) : 0;
        if (w) { BYTE* d; if (SUCCEEDED(rnd->GetBuffer(w, &d))) { out.assign((size_t)w * rw.Format.nChannels, 0.0f);
            for (UINT32 i = 0; i < w; ++i) { float l = q.front(); q.pop_front(); q.pop_front(); for (int k = 0; k < rw.Format.nChannels; ++k) out[i * rw.Format.nChannels + k] = l; }
            excl::FromFloat(out.data(), rf, out.size(), d); rnd->ReleaseBuffer(w, 0); } }
        Sleep(1);
    }
    cc->Stop(); rc->Stop();
    printf("     packets %llu, capture discontinuities %llu, render empty %llu\n", pk, gl, under);
}

void StallTest(IMMDevice* cd, int stallMs, int recover);

void VolumeTest(IMMDevice* cd, IMMDevice* volDev, int everyMs);

int main(int argc, char** argv) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    timeBeginPeriod(1);
    std::wstring want = L"MACKIE";
    if (argc > 1) { want.assign(argv[1], argv[1] + strlen(argv[1])); }
    IMMDeviceEnumerator* en = nullptr;
    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en);
    IMMDeviceCollection* col = nullptr; en->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &col);
    UINT n = 0; col->GetCount(&n);
    for (UINT i = 0; i < n; ++i) {
        IMMDevice* d = nullptr; col->Item(i, &d);
        IPropertyStore* ps = nullptr; d->OpenPropertyStore(STGM_READ, &ps);
        PROPVARIANT v; PropVariantInit(&v); ps->GetValue(PKEY_Device_FriendlyName, &v);
        std::wstring name = v.pwszVal ? v.pwszVal : L"";
        wprintf(L"[%u] %s\n", i, name.c_str());
        auto up = [](std::wstring s) { for (auto& ch : s) ch = (wchar_t)towupper(ch); return s; };
        if (up(name).find(up(want)) != std::wstring::npos) {
            IMMDevice* rd = nullptr; { IMMDeviceCollection* rc = nullptr; en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &rc); UINT rn = 0; rc->GetCount(&rn); for (UINT k = 0; k < rn; ++k) { IMMDevice* x = nullptr; rc->Item(k, &x); IPropertyStore* q = nullptr; x->OpenPropertyStore(STGM_READ, &q); PROPVARIANT pv; PropVariantInit(&pv); q->GetValue(PKEY_Device_FriendlyName, &pv); std::wstring nn = pv.pwszVal ? pv.pwszVal : L""; if (nn.find(L"Headphones") != std::wstring::npos) rd = x; else x->Release(); PropVariantClear(&pv); q->Release(); } }
            StallTest(d, 0, 0); StallTest(d, 60, 0); StallTest(d, 60, 1); StallTest(d, 300, 0);
            if (1) { IMMDevice* hp = nullptr; { IMMDeviceCollection* rc2 = nullptr; en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &rc2); UINT rn2 = 0; rc2->GetCount(&rn2); for (UINT k = 0; k < rn2; ++k) { IMMDevice* x = nullptr; rc2->Item(k, &x); IPropertyStore* q = nullptr; x->OpenPropertyStore(STGM_READ, &q); PROPVARIANT pv; PropVariantInit(&pv); q->GetValue(PKEY_Device_FriendlyName, &pv); if (pv.pwszVal && std::wstring(pv.pwszVal).find(L"Headphones") != std::wstring::npos) hp = x; PropVariantClear(&pv); q->Release(); } }
              if (hp) { VolumeTest(d, hp, 0); VolumeTest(d, hp, 100); VolumeTest(d, hp, 10); } }
            printf("render Headphones found: %d\n", rd ? 1 : 0);
            if (rd) { MonitorTest(d, rd, 576, 5); MonitorTest(d, rd, 1152, 5); }
            for (int mode = 0; mode < 3; ++mode) for (double rp : {3.0, 10.0}) {
                if (mode == 0 && rp > 3) continue;
                std::atomic<bool> stop{false}; std::atomic<int> hrr{0}; std::thread th;
                if (mode && rd) { th = std::thread(RenderLoop, rd, rp, 4, mode - 1, &stop, &hrr); Sleep(300); }
                printf(mode == 0 ? "-- no render\n" : mode == 1 ? "-- render silence, period %.0f ms (hr=0x%08X)\n" : "-- render 440 Hz sine, period %.0f ms (hr=0x%08X)\n", rp, (unsigned)hrr.load());
                Run(d, 3, 4, false, 4);
                stop = true; if (th.joinable()) th.join();
            }
        }
        PropVariantClear(&v); ps->Release(); d->Release();
    }
    return 0;
}

// Overrun recovery test: stall the reader once, then watch the flags for 2 s.
// recover: 0 = do nothing, 1 = Stop/Reset/Start the capture client after the stall
void StallTest(IMMDevice* cd, int stallMs, int recover) {
    IAudioClient* cc = nullptr;
    cd->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&cc);
    WAVEFORMATEXTENSIBLE cw = {}; excl::Fmt cf;
    if (!excl::FindFormat(cc, 48000, true, cw, cf)) return;
    REFERENCE_TIME p = 30000;
    HRESULT h = cc->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, 0, p * 4, p, &cw.Format, nullptr);
    if (FAILED(h)) { printf("  init fail 0x%08X\n", (unsigned)h); cc->Release(); return; }
    IAudioCaptureClient* cap = nullptr; cc->GetService(__uuidof(IAudioCaptureClient), (void**)&cap);
    DWORD t = 0; AvSetMmThreadCharacteristicsW(L"Pro Audio", &t);
    cc->Start();
    unsigned long long pk = 0, gl = 0, glAfter = 0, pkAfter = 0; bool stalled = false;
    const DWORD t0 = GetTickCount(), end = t0 + 4000;
    DWORD tAfter = 0;
    while (GetTickCount() < end) {
        if (!stalled && GetTickCount() - t0 > 1000) {
            Sleep(stallMs); stalled = true; tAfter = GetTickCount();
            if (recover) { cc->Stop(); cc->Reset(); cc->Start(); }
        }
        UINT32 len = 0;
        while (SUCCEEDED(cap->GetNextPacketSize(&len)) && len > 0) {
            BYTE* d; UINT32 n; DWORD f; if (FAILED(cap->GetBuffer(&d, &n, &f, nullptr, nullptr))) break;
            const bool g = (f & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) != 0;
            ++pk; if (g) ++gl;
            if (stalled && GetTickCount() - tAfter > 500) { ++pkAfter; if (g) ++glAfter; }
            cap->ReleaseBuffer(n);
        }
        Sleep(1);
    }
    cc->Stop();
    printf("  stall %d ms, recover=%d: total packets %llu flagged %llu | from 0.5 s after the stall: packets %llu flagged %llu\n",
           stallMs, recover, pk, gl, pkAfter, glAfter);
    cap->Release(); cc->Release();
}

#include <endpointvolume.h>
// Capture while the endpoint volume of another (or the same) USB codec is rewritten.
void VolumeTest(IMMDevice* cd, IMMDevice* volDev, int everyMs) {
    IAudioClient* cc = nullptr; cd->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&cc);
    WAVEFORMATEXTENSIBLE cw = {}; excl::Fmt cf;
    if (!excl::FindFormat(cc, 48000, true, cw, cf)) return;
    REFERENCE_TIME p = 30000;
    if (FAILED(cc->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, 0, p * 4, p, &cw.Format, nullptr))) return;
    IAudioEndpointVolume* ev = nullptr; volDev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, (void**)&ev);
    float orig = 0; ev->GetMasterVolumeLevelScalar(&orig);
    IAudioCaptureClient* cap = nullptr; cc->GetService(__uuidof(IAudioCaptureClient), (void**)&cap);
    DWORD t = 0; AvSetMmThreadCharacteristicsW(L"Pro Audio", &t);
    cc->Start();
    unsigned long long pk = 0, gl = 0, sets = 0; DWORD lastSet = 0; bool alt = false;
    const DWORD end = GetTickCount() + 3000;
    while (GetTickCount() < end) {
        if (everyMs && GetTickCount() - lastSet >= (DWORD)everyMs) {
            ev->SetMasterVolumeLevelScalar(orig + (alt ? 0.002f : 0.0f), nullptr); alt = !alt; ++sets; lastSet = GetTickCount();
        }
        UINT32 len = 0;
        while (SUCCEEDED(cap->GetNextPacketSize(&len)) && len > 0) {
            BYTE* d; UINT32 n; DWORD f; if (FAILED(cap->GetBuffer(&d, &n, &f, nullptr, nullptr))) break;
            ++pk; if (f & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) ++gl; cap->ReleaseBuffer(n);
        }
        Sleep(1);
    }
    cc->Stop(); ev->SetMasterVolumeLevelScalar(orig, nullptr);
    printf("  volume write every %d ms (%llu writes, base %.4f): packets %llu, discontinuities %llu\n", everyMs, sets, orig, pk, gl);
    ev->Release(); cap->Release(); cc->Release();
}
