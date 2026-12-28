#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include <array>
#include <atomic>
#include <mutex>
#include <thread>
#include <cstdint>
#include "bridge_ipc.h"
#include "eq.h"
#include "gate.h"
#include "dynamics.h"

// ASIO channel layout exposed to the host (Reaper):
//   Inputs : N IN strips (incl. Return), each L/R  -> 2N mono input channels
//   Outputs: M OUT strips, each L/R                -> 2M mono output channels
//   Master : internal gain only, never exposed as ASIO I/O
//
// Strip counts are runtime-configurable (up to kMaxMixerInputs/kMaxMixerOutputs)
// so multi-channel interfaces (e.g. a Scarlett 18i8 that exposes several
// stereo endpoints) can use all of their pairs. Default remains 6 IN + Return
// and 4 OUT, matching v1 patches and drivers.

struct AudioDeviceInfo {
    std::wstring id;
    std::wstring name;
    bool isInput = false;
    int channels = 2;   // channel count of the endpoint mix format (probed on refresh)
};

// Per-input monitor switch (like the DAW's record-monitor modes):
//   Off     : muted everywhere (no DAW feed, no direct monitoring)
//   DawOnly : feeds the ASIO bridge only; the DAW routes it back to an Out
//   On      : feeds the ASIO bridge AND the routed Out strips directly
enum class MonitorState : int { Off = 0, DawOnly = 1, On = 2 };

struct InputChannelConfig {
    int inputDeviceIndex = -1;   // Index into inputDevices (-1 = None)
    int channelOffset = 0;       // Stereo pair inside the endpoint (0 = first pair)
    bool routedTo[kMaxBridgeOutputs] = {}; // All inputs start unplugged/deactivated
    float gainL = 0.8f;
    float gainR = 0.8f;
    bool mutedL = false;
    bool mutedR = false;
    float peakL = 0.0f;
    float peakR = 0.0f;
    MonitorState monitor = MonitorState::On;

    // Static MONO toggle (strip button): mirrors the active channel into the
    // silent one frame-by-frame (guitar/mic sources). No detection, no state.
    bool monoFold = false;

    // Per-strip EQ on the monitoring path only (what reaches the OUT strips);
    // the signal sent to the DAW stays clean.
    EqParams eq;

    // Noise gate on the monitoring path and the meters (VIBE page of the display)
    GateParams gate;
    // Note: for the Return strip the inputDeviceIndex indexes the OUTPUT device
    // list instead, because the Return strip captures the loopback of a render
    // endpoint. The Return strip is always the LAST input strip.
};

struct OutputChannelConfig {
    int outputDeviceIndex = -1;  // Index into outputDevices (-1 = None)
    int channelOffset = 0;       // Stereo pair inside the endpoint (0 = first pair)
    float gainL = 0.8f;
    float gainR = 0.8f;
    bool mutedL = false;
    bool mutedR = false;
    bool faderLock = false;   // padlock under the faders: L and R move together
    bool toMaster = false;    // also summed into the MASTER bus (SAMPLER cable)
    float peakL = 0.0f;
    float peakR = 0.0f;

    EqParams eq;   // applied to the strip's mix before its fader and the Master
    DynParams dyn; // compressor / limiter before the EQ and the fader (VIBE page)
    float grDb = 0.0f;   // its gain reduction, for the display
};

// Lock-free SPSC ring of interleaved stereo frames (engine thread <-> ASIO driver thread)
struct AsioBridgeRing {
    std::vector<float> data;          // interleaved L,R
    size_t capacityFrames = 0;
    std::atomic<size_t> writePos{0};  // free-running frame index
    std::atomic<size_t> readPos{0};

    void Init(size_t frames) {
        capacityFrames = frames;
        data.assign(frames * 2, 0.0f);
        writePos.store(0);
        readPos.store(0);
    }

    void Push(const float* stereo, size_t frames) {
        for (size_t i = 0; i < frames; ++i) {
            size_t w = writePos.load(std::memory_order_relaxed);
            size_t r = readPos.load(std::memory_order_acquire);
            if (w - r >= capacityFrames) {
                readPos.store(r + 1, std::memory_order_release); // drop oldest
            }
            size_t slot = (w % capacityFrames) * 2;
            data[slot] = stereo[i * 2];
            data[slot + 1] = stereo[i * 2 + 1];
            writePos.store(w + 1, std::memory_order_release);
        }
    }

