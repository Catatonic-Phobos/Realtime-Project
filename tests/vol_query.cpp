// Dumps Windows endpoint volumes and any AGC / bass / loudness / mute controls of capture endpoints.
#include <windows.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <devicetopology.h>
#include <functiondiscoverykeys_devpkey.h>
#include <cstdio>
#include <string>
#include <set>

static std::set<std::wstring> g_seen;
static void Walk(IPart* part, int depth) {
    LPWSTR id = nullptr; part->GetGlobalId(&id);
    if (!id || !g_seen.insert(id).second) { if (id) CoTaskMemFree(id); return; }
    CoTaskMemFree(id);
    LPWSTR nm = nullptr; part->GetName(&nm);
    IAudioAutoGainControl* agc = nullptr;
    if (SUCCEEDED(part->Activate(CLSCTX_ALL, __uuidof(IAudioAutoGainControl), (void**)&agc)) && agc) {
        BOOL on = 0; agc->GetEnabled(&on);
        wprintf(L"    %*sAGC '%s' enabled=%d\n", depth * 2, L"", nm ? nm : L"", (int)on);
        agc->Release();
    }
    IAudioVolumeLevel* vl = nullptr;
    if (SUCCEEDED(part->Activate(CLSCTX_ALL, __uuidof(IAudioVolumeLevel), (void**)&vl)) && vl) {
        UINT chs = 0; vl->GetChannelCount(&chs);
        for (UINT c = 0; c < chs; ++c) { float lv = 0, lo = 0, hi = 0, st = 0; vl->GetLevel(c, &lv); vl->GetLevelRange(c, &lo, &hi, &st);
            wprintf(L"    %*sLEVEL '%s' ch%u = %.1f dB (range %.1f..%.1f)\n", depth * 2, L"", nm ? nm : L"", c, lv, lo, hi); }
        vl->Release();
    }
    IAudioMute* mu = nullptr;
    if (SUCCEEDED(part->Activate(CLSCTX_ALL, __uuidof(IAudioMute), (void**)&mu)) && mu) {
        BOOL m = 0; mu->GetMute(&m); wprintf(L"    %*sMUTE '%s' = %d\n", depth * 2, L"", nm ? nm : L"", (int)m); mu->Release();
    }
    if (nm) CoTaskMemFree(nm);
    IPartsList* pl = nullptr;
    if (SUCCEEDED(part->EnumPartsIncoming(&pl)) && pl) {
        UINT n = 0; pl->GetCount(&n);
        for (UINT i = 0; i < n; ++i) { IPart* p = nullptr; if (SUCCEEDED(pl->GetPart(i, &p))) { Walk(p, depth + 1); p->Release(); } }
        pl->Release();
    }
}

int main() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* en = nullptr;
    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en);
    for (int flow = 0; flow < 2; ++flow) {
        IMMDeviceCollection* col = nullptr; en->EnumAudioEndpoints(flow ? eCapture : eRender, DEVICE_STATE_ACTIVE, &col);
        UINT n = 0; col->GetCount(&n);
        for (UINT i = 0; i < n; ++i) {
            IMMDevice* d = nullptr; col->Item(i, &d);
            IPropertyStore* ps = nullptr; d->OpenPropertyStore(STGM_READ, &ps);
            PROPVARIANT v; PropVariantInit(&v); ps->GetValue(PKEY_Device_FriendlyName, &v);
            IAudioEndpointVolume* ev = nullptr; d->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, (void**)&ev);
            float s = -1, lo = 0, hi = 0, st = 0, db = 0; BOOL m = 0;
            if (ev) { ev->GetMasterVolumeLevelScalar(&s); ev->GetMasterVolumeLevel(&db); ev->GetVolumeRange(&lo, &hi, &st); ev->GetMute(&m); }
            wprintf(L"%s %-40s scalar %.3f  %.1f dB (range %.1f..%.1f step %.2f) mute %d\n", flow ? L"CAPTURE" : L"RENDER ", v.pwszVal, s, db, lo, hi, st, (int)m);
            if (flow) {   // topology of capture endpoints
                IDeviceTopology* topo = nullptr; IConnector* con = nullptr;
                if (SUCCEEDED(d->Activate(__uuidof(IDeviceTopology), CLSCTX_ALL, nullptr, (void**)&topo)) && SUCCEEDED(topo->GetConnector(0, &con))) {
                    IPart* part = nullptr; if (SUCCEEDED(con->QueryInterface(__uuidof(IPart), (void**)&part))) { g_seen.clear(); Walk(part, 0); part->Release(); }
                }
            }
        }
    }
}
