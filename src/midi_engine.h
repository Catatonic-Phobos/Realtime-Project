#pragma once
// MIDI side of REALTIMEProject: RTP-MIDI (AppleMIDI) network sessions and local
// Windows MIDI ports, patched by cables from IN strips to OUT strips.
//
// Threads owned by the engine:
//   network thread : UDP sockets, AppleMIDI sessions, routing of network input
//   device thread  : the only one that opens/closes MIDI devices, handles
//                    hot-plug and incoming SysEx from local ports
// The GUI may call every public method from its own thread. Nothing here
// touches the audio engine, and every failure is only logged.

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class MidiEngine {
public:
    static constexpr int NUM_INPUTS = 64;
    static constexpr int NUM_OUTPUTS = 64;
    static constexpr int NUM_NET_PORTS = 2;

    enum class SourceType { None, Network, Device };
    enum class NetState { Stopped, Waiting, Connected, PortBusy };

    struct Source {
        SourceType type = SourceType::None;
        int netPort = 0;             // Network: 0 .. NUM_NET_PORTS-1
        std::wstring device;         // Device: Windows port name (kept by name,
                                     // because device indexes shift on hot-plug)
    };

    // Optional observer of every message accepted on an IN strip (tests, logs).
    using Monitor = std::function<void(int inputCh, const uint8_t* data, size_t len)>;

    MidiEngine();
    ~MidiEngine();

    void Start();
    void Stop();

    // Device names currently exposed by Windows.
    static std::vector<std::wstring> ListInputDevices();
    static std::vector<std::wstring> ListOutputDevices();

    Source GetInputSource(int ch) const;
    void SetInputNone(int ch);
    void SetInputNetwork(int ch, int netPort);
    void SetInputDevice(int ch, const std::wstring& name);
    std::wstring GetOutputDevice(int ch) const;          // empty = none
    void SetOutputDevice(int ch, const std::wstring& name);

    bool IsRouted(int in, int out) const;
    void SetRoute(int in, int out, bool on);
    // Channel filter of one cable. Unfiltered (the default) is MIDI ALL; a
    // filtered cable passes only the channels in the mask (bit 0 = channel 1).
    // System messages (clock, start/stop, SysEx) always pass.
    bool IsRouteFiltered(int in, int out) const;
    void SetRouteFiltered(int in, int out, bool filtered);
    uint16_t GetRouteChannels(int in, int out) const;
    void SetRouteChannels(int in, int out, uint16_t mask);
    bool IsInputMuted(int ch) const;
    void SetInputMuted(int ch, bool muted);
    bool IsOutputMuted(int ch) const;
    void SetOutputMuted(int ch, bool muted);

    // GetTickCount64() of the last message through the strip; 0 = never.
    uint64_t InputActivityTick(int ch) const;
    uint64_t OutputActivityTick(int ch) const;

    // UDP control port of a network source (data port = control + 1).
    uint16_t GetNetworkPort(int netPort) const;
    void SetNetworkPort(int netPort, uint16_t udpPort);
    NetState GetNetworkState(int netPort) const;

    void SetMonitor(Monitor m);      // call before Start()

private:
    struct NetPort;
    struct Devices;

    void NetworkThread();
    void DeviceThread();
    void RouteFromInput(int in, const uint8_t* data, size_t len);
    void SendToOutput(int out, const uint8_t* data, size_t len);
    void AllNotesOff(int out, uint16_t channels = 0xFFFF);
    void SetFilter(int in, int out, uint32_t filter);
    void RequestDeviceSync();

    mutable std::mutex m_cfgMutex;   // source / device names
    std::array<Source, NUM_INPUTS> m_inSource;
    std::array<std::wstring, NUM_OUTPUTS> m_outName;

    // Lock-free routing state (read by the MIDI threads)
    std::array<std::atomic<int>, NUM_INPUTS> m_inNet;        // net port or -1
    std::array<std::array<std::atomic<bool>, NUM_OUTPUTS>, NUM_INPUTS> m_routes{};
    // Low 16 bits: channel mask; kFiltered set: the mask applies
    static constexpr uint32_t kFiltered = 0x10000;
    std::array<std::array<std::atomic<uint32_t>, NUM_OUTPUTS>, NUM_INPUTS> m_filter{};
    std::array<std::atomic<bool>, NUM_INPUTS> m_inMuted{};
    std::array<std::atomic<bool>, NUM_OUTPUTS> m_outMuted{};
    // Outputs an IN strip must never feed because they are the same local port
    // (bit per output, 64 outputs): patching them would loop forever.
    std::array<std::atomic<uint64_t>, NUM_INPUTS> m_feedbackMask{};
    void UpdateFeedbackMask();   // m_cfgMutex held
    std::array<std::atomic<uint64_t>, NUM_INPUTS> m_inTick{};
    std::array<std::atomic<uint64_t>, NUM_OUTPUTS> m_outTick{};
    std::array<std::atomic<uint16_t>, NUM_NET_PORTS> m_netPortNum;
    std::array<std::atomic<NetState>, NUM_NET_PORTS> m_netState;

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_netDirty{false};
    std::unique_ptr<Devices> m_dev;
    Monitor m_monitor;
    std::thread m_netThread;
    std::thread m_devThread;
};
