#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#include <windows.h>
#include <mmsystem.h>
#include <avrt.h>

#include "midi_engine.h"
#include "rtp_midi.h"
#include "debug_log.h"

#include <algorithm>
#include <cstring>
#include <deque>

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

namespace {

constexpr int kSysExBuffers = 4;
constexpr int kSysExBufferBytes = 1024;
constexpr uint64_t kPeerTimeoutMs = 90000;   // AppleMIDI peers sync at least every 60 s
constexpr uint64_t kBindRetryMs = 3000;
constexpr uint64_t kDevicePollMs = 2000;
constexpr char kSessionName[] = "REALTIMEProject";

uint32_t ReadU32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

void WriteU32(uint8_t* p, uint32_t v) {
    p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16); p[2] = uint8_t(v >> 8); p[3] = uint8_t(v);
}

// AppleMIDI timestamps are in units of 100 microseconds.
uint64_t SessionClock() {
    static const uint64_t freq = [] {
        LARGE_INTEGER f; QueryPerformanceFrequency(&f); return (uint64_t)f.QuadPart;
    }();
    LARGE_INTEGER c; QueryPerformanceCounter(&c);
    const uint64_t t = (uint64_t)c.QuadPart;
    return (t / freq) * 10000 + (t % freq) * 10000 / freq;
}

struct Peer {
    uint32_t ssrc = 0;
    uint32_t token = 0;
    sockaddr_in ctrl = {};
    bool invited = false;        // false: sender seen only through RTP data
    uint64_t lastSeen = 0;
    uint16_t lastSeq = 0;
    bool needFeedback = false;
    uint64_t lastFeedback = 0;
    rtpmidi::SysExState sysex;
};