    // Returns frames actually consumed (<= frames); missing tail is left untouched
    size_t Pop(float* dst, size_t frames) {
        size_t got = 0;
        for (; got < frames; ++got) {
            size_t w = writePos.load(std::memory_order_acquire);
            size_t r = readPos.load(std::memory_order_relaxed);
            if (w - r == 0) break;
            size_t slot = (r % capacityFrames) * 2;
            dst[got * 2] = data[slot];
            dst[got * 2 + 1] = data[slot + 1];
            readPos.store(r + 1, std::memory_order_release);
        }
        return got;
    }
};

class WasapiEngine {
public:
    static constexpr int MAX_INPUTS = kMaxBridgeInputs;
    static constexpr int MAX_OUTPUTS = kMaxBridgeOutputs;
    static constexpr int DEFAULT_INPUTS = kDefaultBridgeInputs;   // 6 IN + Return
    static constexpr int DEFAULT_OUTPUTS = kDefaultBridgeOutputs;

    // Process-wide shared engine: every ASIO driver instance (audio + control panel)
    // must see the SAME patchbay state, routes and streams.
    static WasapiEngine& Instance();

    WasapiEngine();
    ~WasapiEngine();

    void RefreshDevices();
    // VB-Audio virtual cables are only selectable on the Return strip: this drops
    // them from every other strip (patch files may still name them).
    void DropVirtualStrips();
    // devIdx is an index into the input list (outputList = false) or output list
    bool IsVirtualDevice(bool outputList, int devIdx) const {
        if (devIdx < 0 || devIdx >= 64) return false;
        return (((outputList ? m_virtOut : m_virtIn).load(std::memory_order_relaxed) >> devIdx) & 1) != 0;
    }

    // Snapshot copies (thread-safe against RefreshDevices from other driver instances)
    std::vector<AudioDeviceInfo> GetInputDevices() const;
    std::vector<AudioDeviceInfo> GetOutputDevices() const;

    // Active strip counts (atomic: the audio thread reads them lock-free)
    int NumInputs() const { return m_numInputs.load(std::memory_order_relaxed); }
    int NumOutputs() const { return m_numOutputs.load(std::memory_order_relaxed); }
    int ReturnIndex() const { return NumInputs() - 1; }  // Return strip is always last

    InputChannelConfig& GetInputChannel(int ch) { return m_inputs[ch]; }
    const InputChannelConfig& GetInputChannel(int ch) const { return m_inputs[ch]; }

    OutputChannelConfig& GetOutputChannel(int ch) { return m_outputs[ch]; }
    const OutputChannelConfig& GetOutputChannel(int ch) const { return m_outputs[ch]; }

    // Strip management (any thread; inserts happen before the Return strip).
    // Returns the new strip index or -1 when the cap is reached.
    int AddInputStrip();
    int AddOutputStrip();
    // Removes a strip and shifts the following ones down. The Return strip and
    // the last remaining strip cannot be removed. Triggers a stream reopen.
    bool RemoveInputStrip(int strip);
    bool RemoveOutputStrip(int strip);

    // Channel names for the ASIO bridge header (e.g. "IN 3 (Anlg 3-4)").
    // Called by the IPC pump; safe from any thread.
    void BuildBridgeNames(wchar_t inNames[][kBridgeNameChars], int maxIn,
                          wchar_t outNames[][kBridgeNameChars], int maxOut) const;

    float GetMasterGain() const { return m_masterGain.load(); }
    void SetMasterGain(float g) { m_masterGain.store(g); }
    bool IsMasterMuted() const { return m_masterMuted.load(); }
    void SetMasterMuted(bool m) { m_masterMuted.store(m); }

