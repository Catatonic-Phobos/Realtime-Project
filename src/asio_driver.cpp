#include "asio_driver.h"
#include "debug_log.h"
#include <avrt.h>
#include <string>
#include <cstring>
#include <cstdio>

AsioMixerDriver::AsioMixerDriver() {
    dbglog::Writef("driver ctor");
}

AsioMixerDriver::~AsioMixerDriver() {
    StopStreaming();
    DetachBridge();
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
    dbglog::Writef("driver init sysHandle=%p", sysHandle);
    return 1; // TRUE
}

void STDMETHODCALLTYPE AsioMixerDriver::getDriverName(char* name) {
    if (name) {
        std::strncpy(name, "ASIO Mixer 6Ch (WASAPI)", 31);
        name[31] = '\0';
    }
}

long STDMETHODCALLTYPE AsioMixerDriver::getDriverVersion() {
    return 2;
}

void STDMETHODCALLTYPE AsioMixerDriver::getErrorMessage(char* string) {
    if (string) {
        std::strncpy(string, m_errorMessage, 123);
        string[123] = '\0';
    }
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::start() {
    if (m_running) return ASE_OK;
    dbglog::Writef("ASIO start: sr=%.0f buf=%ld", m_sampleRate, m_bufferSize);
    if (!m_bridge && !AttachBridge()) {
        std::snprintf(m_errorMessage, sizeof(m_errorMessage), "PatchbayTray not reachable");
        return ASE_HWMalfunction;
    }
    // Skip stale buffered audio from any previous session
    for (int i = 0; i < kBridgeInputs; ++i) ShmRingSkipToLatest(m_bridge->in[i]);
    for (int o = 0; o < kBridgeOutputs; ++o) ShmRingSkipToLatest(m_bridge->out[o]);
    m_running = true;
    StartStreaming();
    return ASE_OK;
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::stop() {
    dbglog::Writef("ASIO stop called (running=%d)", (int)m_running);
    // Host stops the driver when the app loses focus with the transport
    // stopped. Only tear down the ASIO streaming: the bridge and the tray's
    // engine stay alive so patchbay passthrough keeps running.
    StopStreaming();
    m_running = false;
    return ASE_OK;
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::getChannels(long* numInputChannels, long* numOutputChannels) {
    if (numInputChannels) *numInputChannels = kNumInputChannels;
    if (numOutputChannels) *numOutputChannels = kNumOutputChannels;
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
    // 128 frames = 2.67 ms @ 48 kHz; keeps the DAW return path snappy
    if (preferredSize) *preferredSize = 128;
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
    if (sPos) {
        unsigned long long pos = m_samplePosition.load(std::memory_order_relaxed);
        sPos->hi = static_cast<unsigned long>(pos >> 32);
        sPos->lo = static_cast<unsigned long>(pos & 0xffffffffull);
    }
    if (tStamp) {
        auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        unsigned long long v = static_cast<unsigned long long>(ns);
        tStamp->hi = static_cast<unsigned long>(v >> 32);
        tStamp->lo = static_cast<unsigned long>(v & 0xffffffffull);
    }
    return ASE_OK;
}

static void GetAsioChannelName(bool isInput, long channel, char* name, size_t nameSize) {
    if (isInput) {
        long strip = channel / 2;
        char lane = (channel % 2 == 0) ? 'L' : 'R';
        if (strip < 6) {
            std::snprintf(name, nameSize, "In %ld %c", strip + 1, lane);
        } else {
            std::snprintf(name, nameSize, "Return %c", lane);
        }
    } else {
        long strip = channel / 2;
        char lane = (channel % 2 == 0) ? 'L' : 'R';
        std::snprintf(name, nameSize, "Out %ld %c", strip + 1, lane);
    }
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::getChannelInfo(ASIOChannelInfo* info) {
    if (!info) return ASE_InvalidParameter;
    long maxChannel = info->isInput ? kNumInputChannels : kNumOutputChannels;
    if (info->channel < 0 || info->channel >= maxChannel) return ASE_InvalidParameter;

    bool opened = info->isInput
        ? (m_inputBuffers[info->channel][0] != nullptr)
        : (m_outputBuffers[info->channel][0] != nullptr);
    info->isActive = opened ? 1 : 0;
    info->channelGroup = 0;
    info->type = ASIOSTFloat32LSB;
    GetAsioChannelName(info->isInput != 0, info->channel, info->name, sizeof(info->name));
    return ASE_OK;
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::createBuffers(ASIOBufferInfo* bufferInfos, long numChannels, long bufferSize, ASIOCallbacks* callbacks) {
    if (!bufferInfos || !callbacks || numChannels <= 0) return ASE_InvalidParameter;
    m_bufferSize = bufferSize;
    m_callbacks = *callbacks;

    m_doubleBuffers[0].assign(numChannels, std::vector<float>(bufferSize, 0.0f));
    m_doubleBuffers[1].assign(numChannels, std::vector<float>(bufferSize, 0.0f));

    for (long i = 0; i < numChannels; ++i) {
        long maxChannel = bufferInfos[i].isInput ? kNumInputChannels : kNumOutputChannels;
        if (bufferInfos[i].channelNum < 0 || bufferInfos[i].channelNum >= maxChannel) {
            return ASE_InvalidParameter;
        }
        bufferInfos[i].buffers[0] = m_doubleBuffers[0][i].data();
        bufferInfos[i].buffers[1] = m_doubleBuffers[1][i].data();

        if (bufferInfos[i].isInput) {
            m_inputBuffers[bufferInfos[i].channelNum][0] = bufferInfos[i].buffers[0];
            m_inputBuffers[bufferInfos[i].channelNum][1] = bufferInfos[i].buffers[1];
        } else {
            m_outputBuffers[bufferInfos[i].channelNum][0] = bufferInfos[i].buffers[0];
            m_outputBuffers[bufferInfos[i].channelNum][1] = bufferInfos[i].buffers[1];
        }
    }
    m_bufferFrames = bufferSize;
    dbglog::Writef("createBuffers: ch=%ld size=%ld", numChannels, bufferSize);
    return ASE_OK;
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::disposeBuffers() {
    dbglog::Writef("disposeBuffers");
    StopStreaming();
    DetachBridge();
    m_doubleBuffers[0].clear();
    m_doubleBuffers[1].clear();
    for (auto& b : m_inputBuffers) { b[0] = nullptr; b[1] = nullptr; }
    for (auto& b : m_outputBuffers) { b[0] = nullptr; b[1] = nullptr; }
    m_bufferFrames = 0;
    return ASE_OK;
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::controlPanel() {
    dbglog::Writef("controlPanel: requesting UI from tray");
    if (!m_bridge) AttachBridge();
    if (m_bridge && m_pipe != INVALID_HANDLE_VALUE) {
        PipePacket pkt = {};
        pkt.msg = kMsgShowUi;
        pkt.pid = GetCurrentProcessId();
        DWORD written = 0;
        WriteFile(m_pipe, &pkt, sizeof(pkt), &written, nullptr);
    }
    return ASE_OK;
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::future(long selector, void* opt) {
    return ASE_InvalidParameter;
}

ASIOError STDMETHODCALLTYPE AsioMixerDriver::outputReady() {
    return ASE_OK;
}

// ---------------------------------------------------------------------------
// IPC bridge

static bool SendPacket(HANDLE pipe, const PipePacket& pkt) {
    DWORD written = 0;
    return WriteFile(pipe, &pkt, sizeof(pkt), &written, nullptr) && written == sizeof(pkt);
}

static bool ReadPacket(HANDLE pipe, PipePacket& pkt) {
    DWORD read = 0;
    return ReadFile(pipe, &pkt, sizeof(pkt), &read, nullptr) && read == sizeof(pkt);
}

static bool TryConnectPipe(HANDLE* outPipe) {
    HANDLE h = CreateFileW(kPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD mode = PIPE_READMODE_BYTE;
    SetNamedPipeHandleState(h, &mode, nullptr, nullptr);
    *outPipe = h;
    return true;
}

static void GetTrayExePath(wchar_t* path, size_t cch) {
    HMODULE hMod = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&GetTrayExePath), &hMod);
    path[0] = L'\0';
    if (!hMod) return;
    wchar_t dllPath[MAX_PATH] = {0};
    GetModuleFileNameW(hMod, dllPath, MAX_PATH);
    wchar_t* slash = wcsrchr(dllPath, L'\\');
    if (slash) *slash = L'\0';
    _snwprintf_s(path, cch, _TRUNCATE, L"%s\\PatchbayTray.exe", dllPath);
}

bool AsioMixerDriver::AttachBridge() {
    if (m_bridge) return true;

    if (m_pipe == INVALID_HANDLE_VALUE) {
        if (!TryConnectPipe(&m_pipe)) {
            // Launch the tray host and wait for its pipe
            wchar_t exePath[MAX_PATH];
            GetTrayExePath(exePath, MAX_PATH);
            if (!exePath[0]) {
                dbglog::Writef("AttachBridge: cannot resolve PatchbayTray.exe path");
                return false;
            }
            dbglog::Writef("AttachBridge: launching %ls", exePath);
            STARTUPINFOW si = {};
            si.cb = sizeof(si);
            PROCESS_INFORMATION pi = {};
            if (!CreateProcessW(exePath, nullptr, nullptr, nullptr, FALSE,
                                DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP,
                                nullptr, nullptr, &si, &pi)) {
                dbglog::Writef("AttachBridge: CreateProcess failed gle=%lu", GetLastError());
                return false;
            }
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            for (int attempt = 0; attempt < 50 && m_pipe == INVALID_HANDLE_VALUE; ++attempt) {
                Sleep(100);
                TryConnectPipe(&m_pipe);
            }
            if (m_pipe == INVALID_HANDLE_VALUE) {
                dbglog::Writef("AttachBridge: tray pipe never appeared");
                return false;
            }
        }
    }

    // Create the shared memory bridge
    static std::atomic<unsigned> s_seq{0};
    m_shmName = L"Local\\PatchbayBridge_";
    m_shmName += std::to_wstring(GetCurrentProcessId());
    m_shmName += L"_";
    m_shmName += std::to_wstring(s_seq.fetch_add(1));

    m_mapFile = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                   0, sizeof(BridgeLayout), m_shmName.c_str());
    if (!m_mapFile) {
        dbglog::Writef("AttachBridge: CreateFileMapping failed gle=%lu", GetLastError());
        return false;
    }
    m_bridge = static_cast<BridgeLayout*>(MapViewOfFile(m_mapFile, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(BridgeLayout)));
    if (!m_bridge) {
        dbglog::Writef("AttachBridge: MapViewOfFile failed gle=%lu", GetLastError());
        CloseHandle(m_mapFile); m_mapFile = nullptr;
        return false;
    }
    memset(m_bridge, 0, sizeof(BridgeLayout));
    m_bridge->magic = kBridgeMagic;
    m_bridge->version = kBridgeVersion;
    m_bridge->sampleRate = kBridgeSampleRate;
    m_bridge->pid = GetCurrentProcessId();

    PipePacket pkt = {};
    pkt.msg = kMsgAttach;
    pkt.pid = GetCurrentProcessId();
    pkt.sampleRate = kBridgeSampleRate;
    wcsncpy(pkt.shmName, m_shmName.c_str(), 159);
    if (!SendPacket(m_pipe, pkt)) {
        dbglog::Writef("AttachBridge: ATTACH send failed gle=%lu", GetLastError());
        DetachBridge();
        return false;
    }
    PipePacket reply = {};
    if (!ReadPacket(m_pipe, reply) || reply.msg != kMsgAttachOk || !reply.ok) {
        dbglog::Writef("AttachBridge: ATTACH rejected (msg=%u ok=%u)", reply.msg, reply.ok);
        DetachBridge();
        return false;
    }
    dbglog::Writef("AttachBridge: attached %ls", m_shmName.c_str());
    return true;
}

void AsioMixerDriver::DetachBridge() {
    if (m_pipe != INVALID_HANDLE_VALUE) {
        if (m_bridge) {
            PipePacket pkt = {};
            pkt.msg = kMsgDetach;
            pkt.pid = GetCurrentProcessId();
            SendPacket(m_pipe, pkt);
        }
        CloseHandle(m_pipe);
        m_pipe = INVALID_HANDLE_VALUE;
    }
    if (m_bridge) {
        UnmapViewOfFile(m_bridge);
        m_bridge = nullptr;
    }
    if (m_mapFile) {
        CloseHandle(m_mapFile);
        m_mapFile = nullptr;
    }
    m_shmName.clear();
}

void AsioMixerDriver::StartStreaming() {
    if (m_bufferFrames <= 0 || !m_bridge) return;
    if (m_streaming.exchange(true)) return;
    dbglog::Writef("StartStreaming: thread launching");
    // The streaming loop is the DAW's pacing clock; run it under the MMCSS
    // "Pro Audio" task so GUI/processing load inside the host can't starve it.
    m_streamThread = std::thread([this]() {
        DWORD taskIndex = 0;
        HANDLE hTask = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);
        if (hTask) AvSetMmThreadPriority(hTask, AVRT_PRIORITY_CRITICAL);
        StreamingLoop();
        if (hTask) AvRevertMmThreadCharacteristics(hTask);
    });
}

void AsioMixerDriver::StopStreaming() {
    if (!m_streaming.exchange(false)) return;
    if (m_streamThread.joinable()) {
        m_streamThread.join();
    }
}

void AsioMixerDriver::StreamingLoop() {
    using clock = std::chrono::steady_clock;
    const double blockSeconds = static_cast<double>(m_bufferFrames) / m_sampleRate;

    std::vector<float> stereoIn(m_bufferFrames * 2, 0.0f);
    std::vector<float> stereoOut(m_bufferFrames * 2, 0.0f);
    int idx = 0;
    auto nextTick = clock::now();
    unsigned long long switchCount = 0;
    unsigned long long poppedTotal = 0;
    auto lastHeartbeat = clock::now();
    // Watchdog: if the tray-side pump stops advancing the input rings
    // (host restarted, pipe died), re-attach to the current host.
    unsigned long long lastPumpWrite = m_bridge ? m_bridge->in[0].writeIdx : 0;
    int stallBlocks = 0;
    auto lastReattachAttempt = clock::now() - std::chrono::seconds(5);
    dbglog::Writef("StreamingLoop: enter, bufferFrames=%ld sr=%.0f", m_bufferFrames, m_sampleRate);

    while (m_streaming.load()) {
        const long frames = m_bufferFrames;
        if (stereoIn.size() < static_cast<size_t>(frames) * 2) stereoIn.resize(frames * 2, 0.0f);
        if (stereoOut.size() < static_cast<size_t>(frames) * 2) stereoOut.resize(frames * 2, 0.0f);

        // 1. Pull each patchbay input strip from the shared ring and
        //    deinterleave into ASIO buffers. Drift control: the capture
        //    device clock and this loop's clock are independent; without a
        //    bound the ring slowly fills to capacity (~340 ms) and latency
        //    grows unbounded. Drop backlog beyond ~43 ms.
        for (int strip = 0; strip < kBridgeInputs; ++strip) {
            if (m_bridge->in[strip].writeIdx - m_bridge->in[strip].readIdx > 2048) {
                ShmRingSkipToLatest(m_bridge->in[strip]);
                dbglog::Writef("StreamingLoop: drift skip on in[%d] (backlog > 2048 frames)", strip);
            }
            size_t got = ShmRingRead(m_bridge->in[strip], stereoIn.data(), frames);
            poppedTotal += got;
            for (size_t f = got; f < static_cast<size_t>(frames); ++f) {
                stereoIn[f * 2] = 0.0f;
                stereoIn[f * 2 + 1] = 0.0f;
            }
            for (int lane = 0; lane < 2; ++lane) {
                float* dst = static_cast<float*>(m_inputBuffers[strip * 2 + lane][idx]);
                if (!dst) continue;
                for (long f = 0; f < frames; ++f) {
                    dst[f] = stereoIn[f * 2 + lane];
                }
            }
        }

        m_samplePosition.fetch_add(static_cast<unsigned long long>(frames), std::memory_order_relaxed);

        // 2. Hand the filled buffer set to the host (it reads inputs and writes outputs)
        if (m_callbacks.bufferSwitch) {
            m_callbacks.bufferSwitch(idx, 1);
        }

        // 3. Consume what the host wrote and feed the shared output rings
        for (int strip = 0; strip < kBridgeOutputs; ++strip) {
            bool any = false;
            for (long f = 0; f < frames; ++f) {
                stereoOut[f * 2] = 0.0f;
                stereoOut[f * 2 + 1] = 0.0f;
            }
            for (int lane = 0; lane < 2; ++lane) {
                const float* src = static_cast<const float*>(m_outputBuffers[strip * 2 + lane][idx]);
                if (!src) continue;
                any = true;
                for (long f = 0; f < frames; ++f) {
                    stereoOut[f * 2 + lane] = src[f];
                }
            }
            if (any) {
                ShmRingWrite(m_bridge->out[strip], stereoOut.data(), frames);
            }
        }

        idx ^= 1;
        ++switchCount;

        // 4. Pace one block per period; resync if the thread fell behind
        nextTick += std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(blockSeconds));
        std::this_thread::sleep_until(nextTick);
        if (clock::now() - nextTick > std::chrono::milliseconds(20)) {
            nextTick = clock::now();
        }
        if (clock::now() - lastHeartbeat > std::chrono::seconds(5)) {
            lastHeartbeat = clock::now();
            dbglog::Writef("StreamingLoop: switches=%llu poppedTotal=%llu pos=%llu",
                           switchCount, poppedTotal,
                           (unsigned long long)m_samplePosition.load());
        }

        // Watchdog: ~0.8 s without the pump writing into the input rings
        // means the tray was restarted; reconnect (relaunching it if needed).
        unsigned long long pumpWrite = m_bridge ? m_bridge->in[0].writeIdx : 0;
        if (pumpWrite != lastPumpWrite) {
            lastPumpWrite = pumpWrite;
            stallBlocks = 0;
        } else if (++stallBlocks >= 150 && clock::now() - lastReattachAttempt > std::chrono::seconds(3)) {
            lastReattachAttempt = clock::now();
            stallBlocks = 0;
            dbglog::Writef("StreamingLoop: bridge stalled (pump gone), re-attaching");
            DetachBridge();
            if (AttachBridge()) {
                for (int i = 0; i < kBridgeInputs; ++i) ShmRingSkipToLatest(m_bridge->in[i]);
                for (int o = 0; o < kBridgeOutputs; ++o) ShmRingSkipToLatest(m_bridge->out[o]);
                lastPumpWrite = m_bridge->in[0].writeIdx;
                dbglog::Writef("StreamingLoop: re-attached to host");
            } else {
                dbglog::Writef("StreamingLoop: re-attach failed, will retry");
            }
        }
    }
    dbglog::Writef("StreamingLoop: exit after %llu switches", switchCount);
}
