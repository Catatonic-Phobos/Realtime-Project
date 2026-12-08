#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include <array>
#include <atomic>
#include <mutex>
#include <thread>
#include <cstdint>

// ASIO channel layout exposed to the host (Reaper):
//   Inputs : 6 IN + 1 Return, each L/R  -> 14 mono input channels
//   Outputs: 4 OUT, each L/R            -> 8 mono output channels
//   Master : internal gain only, never exposed as ASIO I/O
constexpr int kMixerInputs = 7;  // 6 IN + 1 Audio Return
constexpr int kMixerOutputs = 4;
constexpr int kAsioInputChannels = kMixerInputs * 2;    // 14
constexpr int kAsioOutputChannels = kMixerOutputs * 2;  // 8

struct AudioDeviceInfo {
    std::wstring id;
    std::wstring name;
    bool isInput = false;
};

// Per-input monitor switch (like the DAW's record-monitor modes):
//   Off     : muted everywhere (no DAW feed, no direct monitoring)
//   DawOnly : feeds the ASIO bridge only; the DAW routes it back to an Out
//   On      : feeds the ASIO bridge AND the routed Out strips directly
enum class MonitorState : int { Off = 0, DawOnly = 1, On = 2 };

struct InputChannelConfig {
    int inputDeviceIndex = -1;   // Index into inputDevices (-1 = None)
    bool routedTo[kMixerOutputs] = { false, false, false, false }; // All inputs start unplugged/deactivated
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
    // Note: for RETURN_INDEX the inputDeviceIndex indexes the OUTPUT device list instead,
    // because the Return strip captures the loopback of a render endpoint.
};

struct OutputChannelConfig {
    int outputDeviceIndex = -1;  // Index into outputDevices (-1 = None)
    float gainL = 0.8f;
    float gainR = 0.8f;
    bool mutedL = false;
    bool mutedR = false;
    float peakL = 0.0f;
    float peakR = 0.0f;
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
    static constexpr int NUM_INPUTS = kMixerInputs;
    static constexpr int NUM_OUTPUTS = kMixerOutputs;
    static constexpr int RETURN_INDEX = NUM_INPUTS - 1; // Loopback capture of a render device

    // Process-wide shared engine: every ASIO driver instance (audio + control panel)
    // must see the SAME patchbay state, routes and streams.
    static WasapiEngine& Instance();

    WasapiEngine();
    ~WasapiEngine();

    void RefreshDevices();

    // Snapshot copies (thread-safe against RefreshDevices from other driver instances)
    std::vector<AudioDeviceInfo> GetInputDevices() const;
    std::vector<AudioDeviceInfo> GetOutputDevices() const;

    InputChannelConfig& GetInputChannel(int ch) { return m_inputs[ch]; }
    const InputChannelConfig& GetInputChannel(int ch) const { return m_inputs[ch]; }

    OutputChannelConfig& GetOutputChannel(int ch) { return m_outputs[ch]; }
    const OutputChannelConfig& GetOutputChannel(int ch) const { return m_outputs[ch]; }

    float GetMasterGain() const { return m_masterGain.load(); }
    void SetMasterGain(float g) { m_masterGain.store(g); }
    bool IsMasterMuted() const { return m_masterMuted.load(); }
    void SetMasterMuted(bool m) { m_masterMuted.store(m); }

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

    // ASIO bridge (driver streaming thread <-> WASAPI engine thread), interleaved stereo L,R
    void PushAsioInputFrames(int inputCh, const float* stereo, size_t frames);   // producer: engine capture loop
    size_t PopAsioInputFrames(int inputCh, float* dst, size_t frames);           // consumer: ASIO driver thread
    void PushAsioOutputFrames(int outputCh, const float* stereo, size_t frames); // producer: ASIO driver thread
    size_t PopAsioOutputFrames(int outputCh, float* dst, size_t frames);         // consumer: engine render loop

private:
    std::vector<AudioDeviceInfo> m_inputDevices;
    std::vector<AudioDeviceInfo> m_outputDevices;
    mutable std::mutex m_devicesMutex; // Guards the device lists (shared singleton)
    std::array<InputChannelConfig, NUM_INPUTS> m_inputs;
    std::array<OutputChannelConfig, NUM_OUTPUTS> m_outputs;
    std::array<AsioBridgeRing, NUM_INPUTS> m_asioIn;
    std::array<AsioBridgeRing, NUM_OUTPUTS> m_asioOut;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_streamsDirty{false};
    std::atomic<float> m_masterGain{0.8f};
    std::atomic<bool> m_masterMuted{false};
    std::thread m_audioThread;

    // Windows default-device volume sync (bound/unbound on the audio thread only)
    void* m_epVol = nullptr;        // IAudioEndpointVolume*
    void* m_epNotify = nullptr;     // notification sink (owns itself via refcount)
    std::atomic<bool> m_volumeRebind{false};
    void BindWindowsVolume();
    void UnbindWindowsVolume();
};