    // WASAPI Exclusive for the whole engine (MASTER switch). Endpoints that
    // refuse it, shared by several strips, and the Return loopback stay shared.
    // A mode change always reopens, even right after another reopen
    void SetExclusive(bool on);
    bool Exclusive() const { return m_exclusive.load(); }
    int ExclusiveStreams() const { return m_exclusiveStreams.load(); }
    int OpenStreams() const { return m_openStreams.load(); }
    // Whether strip `idx` currently runs in WASAPI Exclusive (display page)
    bool StripExclusive(bool isInput, int idx) const {
        return isInput ? m_inExcl[idx].load(std::memory_order_relaxed)
                       : m_outExcl[idx].load(std::memory_order_relaxed);
    }
    unsigned long long InputGlitches(int i) const { return m_statGlitchIn[i].load(std::memory_order_relaxed); }
    uint32_t SampleRate() const { return m_rate.load(std::memory_order_relaxed); }

    // Tuner tap: a copy of ONE channel of ONE strip (post mono-fold for IN,
    // post master for OUT) goes to a ring that the GUI analyses. kind: 0 = IN,
    // 1 = OUT, -1 = off. Not part of the audio path: one compare per frame
    // while off.
    void SetTap(int kind, int idx, int channel) {
        m_tapKind.store(-1);
        m_tapIdx.store(idx);
        m_tapCh.store(channel);
        m_tapKind.store(kind);
    }
    // Copies the most recent `n` samples (oldest first); false when not enough
    bool ReadTap(float* dst, size_t n) const;
    size_t TapPosition() const { return m_tapPos.load(std::memory_order_acquire); }

    bool Start(uint32_t sampleRate, uint32_t bufferFrames);
    void Stop();
    bool IsRunning() const { return m_running.load(); }

    // Called by the Windows volume-notification sink (any thread):
    // the OS default-device volume/mute mirrors into the patchbay Master.
    void OnWindowsVolumeChanged(float v, bool muted);
    void RequestVolumeRebind() { m_volumeRebind.store(true); }

    // Auto-heal: called when the OS changes an endpoint's format/state
    // (e.g. toggling Spatial Sound) so the audio loop reopens all streams.
        void RequestStreamsReopen() { m_streamsDirty.store(true); }

    // ---- Auto strip management (device hot-plug) ----
    // A background watcher keeps strips in sync with the endpoints Windows
    // exposes: a connected device gains strips for every stereo pair not
    // already covered; a removed device has its strips deleted. Strips the
    // user added that duplicate an existing pair (layering) are untouched.
    void PopulateAllEndpoints();   // one-shot: add strips for every free pair (IN + OUT)
    void SetAutoStrips(bool on) { m_autoStrips.store(on, std::memory_order_relaxed); }
    bool AutoStrips() const { return m_autoStrips.load(std::memory_order_relaxed); }

    // ---- Advanced audio settings (persisted, applied on next Start) ----
    // Buffers are kept in TENTHS OF A MILLISECOND. 0 = AUTO: the engine derives
    // the frame count from the sample rate (IN = rate/1000 = 1 ms,
    // OUT = rate/100 = 10 ms). Any non-zero value is the user's explicit ms*10.
    int InBufferMs10() const { return m_inBufferMs10.load(std::memory_order_relaxed); }
    void SetInBufferMs10(int v) { m_inBufferMs10.store(std::clamp(v, 0, 100000), std::memory_order_relaxed); }
    int OutBufferMs10() const { return m_outBufferMs10.load(std::memory_order_relaxed); }
    void SetOutBufferMs10(int v) { m_outBufferMs10.store(std::clamp(v, 0, 100000), std::memory_order_relaxed); }
    // Frame counts the streams actually use: AUTO (rate/1000 IN, rate/100 OUT)
    // or the user's milliseconds converted at the current master rate.
    int ResolvedInFrames() const {
        const int ms10 = m_inBufferMs10.load(std::memory_order_relaxed);
        return (ms10 > 0) ? (int)(((long long)ms10 * MasterSampleRate()) / 10000)
                          : (int)(MasterSampleRate() / 1000);
    }
    int ResolvedOutFrames() const {
        const int ms10 = m_outBufferMs10.load(std::memory_order_relaxed);
        return (ms10 > 0) ? (int)(((long long)ms10 * MasterSampleRate()) / 10000)
                          : (int)(MasterSampleRate() / 100);
    }
    // Master sample rate in Hz (16000-320000). Default 48000.
    uint32_t MasterSampleRate() const { return m_masterSampleRate.load(std::memory_order_relaxed); }
    void SetMasterSampleRate(uint32_t v) { m_masterSampleRate.store(std::clamp(v, 16000u, 320000u), std::memory_order_relaxed); }

