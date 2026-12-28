#define NOMINMAX
#include "wasapi_engine.h"
#include "capture_ring.h"
#include "exclusive_stream.h"
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <avrt.h>
#include <mmsystem.h>
#include <comdef.h>
#include <endpointvolume.h>
#include <cmath>
#include <algorithm>
#include <vector>
#include <cstring>
#include "debug_log.h"

WasapiEngine& WasapiEngine::Instance() {
    static WasapiEngine instance;
    return instance;
}

// ---------------------------------------------------------------------------
// Windows default-device volume <-> patchbay Master sync.
// Lives on the audio thread (MTA). External volume changes (keyboard, SndVol)
// mirror into the Master; Master fader/mute changes push back to the device.
namespace {

class EndpointVolumeSync : public IAudioEndpointVolumeCallback, public IMMNotificationClient {
public:
    explicit EndpointVolumeSync(WasapiEngine* engine) : m_engine(engine) {}

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown) { *ppv = static_cast<IAudioEndpointVolumeCallback*>(this); }
        else if (riid == __uuidof(IAudioEndpointVolumeCallback)) { *ppv = static_cast<IAudioEndpointVolumeCallback*>(this); }
        else if (riid == __uuidof(IMMNotificationClient)) { *ppv = static_cast<IMMNotificationClient*>(this); }
        else { *ppv = nullptr; return E_NOINTERFACE; }
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG c = --m_refs;
        if (c == 0) delete this;
        return c;
    }

    // IAudioEndpointVolumeCallback
    HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA pNotify) override {
        if (pNotify) m_engine->OnWindowsVolumeChanged(pNotify->fMasterVolume, pNotify->bMuted != FALSE);
        return S_OK;
    }

    // IMMNotificationClient
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override {
        m_engine->RequestStreamsReopen();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == eRender && (role == eMultimedia || role == eConsole)) {
            m_engine->RequestVolumeRebind();
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY pkey) override {
        // Endpoint format / APO chain changed (Spatial Sound toggle, sample
        // rate change, ...): existing WASAPI streams can go silently mute.
        // PKEY_AudioEngine_DeviceFormat = {f19f064d-082c-4e27-bc73-6882a1bb8e4c}, 0
        if (pkey.pid == 0 && pkey.fmtid.Data1 == 0xf19f064d &&
            pkey.fmtid.Data2 == 0x082c && pkey.fmtid.Data3 == 0x4e27 &&
            pkey.fmtid.Data4[0] == 0xbc && pkey.fmtid.Data4[1] == 0x73 &&
            pkey.fmtid.Data4[2] == 0x68 && pkey.fmtid.Data4[3] == 0x82 &&
            pkey.fmtid.Data4[4] == 0xa1 && pkey.fmtid.Data4[5] == 0xbb &&
            pkey.fmtid.Data4[6] == 0x8e && pkey.fmtid.Data4[7] == 0x4c) {
            m_engine->RequestStreamsReopen();
        }
        return S_OK;
    }

private:
    WasapiEngine* m_engine;
    std::atomic<ULONG> m_refs{1};
};

} // namespace

void WasapiEngine::SetExclusive(bool on) {
    const bool was = m_exclusive.exchange(on);
    dbglog::Writef("engine: exclusive mode %s (was %s)", on ? "ON" : "OFF", was ? "on" : "off");
    if (was != on) {
        m_forceReopen.store(true);
        RequestStreamsReopen();
    }
}

void WasapiEngine::OnWindowsVolumeChanged(float v, bool muted) {
    if (m_masterMuted.load() != muted) {
        dbglog::Writef("volume sync: OS mute -> %d (Master follows)", (int)muted);
    }
    m_masterGain.store(std::clamp(v, 0.0f, 1.0f));
    m_masterMuted.store(muted);
}

void WasapiEngine::BindWindowsVolume() {
    IMMDeviceEnumerator* pEnum = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator), (void**)&pEnum)) || !pEnum) return;
    IMMDevice* dev = nullptr;
    if (FAILED(pEnum->GetDefaultAudioEndpoint(eRender, eMultimedia, &dev)) || !dev) {
        pEnum->Release();
        return;
    }
    IAudioEndpointVolume* ep = nullptr;
    if (SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, (void**)&ep)) && ep) {
        auto* sync = new EndpointVolumeSync(this);
        ep->RegisterControlChangeNotify(sync);
        pEnum->RegisterEndpointNotificationCallback(sync);
        m_epVol = ep;
        m_epNotify = sync;
        float v = 0.0f;
        BOOL muted = FALSE;
        if (SUCCEEDED(ep->GetMasterVolumeLevelScalar(&v))) m_masterGain.store(std::clamp(v, 0.0f, 1.0f));
        if (SUCCEEDED(ep->GetMute(&muted))) m_masterMuted.store(muted != FALSE);
        dbglog::Writef("volume sync: bound to default render device (vol=%.2f mute=%d)", v, (int)muted);
    }
    dev->Release();
    pEnum->Release();
}

void WasapiEngine::UnbindWindowsVolume() {
    auto* ep = static_cast<IAudioEndpointVolume*>(m_epVol);
    auto* sync = static_cast<EndpointVolumeSync*>(m_epNotify);
    m_epVol = nullptr;
    m_epNotify = nullptr;
    if (ep && sync) {
        ep->UnregisterControlChangeNotify(sync);
        IMMDeviceEnumerator* pEnum = nullptr;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                       __uuidof(IMMDeviceEnumerator), (void**)&pEnum)) && pEnum) {
            pEnum->UnregisterEndpointNotificationCallback(sync);
            pEnum->Release();
        }
    }
    if (ep) ep->Release();
    if (sync) sync->Release();
    dbglog::Writef("volume sync: unbound");
}

WasapiEngine::WasapiEngine() {
    for (auto& ring : m_asioIn) ring.Init(8192);   // ~170 ms @ 48 kHz
    for (auto& ring : m_asioOut) ring.Init(8192);
    RefreshDevices();
}

WasapiEngine::~WasapiEngine() {
    Stop();
}

void WasapiEngine::PushAsioInputFrames(int inputCh, const float* stereo, size_t frames) {
    if (inputCh < 0 || inputCh >= MAX_INPUTS) return;
    m_asioIn[inputCh].Push(stereo, frames);
}

size_t WasapiEngine::PopAsioInputFrames(int inputCh, float* dst, size_t frames) {
    if (inputCh < 0 || inputCh >= MAX_INPUTS) return 0;
    return m_asioIn[inputCh].Pop(dst, frames);
}

void WasapiEngine::PushAsioOutputFrames(int outputCh, const float* stereo, size_t frames) {
    if (outputCh < 0 || outputCh >= MAX_OUTPUTS) return;
    m_asioOut[outputCh].Push(stereo, frames);
}

size_t WasapiEngine::PopAsioOutputFrames(int outputCh, float* dst, size_t frames) {
    if (outputCh < 0 || outputCh >= MAX_OUTPUTS) return 0;
    return m_asioOut[outputCh].Pop(dst, frames);
}

static void EnumerateEndpoints(EDataFlow dataFlow, bool isInput, std::vector<AudioDeviceInfo>& outList) {
    outList.clear();
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool shouldUninit = SUCCEEDED(hr);

    IMMDeviceEnumerator* pEnumerator = nullptr;
    hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                          __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&pEnumerator));
    if (SUCCEEDED(hr) && pEnumerator) {
        IMMDeviceCollection* pCollection = nullptr;
        hr = pEnumerator->EnumAudioEndpoints(dataFlow, DEVICE_STATE_ACTIVE, &pCollection);
        if (SUCCEEDED(hr) && pCollection) {
            UINT count = 0;
            pCollection->GetCount(&count);
            for (UINT i = 0; i < count; ++i) {
                IMMDevice* pDevice = nullptr;
                if (SUCCEEDED(pCollection->Item(i, &pDevice)) && pDevice) {
                    LPWSTR pwszID = nullptr;
                    pDevice->GetId(&pwszID);

                    IPropertyStore* pProps = nullptr;
                    std::wstring friendlyName = L"Unknown Device";
                    if (SUCCEEDED(pDevice->OpenPropertyStore(STGM_READ, &pProps)) && pProps) {
                        PROPVARIANT varName;
                        PropVariantInit(&varName);
                        if (SUCCEEDED(pProps->GetValue(PKEY_Device_FriendlyName, &varName)) && varName.vt == VT_LPWSTR) {
                            friendlyName = varName.pwszVal;
                        }
                        PropVariantClear(&varName);
                        pProps->Release();
                    }

                    // Probe the mix-format channel count so the GUI knows how
                    // many stereo pairs an endpoint offers (e.g. 18i8 ADAT).
                    int channels = 2;
                    {
                        IAudioClient* probe = nullptr;
                        if (SUCCEEDED(pDevice->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&probe)) && probe) {
                            WAVEFORMATEX* mix = nullptr;
                            if (SUCCEEDED(probe->GetMixFormat(&mix)) && mix) {
                                channels = (mix->nChannels >= 1) ? mix->nChannels : 2;
                                CoTaskMemFree(mix);
                            }
                            probe->Release();
                        }
                    }

                    AudioDeviceInfo info;
                    info.id = pwszID ? pwszID : L"";
                    info.name = friendlyName;
                    info.isInput = isInput;
                    info.channels = channels;
                    outList.push_back(std::move(info));

                    if (pwszID) CoTaskMemFree(pwszID);
                    pDevice->Release();
                }
            }
            pCollection->Release();
        }
        pEnumerator->Release();
    }

    if (shouldUninit) {
        CoUninitialize();
    }
}

