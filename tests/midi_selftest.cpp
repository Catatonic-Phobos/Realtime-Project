// Self-test for the MIDI backend: RTP-MIDI parser + a real AppleMIDI session
// over localhost. Uses high UDP ports so it never collides with a running host
// and opens no MIDI device.
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "midi_engine.h"
#include "rtp_midi.h"

#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

using Bytes = std::vector<uint8_t>;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); ++g_fail; } } while (0)

static Bytes Packet(const Bytes& section, uint32_t ssrc = 0x11223344) {
    Bytes p = { 0x80, 0x61, 0, 1, 0, 0, 0, 0,
                uint8_t(ssrc >> 24), uint8_t(ssrc >> 16), uint8_t(ssrc >> 8), uint8_t(ssrc) };
    p.insert(p.end(), section.begin(), section.end());
    return p;
}

static std::vector<Bytes> Parse(const Bytes& section, rtpmidi::SysExState& sx) {
    std::vector<Bytes> out;
    const Bytes p = Packet(section);
    rtpmidi::ParsePacket(p.data(), p.size(), sx,
        [&](const uint8_t* d, size_t n) { out.emplace_back(d, d + n); });
    return out;
}

static void ParserTests() {
    rtpmidi::SysExState sx;

    // Chord with delta times and running status
    auto m = Parse({ 0x09, 0x90, 60, 100, 0x00, 64, 100, 0x00, 67, 100 }, sx);
    CHECK(m.size() == 3);
    CHECK(m.size() == 3 && m[1] == (Bytes{ 0x90, 64, 100 }) && m[2] == (Bytes{ 0x90, 67, 100 }));

    // Z flag: delta before the first command, multi-byte delta, 1-data message
    m = Parse({ 0x27, 0x81, 0x00, 0xC0, 5, 0x00, 0xD0, 9 }, sx);
    CHECK(m.size() == 2 && m[0] == (Bytes{ 0xC0, 5 }) && m[1] == (Bytes{ 0xD0, 9 }));

    // Real-time between commands keeps running status
    m = Parse({ 0x08, 0x90, 60, 1, 0x00, 0xF8, 0x00, 62, 1 }, sx);
    CHECK(m.size() == 3 && m[1] == Bytes{ 0xF8 } && m[2] == (Bytes{ 0x90, 62, 1 }));

    // Long header + journal bytes after the list are ignored
    m = Parse({ 0xC0, 0x03, 0xB0, 7, 99, 0xAA, 0xBB, 0xCC }, sx);
    CHECK(m.size() == 1 && m[0] == (Bytes{ 0xB0, 7, 99 }));

    // Whole SysEx followed by a note
    m = Parse({ 0x08, 0xF0, 1, 2, 0xF7, 0x00, 0x80, 60, 0 }, sx);
    CHECK(m.size() == 2 && m[0] == (Bytes{ 0xF0, 1, 2, 0xF7 }));

    // SysEx split over three packets
    CHECK(Parse({ 0x04, 0xF0, 1, 2, 0xF0 }, sx).empty());
    CHECK(Parse({ 0x03, 0xF7, 3, 0xF0 }, sx).empty());
    m = Parse({ 0x03, 0xF7, 4, 0xF7 }, sx);
    CHECK(m.size() == 1 && m[0] == (Bytes{ 0xF0, 1, 2, 3, 4, 0xF7 }));

    // Malformed input must not crash or emit
    CHECK(Parse({ 0x0F, 0x90 }, sx).empty());           // length beyond packet
    CHECK(Parse({ 0x02, 0x90, 60 }, sx).empty());       // truncated command
    CHECK(Parse({ 0x02, 60, 100 }, sx).empty());        // no status
}

static sockaddr_in Local(uint16_t port) {
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons(port);
    return a;
}

static int Exchange(SOCKET s, uint16_t port, const Bytes& msg, uint8_t* reply, int cap) {
    const sockaddr_in to = Local(port);
    sendto(s, (const char*)msg.data(), (int)msg.size(), 0, (const sockaddr*)&to, sizeof(to));
    return recv(s, (char*)reply, cap, 0);
}

