#include "asio_driver.h"
#include "mixer_gui.h"
#include <cstring>
#include <cstdio>

AsioMixerDriver::AsioMixerDriver() = default;

AsioMixerDriver::~AsioMixerDriver() {
    stop();
    disposeBuffers();
}

HRESULT STDMETHODCALLTYPE AsioMixerDriver::QueryInterface(REFIID riid, void** ppvObject) {
    if (!ppvObject) return E_POINTER;
    if (riid == IID_IUnknown || riid == CLSID_AsioMixer6Ch) {
        *ppvObject = static_cast<IASIO*>(this);
        AddRef();
        return S_OK;
    }
    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE AsioMixerDriver::AddRef() {
    return ++m_refCount;
}

ULONG STDMETHODCALLTYPE AsioMixerDriver::Release() {
    ULONG count = --m_refCount;
    if (count == 0) {
        delete this;
    }
    return count;
}

ASIOBool STDMETHODCALLTYPE AsioMixerDriver::init(void* sysHandle) {
    m_sysHandle = static_cast<HWND>(sysHandle);
    m_engine.RefreshDevices();
    return 1; // TRUE
}

void STDMETHODCALLTYPE AsioMixerDriver::getDriverName(char* name) {
    if (name) {
        std::strncpy(name, "ASIO Mixer 6Ch (WASAPI)", 31);
        name[31] = '\0';
    }
}

long STDMETHODCALLTYPE AsioMixerDriver::getDriverVersion() {
    return 1;
}

void STDMETHODCALLTYPE AsioMixerDriver::getErrorMessage(char* string) {
    if (string) {
        std::strncpy(string, m_errorMessage, 123);
        string[123] = '\0';
    }
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::start() {
    if (m_running) return ASE_OK;
    m_running = m_engine.Start(static_cast<uint32_t>(m_sampleRate), static_cast<uint32_t>(m_bufferSize));
    return m_running ? ASE_OK : ASE_HWMalfunction;
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::stop() {
    if (!m_running) return ASE_OK;
    m_engine.Stop();
    m_running = false;
    return ASE_OK;
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::getChannels(long* numInputChannels, long* numOutputChannels) {
    if (numInputChannels) *numInputChannels = 6;
    if (numOutputChannels) *numOutputChannels = 6;
    return ASE_OK;
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::getLatencies(long* inputLatency, long* outputLatency) {
    if (inputLatency) *inputLatency = m_bufferSize;
    if (outputLatency) *outputLatency = m_bufferSize;
    return ASE_OK;
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::getBufferSize(long* minSize, long* maxSize, long* preferredSize, long* granularity) {
    if (minSize) *minSize = 64;
    if (maxSize) *maxSize = 2048;
    if (preferredSize) *preferredSize = 256;
    if (granularity) *granularity = 64;
    return ASE_OK;
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::canSampleRate(ASIOSampleRate sampleRate) {
    if (sampleRate == 44100.0 || sampleRate == 48000.0 || sampleRate == 96000.0) {
        return ASE_OK;
    }
    return ASE_NoClock;
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::getSampleRate(ASIOSampleRate* sampleRate) {
    if (sampleRate) *sampleRate = m_sampleRate;
    return ASE_OK;
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::setSampleRate(ASIOSampleRate sampleRate) {
    if (canSampleRate(sampleRate) != ASE_OK) return ASE_NoClock;
    m_sampleRate = sampleRate;
    return ASE_OK;
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::getClockSources(void* clocks, long* numSources) {
    if (numSources) *numSources = 1;
    return ASE_OK;
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::setClockSource(long reference) {
    return (reference == 0) ? ASE_OK : ASE_InvalidParameter;
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::getSamplePosition(ASIOSamples* sPos, ASIOTimeStamp* tStamp) {
    if (sPos) { sPos->hi = 0; sPos->lo = 0; }
    if (tStamp) { tStamp->hi = 0; tStamp->lo = 0; }
    return ASE_OK;
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::getChannelInfo(ASIOChannelInfo* info) {
    if (!info) return ASE_InvalidParameter;
    if (info->channel < 0 || info->channel >= 6) return ASE_InvalidParameter;

    info->isActive = 1;
    info->channelGroup = 0;
    info->type = ASIOSTFloat32LSB;
    std::snprintf(info->name, sizeof(info->name), "%s Ch %ld",
                  info->isInput ? "In" : "Out", info->channel + 1);
    return ASE_OK;
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::createBuffers(ASIOBufferInfo* bufferInfos, long numChannels, long bufferSize, ASIOCallbacks* callbacks) {
    if (!bufferInfos || !callbacks || numChannels <= 0) return ASE_InvalidParameter;
    m_bufferSize = bufferSize;
    m_callbacks = *callbacks;

    m_doubleBuffers[0].assign(numChannels, std::vector<float>(bufferSize, 0.0f));
    m_doubleBuffers[1].assign(numChannels, std::vector<float>(bufferSize, 0.0f));

    for (long i = 0; i < numChannels; ++i) {
        bufferInfos[i].buffers[0] = m_doubleBuffers[0][i].data();
        bufferInfos[i].buffers[1] = m_doubleBuffers[1][i].data();
    }
    return ASE_OK;
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::disposeBuffers() {
    m_doubleBuffers[0].clear();
    m_doubleBuffers[1].clear();
    return ASE_OK;
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::controlPanel() {
    ShowMixerWindow(m_sysHandle, &m_engine);
    return ASE_OK;
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::future(long selector, void* opt) {
    return ASE_InvalidParameter;
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::outputReady() {
    return ASE_OK;
}
