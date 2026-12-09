#pragma once
#include "asio_interface.h"
#include "bridge_ipc.h"
#include <atomic>
#include <vector>
#include <thread>
#include <chrono>

// Channel layout seen by the host (Reaper):
//   Inputs : strip 1 L/R .. strip N L/R (N = tray's active IN count, incl. Return)
//   Outputs: strip 1 L/R .. strip M L/R (M = tray's active OUT count)
//   Master is internal only and is not exposed to the host.
//
// Counts are learned from the tray at driver init (kMsgQuery) and fall back
// to the v1 defaults when the tray is not running. Channel names come from
// the shared-memory header, so DAW channel labels track the GUI strips.
//
// This driver is a thin IPC client: the WASAPI engine and the patchbay state
// live in PatchbayTray.exe (started with Windows). Audio crosses processes
// through shared-memory rings; this DLL only deinterleaves/interleaves ASIO
// buffers and paces the stream.
class AsioMixerDriver : public IASIO {
public:
    static constexpr long kMaxInputChannels = kMaxBridgeInputs * 2;    // 64
    static constexpr long kMaxOutputChannels = kMaxBridgeOutputs * 2;  // 32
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
    std::vector<std::vector<float>> m_doubleBuffers[2];

    // Active channel counts (learned from the tray, defaults match v1)
    long m_numInChannels = kDefaultBridgeInputs * 2;    // 14
    long m_numOutChannels = kDefaultBridgeOutputs * 2;  // 8

    // Host-opened channel map: ASIO channel number -> buffer pair (nullptr when not opened)
    void* m_inputBuffers[kMaxInputChannels][2] = {};
    void* m_outputBuffers[kMaxOutputChannels][2] = {};
    long m_bufferFrames = 0;
    int m_activeBuffer = 0;
    std::atomic<bool> m_streaming{false};
    std::thread m_streamThread;
    std::atomic<unsigned long long> m_samplePosition{0};

    // IPC bridge to PatchbayTray.exe
    HANDLE m_pipe = INVALID_HANDLE_VALUE;
    HANDLE m_mapFile = nullptr;
    BridgeLayout* m_bridge = nullptr;
    std::wstring m_shmName;

    bool AttachBridge();      // ensure tray is running, create shm, ATTACH
    void DetachBridge();      // DETACH + unmap + close
    void StreamingLoop();
    void StartStreaming();
    void StopStreaming();
};