static void SessionTests() {
    constexpr uint16_t kPort = 15004;
    std::mutex mtx;
    std::vector<Bytes> got;

    MidiEngine e;
    e.SetNetworkPort(0, kPort);
    e.SetNetworkPort(1, kPort + 2);
    e.SetInputNetwork(0, 0);
    e.SetMonitor([&](int ch, const uint8_t* d, size_t n) {
        std::lock_guard<std::mutex> lk(mtx);
        if (ch == 0) got.emplace_back(d, d + n);
    });
    e.Start();
    Sleep(300);
    CHECK(e.GetNetworkState(0) == MidiEngine::NetState::Waiting);

    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    DWORD timeout = 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeout, sizeof(timeout));
    uint8_t r[128] = {};

    const Bytes invite = { 0xFF, 0xFF, 'I', 'N', 0, 0, 0, 2, 9, 9, 9, 9,
                           0x11, 0x22, 0x33, 0x44, 't', 0 };
    for (uint16_t port : { kPort, uint16_t(kPort + 1) }) {
        const int n = Exchange(s, port, invite, r, sizeof(r));
        CHECK(n > 16 && r[2] == 'O' && r[3] == 'K' && r[8] == 9);
    }

    Bytes ck(36, 0);
    ck[0] = ck[1] = 0xFF; ck[2] = 'C'; ck[3] = 'K';
    ck[4] = 0x11; ck[5] = 0x22; ck[6] = 0x33; ck[7] = 0x44;
    ck[19] = 42;
    const int n = Exchange(s, kPort + 1, ck, r, sizeof(r));
    CHECK(n == 36 && r[8] == 1 && r[19] == 42);
    Sleep(200);
    CHECK(e.GetNetworkState(0) == MidiEngine::NetState::Connected);

    // 10-note chord in one packet
    Bytes section = { 0x80, 0, 0x90, 40, 100 };
    for (int i = 1; i < 10; ++i) section.insert(section.end(), { 0x00, uint8_t(40 + i), 100 });
    section[1] = uint8_t(section.size() - 2);
    const Bytes pkt = Packet(section);
    const sockaddr_in to = Local(kPort + 1);
    sendto(s, (const char*)pkt.data(), (int)pkt.size(), 0, (const sockaddr*)&to, sizeof(to));
    Sleep(300);
    {
        std::lock_guard<std::mutex> lk(mtx);
        CHECK(got.size() == 10);
    }

    // Channel filter, per cable (no MIDI device needed: the OUT activity tick
    // tells whether the message was let through)
    auto send = [&](const Bytes& cmd) {
        Bytes sec = { uint8_t(cmd.size()) };
        sec.insert(sec.end(), cmd.begin(), cmd.end());
        const Bytes p = Packet(sec);
        sendto(s, (const char*)p.data(), (int)p.size(), 0, (const sockaddr*)&to, sizeof(to));
        Sleep(100);
    };
    e.SetRoute(0, 0, true);
    e.SetRoute(0, 1, true);
    e.SetRouteChannels(0, 0, 1u << 9);   // OUT 1 takes channel 10 only
    e.SetRouteFiltered(0, 0, true);
    CHECK(e.IsRouteFiltered(0, 0) && e.GetRouteChannels(0, 0) == (1u << 9));
    send({ 0x90, 60, 100 });             // channel 1
    CHECK(e.OutputActivityTick(0) == 0);
    CHECK(e.OutputActivityTick(1) != 0); // the other cable is MIDI ALL
    send({ 0x99, 36, 100 });             // channel 10
    const uint64_t onTen = e.OutputActivityTick(0);
    CHECK(onTen != 0);
    Sleep(50);
    send({ 0xF2, 0, 0 });                // system messages always pass
    CHECK(e.OutputActivityTick(0) > onTen);

    // A second host on the same ports must report them busy
    MidiEngine other;
    other.SetNetworkPort(0, kPort);
    other.SetNetworkPort(1, kPort + 4);
    other.Start();
    Sleep(300);
    CHECK(other.GetNetworkState(0) == MidiEngine::NetState::PortBusy);
    CHECK(other.GetNetworkState(1) == MidiEngine::NetState::Waiting);
    other.Stop();

    const Bytes bye = { 0xFF, 0xFF, 'B', 'Y', 0, 0, 0, 2, 9, 9, 9, 9, 0x11, 0x22, 0x33, 0x44 };
    const sockaddr_in ctl = Local(kPort);
    sendto(s, (const char*)bye.data(), (int)bye.size(), 0, (const sockaddr*)&ctl, sizeof(ctl));
    Sleep(300);
    CHECK(e.GetNetworkState(0) == MidiEngine::NetState::Waiting);

    // 64 outputs: routes beyond the first 32 outputs work like the others
    e.SetRoute(0, 50, true);
    e.SetRoute(0, 35, true);
    e.SetOutputMuted(35, true);
    CHECK(e.IsRouted(0, 50) && e.IsRouted(0, 35) && !e.IsRouted(0, 36));
    send({ 0x90, 62, 90 });
    CHECK(e.OutputActivityTick(50) != 0);
    CHECK(e.OutputActivityTick(35) == 0);   // muted
    e.SetRoute(0, 50, false);
    CHECK(!e.IsRouted(0, 50));

    closesocket(s);
    e.Stop();
}

int main() {
    WSADATA wsa = {};
    WSAStartup(MAKEWORD(2, 2), &wsa);
    ParserTests();
    SessionTests();
    WSACleanup();
    printf(g_fail ? "%d check(s) failed\n" : "all checks passed\n", g_fail);
    return g_fail ? 1 : 0;
}