// Simulation hook for demos/tests: while the marker file exists, a fake
// "Simulated 18i8" (18-in / 8-out) shows up as a regular endpoint pair so
// the hot-plug auto strips can be exercised without hardware. Deleting the
// file makes the watcher prune its strips. Strips bound to the fake ID
// never open a stream (GetDevice fails once, silently).
static void AppendSimulatedDevices(std::vector<AudioDeviceInfo>& ins,
                                   std::vector<AudioDeviceInfo>& outs) {
    wchar_t appData[MAX_PATH] = {0};
    if (GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH) == 0) return;
    const std::wstring marker = std::wstring(appData) + L"\\Patchbay\\simulate_device";
    if (GetFileAttributesW(marker.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    AudioDeviceInfo fin;
    fin.id = L"SIM-IN-18I8"; fin.name = L"Simulated 18i8 (Test)";
    fin.isInput = true; fin.channels = 18;
    ins.push_back(fin);
    AudioDeviceInfo fout;
    fout.id = L"SIM-OUT-18I8"; fout.name = L"Simulated 18i8 Out (Test)";
    fout.isInput = false; fout.channels = 8;
    outs.push_back(fout);
}

void WasapiEngine::RefreshDevices() {
    // Build outside the lock: enumeration does COM calls on this thread
    std::vector<AudioDeviceInfo> inputs, outputs;
    EnumerateEndpoints(eCapture, true, inputs);
    EnumerateEndpoints(eRender, false, outputs);
    AppendSimulatedDevices(inputs, outputs);
    std::vector<int> deadIn, deadOut;
    {
        std::lock_guard<std::mutex> lk(m_devicesMutex);
        // Re-match strip -> device references by endpoint ID so a device
        // plugging or unplugging never shifts surviving strips onto the
        // wrong device. Strips whose endpoint vanished are pruned.
        const int nIn = m_numInputs.load(std::memory_order_relaxed);
        for (int i = 0; i < nIn; ++i) {
            auto& cfg = m_inputs[i];
            // The Return strip indexes the OUTPUT device list (loopback)
            const bool isReturn = (i == nIn - 1);
            auto& oldList = isReturn ? m_outputDevices : m_inputDevices;
            auto& newList = isReturn ? outputs : inputs;
            const int oldIdx = cfg.inputDeviceIndex;
            if (oldIdx < 0 || oldIdx >= (int)oldList.size()) continue;  // None stays None
            const std::wstring& id = oldList[oldIdx].id;
            int ni = -1;
            for (size_t j = 0; j < newList.size(); ++j)
                if (newList[j].id == id) { ni = (int)j; break; }
            cfg.inputDeviceIndex = ni;
            if (ni < 0 && !isReturn) deadIn.push_back(i);
        }
        const int nOut = m_numOutputs.load(std::memory_order_relaxed);
        for (int o = 0; o < nOut; ++o) {
            auto& cfg = m_outputs[o];
            const int oldIdx = cfg.outputDeviceIndex;
            if (oldIdx < 0 || oldIdx >= (int)m_outputDevices.size()) continue;
            const std::wstring& id = m_outputDevices[oldIdx].id;
            int ni = -1;
            for (size_t j = 0; j < outputs.size(); ++j)
                if (outputs[j].id == id) { ni = (int)j; break; }
            cfg.outputDeviceIndex = ni;
            if (ni < 0) deadOut.push_back(o);
        }
        m_inputDevices = std::move(inputs);
        m_outputDevices = std::move(outputs);
    }
    {
        std::lock_guard<std::mutex> lk(m_devicesMutex);
        auto mask = [](const std::vector<AudioDeviceInfo>& list) {
            unsigned long long bits = 0;
            for (size_t i = 0; i < list.size() && i < 64; ++i)
                if (list[i].name.find(L"VB-Audio") != std::wstring::npos) bits |= 1ull << i;
            return bits;
        };
        m_virtIn.store(mask(m_inputDevices));
        m_virtOut.store(mask(m_outputDevices));
    }
    DropVirtualStrips();
    // Prune strips whose endpoint no longer exists (descending: removal shifts indices)
    for (int i = (int)deadIn.size() - 1; i >= 0; --i) {
        dbglog::Writef("auto: IN strip %d removed (endpoint vanished)", deadIn[i]);
        RemoveInputStrip(deadIn[i]);
    }
    for (int o = (int)deadOut.size() - 1; o >= 0; --o) {
        dbglog::Writef("auto: OUT strip %d removed (endpoint vanished)", deadOut[o]);
        RemoveOutputStrip(deadOut[o]);
    }
}

void WasapiEngine::DropVirtualStrips() {
    const int nIn = m_numInputs.load(std::memory_order_relaxed);
    for (int i = 0; i < nIn - 1; ++i)   // the last IN strip is the Return
        if (IsVirtualDevice(false, m_inputs[i].inputDeviceIndex)) {
            m_inputs[i].inputDeviceIndex = -1; m_inputs[i].channelOffset = 0;
        }
}

std::vector<AudioDeviceInfo> WasapiEngine::GetInputDevices() const {
    std::lock_guard<std::mutex> lk(m_devicesMutex);
    return m_inputDevices;
}

std::vector<AudioDeviceInfo> WasapiEngine::GetOutputDevices() const {
    std::lock_guard<std::mutex> lk(m_devicesMutex);
    return m_outputDevices;
}

// ---------------------------------------------------------------------------
// Strip management (runtime-configurable channel counts)

int WasapiEngine::AddInputStrip() {
    int n = m_numInputs.load(std::memory_order_relaxed);
    if (n < 1 || n >= MAX_INPUTS) return -1;
    // Insert before the Return strip (always last)
    const int at = n - 1;
    for (int i = n; i > at; --i) m_inputs[i] = m_inputs[i - 1];
    m_inputs[at] = InputChannelConfig{};
    m_numInputs.store(n + 1, std::memory_order_relaxed);
    RequestStreamsReopen();
    dbglog::Writef("engine: input strip inserted at %d (count=%d)", at, n + 1);
    return at;
}

bool WasapiEngine::RemoveInputStrip(int strip) {
    int n = m_numInputs.load(std::memory_order_relaxed);
    if (strip < 0 || strip >= n - 1 || n <= 2) return false;  // keep 1 IN + Return
    for (int i = strip; i < n - 1; ++i) m_inputs[i] = m_inputs[i + 1];
    m_inputs[n - 1] = InputChannelConfig{};
    m_numInputs.store(n - 1, std::memory_order_relaxed);
    RequestStreamsReopen();
    dbglog::Writef("engine: input strip %d removed (count=%d)", strip, n - 1);
    return true;
}

int WasapiEngine::AddOutputStrip() {
    int n = m_numOutputs.load(std::memory_order_relaxed);
    if (n < 1 || n >= MAX_OUTPUTS) return -1;
    m_outputs[n] = OutputChannelConfig{};
    m_numOutputs.store(n + 1, std::memory_order_relaxed);
    RequestStreamsReopen();
    dbglog::Writef("engine: output strip added at %d (count=%d)", n, n + 1);
    return n;
}

bool WasapiEngine::RemoveOutputStrip(int strip) {
    int n = m_numOutputs.load(std::memory_order_relaxed);
    if (strip < 0 || strip >= n || n <= 1) return false;  // keep at least one Out
    for (int i = strip; i < n - 1; ++i) m_outputs[i] = m_outputs[i + 1];
    m_outputs[n - 1] = OutputChannelConfig{};
    m_numOutputs.store(n - 1, std::memory_order_relaxed);
    RequestStreamsReopen();
    dbglog::Writef("engine: output strip %d removed (count=%d)", strip, n - 1);
    return true;
}

// ---------------------------------------------------------------------------
// Auto strip management (device hot-plug)

bool WasapiEngine::PairCovered(bool isInput, int devIdx, int pair) const {
    if (isInput) {
        const int n = m_numInputs.load(std::memory_order_relaxed);
        for (int i = 0; i < n - 1; ++i) {   // Return never takes a capture endpoint
            const auto& c = m_inputs[i];
            if (c.inputDeviceIndex == devIdx && c.channelOffset == pair) return true;
        }
    } else {
        const int n = m_numOutputs.load(std::memory_order_relaxed);
        for (int o = 0; o < n; ++o) {
            const auto& c = m_outputs[o];
            if (c.outputDeviceIndex == devIdx && c.channelOffset == pair) return true;
        }
    }
    return false;
}

// Adds one strip per (device, stereo pair) not covered by any strip yet.
// Manual strips that duplicate an existing pair (layering) don't count as
// coverage, but they also don't block the auto pass.
int WasapiEngine::AddFreePairsForDevices(bool isInput) {
    const auto devs = isInput ? GetInputDevices() : GetOutputDevices();
    int added = 0;
    for (size_t d = 0; d < devs.size(); ++d) {
        const int pairs = std::max(1, devs[d].channels / 2);
        for (int p = 0; p < pairs; ++p) {
            if (IsVirtualDevice(!isInput, (int)d)) continue;
            if (PairCovered(isInput, (int)d, p)) continue;
            const int idx = isInput ? AddInputStrip() : AddOutputStrip();
            if (idx < 0) return added;   // strip cap reached
            if (isInput) {
                m_inputs[idx].inputDeviceIndex = (int)d;
                m_inputs[idx].channelOffset = p;
            } else {
                m_outputs[idx].outputDeviceIndex = (int)d;
                m_outputs[idx].channelOffset = p;
            }
            dbglog::Writef("auto: added %s strip %d (pair %d-%d)",
                           isInput ? "IN" : "OUT", idx, p * 2 + 1, p * 2 + 2);
            ++added;
        }
    }
    return added;
}

void WasapiEngine::PopulateAllEndpoints() {
    RefreshDevices();
    const int a = AddFreePairsForDevices(true);
    const int b = AddFreePairsForDevices(false);
    dbglog::Writef("auto: populate all endpoints -> +%d IN, +%d OUT strips", a, b);
}

// Low-priority poller: full endpoint enumeration every 2.5 s costs a few ms
// and catches hot-plug without an IMMNotificationClient COM sink.
void WasapiEngine::DeviceWatcherLoop() {
    dbglog::Writef("auto: device watcher running (poll 2.5s)");
    std::vector<std::wstring> lastIn, lastOut;
    {
        std::lock_guard<std::mutex> lk(m_devicesMutex);
        for (const auto& d : m_inputDevices) lastIn.push_back(d.id);
        for (const auto& d : m_outputDevices) lastOut.push_back(d.id);
    }
    unsigned long long lastStarved = 0, lastGlitch = 0;
    ULONGLONG lastReport = GetTickCount64();
    const std::wstring dumpFlag = dbglog::TempPath(L"patchbay_dump.flag");
    while (m_watcherRun.load()) {
        Sleep(2500);
        if (!m_watcherRun.load()) break;
        // Audio health: only a real problem is written, and at most every 10 s
        {
            const unsigned long long st = m_statStarved.load(std::memory_order_relaxed);
            const unsigned long long gl = m_statGlitch.load(std::memory_order_relaxed);
            const ULONGLONG now = GetTickCount64();
            if ((st > lastStarved || gl >= lastGlitch + 10) && now - lastReport >= 10000) {
                dbglog::Errorf("audio health: output buffer empty +%llu, capture discontinuities +%llu in the last %llu s "
                               "(in0 %llu in1 %llu in2 %llu in3 %llu total; longest engine pause %.1f ms)",
                               st - lastStarved, gl - lastGlitch, (now - lastReport) / 1000,
                               m_statGlitchIn[0].load(), m_statGlitchIn[1].load(), m_statGlitchIn[2].load(),
                               m_statGlitchIn[3].load(), m_statGapUs.load() / 1000.0);
                lastStarved = st; lastGlitch = gl; lastReport = now;
            } else if (st == lastStarved && gl < lastGlitch + 10 && now - lastReport >= 10000) {
                lastGlitch = gl; lastReport = now;     // quiet period: forget isolated glitches
            }
        }
        if (GetFileAttributesW(dumpFlag.c_str()) != INVALID_FILE_ATTRIBUTES) {
            // the flag's first character (0-9) picks the IN strip to record, default 0
            int which = 0;
            if (HANDLE hf = CreateFileW(dumpFlag.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr); hf != INVALID_HANDLE_VALUE) {
                char c = 0; DWORD n = 0;
                if (ReadFile(hf, &c, 1, &n, nullptr) && n == 1 && c >= '0' && c <= '9') which = c - '0';
                CloseHandle(hf);
            }
            m_dumpIn.store(which);
            DeleteFileW(dumpFlag.c_str());
            m_dumpRequest.store(true);
        }
        std::vector<AudioDeviceInfo> ins, outs;
        EnumerateEndpoints(eCapture, true, ins);
        EnumerateEndpoints(eRender, false, outs);
        AppendSimulatedDevices(ins, outs);
        std::vector<std::wstring> nowIn, nowOut;
        for (const auto& d : ins) nowIn.push_back(d.id);
        for (const auto& d : outs) nowOut.push_back(d.id);
        if (nowIn == lastIn && nowOut == lastOut) continue;
        dbglog::Writef("auto: device topology changed (IN %zu->%zu, OUT %zu->%zu)",
                       lastIn.size(), nowIn.size(), lastOut.size(), nowOut.size());
        RefreshDevices();   // remaps surviving strips by ID, prunes vanished
        const int a = AddFreePairsForDevices(true);
        const int b = AddFreePairsForDevices(false);
        if (a || b) dbglog::Writef("auto: +%d IN / +%d OUT strips for new endpoints", a, b);
        {
            std::lock_guard<std::mutex> lk(m_devicesMutex);
            lastIn = std::move(nowIn);
            lastOut = std::move(nowOut);
        }
    }
    dbglog::Writef("auto: device watcher exited");
}

static void ShortenDeviceName(const std::wstring& full, wchar_t* dst, size_t cch) {
    // "Analogue 1-2 (Focusrite USB Audio)" -> "Analogue 1-2"
    std::wstring s = full;
    size_t p = s.find(L" (");
    if (p != std::wstring::npos && p > 0) s.resize(p);
    if (s.empty()) s = full;
    _snwprintf_s(dst, cch, _TRUNCATE, L"%s", s.c_str());
}

void WasapiEngine::BuildBridgeNames(wchar_t inNames[][kBridgeNameChars], int maxIn,
                                    wchar_t outNames[][kBridgeNameChars], int maxOut) const {
    // Snapshot the device lists (they change on RefreshDevices from other threads)
    std::vector<AudioDeviceInfo> ins, outs;
    {
        std::lock_guard<std::mutex> lk(m_devicesMutex);
        ins = m_inputDevices;
        outs = m_outputDevices;
    }
    const int nIn = m_numInputs.load(std::memory_order_relaxed);
    for (int i = 0; i < maxIn; ++i) {
        inNames[i][0] = L'\0';
        if (i >= nIn) continue;
        if (i == nIn - 1) {
            _snwprintf_s(inNames[i], kBridgeNameChars, _TRUNCATE, L"Return");
            continue;
        }
        const auto& cfg = m_inputs[i];
        if (cfg.inputDeviceIndex >= 0 && cfg.inputDeviceIndex < (int)ins.size()) {
            wchar_t dev[kBridgeNameChars];
            ShortenDeviceName(ins[cfg.inputDeviceIndex].name, dev, kBridgeNameChars);
            if (cfg.channelOffset > 0) {
                _snwprintf_s(inNames[i], kBridgeNameChars, _TRUNCATE, L"IN %d (%s %d-%d)",
                             i + 1, dev, cfg.channelOffset * 2 + 1, cfg.channelOffset * 2 + 2);
            } else {
                _snwprintf_s(inNames[i], kBridgeNameChars, _TRUNCATE, L"IN %d (%s)", i + 1, dev);
            }
        } else if (cfg.channelOffset > 0) {
            _snwprintf_s(inNames[i], kBridgeNameChars, _TRUNCATE, L"IN %d (%d-%d)",
                         i + 1, cfg.channelOffset * 2 + 1, cfg.channelOffset * 2 + 2);
        } else {
            _snwprintf_s(inNames[i], kBridgeNameChars, _TRUNCATE, L"IN %d", i + 1);
        }
    }
    const int nOut = m_numOutputs.load(std::memory_order_relaxed);
    for (int o = 0; o < maxOut; ++o) {
        outNames[o][0] = L'\0';
        if (o >= nOut) continue;
        const auto& cfg = m_outputs[o];
        if (cfg.outputDeviceIndex >= 0 && cfg.outputDeviceIndex < (int)outs.size()) {
            wchar_t dev[kBridgeNameChars];
            ShortenDeviceName(outs[cfg.outputDeviceIndex].name, dev, kBridgeNameChars);
            if (cfg.channelOffset > 0) {
                _snwprintf_s(outNames[o], kBridgeNameChars, _TRUNCATE, L"OUT %d (%s %d-%d)",
                             o + 1, dev, cfg.channelOffset * 2 + 1, cfg.channelOffset * 2 + 2);
            } else {
                _snwprintf_s(outNames[o], kBridgeNameChars, _TRUNCATE, L"OUT %d (%s)", o + 1, dev);
            }
        } else {
            _snwprintf_s(outNames[o], kBridgeNameChars, _TRUNCATE, L"OUT %d", o + 1);
        }
    }
}

struct ActiveCapture {
    IAudioClient* client = nullptr;
    excl::Fmt fmt = excl::Fmt::F32;
    bool exclusive = false;
    IAudioCaptureClient* capture = nullptr;
    int deviceIdx = -1;
    int channels = 2;   // Channel count of the format the client was initialized with
    int offset = 0;     // Active stereo pair inside the stream (channelOffset * 2 = first channel)
    bool aloneAtOpen = true;   // whether no other strip shared this endpoint when it was opened
    StereoRingBuffer ring;
};

struct ActiveRender {
    IAudioClient* client = nullptr;
    excl::Fmt fmt = excl::Fmt::F32;
    bool exclusive = false;
    IAudioRenderClient* render = nullptr;
    UINT32 bufferFrames = 0;
    int deviceIdx = -1;
    int channels = 2;   // Channel count of the format the client was initialized with
    int offset = 0;     // Active stereo pair inside the stream
    bool aloneAtOpen = true;
};

static WAVEFORMATEX MakeFloatStereoFormat(uint32_t sampleRate) {
    WAVEFORMATEX wfx = {};
    wfx.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    wfx.nChannels = 2;
    wfx.nSamplesPerSec = sampleRate;
    wfx.wBitsPerSample = 32;
    wfx.nBlockAlign = (wfx.nChannels * wfx.wBitsPerSample) / 8;
    wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;
    return wfx;
}

// Diagnostic recorder: while %TEMP%\patchbay_dump.flag exists at a heartbeat, the
// Return capture and the first OUT's final mix are kept for 10 s and written
// as float WAVs, so a defect can be traced to where it is born.
static void WriteFloatWav(const std::wstring& path, const std::vector<float>& d, size_t frames, uint32_t rate) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    const uint32_t bytes = (uint32_t)(frames * 2 * sizeof(float));
#pragma pack(push, 1)
    struct {
        char riff[4]; uint32_t size; char wave[4]; char fmt[4]; uint32_t fmtSize;
        uint16_t tag, ch; uint32_t rate, byteRate; uint16_t align, bits; char data[4]; uint32_t dataSize;
    } hd = { {'R','I','F','F'}, 36 + bytes, {'W','A','V','E'}, {'f','m','t',' '}, 16,
             3, 2, rate, rate * 8, 8, 32, {'d','a','t','a'}, bytes };
#pragma pack(pop)
    DWORD w = 0;
    WriteFile(h, &hd, sizeof(hd), &w, nullptr);
    WriteFile(h, d.data(), bytes, &w, nullptr);
    CloseHandle(h);
}

