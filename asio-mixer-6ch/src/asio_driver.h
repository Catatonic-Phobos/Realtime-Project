#pragma once
#include "asio_interface.h"
#include "wasapi_engine.h"
#include <atomic>
#include <vector>

class AsioMixerDriver : public IASIO {
public:
    AsioMixerDriver();
    virtual ~AsioMixerDriver();

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;

    // IASIO
    ASIOBool STDMETHODCALLTYPE init(void* sysHandle) override;
    void STDMETHODCALLTYPE getDriverName(char* name) override;
    long STDMETHODCALLTYPE getDriverVersion() override;
    void STDMETHODCALLTYPE getErrorMessage(char* string) override;
    ASIOError STDMETHODCALLTYPE start() override;
    ASIOError STDMETHODCALLTYPE stop() override;
    ASIOError STDMETHODCALLTYPE getChannels(long* numInputChannels, long* numOutputChannels) override;
    ASIOError STDMETHODCALLTYPE getLatencies(long* inputLatency, long* outputLatency) override;
    ASIOError STDMETHODCALLTYPE getBufferSize(long* minSize, long* maxSize, long* preferredSize, long* granularity) override;
    ASIOError STDMETHODCALLTYPE canSampleRate(ASIOSampleRate sampleRate) override;
    ASIOError STDMETHODCALLTYPE getSampleRate(ASIOSampleRate* sampleRate) override;
    ASIOError STDMETHODCALLTYPE setSampleRate(ASIOSampleRate sampleRate) override;
    ASIOError STDMETHODCALLTYPE getClockSources(void* clocks, long* numSources) override;
    ASIOError STDMETHODCALLTYPE setClockSource(long reference) override;
    ASIOError STDMETHODCALLTYPE getSamplePosition(ASIOSamples* sPos, ASIOTimeStamp* tStamp) override;
    ASIOError STDMETHODCALLTYPE getChannelInfo(ASIOChannelInfo* info) override;
    ASIOError STDMETHODCALLTYPE createBuffers(ASIOBufferInfo* bufferInfos, long numChannels, long bufferSize, ASIOCallbacks* callbacks) override;
    ASIOError STDMETHODCALLTYPE disposeBuffers() override;
    ASIOError STDMETHODCALLTYPE controlPanel() override;
    ASIOError STDMETHODCALLTYPE future(long selector, void* opt) override;
    ASIOError STDMETHODCALLTYPE outputReady() override;

private:
    std::atomic<ULONG> m_refCount{1};
    HWND m_sysHandle = nullptr;
    ASIOSampleRate m_sampleRate = 48000.0;
    long m_bufferSize = 256;
    bool m_running = false;
    char m_errorMessage[128] = {0};

    ASIOCallbacks m_callbacks = {};
    std::vector<ASIOBufferInfo> m_bufferInfos;
    std::vector<std::vector<float>> m_doubleBuffers[2];

    WasapiEngine m_engine;
};
