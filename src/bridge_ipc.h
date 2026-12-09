#pragma once
// Cross-process bridge between the PatchbayTray host (which owns the WASAPI
// engine) and the ASIO driver DLL loaded by the host DAW.
//
// Audio transport : named shared memory with lock-free SPSC stereo rings.
// Control channel : named pipe carrying fixed-size PipePacket messages.
//
// The DLL creates the shared memory (name Local\PatchbayBridge_<pid>_<n>),
// connects to the pipe, asks the tray for the active strip counts
// (kMsgQuery), then sends kMsgAttach. The tray validates the counts, writes
// the authoritative channel names into the header and starts pumping frames
// between the engine's internal rings and the shared memory.
//
// The mapping is sized for the MAXIMUM channel counts so ring addresses
// never move; only the active counts in the header change at runtime.

#include <windows.h>
#include <cstdint>

constexpr unsigned kBridgeMagic = 0x50425442;  // 'PBTB'
constexpr unsigned kBridgeVersion = 2;
constexpr int kBridgeRingFrames = 16384;       // ~340 ms @ 48 kHz
constexpr unsigned kBridgeSampleRate = 48000;  // Engine runs at a fixed master rate

// Channel capacity. 32 input rings / 16 output rings cover every consumer
// interface we target (a Scarlett 18i8 exposes ~9 capture + 4 render pairs).
constexpr int kMaxBridgeInputs = 32;     // IN strips incl. Return
constexpr int kMaxBridgeOutputs = 16;    // OUT strips
constexpr int kDefaultBridgeInputs = 7;  // 6 IN + 1 Return (matches v1 installs)
constexpr int kDefaultBridgeOutputs = 4;
constexpr int kBridgeNameChars = 48;     // display name per ring, e.g. "IN 3 (Anlg 3-4)"

// Lock-free SPSC ring of interleaved stereo frames living in shared memory.
// One writer, one reader, possibly in different processes. Indices are
// free-running; aligned 64-bit reads/writes are atomic on x64.
struct alignas(64) ShmRing {
    volatile unsigned long long writeIdx;  // total frames written
    volatile unsigned long long readIdx;   // total frames read
    unsigned long long pad[6];
    float data[kBridgeRingFrames * 2];
};

struct BridgeLayout {
    unsigned magic;
    unsigned version;
    unsigned sampleRate;
    unsigned pid;
    unsigned inputCount;   // active input rings (<= kMaxBridgeInputs)
    unsigned outputCount;  // active output rings (<= kMaxBridgeOutputs)
    unsigned reserved[2];
    wchar_t inputNames[kMaxBridgeInputs][kBridgeNameChars];   // tray-written, ASIO channel names
    wchar_t outputNames[kMaxBridgeOutputs][kBridgeNameChars];
    ShmRing in[kMaxBridgeInputs];    // engine -> host (ASIO inputs)
    ShmRing out[kMaxBridgeOutputs];  // host (ASIO outputs) -> engine
};

inline size_t ShmRingAvailable(const ShmRing& r) {
    return (size_t)(r.writeIdx - r.readIdx);
}

inline void ShmRingWrite(ShmRing& r, const float* stereo, size_t frames) {
    for (size_t i = 0; i < frames; ++i) {
        unsigned long long w = r.writeIdx;
        unsigned long long rd = r.readIdx;
        if (w - rd >= kBridgeRingFrames) {
            InterlockedExchange64((volatile long long*)&r.readIdx, (long long)(rd + 1)); // drop oldest
        }
        size_t slot = (size_t)((w % kBridgeRingFrames) * 2);
        r.data[slot] = stereo[i * 2];
        r.data[slot + 1] = stereo[i * 2 + 1];
        InterlockedExchange64((volatile long long*)&r.writeIdx, (long long)(w + 1));
    }
}

inline size_t ShmRingRead(ShmRing& r, float* dst, size_t frames) {
    size_t got = 0;
    for (; got < frames; ++got) {
        unsigned long long w = r.writeIdx;
        unsigned long long rd = r.readIdx;
        if (w - rd == 0) break;
        size_t slot = (size_t)((rd % kBridgeRingFrames) * 2);
        dst[got * 2] = r.data[slot];
        dst[got * 2 + 1] = r.data[slot + 1];
        InterlockedExchange64((volatile long long*)&r.readIdx, (long long)(rd + 1));
    }
    return got;
}

// Discard everything buffered (used when streaming resumes to avoid stale audio)
inline void ShmRingSkipToLatest(ShmRing& r) {
    InterlockedExchange64((volatile long long*)&r.readIdx, (long long)r.writeIdx);
}

// ---- Control pipe protocol ----

constexpr wchar_t kPipeName[] = L"\\\\.\\pipe\\AsioMixer6Ch\\Ctl";

enum PipeMsg : unsigned {
    kMsgAttach = 1,    // client -> server: register a shared memory bridge
    kMsgAttachOk = 2,  // server -> client
    kMsgDetach = 3,    // client -> server: release the bridge
    kMsgShowUi = 4,    // client -> server: open the mixer window
    kMsgQuery = 5,     // client -> server: ask for the active strip counts
    kMsgQueryOk = 6,   // server -> client: inputCount/outputCount filled
};

struct PipePacket {
    unsigned msg;
    unsigned pid;
    unsigned sampleRate;
    unsigned ok;
    unsigned inputCount;   // kMsgQueryOk reply / claimed by kMsgAttach
    unsigned outputCount;
    wchar_t shmName[160];
};
static_assert(sizeof(PipePacket) == 6 * 4 + 160 * 2, "PipePacket layout");