bool WasapiEngine::ReadTap(float* dst, size_t n) const {
    if (n == 0 || n > kTapFrames / 2) return false;
    const size_t end = m_tapPos.load(std::memory_order_acquire);
    if (end < n) return false;
    for (size_t i = 0; i < n; ++i) dst[i] = m_tapBuf[(end - n + i) % kTapFrames];
    return true;
}

bool WasapiEngine::Start(uint32_t sampleRate, uint32_t bufferFrames) {
    if (m_running.exchange(true)) {
        dbglog::Writef("engine Start: already running");
        return true;
    }

    // Use configured master sample rate (defaults to 48000)
    const uint32_t masterRate = MasterSampleRate();
    // Buffer frames: AUTO (1 ms IN / 10 ms OUT derived from the sample rate)
    // unless the user chose an explicit value in Advanced Control.
    const int inFrames = ResolvedInFrames();
    const int outFrames = ResolvedOutFrames();
    // Convert frame counts to 100ns units for WASAPI
    const REFERENCE_TIME hnsInputDuration = (REFERENCE_TIME)(10000000.0 * inFrames / masterRate);
    const REFERENCE_TIME hnsOutputDuration = (REFERENCE_TIME)(10000000.0 * outFrames / masterRate);

    dbglog::Writef("engine Start: launching audio thread (sr=%u inFrames=%d outFrames=%d)", masterRate, inFrames, outFrames);

    if (m_autoStrips.load(std::memory_order_relaxed) && !m_watcherThread.joinable()) {
        m_watcherRun.store(true);
        m_watcherThread = std::thread([this]() { DeviceWatcherLoop(); });
    }

    m_audioThread = std::thread([this, masterRate, inFrames, hnsInputDuration, hnsOutputDuration]() {
        timeBeginPeriod(1);
        HRESULT cohr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        dbglog::Writef("engine thread: CoInitializeEx hr=0x%08lX", cohr);
        DWORD taskIndex = 0;
        HANDLE hTask = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);
        if (hTask) AvSetMmThreadPriority(hTask, AVRT_PRIORITY_CRITICAL);

        IMMDeviceEnumerator* pEnum = nullptr;
        {
            HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                             __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&pEnum));
            dbglog::Writef("engine thread: CoCreateInstance hr=0x%08lX pEnum=%p", hr, (void*)pEnum);
        }

        BindWindowsVolume();
        float lastPushedGain = m_masterGain.load();
        bool lastPushedMute = m_masterMuted.load();

        WAVEFORMATEX wfx = MakeFloatStereoFormat(masterRate);

        ActiveCapture captures[MAX_INPUTS];
        ActiveRender renders[MAX_OUTPUTS];
        for (int i = 0; i < MAX_INPUTS; ++i) {
            captures[i].ring.Init(masterRate / 5); // 200ms ring buffer
        }

        auto openStreams = [&]() {
            if (!pEnum) return;
            const int numIn = m_numInputs.load(std::memory_order_relaxed);
            const int numOut = m_numOutputs.load(std::memory_order_relaxed);
            DropVirtualStrips();   // a loaded patch can still name a cable
            // Release captures/renders beyond the active strip count
            // (strips were removed while the engine was running)
            for (int i = numIn; i < MAX_INPUTS; ++i) {
                if (captures[i].client || captures[i].capture || captures[i].deviceIdx != -1) {
                    if (captures[i].client) captures[i].client->Stop();
                    if (captures[i].capture) { captures[i].capture->Release(); captures[i].capture = nullptr; }
                    if (captures[i].client) { captures[i].client->Release(); captures[i].client = nullptr; }
                    captures[i].deviceIdx = -1;
                    captures[i].offset = 0;
                }
            }
            for (int o = numOut; o < MAX_OUTPUTS; ++o) {
                if (renders[o].client || renders[o].render || renders[o].deviceIdx != -1) {
                    if (renders[o].client) renders[o].client->Stop();
                    if (renders[o].render) { renders[o].render->Release(); renders[o].render = nullptr; }
                    if (renders[o].client) { renders[o].client->Release(); renders[o].client = nullptr; }
                    renders[o].deviceIdx = -1;
                    renders[o].offset = 0;
                    renders[o].channels = 2;
                }
            }
            for (int i = 0; i < numIn; ++i) {
                int devIdx = m_inputs[i].inputDeviceIndex;
                const int cfgOffset = (m_inputs[i].channelOffset > 0) ? m_inputs[i].channelOffset : 0;
                // The Return strip captures the LOOPBACK of a render (output) device
                const bool isReturn = (i == numIn - 1);
                // Sharing an endpoint with another strip decides exclusive vs shared:
                // when that changes, the strip has to be opened again.
                bool aloneNow = cfgOffset == 0;
                if (isReturn) aloneNow = true;
                else for (int k = 0; k < numIn - 1; ++k)
                    if (k != i && m_inputs[k].inputDeviceIndex == devIdx) aloneNow = false;
                if (devIdx != captures[i].deviceIdx || cfgOffset != captures[i].offset ||
                    (devIdx >= 0 && aloneNow != captures[i].aloneAtOpen)) {
                    captures[i].aloneAtOpen = aloneNow;
                    if (captures[i].client) captures[i].client->Stop();
                    if (captures[i].capture) { captures[i].capture->Release(); captures[i].capture = nullptr; }
                    if (captures[i].client) { captures[i].client->Release(); captures[i].client = nullptr; }
                    captures[i].deviceIdx = devIdx;
                    captures[i].offset = cfgOffset;
                    captures[i].channels = 2;
                    captures[i].fmt = excl::Fmt::F32;
                    captures[i].exclusive = false;
                    captures[i].ring.Init(masterRate / 5);

                    // Copy the device id under the lock (list may be refreshed concurrently)
                    std::wstring devId;
                    // Virtual cables are routers, not interfaces: always Shared
                    bool virtualCable = false;
                    {
                        std::lock_guard<std::mutex> lk(m_devicesMutex);
                        const auto& devList = isReturn ? m_outputDevices : m_inputDevices;
                        if (devIdx >= 0 && devIdx < (int)devList.size()) {
                            devId = devList[devIdx].id;
                            virtualCable = devList[devIdx].name.find(L"VB-Audio") != std::wstring::npos;
                        }
                    }

                    if (!devId.empty()) {
                        dbglog::Writef("openStreams: cap[%d] devIdx=%d isReturn=%d id=%ls",
                                       i, devIdx, (int)isReturn, devId.c_str());
                        IMMDevice* pDev = nullptr;
                        HRESULT hrGet = pEnum->GetDevice(devId.c_str(), &pDev);
                        if (SUCCEEDED(hrGet) && pDev) {
                            HRESULT hrAct = pDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&captures[i].client);
                            dbglog::Writef("openStreams: cap[%d] Activate hr=0x%08lX", i, hrAct);
                            if (SUCCEEDED(hrAct) && captures[i].client) {
                                bool usedClient3 = false;
                                bool opened = false;
                                // One strip per endpoint: exclusive allows a single client
                                bool alone = cfgOffset == 0;
                                for (int k = 0; k < numIn - 1; ++k)
                                    if (k != i && m_inputs[k].inputDeviceIndex == devIdx) alone = false;
                                if (m_exclusive.load() && !isReturn && !alone)
                                    dbglog::Writef("openStreams: cap[%d] shared (endpoint used by more than one strip)", i);
                                dbglog::Writef("openStreams: cap[%d] dev=%d cable=%d exclusiveMode=%d alone=%d return=%d",
                                               i, devIdx, (int)virtualCable, (int)m_exclusive.load(), (int)alone, (int)isReturn);
                                if (m_exclusive.load() && !isReturn && alone && !virtualCable) {
                                    const HRESULT hrX = excl::Open(pDev, &captures[i].client, masterRate, true,
                                                                   captures[i].channels, captures[i].fmt);
                                    opened = captures[i].exclusive = SUCCEEDED(hrX);
                                    if (!opened) captures[i].fmt = excl::Fmt::F32;
                                    dbglog::Writef("openStreams: cap[%d] exclusive %ls hr=0x%08lX", i,
                                                   excl::Name(captures[i].fmt), hrX);
                                }
                                if (!isReturn && !opened && captures[i].client) {
                                    // Small-period capture for IN strips (user request:
                                    // ~48 samples @ 48 kHz). Most devices clamp to their
                                    // minimum shared period (typically ~3 ms); fall back to
                                    // the default 10 ms path when unavailable or when the
                                    // mix format is not already at the master rate.
                                    IAudioClient3* c3 = nullptr;
                                    if (SUCCEEDED(pDev->Activate(__uuidof(IAudioClient3), CLSCTX_ALL, nullptr, (void**)&c3)) && c3) {
                                        WAVEFORMATEX* mix = nullptr;
                                        if (SUCCEEDED(c3->GetMixFormat(&mix)) && mix) {
                                            if (mix->nSamplesPerSec == (DWORD)masterRate) {
                                                UINT32 defP = 0, fundP = 0, minP = 0, maxP = 0;
                                                if (SUCCEEDED(c3->GetSharedModeEnginePeriod(mix, &defP, &fundP, &minP, &maxP))) {
                                                    UINT32 period = std::clamp<UINT32>((UINT32)std::max(1, inFrames), minP, maxP);
                                                    HRESULT hr3 = c3->InitializeSharedAudioStream(
                                                        AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                                        period, mix, nullptr);
                                                    dbglog::Writef("openStreams: cap[%d] IAudioClient3 period=%d (min=%d max=%d) hr=0x%08lX",
                                                                   i, (int)period, (int)minP, (int)maxP, hr3);
                                                    if (SUCCEEDED(hr3)) {
                                                        captures[i].client->Release();
                                                        captures[i].client = c3;
                                                        captures[i].channels = (mix->nChannels >= 1) ? mix->nChannels : 2;
                                                        usedClient3 = true;
                                                    }
                                                }
                                            } else {
                                                dbglog::Writef("openStreams: cap[%d] mix rate %lu != master %u, skipping IAudioClient3",
                                                               i, mix->nSamplesPerSec, masterRate);
                                            }
                                            CoTaskMemFree(mix);
                                        }
                                        if (!usedClient3) c3->Release();
                                    }
                                }
                                if (!usedClient3 && !opened && captures[i].client) {
                                    DWORD flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
                                    if (isReturn) flags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
                                    HRESULT hrInit = captures[i].client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, hnsInputDuration, 0, &wfx, nullptr);
                                    dbglog::Writef("openStreams: cap[%d] Initialize(float2ch) hr=0x%08lX", i, hrInit);
                                    opened = SUCCEEDED(hrInit);
                                    if (opened) {
                                        captures[i].channels = 2;
                                    } else if (isReturn) {
                                    // Fallback: loopback with the device's native mix format
                                    // (shared-mode mix format is always 32-bit float)
                                    WAVEFORMATEX* mix = nullptr;
                                    if (SUCCEEDED(captures[i].client->GetMixFormat(&mix)) && mix) {
                                        captures[i].client->Release();
                                        captures[i].client = nullptr;
                                        HRESULT hrAct2 = pDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&captures[i].client);
                                        HRESULT hrInit2 = E_FAIL;
                                        if (SUCCEEDED(hrAct2) && captures[i].client) {
                                            hrInit2 = captures[i].client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, hnsInputDuration, 0, mix, nullptr);
                                        }
                                        dbglog::Writef("openStreams: cap[%d] loopback fallback Activate hr=0x%08lX Init hr=0x%08lX ch=%d", i, hrAct2, hrInit2, mix->nChannels);
                                        if (SUCCEEDED(hrInit2)) captures[i].channels = (mix->nChannels >= 1) ? mix->nChannels : 2;
                                        opened = SUCCEEDED(hrInit2);
                                        CoTaskMemFree(mix);
                                    }
                                    }
                                }
                                if (opened) {
                                    HRESULT hrSvc = captures[i].client->GetService(__uuidof(IAudioCaptureClient), (void**)&captures[i].capture);
                                    HRESULT hrStart = captures[i].client->Start();
                                    dbglog::Writef("openStreams: cap[%d] GetService hr=0x%08lX Start hr=0x%08lX", i, hrSvc, hrStart);
                                    if (isReturn) {
                                        WAVEFORMATEX* nm = nullptr;
                                        if (SUCCEEDED(captures[i].client->GetMixFormat(&nm)) && nm) {
                                            dbglog::Writef("openStreams: cap[%d] endpoint mix format %lu Hz, %d ch, %d bit (we capture at %u Hz)",
                                                           i, nm->nSamplesPerSec, nm->nChannels, nm->wBitsPerSample, masterRate);
                                            CoTaskMemFree(nm);
                                        }
                                    }
                                }
                            }
                            pDev->Release();
                        } else {
                            dbglog::Errorf("openStreams: cap[%d] GetDevice FAILED hr=0x%08lX", i, hrGet);
                        }
                    }
                }
            }

            // Pass 0 reopens the strips whose device, pair or sharing changed.
            // Pass 1 gives a second try to strips that ended up without a stream
            // (the endpoint may have been held by a strip that was reopened later).
            // The endpoint the Return strip loops back must stay Shared: in
            // Exclusive, Windows programs cannot play into it and the Return is mute.
            const int returnDev = numIn > 0 ? m_inputs[numIn - 1].inputDeviceIndex : -1;
            bool reopenedAny = false;
            for (int pass = 0; pass < 2; ++pass) {
            if (pass == 1 && !reopenedAny) break;
            for (int o = 0; o < numOut; ++o) {
                int devIdx = m_outputs[o].outputDeviceIndex;
                const int cfgOffset = (m_outputs[o].channelOffset > 0) ? m_outputs[o].channelOffset : 0;
                bool aloneNow = cfgOffset == 0;
                for (int k = 0; k < numOut; ++k)
                    if (k != o && m_outputs[k].outputDeviceIndex == devIdx) aloneNow = false;
                if (devIdx == returnDev) aloneNow = false;
                const bool changed = devIdx != renders[o].deviceIdx || cfgOffset != renders[o].offset ||
                                     (devIdx >= 0 && aloneNow != renders[o].aloneAtOpen);
                const bool retry = pass == 1 && devIdx >= 0 && !renders[o].render;
                if (pass == 0 ? changed : retry) {
                    if (pass == 0) reopenedAny = true;
                    renders[o].aloneAtOpen = aloneNow;
                    if (renders[o].client) renders[o].client->Stop();
                    if (renders[o].render) { renders[o].render->Release(); renders[o].render = nullptr; }
                    if (renders[o].client) { renders[o].client->Release(); renders[o].client = nullptr; }
                    renders[o].deviceIdx = devIdx;
                    renders[o].offset = cfgOffset;
                    renders[o].channels = 2;
                    renders[o].fmt = excl::Fmt::F32;
                    renders[o].exclusive = false;

                    std::wstring devId;
                    bool virtualCable = false;
                    {
                        std::lock_guard<std::mutex> lk(m_devicesMutex);
                        if (devIdx >= 0 && devIdx < (int)m_outputDevices.size()) {
                            devId = m_outputDevices[devIdx].id;
                            virtualCable = m_outputDevices[devIdx].name.find(L"VB-Audio") != std::wstring::npos;
                        }
                    }

                    if (!devId.empty()) {
                        dbglog::Writef("openStreams: rend[%d] devIdx=%d off=%d id=%ls", o, devIdx, cfgOffset, devId.c_str());
                        IMMDevice* pDev = nullptr;
                        HRESULT hrGet = pEnum->GetDevice(devId.c_str(), &pDev);
                        if (SUCCEEDED(hrGet) && pDev) {
                            HRESULT hrAct = pDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&renders[o].client);
                            dbglog::Writef("openStreams: rend[%d] Activate hr=0x%08lX", o, hrAct);
                            bool opened = false;
                            if (SUCCEEDED(hrAct) && renders[o].client) {
                                // Multi-channel endpoints with a pair beyond the
                                // first selected: initialize with the native mix
                                // format and render into the selected pair slots.
                                bool alone = cfgOffset == 0;
                                for (int k = 0; k < numOut; ++k)
                                    if (k != o && m_outputs[k].outputDeviceIndex == devIdx) alone = false;
                                if (devIdx == returnDev) alone = false;
                                if (m_exclusive.load() && !alone)
                                    dbglog::Writef("openStreams: rend[%d] shared (endpoint also used by another strip or the Return)", o);
                                dbglog::Writef("openStreams: rend[%d] dev=%d cable=%d exclusiveMode=%d alone=%d",
                                               o, devIdx, (int)virtualCable, (int)m_exclusive.load(), (int)alone);
                                if (m_exclusive.load() && alone && !virtualCable) {
                                    const HRESULT hrX = excl::Open(pDev, &renders[o].client, masterRate, false,
                                                                   renders[o].channels, renders[o].fmt);
                                    opened = renders[o].exclusive = SUCCEEDED(hrX);
                                    if (!opened) renders[o].fmt = excl::Fmt::F32;
                                    dbglog::Writef("openStreams: rend[%d] exclusive %ls hr=0x%08lX", o,
                                                   excl::Name(renders[o].fmt), hrX);
                                }
                                if (cfgOffset > 0) {
                                    WAVEFORMATEX* mix = nullptr;
                                    if (SUCCEEDED(renders[o].client->GetMixFormat(&mix)) && mix) {
                                        if (mix->nSamplesPerSec == (DWORD)masterRate && mix->nChannels >= cfgOffset * 2 + 2) {
                                            HRESULT hrInit = renders[o].client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, hnsOutputDuration, 0, mix, nullptr);
                                            dbglog::Writef("openStreams: rend[%d] Initialize(mix %dch, pair %d) hr=0x%08lX", o, mix->nChannels, cfgOffset, hrInit);
                                            if (SUCCEEDED(hrInit)) {
                                                renders[o].channels = mix->nChannels;
                                                opened = true;
                                            }
                                        }
                                        CoTaskMemFree(mix);
                                    }
                                }
                                if (!opened && renders[o].client) {
                                    DWORD flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
                                    HRESULT hrInit = renders[o].client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, hnsOutputDuration, 0, &wfx, nullptr);
                                    dbglog::Writef("openStreams: rend[%d] Initialize hr=0x%08lX", o, hrInit);
                                    opened = SUCCEEDED(hrInit);
                                }
                                if (opened) {
                                    renders[o].client->GetBufferSize(&renders[o].bufferFrames);
                                    HRESULT hrSvc = renders[o].client->GetService(__uuidof(IAudioRenderClient), (void**)&renders[o].render);
                                    HRESULT hrStart = renders[o].client->Start();
                                    dbglog::Writef("openStreams: rend[%d] buf=%u ch=%d GetService hr=0x%08lX Start hr=0x%08lX", o, renders[o].bufferFrames, renders[o].channels, hrSvc, hrStart);
                                }
                            }
                            pDev->Release();
                        } else {
                            dbglog::Errorf("openStreams: rend[%d] GetDevice FAILED hr=0x%08lX", o, hrGet);
                        }
                    }
                }
            }
            }   // pass
        };

        // MASTER bus: OUT strips with toMaster are summed here and written to the
        // SAMPLER cable (the MASTER input), in shared mode.
        IAudioClient* mClient = nullptr;
        IAudioRenderClient* mRender = nullptr;
        UINT32 mBufFrames = 0;
        std::wstring mDevId;
        std::vector<float> masterBus(4096 * 2, 0.0f);
        UINT32 masterBusFrames = 0;
        auto releaseMaster = [&]() {
            if (mClient) mClient->Stop();
            if (mRender) { mRender->Release(); mRender = nullptr; }
            if (mClient) { mClient->Release(); mClient = nullptr; }
            mDevId.clear();
        };
        auto openMaster = [&]() {
            std::wstring wantId;
            std::vector<AudioDeviceInfo> outputDevices;
            {
                std::lock_guard<std::mutex> lk(m_devicesMutex);
                outputDevices = m_outputDevices;
            }
            static bool masterDevicesLogged = false;
            if (!masterDevicesLogged) {
                for (const auto& d : outputDevices)
                    dbglog::Errorf("openMaster: render endpoint dev=%ls name=%ls", d.id.c_str(), d.name.c_str());
                masterDevicesLogged = true;
            }
            for (const auto& d : outputDevices)
                if (d.name.find(L"SAMPLER") != std::wstring::npos ||
                    d.name.find(L"CABLE Input") != std::wstring::npos) {
                    wantId = d.id;
                    break;
                }
            if (wantId.empty()) {
                std::wstring vbId;
                int vbCount = 0;
                for (const auto& d : outputDevices)
                    if (d.name.find(L"VB-Audio") != std::wstring::npos) {
                        vbId = d.id;
                        ++vbCount;
                    }
                if (vbCount == 1) wantId = vbId;
            }
            if (wantId.empty()) {
                static bool masterNotFoundLogged = false;
                if (!masterNotFoundLogged) {
                    dbglog::Errorf("openMaster: SAMPLER/CABLE Input/unique VB-Audio render endpoint not found");
                    masterNotFoundLogged = true;
                }
                return;
            }
            if (!mDevId.empty() && wantId == mDevId && mClient) return;
            releaseMaster();
            IMMDevice* pDev = nullptr;
            if (SUCCEEDED(pEnum->GetDevice(wantId.c_str(), &pDev)) && pDev) {
                if (SUCCEEDED(pDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&mClient)) && mClient) {
                    const DWORD flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
                    if (SUCCEEDED(mClient->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, hnsOutputDuration, 0, &wfx, nullptr)) &&
                        SUCCEEDED(mClient->GetBufferSize(&mBufFrames)) &&
                        SUCCEEDED(mClient->GetService(__uuidof(IAudioRenderClient), (void**)&mRender)) &&
                        SUCCEEDED(mClient->Start())) {
                        mDevId = wantId;
                        dbglog::Errorf("openMaster: SAMPLER cable open, buf=%u dev=%ls", mBufFrames, wantId.c_str());
                    } else {
                        dbglog::Errorf("openMaster: SAMPLER cable could not be opened");
                        releaseMaster();
                    }
                }
                pDev->Release();
            }
        };

        std::vector<float> tempIn(4096 * 2, 0.0f);
        std::vector<float> tempOut(4096 * 2, 0.0f);
        std::vector<float> tempAsio(4096 * 2, 0.0f);
        std::vector<float> converted;
        std::vector<float> eqTmp;
        // diagnostic recorder state (see WriteFloatWav)
        constexpr size_t kDumpFrames = 480000;   // 10 s at 48 kHz
        bool dumpActive = false;
        int dumpIn = 0;
        size_t dumpRetPos = 0, dumpOutPos = 0;
        ULONGLONG dumpStart = 0;
        std::vector<float> dumpRet, dumpOut;
        const std::wstring dumpDir = dbglog::TempPath(L"");
        EqState eqIn[MAX_INPUTS], eqOut[MAX_OUTPUTS];
        DynState dynOut[MAX_OUTPUTS];
        GateState gateIn[MAX_INPUTS];
        std::vector<float> gateG;
        auto lastBeat = std::chrono::steady_clock::now();
        // Opening a stream in exclusive mode changes the endpoint format, and
        // Windows reports that as a device change. Reacting to our own open
        // would close and reopen everything in a loop (silence), so these
        // notifications are ignored for a few seconds after every (re)open.
        auto settleUntil = lastBeat + std::chrono::seconds(3);
        UINT32 lastMaster = 0;
        unsigned long long iterCount = 0;
        float maxPeakSinceBeat[MAX_INPUTS][2] = {};
        float maxOutPeakSinceBeat[MAX_OUTPUTS][2] = {};
        unsigned long long outWriteCount = 0;
        unsigned long long asioPopSinceBeat[MAX_OUTPUTS] = {};
        size_t asioInPendingSinceBeat[MAX_INPUTS] = {};
        unsigned long long devStarved[MAX_OUTPUTS] = {};   // output buffer found empty
        unsigned long long capGlitch[MAX_INPUTS] = {};     // capture discontinuities
        unsigned long long capGlitchBeat[MAX_INPUTS] = {};   // capGlitch at the previous 2 s beat
        int capBadBeats[MAX_INPUTS] = {};                     // consecutive beats with a glitch on nearly every packet
        std::chrono::steady_clock::time_point capHealAt[MAX_INPUTS] = {};
        std::chrono::steady_clock::time_point capStallAt[MAX_INPUTS] = {};   // last stall reopen (cooldown)
        // Diagnostics only (no behaviour change): gaps between capture packets.
        long long capLastQpc[MAX_INPUTS] = {};          // QPC of the last packet (or of reopen)
        bool capLastSilent[MAX_INPUTS] = {};           // last packet carried AUDCLNT_BUFFERFLAGS_SILENT
        bool capGapReported[MAX_INPUTS] = {};          // one log line per stall, re-armed by a packet
        void* capTrackedPtr[MAX_INPUTS] = {};          // detects reopen to reset the gap timer
        unsigned long long capPkts[MAX_INPUTS] = {};   // packets received (diagnostics heartbeat)
        int diagBeats = 0;                             // 2 s beats since the last DIAG heartbeat

        LARGE_INTEGER qpcFreq, qpcPrev = {};
        QueryPerformanceFrequency(&qpcFreq);
        unsigned maxGapUs = 0;
        unsigned curTurnGapUs = 0;   // time since the previous engine turn (us)
        unsigned long long lastFailMask = 0;   // strips whose device could not be opened (logged on change only)
        while (m_running.load()) {
            ++iterCount;
            {   // pause since the previous turn (no I/O, two cheap calls)
                LARGE_INTEGER now; QueryPerformanceCounter(&now);
                if (qpcPrev.QuadPart) {
                    const unsigned gap = (unsigned)((now.QuadPart - qpcPrev.QuadPart) * 1000000 / qpcFreq.QuadPart);
                    if (gap > maxGapUs) maxGapUs = gap;
                    curTurnGapUs = gap;
                }
                qpcPrev = now;
            }
            // Active strip counts, re-read every iteration so strip
            // add/remove from the GUI is picked up immediately.
            const int numIn = m_numInputs.load(std::memory_order_relaxed);
            const int numOut = m_numOutputs.load(std::memory_order_relaxed);
            // Diagnostic recorder: requested by the watcher thread; the files are
            // written by a short-lived thread, never from here.
            if (!dumpActive && m_dumpRequest.load(std::memory_order_relaxed)) {
                m_dumpRequest.store(false);
                dumpRet.assign(kDumpFrames * 2, 0.0f);
                dumpOut.assign(kDumpFrames * 2, 0.0f);
                dumpRetPos = dumpOutPos = 0;
                dumpStart = GetTickCount64();
                dumpIn = m_dumpIn.load();
                dumpActive = true;
            }
            if (dumpActive && (GetTickCount64() - dumpStart > 12000 ||
                               (dumpRetPos >= kDumpFrames && dumpOutPos >= kDumpFrames))) {
                dumpActive = false;
                std::thread([dir = dumpDir, a = std::move(dumpRet), b = std::move(dumpOut),
                             ra = std::max<size_t>(dumpRetPos, 1), rb = std::max<size_t>(dumpOutPos, 1), masterRate]() {
                    WriteFloatWav(dir + L"patchbay_dump_return.wav", a, ra, masterRate);
                    WriteFloatWav(dir + L"patchbay_dump_out1.wav", b, rb, masterRate);
                }).detach();
                dumpRet = std::vector<float>();
                dumpOut = std::vector<float>();
            }
            if (std::chrono::steady_clock::now() - lastBeat > std::chrono::seconds(2)) {
                lastBeat = std::chrono::steady_clock::now();
                {
                    unsigned long long st = 0, gl = 0;
                    for (int o = 0; o < numOut; ++o) st += devStarved[o];
                    for (int i = 0; i < numIn; ++i) gl += capGlitch[i];
                    m_statStarved.store(st, std::memory_order_relaxed);
                    m_statGlitch.store(gl, std::memory_order_relaxed);
                    for (int i = 0; i < numIn; ++i) m_statGlitchIn[i].store(capGlitch[i], std::memory_order_relaxed);
                    m_statGapUs.store(maxGapUs, std::memory_order_relaxed);
                    maxGapUs = 0;
                }
              if (dbglog::Verbose()) {   // the trace below is verbose-only: no disk I/O by default
                int activeCaps = 0, activeRends = 0;
                for (int i = 0; i < numIn; ++i) if (captures[i].capture) ++activeCaps;
                for (int o = 0; o < numOut; ++o) if (renders[o].render) ++activeRends;
                dbglog::Writef("engine heartbeat: iter=%llu in=%d out=%d activeCaps=%d activeRends=%d lastMaster=%u outWrites=%llu",
                               iterCount, numIn, numOut, activeCaps, activeRends, lastMaster, outWriteCount);
                for (int o = 0; o < numOut; ++o)
                    if (devStarved[o]) dbglog::Writef("  out[%d] device buffer empty %llu times so far", o, devStarved[o]);
                for (int i = 0; i < numIn; ++i)
                    if (capGlitch[i]) dbglog::Writef("  in[%d] capture discontinuities %llu so far", i, capGlitch[i]);
                size_t underruns = 0;
                for (int i = 0; i < numIn; ++i) underruns += captures[i].ring.underruns;
                if (underruns) dbglog::Writef("  exclusive ring underruns so far: %zu", underruns);
                for (int i = 0; i < numIn; ++i) {
                    if (maxPeakSinceBeat[i][0] > 0.01f || maxPeakSinceBeat[i][1] > 0.01f)
                        dbglog::Writef("  in[%d] maxPeak L=%.3f R=%.3f routed=%d%d%d%d",
                                       i, maxPeakSinceBeat[i][0], maxPeakSinceBeat[i][1],
                                       (int)m_inputs[i].routedTo[0], (int)m_inputs[i].routedTo[1],
                                       (int)m_inputs[i].routedTo[2], (int)m_inputs[i].routedTo[3]);
                    maxPeakSinceBeat[i][0] = 0.0f;
                    maxPeakSinceBeat[i][1] = 0.0f;
                }
                for (int o = 0; o < numOut; ++o) {
                    if (maxOutPeakSinceBeat[o][0] > 0.01f || maxOutPeakSinceBeat[o][1] > 0.01f)
                        dbglog::Writef("  out[%d] maxPeak L=%.3f R=%.3f", o, maxOutPeakSinceBeat[o][0], maxOutPeakSinceBeat[o][1]);
                    maxOutPeakSinceBeat[o][0] = 0.0f;
                    maxOutPeakSinceBeat[o][1] = 0.0f;
                }
                for (int i = 0; i < numIn; ++i) {
                    size_t pend = (size_t)(m_asioIn[i].writePos.load() - m_asioIn[i].readPos.load());
                    if (pend > 0) asioInPendingSinceBeat[i] = pend;
                }
                for (int i = 0; i < numIn; ++i) {
                    if (asioInPendingSinceBeat[i] > 0)
                        dbglog::Writef("  dawIn[%d] pending=%zu frames queued for DAW", i, asioInPendingSinceBeat[i]);
                    asioInPendingSinceBeat[i] = 0;
                }
                for (int o = 0; o < numOut; ++o) {
                    size_t pend = (size_t)(m_asioOut[o].writePos.load() - m_asioOut[o].readPos.load());
                    if (asioPopSinceBeat[o] > 0 || pend > 0)
                        dbglog::Writef("  dawOut[%d] popped=%llu pending=%zu (frames returned by DAW)", o, asioPopSinceBeat[o], pend);
                    asioPopSinceBeat[o] = 0;
                }
              }
                // Watchdog: a capture that flags a discontinuity on nearly every packet
                // (seen after loading a saved patch) is stuck in a bad state; closing it lets
                // openStreams() bring it back up clean, like deleting and re-adding the strip.
                for (int i = 0; i < numIn; ++i) {
                    const unsigned long long d = capGlitch[i] - capGlitchBeat[i];
                    capGlitchBeat[i] = capGlitch[i];
                    capBadBeats[i] = (captures[i].capture && d >= 300) ? capBadBeats[i] + 1 : 0;
                    const auto nowT = std::chrono::steady_clock::now();
                    // Diagnostics heartbeat every 10 s: proves the engine is alive even when a stream is quiet.
                    if (i == 0 && ++diagBeats >= 5) {
                        diagBeats = 0;
                        for (int k = 0; k < numIn; ++k) {
                            LARGE_INTEGER q; QueryPerformanceCounter(&q);
                            const double ageMs = captures[k].capture && capLastQpc[k]
                                ? (double)(q.QuadPart - capLastQpc[k]) * 1000.0 / (double)qpcFreq.QuadPart : -1.0;
                            dbglog::Errorf("DIAG HB IN %d: open=%d pkts=%llu lastPacketAgeMs=%.0f discont=%llu",
                                           k + 1, (int)(captures[k].capture != nullptr), capPkts[k], ageMs, capGlitch[k]);
                        }
                    }
                    // Diagnostics: no packet for >1 s while the stream is open (log once per stall).
                    if (captures[i].capture && capLastQpc[i] && !capGapReported[i]) {
                        LARGE_INTEGER q; QueryPerformanceCounter(&q);
                        const double gapMs = (double)(q.QuadPart - capLastQpc[i]) * 1000.0 / (double)qpcFreq.QuadPart;
                        if (gapMs > 1000.0) {
                            capGapReported[i] = true;
                            dbglog::Errorf("DIAG IN %d: no capture packet for %.0f ms (lastWasSilent=%d, exclusive=%d)",
                                           i + 1, gapMs, (int)capLastSilent[i], (int)captures[i].exclusive);
                        }
                    }
                    if (capBadBeats[i] >= 2 && nowT - capHealAt[i] > std::chrono::seconds(30)) {
                        capHealAt[i] = nowT;
                        capBadBeats[i] = 0;
                        dbglog::Errorf("IN %d: capture flagged %llu discontinuities in 2 s, reopening its stream", i + 1, d);
                        if (captures[i].client) captures[i].client->Stop();
                        if (captures[i].capture) { captures[i].capture->Release(); captures[i].capture = nullptr; }
                        if (captures[i].client) { captures[i].client->Release(); captures[i].client = nullptr; }
                        captures[i].deviceIdx = -1;
                    }
                }
            }
            openStreams();
            openMaster();

            {
                int open = 0, exclusive = 0;
                for (int i = 0; i < numIn; ++i)
                    if (captures[i].capture) { ++open; exclusive += captures[i].exclusive; }
                for (int o = 0; o < numOut; ++o)
                    if (renders[o].render) { ++open; exclusive += renders[o].exclusive; }
                m_openStreams.store(open);
                // Report a strip whose device could not be opened once, when the set
                // of failing strips changes. This block runs every turn of the loop:
                // it must never write to disk on each pass.
                {
                    unsigned long long failMask = 0;
                    for (int i = 0; i < numIn - 1 && i < 32; ++i)
                        if (m_inputs[i].inputDeviceIndex >= 0 && !captures[i].capture) failMask |= 1ull << i;
                    for (int o = 0; o < numOut && o < 32; ++o)
                        if (m_outputs[o].outputDeviceIndex >= 0 && !renders[o].render) failMask |= 1ull << (32 + o);
                    if (failMask != lastFailMask) {
                        lastFailMask = failMask;
                        for (int i = 0; i < 32; ++i)
                            if (failMask & (1ull << i))
                                dbglog::Errorf("IN %d: a device is selected but its stream could not be opened", i + 1);
                        for (int o = 0; o < 32; ++o)
                            if (failMask & (1ull << (32 + o)))
                                dbglog::Errorf("OUT %d: a device is selected but its stream could not be opened", o + 1);
                    }
                }
                for (int i = 0; i < numIn; ++i) m_inExcl[i].store(captures[i].capture && captures[i].exclusive);
                for (int o = 0; o < numOut; ++o) m_outExcl[o].store(renders[o].render && renders[o].exclusive);
                m_rate.store(masterRate);
                m_exclusiveStreams.store(exclusive);
            }

            // Auto-heal: a device property/state change can leave open WASAPI
            // streams silently mute (e.g. toggling Spatial Sound). Tear every
            // stream down so openStreams() re-creates them from scratch.
            const bool force = m_forceReopen.exchange(false);
            if (m_streamsDirty.exchange(false) &&
                (force || !(m_exclusive.load() && std::chrono::steady_clock::now() < settleUntil))) {
                settleUntil = std::chrono::steady_clock::now() + std::chrono::seconds(3);
                dbglog::Writef("auto-heal: device change detected, reopening all streams");
                for (int i = 0; i < numIn; ++i) {
                    if (captures[i].client) captures[i].client->Stop();
                    if (captures[i].capture) { captures[i].capture->Release(); captures[i].capture = nullptr; }
                    if (captures[i].client) { captures[i].client->Release(); captures[i].client = nullptr; }
                    captures[i].deviceIdx = -1;
                }
                for (int o = 0; o < numOut; ++o) {
                    if (renders[o].client) renders[o].client->Stop();
                    if (renders[o].render) { renders[o].render->Release(); renders[o].render = nullptr; }
                    if (renders[o].client) { renders[o].client->Release(); renders[o].client = nullptr; }
                    renders[o].deviceIdx = -1;
                }
                openStreams();
                openMaster();
            }

            // Volume sync: default-device changes rebind; Master fader/mute
            // changes made in the GUI push back to the Windows device.
            if (m_volumeRebind.exchange(false)) {
                UnbindWindowsVolume();
                BindWindowsVolume();
                lastPushedGain = m_masterGain.load();
                lastPushedMute = m_masterMuted.load();
            }
            if (m_epVol) {
                float g = m_masterGain.load();
                bool m = m_masterMuted.load();
                if (g != lastPushedGain) {
                    static_cast<IAudioEndpointVolume*>(m_epVol)->SetMasterVolumeLevelScalar(g, nullptr);
                    lastPushedGain = g;
                }
                if (m != lastPushedMute) {
                    static_cast<IAudioEndpointVolume*>(m_epVol)->SetMute(m ? TRUE : FALSE, nullptr);
                    lastPushedMute = m;
                }
            }

            // Stall heal, every turn: shared-mode capture keeps delivering packets (SILENT
            // during silence), so a non-loopback capture with no packet for 500 ms is stuck.
            // Reopen it at once. Skipped when the engine itself was paused (not a device fault)
            // and for the last strip, which is the Return loopback and may idle legitimately.
            if (curTurnGapUs < 50000) {
                for (int i = 0; i < numIn - 1; ++i) {
                    if (!captures[i].capture || !capLastQpc[i] || capTrackedPtr[i] != (void*)captures[i].capture) continue;
                    LARGE_INTEGER q; QueryPerformanceCounter(&q);
                    const double gapMs = (double)(q.QuadPart - capLastQpc[i]) * 1000.0 / (double)qpcFreq.QuadPart;
                    const auto nowT = std::chrono::steady_clock::now();
                    if (gapMs > 500.0 && nowT - capStallAt[i] > std::chrono::milliseconds(500)) {
                        capStallAt[i] = nowT;
                        dbglog::Errorf("AUTOHEAL IN %d: no packet for %.0f ms, reopening stream", i + 1, gapMs);
                        if (captures[i].client) captures[i].client->Stop();
                        if (captures[i].capture) { captures[i].capture->Release(); captures[i].capture = nullptr; }
                        if (captures[i].client) { captures[i].client->Release(); captures[i].client = nullptr; }
                        captures[i].deviceIdx = -1;
                    }
                }
            }

            // 1. Drain ALL available capture packets into each input's ring buffer
            const int tapKind = m_tapKind.load(std::memory_order_relaxed);
            const int tapIdx = m_tapIdx.load(std::memory_order_relaxed);
            const int tapCh = m_tapCh.load(std::memory_order_relaxed);
            size_t tapPos = m_tapPos.load(std::memory_order_relaxed);
            for (int i = 0; i < numIn; ++i) {
                float pL = m_inputs[i].peakL * 0.88f;
                float pR = m_inputs[i].peakR * 0.88f;
                // Monitor switch: where the post-fader signal is allowed to go
                const bool feedDaw = (m_inputs[i].monitor != MonitorState::Off);
                const bool feedOuts = (m_inputs[i].monitor == MonitorState::On);

                if (captures[i].capture) {
                    if (capTrackedPtr[i] != (void*)captures[i].capture) {   // new/reopened stream: restart gap timer
                        capTrackedPtr[i] = (void*)captures[i].capture;
                        LARGE_INTEGER q; QueryPerformanceCounter(&q);
                        capLastQpc[i] = q.QuadPart;
                        capGapReported[i] = false;
                    }
                    UINT32 packetLength = 0;
                    while (SUCCEEDED(captures[i].capture->GetNextPacketSize(&packetLength)) && packetLength > 0) {
                        BYTE* pData = nullptr;
                        UINT32 numFrames = 0;
                        DWORD flags = 0;
                        if (SUCCEEDED(captures[i].capture->GetBuffer(&pData, &numFrames, &flags, nullptr, nullptr))) {
                            {
                                LARGE_INTEGER q; QueryPerformanceCounter(&q);
                                const double gapMs = (double)(q.QuadPart - capLastQpc[i]) * 1000.0 / (double)qpcFreq.QuadPart;
                                if (gapMs > 300.0 && capLastQpc[i]) {
                                    dbglog::Errorf("DIAG IN %d: capture packet gap %.0f ms (lastWasSilent=%d, nowSilent=%d)",
                                                   i + 1, gapMs, (int)capLastSilent[i], (int)((flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0));
                                }
                                capLastQpc[i] = q.QuadPart;
                                capLastSilent[i] = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
                                capGapReported[i] = false;
                                ++capPkts[i];
                            }
                            if (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) ++capGlitch[i];
                            if (numFrames > 0) {
                                if (tempIn.size() < numFrames * 2) tempIn.resize(numFrames * 2);
                                if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT) && pData) {
                                    const int ch = (captures[i].channels >= 1) ? captures[i].channels : 2;
                                    const float* src = reinterpret_cast<const float*>(pData);
                                    if (captures[i].fmt != excl::Fmt::F32) {
                                        converted.resize((size_t)numFrames * ch);
                                        excl::ToFloat(pData, captures[i].fmt, converted.size(), converted.data());
                                        src = converted.data();
                                    }
                                    // Stereo pair selected for this strip inside
                                    // the endpoint's channel stream
                                    int off = captures[i].offset * 2;
                                    if (off + 1 >= ch) off = 0;
                                    if (gateG.size() < numFrames) gateG.resize(numFrames);
                                    const float gThr = GateThresholdLin(m_inputs[i].gate.preset);
                                    bool gateShut = false;
                                    for (UINT32 f = 0; f < numFrames; ++f) {
                                        float l = src[f * ch + off];
                                        float r = (ch > off + 1) ? src[f * ch + off + 1] : l;
                                        if (m_inputs[i].monoFold) {
                                            // Static MONO: whichever channel carries
                                            // signal is mirrored into the silent one.
                                            if (l == 0.0f && r != 0.0f) l = r;
                                            else if (r == 0.0f && l != 0.0f) r = l;
                                        }
                                        if (tapKind == 0 && tapIdx == i)
                                            m_tapBuf[tapPos++ % kTapFrames] = tapCh ? r : l;
                                        if (dumpActive && i == dumpIn && dumpRetPos < kDumpFrames) {
                                            dumpRet[dumpRetPos * 2] = l;
                                            dumpRet[dumpRetPos * 2 + 1] = r;
                                            ++dumpRetPos;
                                        }
                                        const float g = gateIn[i].Step(std::max(std::fabs(l), std::fabs(r)), gThr, (float)masterRate);
                                        gateG[f] = g;
                                        if (g < 1.0f) gateShut = true;
                                        pL = std::max(pL, std::fabs(l) * g);
                                        pR = std::max(pR, std::fabs(r) * g);
                                        tempIn[f * 2] = m_inputs[i].mutedL ? 0.0f : (l * m_inputs[i].gainL);
                                        tempIn[f * 2 + 1] = m_inputs[i].mutedR ? 0.0f : (r * m_inputs[i].gainR);
                                        maxPeakSinceBeat[i][0] = std::max(maxPeakSinceBeat[i][0], std::fabs(tempIn[f * 2]));
                                        maxPeakSinceBeat[i][1] = std::max(maxPeakSinceBeat[i][1], std::fabs(tempIn[f * 2 + 1]));
                                    }
                                    // Gate + EQ, computed once per block. The OUT strips always get it;
                                    // the DAW gets it too, except the Return (loopback stays clean).
                                    const bool procDaw = feedDaw && i != ReturnIndex();
                                    if (feedOuts || procDaw) {
                                        eqIn[i].Update(m_inputs[i].eq, (double)masterRate);
                                        if (eqIn[i].Active() || gateShut) {
                                            eqTmp.assign(tempIn.begin(), tempIn.begin() + (size_t)numFrames * 2);
                                            if (gateShut)
                                                for (UINT32 f = 0; f < numFrames; ++f) { eqTmp[f * 2] *= gateG[f]; eqTmp[f * 2 + 1] *= gateG[f]; }
                                            if (eqIn[i].Active()) eqIn[i].Process(eqTmp.data(), numFrames);
                                            if (feedOuts) captures[i].ring.Push(eqTmp.data(), numFrames);
                                            if (procDaw) PushAsioInputFrames(i, eqTmp.data(), numFrames);
                                        } else {
                                            if (feedOuts) captures[i].ring.Push(tempIn.data(), numFrames);
                                            if (procDaw) PushAsioInputFrames(i, tempIn.data(), numFrames);
                                        }
                                    }
                                    if (feedDaw && !procDaw) PushAsioInputFrames(i, tempIn.data(), numFrames);
                                } else {
                                    std::fill_n(tempIn.begin(), numFrames * 2, 0.0f);
                                    if (feedOuts) captures[i].ring.Push(tempIn.data(), numFrames);
                                    if (feedDaw) PushAsioInputFrames(i, tempIn.data(), numFrames);   // silence
                                }
                            }
                            captures[i].capture->ReleaseBuffer(numFrames);
                        } else {
                            break;
                        }
                    }
                }
                m_inputs[i].peakL = std::clamp(pL, 0.0f, 1.0f);
                m_inputs[i].peakR = std::clamp(pR, 0.0f, 1.0f);
            }

            if (tapKind == 0) m_tapPos.store(tapPos, std::memory_order_release);

            // 2. Determine master clock frames to advance based on active outputs (or 240 frames = 5ms)
            UINT32 masterFrames = 0;
            for (int o = 0; o < numOut; ++o) {
                if (renders[o].render && renders[o].client) {
                    UINT32 padding = 0;
                    if (SUCCEEDED(renders[o].client->GetCurrentPadding(&padding))) {
                        UINT32 avail = renders[o].bufferFrames - padding;
                        if (avail > masterFrames) masterFrames = avail;
                    }
                }
            }
            if (mRender && mClient) {
                UINT32 padding = 0;
                if (SUCCEEDED(mClient->GetCurrentPadding(&padding))) {
                    UINT32 avail = (mBufFrames > padding) ? mBufFrames - padding : 0;
                    if (avail > masterFrames) masterFrames = avail;
                }
            }
            if (masterFrames == 0) {
                Sleep(2);
                continue;
            }
            masterFrames = std::min<UINT32>(masterFrames, 2048);
            lastMaster = masterFrames;

            if (tempOut.size() < masterFrames * 2) tempOut.resize(masterFrames * 2);
            if (tempIn.size() < masterFrames * 2) tempIn.resize(masterFrames * 2);

            // 3. Mix routed inputs into each active output
            std::fill_n(masterBus.begin(), std::min<size_t>(masterBus.size(), (size_t)masterFrames * 2), 0.0f);
            masterBusFrames = 0;
            for (int o = 0; o < numOut; ++o) {
                float pL = m_outputs[o].peakL * 0.88f;
                float pR = m_outputs[o].peakR * 0.88f;

                if (renders[o].render && renders[o].client) {
                    UINT32 padding = 0;
                    if (SUCCEEDED(renders[o].client->GetCurrentPadding(&padding))) {
                        if (padding == 0 && outWriteCount > 400) ++devStarved[o];
                        UINT32 avail = renders[o].bufferFrames - padding;
                        UINT32 toWrite = std::min(avail, masterFrames);
                        if (toWrite > 0) {
                            std::fill_n(tempOut.begin(), toWrite * 2, 0.0f);
                            for (int i = 0; i < numIn; ++i) {
                                if (m_inputs[i].routedTo[o] && captures[i].ring.countFrames[o] > 0) {
                                    captures[i].ring.ReadForOutput(o, tempIn.data(), toWrite,
                                                                   renders[o].exclusive ? 576 : 0);
                                    for (UINT32 f = 0; f < toWrite * 2; ++f) {
                                        tempOut[f] += tempIn[f];
                                    }
                                }
                            }
                            // Mix in what the ASIO host (Reaper) plays through this output
                            {
                                // Drift control: Reaper's clock and this loop's
                                // clock are independent; bound the return ring
                                // instead of letting latency grow to capacity.
                                size_t pend = (size_t)(m_asioOut[o].writePos.load() - m_asioOut[o].readPos.load());
                                if (pend > 2048) {
                                    m_asioOut[o].readPos.store(m_asioOut[o].writePos.load());
                                    dbglog::Writef("engine: drift skip on dawOut[%d] (backlog > 2048 frames)", o);
                                }
                                if (tempAsio.size() < toWrite * 2) tempAsio.resize(toWrite * 2);
                                size_t got = PopAsioOutputFrames(o, tempAsio.data(), toWrite);
                                asioPopSinceBeat[o] += got;
                                for (size_t f = 0; f < got * 2; ++f) {
                                    tempOut[f] += tempAsio[f];
                                }
                            }
                            // Compressor / limiter first, then the strip EQ (so boosts are not squashed), before the fader and the Master
                            dynOut[o].Process(tempOut.data(), (int)toWrite, m_outputs[o].dyn, (float)masterRate);
                            m_outputs[o].grDb = dynOut[o].grDb;
                            eqOut[o].Update(m_outputs[o].eq, (double)masterRate);
                            if (eqOut[o].Active()) eqOut[o].Process(tempOut.data(), toWrite);
                            float master = m_masterMuted.load() ? 0.0f : m_masterGain.load();
                            for (UINT32 f = 0; f < toWrite; ++f) {
                                float l = m_outputs[o].mutedL ? 0.0f : (tempOut[f * 2] * m_outputs[o].gainL * master);
                                float r = m_outputs[o].mutedR ? 0.0f : (tempOut[f * 2 + 1] * m_outputs[o].gainR * master);
                                tempOut[f * 2] = std::clamp(l, -1.0f, 1.0f);
                                tempOut[f * 2 + 1] = std::clamp(r, -1.0f, 1.0f);
                                if (tapKind == 1 && tapIdx == o)
                                    m_tapBuf[tapPos++ % kTapFrames] = tempOut[f * 2 + (tapCh ? 1 : 0)];
                                if (dumpActive && o == 0 && dumpOutPos < kDumpFrames) {
                                    dumpOut[dumpOutPos * 2] = tempOut[f * 2];
                                    dumpOut[dumpOutPos * 2 + 1] = tempOut[f * 2 + 1];
                                    ++dumpOutPos;
                                }
                                pL = std::max(pL, std::fabs(tempOut[f * 2]));
                                pR = std::max(pR, std::fabs(tempOut[f * 2 + 1]));
                                maxOutPeakSinceBeat[o][0] = std::max(maxOutPeakSinceBeat[o][0], std::fabs(tempOut[f * 2]));
                                maxOutPeakSinceBeat[o][1] = std::max(maxOutPeakSinceBeat[o][1], std::fabs(tempOut[f * 2 + 1]));
                            }
                            if (m_outputs[o].toMaster) {
                                bool returnMonRoutedToThisOut = false;
                                const int returnIdx = ReturnIndex();
                                if (returnIdx >= 0 && m_inputs[returnIdx].monitor == MonitorState::On)
                                    returnMonRoutedToThisOut = m_inputs[returnIdx].routedTo[o];
                                if (!returnMonRoutedToThisOut) {
                                    for (UINT32 f = 0; f < toWrite * 2; ++f) masterBus[f] += tempOut[f];
                                    masterBusFrames = std::max(masterBusFrames, toWrite);
                                }
                            }
                            BYTE* pData = nullptr;
                            if (SUCCEEDED(renders[o].render->GetBuffer(toWrite, &pData)) && pData) {
                                const int rch = renders[o].channels;
                                if (rch > 2) {
                                    // Multi-channel mix format: write the strip's
                                    // stereo pair into its channel slots, silence elsewhere
                                    const int dstOff = renders[o].offset * 2;
                                    converted.assign((size_t)toWrite * rch, 0.0f);
                                    float* out = converted.data();
                                    for (UINT32 f = 0; f < toWrite; ++f) {
                                        out[(size_t)f * rch + dstOff] = tempOut[f * 2];
                                        out[(size_t)f * rch + dstOff + 1] = tempOut[f * 2 + 1];
                                    }
                                    excl::FromFloat(out, renders[o].fmt, converted.size(), pData);
                                } else {
                                    excl::FromFloat(tempOut.data(), renders[o].fmt, (size_t)toWrite * 2, pData);
                                }
                                renders[o].render->ReleaseBuffer(toWrite, 0);
                                ++outWriteCount;
                            }
                        }
                    }
                }
                m_outputs[o].peakL = std::clamp(pL, 0.0f, 1.0f);
                m_outputs[o].peakR = std::clamp(pR, 0.0f, 1.0f);
            }

            // MASTER bus out to the SAMPLER cable
            if (mRender && mClient && masterBusFrames > 0) {
                UINT32 mPad = 0;
                if (SUCCEEDED(mClient->GetCurrentPadding(&mPad)) && mPad < mBufFrames) {
                    const UINT32 n = std::min(mBufFrames - mPad, masterBusFrames);
                    BYTE* pd = nullptr;
                    if (n > 0 && SUCCEEDED(mRender->GetBuffer(n, &pd)) && pd) {
                        for (size_t k = 0; k < (size_t)n * 2; ++k) masterBus[k] = std::clamp(masterBus[k], -1.0f, 1.0f);
                        excl::FromFloat(masterBus.data(), excl::Fmt::F32, (size_t)n * 2, pd);
                        mRender->ReleaseBuffer(n, 0);
                        static bool masterWriteLogged = false;
                        if (!masterWriteLogged) {
                            dbglog::Writef("master: first write to SAMPLER frames=%u pad=%u", n, mPad);
                            masterWriteLogged = true;
                        }
                    }
                }
            }

            if (tapKind == 1) m_tapPos.store(tapPos, std::memory_order_release);

            Sleep(1);
        }

        for (int i = 0; i < MAX_INPUTS; ++i) {
            if (captures[i].client) { captures[i].client->Stop(); captures[i].client->Release(); }
            if (captures[i].capture) captures[i].capture->Release();
        }
        for (int o = 0; o < MAX_OUTPUTS; ++o) {
            if (renders[o].client) { renders[o].client->Stop(); renders[o].client->Release(); }
            if (renders[o].render) renders[o].render->Release();
        }
        releaseMaster();
        UnbindWindowsVolume();
        if (pEnum) pEnum->Release();
        if (hTask) AvRevertMmThreadCharacteristics(hTask);
        CoUninitialize();
        timeEndPeriod(1);
    });

    return true;
}

void WasapiEngine::Stop() {
    if (!m_running.exchange(false)) return;
    dbglog::Writef("engine Stop: joining audio thread");
    m_watcherRun.store(false);
    if (m_watcherThread.joinable()) m_watcherThread.join();
    if (m_audioThread.joinable()) {
        m_audioThread.join();
    }
    dbglog::Writef("engine Stop: audio thread exited");
}