SOCKET OpenUdp(uint16_t port) {
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return INVALID_SOCKET;
    // Exclusive: a second MIDI host on the same port must fail loudly
    // instead of silently sharing (and stealing) packets.
    BOOL yes = TRUE;
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&yes, sizeof(yes));
    u_long nonBlocking = 1;
    ioctlsocket(s, FIONBIO, &nonBlocking);
    BOOL off = FALSE;
    DWORD ret = 0;
    WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof(off), nullptr, 0, &ret, nullptr, nullptr);
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    if (bind(s, (const sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

struct InPort {
    HMIDIIN handle = nullptr;
    std::wstring name;
    std::atomic<bool> closing{false};
    MIDIHDR hdr[kSysExBuffers] = {};
    char buf[kSysExBuffers][kSysExBufferBytes] = {};
    std::vector<uint8_t> partial;     // SysEx spanning several buffers
};

} // namespace

struct Ctx {
    MidiEngine* engine = nullptr;
    int ch = 0;
};

struct MidiEngine::NetPort {
    SOCKET ctrl = INVALID_SOCKET;
    SOCKET data = INVALID_SOCKET;
    uint64_t lastBindTry = 0;
    std::vector<Peer> peers;
};

struct MidiEngine::Devices {
    std::mutex outMutex;                          // guards out[] and sends
    HMIDIOUT out[NUM_OUTPUTS] = {};
    std::wstring outName[NUM_OUTPUTS];

    InPort in[NUM_INPUTS];
    Ctx ctx[NUM_INPUTS];
    HANDLE wake = nullptr;

    std::mutex sysexMutex;
    std::deque<std::pair<int, std::vector<uint8_t>>> sysex;   // (input, chunk)

    // winmm callback: only copy/forward here, no device management
    static void CALLBACK InProc(HMIDIIN, UINT msg, DWORD_PTR inst, DWORD_PTR p1, DWORD_PTR) {
        auto* ctx = reinterpret_cast<Ctx*>(inst);
        if (!ctx) return;
        MidiEngine* e = ctx->engine;
        if (msg == MIM_DATA) {
            const uint8_t status = uint8_t(p1);
            const uint8_t bytes[3] = { status, uint8_t(p1 >> 8), uint8_t(p1 >> 16) };
            e->RouteFromInput(ctx->ch, bytes, 1 + (size_t)rtpmidi::detail::DataLength(status));
        } else if (msg == MIM_LONGDATA) {
            if (e->m_dev->in[ctx->ch].closing.load()) return;
            auto* h = reinterpret_cast<MIDIHDR*>(p1);
            {
                std::lock_guard<std::mutex> lk(e->m_dev->sysexMutex);
                const auto* d = reinterpret_cast<const uint8_t*>(h->lpData);
                e->m_dev->sysex.emplace_back(ctx->ch,
                    std::vector<uint8_t>(d, d + h->dwBytesRecorded));
            }
            SetEvent(e->m_dev->wake);
        }
    }
};

MidiEngine::MidiEngine() : m_dev(new Devices) {
    for (auto& n : m_inNet) n.store(-1);
    for (int p = 0; p < NUM_NET_PORTS; ++p) {
        m_netPortNum[p].store(uint16_t(5004 + p * 2));
        m_netState[p].store(NetState::Stopped);
    }
    for (int i = 0; i < NUM_INPUTS; ++i) m_dev->ctx[i] = { this, i };
    m_dev->wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
}

MidiEngine::~MidiEngine() {
    Stop();
    if (m_dev->wake) CloseHandle(m_dev->wake);
}

void MidiEngine::Start() {
    if (m_running.exchange(true)) return;
    m_devThread = std::thread([this] { DeviceThread(); });
    m_netThread = std::thread([this] { NetworkThread(); });
}

void MidiEngine::Stop() {
    if (!m_running.exchange(false)) return;
    SetEvent(m_dev->wake);
    if (m_netThread.joinable()) m_netThread.join();
    if (m_devThread.joinable()) m_devThread.join();
}

std::vector<std::wstring> MidiEngine::ListInputDevices() {
    std::vector<std::wstring> list;
    const UINT n = midiInGetNumDevs();
    for (UINT i = 0; i < n; ++i) {
        MIDIINCAPSW caps = {};
        list.push_back(midiInGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR
                           ? caps.szPname : L"");
    }
    return list;
}

std::vector<std::wstring> MidiEngine::ListOutputDevices() {
    std::vector<std::wstring> list;
    const UINT n = midiOutGetNumDevs();
    for (UINT i = 0; i < n; ++i) {
        MIDIOUTCAPSW caps = {};
        list.push_back(midiOutGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR
                           ? caps.szPname : L"");
    }
    return list;
}

// ---------------------------------------------------------------------------
// Configuration

MidiEngine::Source MidiEngine::GetInputSource(int ch) const {
    if (ch < 0 || ch >= NUM_INPUTS) return {};
    std::lock_guard<std::mutex> lk(m_cfgMutex);
    return m_inSource[ch];
}

void MidiEngine::SetInputNone(int ch) {
    if (ch < 0 || ch >= NUM_INPUTS) return;
    {
        std::lock_guard<std::mutex> lk(m_cfgMutex);
        m_inSource[ch] = Source{};
        m_inNet[ch].store(-1);
        UpdateFeedbackMask();
    }
    RequestDeviceSync();
}

void MidiEngine::SetInputNetwork(int ch, int netPort) {
    if (ch < 0 || ch >= NUM_INPUTS || netPort < 0 || netPort >= NUM_NET_PORTS) return;
    {
        std::lock_guard<std::mutex> lk(m_cfgMutex);
        m_inSource[ch] = Source{ SourceType::Network, netPort, L"" };
        m_inNet[ch].store(netPort);
        UpdateFeedbackMask();
    }
    RequestDeviceSync();
}

void MidiEngine::SetInputDevice(int ch, const std::wstring& name) {
    if (ch < 0 || ch >= NUM_INPUTS) return;
    if (name.empty()) { SetInputNone(ch); return; }
    {
        std::lock_guard<std::mutex> lk(m_cfgMutex);
        // Windows opens a MIDI port once: picking it here moves it
        for (auto& s : m_inSource)
            if (s.type == SourceType::Device && s.device == name) s = Source{};
        m_inSource[ch] = Source{ SourceType::Device, 0, name };
        m_inNet[ch].store(-1);
        UpdateFeedbackMask();
    }
    RequestDeviceSync();
}

std::wstring MidiEngine::GetOutputDevice(int ch) const {
    if (ch < 0 || ch >= NUM_OUTPUTS) return L"";
    std::lock_guard<std::mutex> lk(m_cfgMutex);
    return m_outName[ch];
}

void MidiEngine::SetOutputDevice(int ch, const std::wstring& name) {
    if (ch < 0 || ch >= NUM_OUTPUTS) return;
    AllNotesOff(ch);
    {
        std::lock_guard<std::mutex> lk(m_cfgMutex);
        if (!name.empty())
            for (auto& n : m_outName)
                if (n == name) n.clear();
        m_outName[ch] = name;
        UpdateFeedbackMask();
    }
    RequestDeviceSync();
}

void MidiEngine::UpdateFeedbackMask() {
    for (int i = 0; i < NUM_INPUTS; ++i) {
        uint64_t mask = 0;
        if (m_inSource[i].type == SourceType::Device)
            for (int o = 0; o < NUM_OUTPUTS; ++o)
                if (m_outName[o] == m_inSource[i].device) mask |= 1ull << o;
        m_feedbackMask[i].store(mask);
    }
}

bool MidiEngine::IsRouted(int in, int out) const {
    if (in < 0 || in >= NUM_INPUTS || out < 0 || out >= NUM_OUTPUTS) return false;
    return m_routes[in][out].load();
}

void MidiEngine::SetRoute(int in, int out, bool on) {
    if (in < 0 || in >= NUM_INPUTS || out < 0 || out >= NUM_OUTPUTS) return;
    if (m_routes[in][out].exchange(on) && !on) AllNotesOff(out);
}

bool MidiEngine::IsRouteFiltered(int in, int out) const {
    if (in < 0 || in >= NUM_INPUTS || out < 0 || out >= NUM_OUTPUTS) return false;
    return (m_filter[in][out].load() & kFiltered) != 0;
}

uint16_t MidiEngine::GetRouteChannels(int in, int out) const {
    if (in < 0 || in >= NUM_INPUTS || out < 0 || out >= NUM_OUTPUTS) return 0;
    return uint16_t(m_filter[in][out].load());
}

void MidiEngine::SetRouteFiltered(int in, int out, bool filtered) {
    SetFilter(in, out, GetRouteChannels(in, out) | (filtered ? kFiltered : 0));
}

void MidiEngine::SetRouteChannels(int in, int out, uint16_t mask) {
    SetFilter(in, out, mask | (IsRouteFiltered(in, out) ? kFiltered : 0));
}

// Channels that stop passing get All Notes Off: their note-offs would be
// filtered out from now on.
void MidiEngine::SetFilter(int in, int out, uint32_t filter) {
    if (in < 0 || in >= NUM_INPUTS || out < 0 || out >= NUM_OUTPUTS) return;
    auto passing = [](uint32_t f) { return uint16_t((f & kFiltered) ? f : 0xFFFF); };
    const uint16_t before = passing(m_filter[in][out].exchange(filter));
    const uint16_t cut = uint16_t(before & ~passing(filter));
    if (cut && m_routes[in][out].load()) AllNotesOff(out, cut);
}

bool MidiEngine::IsInputMuted(int ch) const {
    return ch >= 0 && ch < NUM_INPUTS && m_inMuted[ch].load();
}

void MidiEngine::SetInputMuted(int ch, bool muted) {
    if (ch < 0 || ch >= NUM_INPUTS) return;
    if (m_inMuted[ch].exchange(muted) || !muted) return;
    for (int o = 0; o < NUM_OUTPUTS; ++o)
        if (m_routes[ch][o].load()) AllNotesOff(o);
}

bool MidiEngine::IsOutputMuted(int ch) const {
    return ch >= 0 && ch < NUM_OUTPUTS && m_outMuted[ch].load();
}

void MidiEngine::SetOutputMuted(int ch, bool muted) {
    if (ch < 0 || ch >= NUM_OUTPUTS) return;
    if (!m_outMuted[ch].exchange(muted) && muted) AllNotesOff(ch);
}

uint64_t MidiEngine::InputActivityTick(int ch) const {
    return (ch >= 0 && ch < NUM_INPUTS) ? m_inTick[ch].load() : 0;
}

uint64_t MidiEngine::OutputActivityTick(int ch) const {
    return (ch >= 0 && ch < NUM_OUTPUTS) ? m_outTick[ch].load() : 0;
}

uint16_t MidiEngine::GetNetworkPort(int netPort) const {
    return (netPort >= 0 && netPort < NUM_NET_PORTS) ? m_netPortNum[netPort].load() : 0;
}

void MidiEngine::SetNetworkPort(int netPort, uint16_t udpPort) {
    if (netPort < 0 || netPort >= NUM_NET_PORTS || udpPort == 0 || udpPort == 0xFFFF) return;
    if (m_netPortNum[netPort].exchange(udpPort) != udpPort) m_netDirty.store(true);
}

MidiEngine::NetState MidiEngine::GetNetworkState(int netPort) const {
    return (netPort >= 0 && netPort < NUM_NET_PORTS) ? m_netState[netPort].load()
                                                     : NetState::Stopped;
}

void MidiEngine::SetMonitor(Monitor m) { m_monitor = std::move(m); }

void MidiEngine::RequestDeviceSync() { SetEvent(m_dev->wake); }

// ---------------------------------------------------------------------------
// Routing

void MidiEngine::RouteFromInput(int in, const uint8_t* data, size_t len) {
    if (!len || m_inMuted[in].load()) return;
    const uint64_t now = GetTickCount64();
    const bool clockOnly = data[0] >= 0xF8;   // clock/active sensing: no LED
    if (!clockOnly) m_inTick[in].store(now);
    if (m_monitor) m_monitor(in, data, len);

    const uint64_t blocked = m_feedbackMask[in].load();
    for (int o = 0; o < NUM_OUTPUTS; ++o) {
        if (!m_routes[in][o].load() || m_outMuted[o].load() || (blocked & (1ull << o))) continue;
        const uint32_t filter = m_filter[in][o].load();
        const bool channelMsg = data[0] < 0xF0;
        if (channelMsg && (filter & kFiltered) && !(filter & (1u << (data[0] & 0x0F)))) continue;
        SendToOutput(o, data, len);
        if (!clockOnly) m_outTick[o].store(now);
    }
}

void MidiEngine::SendToOutput(int out, const uint8_t* data, size_t len) {
    std::lock_guard<std::mutex> lk(m_dev->outMutex);
    HMIDIOUT h = m_dev->out[out];
    if (!h) return;
    if (data[0] != 0xF0) {
        DWORD msg = 0;
        for (size_t i = 0; i < len && i < 3; ++i) msg |= DWORD(data[i]) << (8 * i);
        midiOutShortMsg(h, msg);
        return;
    }
    std::vector<uint8_t> copy(data, data + len);
    MIDIHDR mh = {};
    mh.lpData = reinterpret_cast<LPSTR>(copy.data());
    mh.dwBufferLength = mh.dwBytesRecorded = (DWORD)copy.size();
    if (midiOutPrepareHeader(h, &mh, sizeof(mh)) != MMSYSERR_NOERROR) return;
    midiOutLongMsg(h, &mh, sizeof(mh));
    // The driver owns the buffer until it reports done
    for (int wait = 0; midiOutUnprepareHeader(h, &mh, sizeof(mh)) == MIDIERR_STILLPLAYING; ++wait) {
        if (wait >= 500) midiOutReset(h);
        Sleep(1);
    }
}

// Sustain off + All Notes Off on every channel: used whenever a path to an
// output is cut, so nothing stays ringing.
void MidiEngine::AllNotesOff(int out, uint16_t channels) {
    std::lock_guard<std::mutex> lk(m_dev->outMutex);
    HMIDIOUT h = m_dev->out[out];
    if (!h) return;
    for (DWORD ch = 0; ch < 16; ++ch) {
        if (!(channels & (1u << ch))) continue;
        midiOutShortMsg(h, (0xB0 | ch) | (64u << 8));
        midiOutShortMsg(h, (0xB0 | ch) | (123u << 8));
    }
}

// ---------------------------------------------------------------------------
// Device thread

void MidiEngine::DeviceThread() {
    Devices& d = *m_dev;

    auto closeIn = [&](InPort& p) {
        if (!p.handle) return;
        p.closing.store(true);
        midiInStop(p.handle);
        midiInReset(p.handle);
        for (auto& h : p.hdr)
            if (h.dwFlags & MHDR_PREPARED) midiInUnprepareHeader(p.handle, &h, sizeof(h));
        midiInClose(p.handle);
        p.handle = nullptr;
        p.name.clear();
        p.partial.clear();
    };

    auto openIn = [&](int ch, UINT id, const std::wstring& name) {
        InPort& p = d.in[ch];
        p.closing.store(false);
        if (midiInOpen(&p.handle, id, (DWORD_PTR)&Devices::InProc, (DWORD_PTR)&d.ctx[ch],
                       CALLBACK_FUNCTION) != MMSYSERR_NOERROR) {
            p.handle = nullptr;
            return;
        }
        p.name = name;
        for (int b = 0; b < kSysExBuffers; ++b) {
            p.hdr[b] = {};
            p.hdr[b].lpData = p.buf[b];
            p.hdr[b].dwBufferLength = kSysExBufferBytes;
            if (midiInPrepareHeader(p.handle, &p.hdr[b], sizeof(MIDIHDR)) == MMSYSERR_NOERROR)
                midiInAddBuffer(p.handle, &p.hdr[b], sizeof(MIDIHDR));
        }
        midiInStart(p.handle);
        dbglog::Writef("midi: IN %d opened '%ls'", ch + 1, name.c_str());
    };

    auto closeOut = [&](int o) {
        HMIDIOUT h = nullptr;
        {
            std::lock_guard<std::mutex> lk(d.outMutex);
            std::swap(h, d.out[o]);
        }
        d.outName[o].clear();
        if (h) { midiOutReset(h); midiOutClose(h); }
    };

    auto sync = [&] {
        std::array<Source, NUM_INPUTS> in;
        std::array<std::wstring, NUM_OUTPUTS> out;
        {
            std::lock_guard<std::mutex> lk(m_cfgMutex);
            in = m_inSource;
            out = m_outName;
        }
        const auto inDevs = ListInputDevices();
        const auto outDevs = ListOutputDevices();
        auto find = [](const std::vector<std::wstring>& list, const std::wstring& name) {
            auto it = std::find(list.begin(), list.end(), name);
            return it == list.end() ? -1 : (int)(it - list.begin());
        };

        // Close everything stale first so moved ports are free to reopen
        for (int i = 0; i < NUM_INPUTS; ++i) {
            const InPort& p = d.in[i];
            if (p.handle && (in[i].type != SourceType::Device || in[i].device != p.name ||
                             find(inDevs, p.name) < 0))
                closeIn(d.in[i]);
        }
        for (int o = 0; o < NUM_OUTPUTS; ++o)
            if (d.out[o] && (out[o] != d.outName[o] || find(outDevs, d.outName[o]) < 0))
                closeOut(o);

        for (int i = 0; i < NUM_INPUTS; ++i) {
            if (d.in[i].handle || in[i].type != SourceType::Device) continue;
            const int id = find(inDevs, in[i].device);
            if (id >= 0) openIn(i, (UINT)id, in[i].device);
        }
        for (int o = 0; o < NUM_OUTPUTS; ++o) {
            if (d.out[o] || out[o].empty()) continue;
            const int id = find(outDevs, out[o]);
            if (id < 0) continue;
            HMIDIOUT h = nullptr;
            if (midiOutOpen(&h, (UINT)id, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) continue;
            d.outName[o] = out[o];
            std::lock_guard<std::mutex> lk(d.outMutex);
            d.out[o] = h;
            dbglog::Writef("midi: OUT %d opened '%ls'", o + 1, out[o].c_str());
        }
    };

    uint64_t lastSync = 0;
    bool force = true;
    while (m_running.load()) {
        const uint64_t now = GetTickCount64();
        if (force || now - lastSync >= kDevicePollMs) {
            sync();
            lastSync = now;
        }

        // Incoming SysEx: reassemble, route, hand the buffers back
        std::deque<std::pair<int, std::vector<uint8_t>>> chunks;
        {
            std::lock_guard<std::mutex> lk(d.sysexMutex);
            chunks.swap(d.sysex);
        }
        for (auto& c : chunks) {
            InPort& p = d.in[c.first];
            if (!p.handle || c.second.empty()) continue;
            if (c.second.front() == 0xF0) p.partial.clear();
            if (p.partial.size() + c.second.size() > rtpmidi::kMaxSysExBytes) p.partial.clear();
            p.partial.insert(p.partial.end(), c.second.begin(), c.second.end());
            if (p.partial.back() == 0xF7) {
                if (p.partial.front() == 0xF0)
                    RouteFromInput(c.first, p.partial.data(), p.partial.size());
                p.partial.clear();
            }
        }
        for (auto& p : d.in) {
            if (!p.handle) continue;
            for (auto& h : p.hdr)
                if (h.dwFlags & MHDR_DONE) midiInAddBuffer(p.handle, &h, sizeof(h));
        }

        const DWORD r = WaitForSingleObject(d.wake, 250);
        // A wake may be a config change or SysEx; config sync is cheap enough
        force = (r == WAIT_OBJECT_0);
    }

    for (auto& p : d.in) closeIn(p);
    for (int o = 0; o < NUM_OUTPUTS; ++o) {
        AllNotesOff(o);
        closeOut(o);
    }
}

// ---------------------------------------------------------------------------
// Network thread: AppleMIDI session (responder side) + RTP-MIDI

void MidiEngine::NetworkThread() {
    WSADATA wsa = {};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        dbglog::Errorf("midi: WSAStartup failed, network MIDI disabled");
        return;
    }
    DWORD taskIndex = 0;
    HANDLE task = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);

    const uint32_t localSsrc = (uint32_t)SessionClock() ^ (GetCurrentProcessId() << 16);
    NetPort ports[NUM_NET_PORTS];
    uint8_t buf[2048];

    auto silence = [&](int p) {
        for (int i = 0; i < NUM_INPUTS; ++i) {
            if (m_inNet[i].load() != p) continue;
            for (int o = 0; o < NUM_OUTPUTS; ++o)
                if (m_routes[i][o].load()) AllNotesOff(o);
        }
    };

    auto sendBye = [&](NetPort& np, const Peer& peer) {
        if (!peer.invited) return;
        uint8_t m[16] = { 0xFF, 0xFF, 'B', 'Y' };
        WriteU32(m + 4, 2);
        WriteU32(m + 8, peer.token);
        WriteU32(m + 12, localSsrc);
        sendto(np.ctrl, (const char*)m, sizeof(m), 0, (const sockaddr*)&peer.ctrl, sizeof(peer.ctrl));
    };

    auto closePort = [&](NetPort& np) {
        for (const auto& peer : np.peers) sendBye(np, peer);
        np.peers.clear();
        if (np.ctrl != INVALID_SOCKET) closesocket(np.ctrl);
        if (np.data != INVALID_SOCKET) closesocket(np.data);
        np.ctrl = np.data = INVALID_SOCKET;
        np.lastBindTry = 0;
    };

    auto findPeer = [](NetPort& np, uint32_t ssrc) -> Peer* {
        for (auto& peer : np.peers)
            if (peer.ssrc == ssrc) return &peer;
        return nullptr;
    };

    auto handle = [&](int p, SOCKET s, bool isControl, int len, const sockaddr_in& from) {
        NetPort& np = ports[p];
        const uint64_t now = GetTickCount64();
        auto reply = [&](const uint8_t* m, int n) {
            sendto(s, (const char*)m, n, 0, (const sockaddr*)&from, sizeof(from));
        };

        if (len >= 4 && buf[0] == 0xFF && buf[1] == 0xFF) {
            if (buf[2] == 'I' && buf[3] == 'N' && len >= 16) {
                const uint32_t token = ReadU32(buf + 8);
                const uint32_t ssrc = ReadU32(buf + 12);
                Peer* peer = findPeer(np, ssrc);
                if (!peer) {
                    np.peers.push_back(Peer{});
                    peer = &np.peers.back();
                    peer->ssrc = ssrc;
                    dbglog::Writef("midi: peer %08X joined port %u", ssrc, m_netPortNum[p].load());
                }
                peer->token = token;
                peer->lastSeen = now;
                if (isControl) { peer->ctrl = from; peer->invited = true; }
                uint8_t ok[16 + sizeof(kSessionName)] = { 0xFF, 0xFF, 'O', 'K' };
                WriteU32(ok + 4, 2);
                WriteU32(ok + 8, token);
                WriteU32(ok + 12, localSsrc);
                std::memcpy(ok + 16, kSessionName, sizeof(kSessionName));
                reply(ok, (int)sizeof(ok));
            } else if (buf[2] == 'C' && buf[3] == 'K' && len >= 36) {
                const uint32_t ssrc = ReadU32(buf + 4);
                if (Peer* peer = findPeer(np, ssrc)) peer->lastSeen = now;
                // count 0 -> answer count 1 with our clock; count 2 closes the exchange
                if (buf[8] == 0) {
                    const uint64_t t = SessionClock();
                    buf[8] = 1;
                    WriteU32(buf + 4, localSsrc);
                    WriteU32(buf + 20, uint32_t(t >> 32));
                    WriteU32(buf + 24, uint32_t(t));
                    reply(buf, 36);
                }
            } else if (buf[2] == 'B' && buf[3] == 'Y' && len >= 16) {
                const uint32_t ssrc = ReadU32(buf + 12);
                auto it = std::remove_if(np.peers.begin(), np.peers.end(),
                                         [&](const Peer& x) { return x.ssrc == ssrc; });
                if (it != np.peers.end()) {
                    np.peers.erase(it, np.peers.end());
                    silence(p);
                    dbglog::Writef("midi: peer %08X left port %u", ssrc, m_netPortNum[p].load());
                }
            }
            return;
        }

        if (len <= (int)rtpmidi::kRtpHeaderBytes || (buf[0] & 0xC0) != 0x80) return;
        const uint32_t ssrc = ReadU32(buf + 8);
        Peer* peer = findPeer(np, ssrc);
        if (!peer) {   // e.g. we restarted and the sender kept its session
            np.peers.push_back(Peer{});
            peer = &np.peers.back();
            peer->ssrc = ssrc;
        }
        peer->lastSeen = now;
        peer->lastSeq = uint16_t((buf[2] << 8) | buf[3]);
        peer->needFeedback = peer->invited;
        rtpmidi::ParsePacket(buf, (size_t)len, peer->sysex,
            [&](const uint8_t* data, size_t n) {
                for (int i = 0; i < NUM_INPUTS; ++i)
                    if (m_inNet[i].load() == p) RouteFromInput(i, data, n);
            });
    };

    while (m_running.load()) {
        if (m_netDirty.exchange(false))
            for (auto& np : ports) closePort(np);

        const uint64_t now = GetTickCount64();
        WSAPOLLFD fds[NUM_NET_PORTS * 2];
        int fdPort[NUM_NET_PORTS * 2];
        bool fdCtrl[NUM_NET_PORTS * 2];
        int nfds = 0;

        for (int p = 0; p < NUM_NET_PORTS; ++p) {
            NetPort& np = ports[p];
            const uint16_t port = m_netPortNum[p].load();
            if (np.ctrl == INVALID_SOCKET && (!np.lastBindTry || now - np.lastBindTry >= kBindRetryMs)) {
                np.lastBindTry = now;
                np.ctrl = OpenUdp(port);
                np.data = OpenUdp(uint16_t(port + 1));
                if (np.ctrl == INVALID_SOCKET || np.data == INVALID_SOCKET) {
                    if (np.ctrl != INVALID_SOCKET) closesocket(np.ctrl);
                    if (np.data != INVALID_SOCKET) closesocket(np.data);
                    np.ctrl = np.data = INVALID_SOCKET;
                    if (m_netState[p].exchange(NetState::PortBusy) != NetState::PortBusy)
                        dbglog::Writef("midi: UDP %u/%u busy, will retry", port, port + 1);
                } else {
                    m_netState[p].store(NetState::Waiting);
                    dbglog::Writef("midi: listening on UDP %u/%u", port, port + 1);
                }
            }
            if (np.ctrl == INVALID_SOCKET) continue;

            for (size_t k = 0; k < np.peers.size();) {
                Peer& peer = np.peers[k];
                if (now - peer.lastSeen > kPeerTimeoutMs) {
                    np.peers.erase(np.peers.begin() + k);
                    silence(p);
                    continue;
                }
                // Receiver feedback lets the sender trim its recovery journal
                if (peer.needFeedback && now - peer.lastFeedback >= 1000) {
                    uint8_t rs[12] = { 0xFF, 0xFF, 'R', 'S' };
                    WriteU32(rs + 4, localSsrc);
                    rs[8] = uint8_t(peer.lastSeq >> 8);
                    rs[9] = uint8_t(peer.lastSeq);
                    sendto(np.ctrl, (const char*)rs, sizeof(rs), 0,
                           (const sockaddr*)&peer.ctrl, sizeof(peer.ctrl));
                    peer.needFeedback = false;
                    peer.lastFeedback = now;
                }
                ++k;
            }
            m_netState[p].store(np.peers.empty() ? NetState::Waiting : NetState::Connected);

            fds[nfds] = { np.ctrl, POLLRDNORM, 0 }; fdPort[nfds] = p; fdCtrl[nfds] = true; ++nfds;
            fds[nfds] = { np.data, POLLRDNORM, 0 }; fdPort[nfds] = p; fdCtrl[nfds] = false; ++nfds;
        }

        if (!nfds) { Sleep(100); continue; }
        if (WSAPoll(fds, (ULONG)nfds, 100) <= 0) continue;

        for (int f = 0; f < nfds; ++f) {
            if (!(fds[f].revents & POLLRDNORM)) continue;
            // Drain, but bounded so one flooding sender cannot starve the rest
            for (int n = 0; n < 256; ++n) {
                sockaddr_in from = {};
                int fromLen = sizeof(from);
                const int len = recvfrom(fds[f].fd, (char*)buf, sizeof(buf), 0,
                                         (sockaddr*)&from, &fromLen);
                if (len <= 0) break;
                handle(fdPort[f], fds[f].fd, fdCtrl[f], len, from);
            }
        }
    }

    for (int p = 0; p < NUM_NET_PORTS; ++p) {
        closePort(ports[p]);
        m_netState[p].store(NetState::Stopped);
    }
    if (task) AvRevertMmThreadCharacteristics(task);
    WSACleanup();
}
