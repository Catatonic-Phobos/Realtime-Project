#define NOMINMAX
#include "wasapi_engine.h"
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <avrt.h>
#include <mmsystem.h>
#include <comdef.h>
#include <cmath>
#include <algorithm>
#include <vector>
#include <cstring>

WasapiEngine::WasapiEngine() {
    RefreshDevices();
}

WasapiEngine::~WasapiEngine() {
    Stop();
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

                    AudioDeviceInfo info;
                    info.id = pwszID ? pwszID : L"";
                    info.name = friendlyName;
                    info.isInput = isInput;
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

void WasapiEngine::RefreshDevices() {
    EnumerateEndpoints(eCapture, true, m_inputDevices);
    EnumerateEndpoints(eRender, false, m_outputDevices);
}

// Simple stereo float32 ring buffer with independent read cursors per output
struct StereoRingBuffer {
    std::vector<float> data;
    size_t capacityFrames = 0;
    size_t writePos = 0;
    size_t readPos[WasapiEngine::NUM_OUTPUTS] = {0};
    size_t countFrames[WasapiEngine::NUM_OUTPUTS] = {0};

    void Init(size_t frames) {
        capacityFrames = frames;
        data.assign(frames * 2, 0.0f);
        writePos = 0;
        for (int o = 0; o < WasapiEngine::NUM_OUTPUTS; ++o) {
            readPos[o] = 0;
            countFrames[o] = 0;
        }
    }

    void Push(const float* src, size_t frames) {
        for (size_t i = 0; i < frames; ++i) {
            for (int o = 0; o < WasapiEngine::NUM_OUTPUTS; ++o) {
                if (countFrames[o] == capacityFrames) {
                    readPos[o] = (readPos[o] + 1) % capacityFrames;
                    --countFrames[o];
                }
                ++countFrames[o];
            }
            data[writePos * 2] = src[i * 2];
            data[writePos * 2 + 1] = src[i * 2 + 1];
            writePos = (writePos + 1) % capacityFrames;
        }
    }

    void ReadForOutput(int outIdx, float* dst, size_t frames) {
        size_t avail = std::min(frames, countFrames[outIdx]);
        for (size_t i = 0; i < avail; ++i) {
            dst[i * 2] = data[readPos[outIdx] * 2];
            dst[i * 2 + 1] = data[readPos[outIdx] * 2 + 1];
            readPos[outIdx] = (readPos[outIdx] + 1) % capacityFrames;
        }
        countFrames[outIdx] -= avail;
        for (size_t i = avail; i < frames; ++i) {
            dst[i * 2] = 0.0f;
            dst[i * 2 + 1] = 0.0f;
        }
    }
};

struct ActiveCapture {
    IAudioClient* client = nullptr;
    IAudioCaptureClient* capture = nullptr;
    int deviceIdx = -1;
    StereoRingBuffer ring;
};

struct ActiveRender {
    IAudioClient* client = nullptr;
    IAudioRenderClient* render = nullptr;
    UINT32 bufferFrames = 0;
    int deviceIdx = -1;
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

bool WasapiEngine::Start(uint32_t sampleRate, uint32_t bufferFrames) {
    if (m_running.load()) return true;
    m_running.store(true);

    // Always prefer 48000 Hz as master clock
    const uint32_t masterRate = 48000;

    m_audioThread = std::thread([this, masterRate]() {
        timeBeginPeriod(1);
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        DWORD taskIndex = 0;
        HANDLE hTask = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);

        IMMDeviceEnumerator* pEnum = nullptr;
        CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                         __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&pEnum));

        WAVEFORMATEX wfx = MakeFloatStereoFormat(masterRate);
        REFERENCE_TIME hnsInputDuration = 0;        // Let WASAPI use device's native minimum period (prevents Initialize failure)
        REFERENCE_TIME hnsOutputDuration = 100000; // 480 frames @ 48000 Hz (10ms)

        ActiveCapture captures[NUM_INPUTS];
        ActiveRender renders[NUM_OUTPUTS];
        for (int i = 0; i < NUM_INPUTS; ++i) {
            captures[i].ring.Init(masterRate / 5); // 200ms ring buffer
        }

        auto openStreams = [&]() {
            if (!pEnum) return;
            for (int i = 0; i < NUM_INPUTS; ++i) {
                int devIdx = m_inputs[i].inputDeviceIndex;
                if (devIdx != captures[i].deviceIdx) {
                    if (captures[i].client) captures[i].client->Stop();
                    if (captures[i].capture) { captures[i].capture->Release(); captures[i].capture = nullptr; }
                    if (captures[i].client) { captures[i].client->Release(); captures[i].client = nullptr; }
                    captures[i].deviceIdx = devIdx;
                    captures[i].ring.Init(masterRate / 5);

                    if (devIdx >= 0 && devIdx < (int)m_inputDevices.size()) {
                        IMMDevice* pDev = nullptr;
                        if (SUCCEEDED(pEnum->GetDevice(m_inputDevices[devIdx].id.c_str(), &pDev)) && pDev) {
                            if (SUCCEEDED(pDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&captures[i].client))) {
                                DWORD flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
                                if (SUCCEEDED(captures[i].client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, hnsInputDuration, 0, &wfx, nullptr))) {
                                    captures[i].client->GetService(__uuidof(IAudioCaptureClient), (void**)&captures[i].capture);
                                    captures[i].client->Start();
                                }
                            }
                            pDev->Release();
                        }
                    }
                }
            }

            for (int o = 0; o < NUM_OUTPUTS; ++o) {
                int devIdx = m_outputs[o].outputDeviceIndex;
                if (devIdx != renders[o].deviceIdx) {
                    if (renders[o].client) renders[o].client->Stop();
                    if (renders[o].render) { renders[o].render->Release(); renders[o].render = nullptr; }
                    if (renders[o].client) { renders[o].client->Release(); renders[o].client = nullptr; }
                    renders[o].deviceIdx = devIdx;

                    if (devIdx >= 0 && devIdx < (int)m_outputDevices.size()) {
                        IMMDevice* pDev = nullptr;
                        if (SUCCEEDED(pEnum->GetDevice(m_outputDevices[devIdx].id.c_str(), &pDev)) && pDev) {
                            if (SUCCEEDED(pDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&renders[o].client))) {
                                DWORD flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
                                if (SUCCEEDED(renders[o].client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, hnsOutputDuration, 0, &wfx, nullptr))) {
                                    renders[o].client->GetBufferSize(&renders[o].bufferFrames);
                                    renders[o].client->GetService(__uuidof(IAudioRenderClient), (void**)&renders[o].render);
                                    renders[o].client->Start();
                                }
                            }
                            pDev->Release();
                        }
                    }
                }
            }
        };

        std::vector<float> tempIn(4096 * 2, 0.0f);
        std::vector<float> tempOut(4096 * 2, 0.0f);

        while (m_running.load()) {
            openStreams();

            // 1. Drain ALL available capture packets into each input's ring buffer
            for (int i = 0; i < NUM_INPUTS; ++i) {
                float pL = m_inputs[i].peakL * 0.88f;
                float pR = m_inputs[i].peakR * 0.88f;

                if (captures[i].capture) {
                    UINT32 packetLength = 0;
                    while (SUCCEEDED(captures[i].capture->GetNextPacketSize(&packetLength)) && packetLength > 0) {
                        BYTE* pData = nullptr;
                        UINT32 numFrames = 0;
                        DWORD flags = 0;
                        if (SUCCEEDED(captures[i].capture->GetBuffer(&pData, &numFrames, &flags, nullptr, nullptr))) {
                            if (numFrames > 0) {
                                if (tempIn.size() < numFrames * 2) tempIn.resize(numFrames * 2);
                                if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT) && pData) {
                                    const float* src = reinterpret_cast<const float*>(pData);
                                    for (UINT32 f = 0; f < numFrames; ++f) {
                                        float l = src[f * 2];
                                        float r = src[f * 2 + 1];
                                        pL = std::max(pL, std::fabs(l));
                                        pR = std::max(pR, std::fabs(r));
                                        tempIn[f * 2] = m_inputs[i].mutedL ? 0.0f : (l * m_inputs[i].gainL);
                                        tempIn[f * 2 + 1] = m_inputs[i].mutedR ? 0.0f : (r * m_inputs[i].gainR);
                                    }
                                    captures[i].ring.Push(tempIn.data(), numFrames);
                                } else {
                                    std::fill_n(tempIn.begin(), numFrames * 2, 0.0f);
                                    captures[i].ring.Push(tempIn.data(), numFrames);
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

            // 2. Determine master clock frames to advance based on active outputs (or 480 frames = 10ms)
            UINT32 masterFrames = 0;
            for (int o = 0; o < NUM_OUTPUTS; ++o) {
                if (renders[o].render && renders[o].client) {
                    UINT32 padding = 0;
                    if (SUCCEEDED(renders[o].client->GetCurrentPadding(&padding))) {
                        UINT32 avail = renders[o].bufferFrames - padding;
                        if (avail > masterFrames) masterFrames = avail;
                    }
                }
            }
            if (masterFrames == 0) {
                Sleep(2);
                continue;
            }
            masterFrames = std::min<UINT32>(masterFrames, 2048);

            if (tempOut.size() < masterFrames * 2) tempOut.resize(masterFrames * 2);
            if (tempIn.size() < masterFrames * 2) tempIn.resize(masterFrames * 2);

            // 3. Mix routed inputs into each active output
            for (int o = 0; o < NUM_OUTPUTS; ++o) {
                float pL = m_outputs[o].peakL * 0.88f;
                float pR = m_outputs[o].peakR * 0.88f;

                if (renders[o].render && renders[o].client) {
                    UINT32 padding = 0;
                    if (SUCCEEDED(renders[o].client->GetCurrentPadding(&padding))) {
                        UINT32 avail = renders[o].bufferFrames - padding;
                        UINT32 toWrite = std::min(avail, masterFrames);
                        if (toWrite > 0) {
                            std::fill_n(tempOut.begin(), toWrite * 2, 0.0f);
                            for (int i = 0; i < NUM_INPUTS; ++i) {
                                if (m_inputs[i].routedTo[o] && captures[i].ring.countFrames[o] > 0) {
                                    captures[i].ring.ReadForOutput(o, tempIn.data(), toWrite);
                                    for (UINT32 f = 0; f < toWrite * 2; ++f) {
                                        tempOut[f] += tempIn[f];
                                    }
                                }
                            }
                            float master = m_masterMuted.load() ? 0.0f : m_masterGain.load();
                            for (UINT32 f = 0; f < toWrite; ++f) {
                                float l = m_outputs[o].mutedL ? 0.0f : (tempOut[f * 2] * m_outputs[o].gainL * master);
                                float r = m_outputs[o].mutedR ? 0.0f : (tempOut[f * 2 + 1] * m_outputs[o].gainR * master);
                                tempOut[f * 2] = std::clamp(l, -1.0f, 1.0f);
                                tempOut[f * 2 + 1] = std::clamp(r, -1.0f, 1.0f);
                                pL = std::max(pL, std::fabs(tempOut[f * 2]));
                                pR = std::max(pR, std::fabs(tempOut[f * 2 + 1]));
                            }
                            BYTE* pData = nullptr;
                            if (SUCCEEDED(renders[o].render->GetBuffer(toWrite, &pData)) && pData) {
                                std::memcpy(pData, tempOut.data(), toWrite * 2 * sizeof(float));
                                renders[o].render->ReleaseBuffer(toWrite, 0);
                            }
                        }
                    }
                }
                m_outputs[o].peakL = std::clamp(pL, 0.0f, 1.0f);
                m_outputs[o].peakR = std::clamp(pR, 0.0f, 1.0f);
            }

            Sleep(1);
        }

        for (int i = 0; i < NUM_INPUTS; ++i) {
            if (captures[i].client) { captures[i].client->Stop(); captures[i].client->Release(); }
            if (captures[i].capture) captures[i].capture->Release();
        }
        for (int o = 0; o < NUM_OUTPUTS; ++o) {
            if (renders[o].client) { renders[o].client->Stop(); renders[o].client->Release(); }
            if (renders[o].render) renders[o].render->Release();
        }
        if (pEnum) pEnum->Release();
        if (hTask) AvRevertMmThreadCharacteristics(hTask);
        CoUninitialize();
        timeEndPeriod(1);
    });

    return true;
}

void WasapiEngine::Stop() {
    if (!m_running.load()) return;
    m_running.store(false);
    if (m_audioThread.joinable()) {
        m_audioThread.join();
    }
}