    // ASIO bridge (driver streaming thread <-> WASAPI engine thread), interleaved stereo L,R
    void PushAsioInputFrames(int inputCh, const float* stereo, size_t frames);   // producer: engine capture loop
    size_t PopAsioInputFrames(int inputCh, float* dst, size_t frames);           // consumer: ASIO driver thread
    void PushAsioOutputFrames(int outputCh, const float* stereo, size_t frames); // producer: ASIO driver thread
    size_t PopAsioOutputFrames(int outputCh, float* dst, size_t frames);         // consumer: engine render loop

private:
    std::vector<AudioDeviceInfo> m_inputDevices;
    std::vector<AudioDeviceInfo> m_outputDevices;
    mutable std::mutex m_devicesMutex; // Guards the device lists (shared singleton)
    // Fixed-capacity strip storage: the audio thread reads these lock-free
    // while the GUI inserts/removes strips (count changes are atomic).
    std::array<InputChannelConfig, MAX_INPUTS> m_inputs;
    std::array<OutputChannelConfig, MAX_OUTPUTS> m_outputs;
    std::atomic<int> m_numInputs{DEFAULT_INPUTS};
    std::atomic<int> m_numOutputs{DEFAULT_OUTPUTS};
    std::array<AsioBridgeRing, MAX_INPUTS> m_asioIn;
    std::array<AsioBridgeRing, MAX_OUTPUTS> m_asioOut;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_streamsDirty{false};
    std::atomic<bool> m_exclusive{true};   // always on; a device that refuses it stays shared
    std::atomic<bool> m_forceReopen{false};
    std::atomic<int> m_exclusiveStreams{0};
    std::atomic<int> m_openStreams{0};
    // Health counters the audio thread bumps (no I/O there); the watcher thread
    // reports them, and turns the dump flag file into a request.
    std::atomic<unsigned long long> m_virtIn{0}, m_virtOut{0};   // device-list bits of the virtual cables
    std::atomic<unsigned long long> m_statStarved{0}, m_statGlitch{0};
    std::atomic<unsigned long long> m_statGlitchIn[MAX_INPUTS] = {};   // per input
    std::atomic<unsigned> m_statGapUs{0};     // longest pause between engine loop turns (last window)
    std::atomic<bool> m_dumpRequest{false};
    std::atomic<int> m_dumpIn{0};
    std::array<std::atomic<bool>, MAX_INPUTS> m_inExcl{};
    std::array<std::atomic<bool>, MAX_OUTPUTS> m_outExcl{};
    std::atomic<uint32_t> m_rate{48000};
    static constexpr size_t kTapFrames = 65536;
    std::atomic<int> m_tapKind{-1}, m_tapIdx{0}, m_tapCh{0};
    std::atomic<size_t> m_tapPos{0};
    std::array<float, kTapFrames> m_tapBuf{};
    std::atomic<float> m_masterGain{0.8f};
    std::atomic<bool> m_masterMuted{false};
    std::thread m_audioThread;

    // Auto strip management (hot-plug watcher)
    std::atomic<bool> m_autoStrips{true};
    std::atomic<bool> m_watcherRun{false};
    std::thread m_watcherThread;
    bool PairCovered(bool isInput, int devIdx, int pair) const;
    int  AddFreePairsForDevices(bool isInput);
    void DeviceWatcherLoop();

        // Windows default-device volume sync (bound/unbound on the audio thread only)
    void* m_epVol = nullptr;        // IAudioEndpointVolume*
    void* m_epNotify = nullptr;     // notification sink (owns itself via refcount)
    std::atomic<bool> m_volumeRebind{false};
    void BindWindowsVolume();
    void UnbindWindowsVolume();

    // Advanced audio settings (persisted): buffers in tenths of a ms, 0 = AUTO.
    std::atomic<int> m_inBufferMs10{0};           // IN buffer: 0 = AUTO (1 ms)
    std::atomic<int> m_outBufferMs10{0};          // OUT buffer: 0 = AUTO (10 ms)
    std::atomic<uint32_t> m_masterSampleRate{48000}; // Master sample rate
};
