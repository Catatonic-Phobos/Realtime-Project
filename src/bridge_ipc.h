#pragma once
// Cross-process bridge between the PatchbayTray host (which owns the WASAPI
// engine) and the ASIO driver DLL loaded by the host DAW.
//
// Audio transport : named shared memory with lock-free SPSC stereo rings.
// Control channel : named pipe carrying fixed-size PipePacket messages.
//
// The DLL creates the shared memory (name Local\PatchbayBridge_<pid>_<n>),
// connects to the pipe and sends kMsgAttach. The tray opens the mapping and
// pumps frames between the engine's internal rings and the shared memory.

#include <windows.h>
#include <cstdint>

constexpr unsigned kBridgeMagic = 0x50425442;  // 'PBTB'
constexpr unsigned kBridgeVersion = 1;
constexpr int kBridgeRingFrames = 16384;       // ~340 ms @ 48 kHz
constexpr unsigned kBridgeSampleRate = 48000;  // Engine runs at a fixed master rate

constexpr int kBridgeInputs = 7;   // 6 IN + 1 Return
constexpr int kBridgeOutputs = 4;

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
    ShmRing in[kBridgeInputs];    // engine -> host (ASIO inputs)
    ShmRing out[kBridgeOutputs];  // host (ASIO outputs) -> engine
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
    kMsgAttach = 1,   // client -> server: register a shared memory bridge
    kMsgAttachOk = 2, // server -> client
    kMsgDetach = 3,   // client -> server: release the bridge
    kMsgShowUi = 4,   // client -> server: open the mixer window
};

struct PipePacket {
    unsigned msg;
    unsigned pid;
    unsigned sampleRate;
    unsigned ok;
    wchar_t shmName[160];
};
static_assert(sizeof(PipePacket) == 4 * 4 + 160 * 2, "PipePacket layout");
