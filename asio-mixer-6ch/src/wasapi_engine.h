#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include <array>
#include <atomic>
#include <thread>
#include <cstdint>

struct AudioDeviceInfo {
    std::wstring id;
    std::wstring name;
    bool isInput = false;
};

struct InputChannelConfig {
    int inputDeviceIndex = -1;   // Index into inputDevices (-1 = None)
    bool routedTo[3] = { false, false, false }; // All inputs start unplugged/deactivated
    float gainL = 0.8f;
    float gainR = 0.8f;
    bool mutedL = false;
    bool mutedR = false;
    float peakL = 0.0f;
    float peakR = 0.0f;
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

class WasapiEngine {
public:
    static constexpr int NUM_INPUTS = 7; // 6 IN + 1 Audio Return (CABLE)
    static constexpr int NUM_OUTPUTS = 3;

    WasapiEngine();
    ~WasapiEngine();

    void RefreshDevices();

    const std::vector<AudioDeviceInfo>& GetInputDevices() const { return m_inputDevices; }
    const std::vector<AudioDeviceInfo>& GetOutputDevices() const { return m_outputDevices; }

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

private:
    std::vector<AudioDeviceInfo> m_inputDevices;
    std::vector<AudioDeviceInfo> m_outputDevices;
    std::array<InputChannelConfig, NUM_INPUTS> m_inputs;
    std::array<OutputChannelConfig, NUM_OUTPUTS> m_outputs;
    std::atomic<bool> m_running{false};
    std::atomic<float> m_masterGain{0.8f};
    std::atomic<bool> m_masterMuted{false};
    std::thread m_audioThread;
};
