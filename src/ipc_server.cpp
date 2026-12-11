#include "ipc_server.h"
#include "bridge_ipc.h"
#include "wasapi_engine.h"
#include "mixer_gui.h"
#include "debug_log.h"
#include <avrt.h>
#include <sddl.h>
#include <thread>
#include <atomic>
#include <chrono>
#include <cstring>

namespace {

struct BridgeEntry {
    HANDLE mapFile = nullptr;
    BridgeLayout* layout = nullptr;
    std::atomic<bool> pumpRun{false};
    std::thread pump;
};

struct ConnState {
    HANDLE pipe = INVALID_HANDLE_VALUE;
    WasapiEngine* engine = nullptr;
    BridgeEntry* bridge = nullptr;
};

std::thread g_listenThread;
std::atomic<bool> g_serverRun{false};
WasapiEngine* g_engine = nullptr;

void PumpThread(ConnState* cs) {
    // Bridge audio mover: MMCSS "Pro Audio" keeps it above GUI load.
    DWORD taskIndex = 0;
    HANDLE hTask = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);
    if (hTask) AvSetMmThreadPriority(hTask, AVRT_PRIORITY_CRITICAL);
    BridgeEntry* b = cs->bridge;
    WasapiEngine* engine = cs->engine;
    std::vector<float> tmp(4096 * 2, 0.0f);
    const int nIn = (b->layout->inputCount > 0 && b->layout->inputCount <= kMaxBridgeInputs)
                        ? (int)b->layout->inputCount : kDefaultBridgeInputs;
    const int nOut = (b->layout->outputCount > 0 && b->layout->outputCount <= kMaxBridgeOutputs)
                        ? (int)b->layout->outputCount : kDefaultBridgeOutputs;
    dbglog::Writef("pump: enter (pid=%u in=%d out=%d)", b->layout->pid, nIn, nOut);
    // Channel names in the shm header drive the DAW's channel list; refresh
    // them periodically so strip add/remove / device changes propagate.
    auto refreshNames = [&]() {
        engine->BuildBridgeNames(b->layout->inputNames, kMaxBridgeInputs,
                                 b->layout->outputNames, kMaxBridgeOutputs);
    };
    refreshNames();
    auto lastNames = std::chrono::steady_clock::now();
    while (b->pumpRun.load()) {
        bool any = false;
        // Heartbeat for the driver watchdog: advances even when no input
        // strip has a device (reserved[0] of the shared header)
        InterlockedIncrement(reinterpret_cast<volatile LONG*>(&b->layout->reserved[0]));
        // engine capture -> shared input rings (consumed later by the DAW)
        for (int i = 0; i < nIn; ++i) {
            size_t got;
            while ((got = engine->PopAsioInputFrames(i, tmp.data(), 1024)) > 0) {
                ShmRingWrite(b->layout->in[i], tmp.data(), got);
                any = true;
            }
        }
        // shared output rings (written by the DAW) -> engine render
        for (int o = 0; o < nOut; ++o) {
            size_t got;
            while ((got = ShmRingRead(b->layout->out[o], tmp.data(), 1024)) > 0) {
                engine->PushAsioOutputFrames(o, tmp.data(), got);
                any = true;
            }
        }
        if (!any) Sleep(1);
        if (std::chrono::steady_clock::now() - lastNames > std::chrono::milliseconds(500)) {
            lastNames = std::chrono::steady_clock::now();
            refreshNames();
        }
    }
    if (hTask) AvRevertMmThreadCharacteristics(hTask);
    dbglog::Writef("pump: exit");
}

void DestroyBridge(ConnState* cs) {
    if (!cs->bridge) return;
    BridgeEntry* b = cs->bridge;
    cs->bridge = nullptr;
    b->pumpRun.store(false);
    if (b->pump.joinable()) b->pump.join();
    if (b->layout) UnmapViewOfFile(b->layout);
    if (b->mapFile) CloseHandle(b->mapFile);
    delete b;
}

void ConnectionThread(ConnState* cs) {
    HANDLE pipe = cs->pipe;
    for (;;) {
        PipePacket pkt = {};
        DWORD read = 0;
        if (!ReadFile(pipe, &pkt, sizeof(pkt), &read, nullptr) || read != sizeof(pkt)) {
            break; // client disconnected or died
        }
        if (pkt.msg == kMsgQuery) {
            WasapiEngine* engine = cs->engine;
            PipePacket reply = {};
            reply.msg = kMsgQueryOk;
            reply.pid = GetCurrentProcessId();
            reply.ok = 1;
            reply.inputCount = (unsigned)engine->NumInputs();
            reply.outputCount = (unsigned)engine->NumOutputs();
            DWORD written = 0;
            if (!WriteFile(pipe, &reply, sizeof(reply), &written, nullptr)) break;
            dbglog::Writef("pipe: QUERY pid=%u -> in=%u out=%u", pkt.pid, reply.inputCount, reply.outputCount);
        } else if (pkt.msg == kMsgAttach) {
            WasapiEngine* engine = cs->engine;
            dbglog::Writef("pipe: ATTACH pid=%u shm=%ls", pkt.pid, pkt.shmName);
            DestroyBridge(cs); // one bridge per connection; a re-attach replaces it
            BridgeEntry* b = new BridgeEntry();
            b->mapFile = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, pkt.shmName);
            DWORD mapErr = b->mapFile ? 0 : GetLastError();
            if (b->mapFile) {
                b->layout = static_cast<BridgeLayout*>(
                    MapViewOfFile(b->mapFile, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(BridgeLayout)));
                if (!b->layout) mapErr = GetLastError();
            }
            if (!b->layout)
                dbglog::Writef("pipe: ATTACH mapping failed open=%d view_err=%lu size=%zu",
                               b->mapFile ? 1 : 0, (unsigned long)mapErr, sizeof(BridgeLayout));
            // The header counts must match the engine's live strip counts; a
            // mismatch means the engine changed between kMsgQuery and kMsgAttach
            // and the client retries with fresh counts.
            const unsigned wantIn = (unsigned)engine->NumInputs();
            const unsigned wantOut = (unsigned)engine->NumOutputs();
            bool ok = b->layout && b->layout->magic == kBridgeMagic &&
                      b->layout->version == kBridgeVersion &&
                      b->layout->inputCount == wantIn &&
                      b->layout->outputCount == wantOut;
            PipePacket reply = {};
            reply.msg = kMsgAttachOk;
            reply.pid = GetCurrentProcessId();
            reply.ok = ok ? 1 : 0;
            reply.inputCount = wantIn;
            reply.outputCount = wantOut;
            if (ok) {
                // Names are tray-owned: write the authoritative set before ACK
                engine->BuildBridgeNames(b->layout->inputNames, kMaxBridgeInputs,
                                         b->layout->outputNames, kMaxBridgeOutputs);
            }
            DWORD written = 0;
            if (!WriteFile(pipe, &reply, sizeof(reply), &written, nullptr) || !ok) {
                if (b->layout) dbglog::Writef("pipe: ATTACH rejected (bad mapping or counts %u/%u vs %u/%u)",
                                              b->layout ? b->layout->inputCount : 0, b->layout ? b->layout->outputCount : 0,
                                              wantIn, wantOut);
                DestroyBridge(cs);
                continue;
            }
            cs->bridge = b;
            b->pumpRun.store(true);
            b->pump = std::thread(PumpThread, cs);
        } else if (pkt.msg == kMsgDetach) {
            dbglog::Writef("pipe: DETACH pid=%u", pkt.pid);
            DestroyBridge(cs);
        } else if (pkt.msg == kMsgShowUi) {
            dbglog::Writef("pipe: SHOW_UI pid=%u", pkt.pid);
            WasapiEngine* engine = cs->engine;
            std::thread([engine]() {
                ShowMixerWindow(nullptr, engine);
            }).detach();
        }
    }
    DestroyBridge(cs);
    CloseHandle(pipe);
    delete cs;
    dbglog::Writef("pipe: connection closed");
}

void ListenThread() {
    dbglog::Writef("pipe: listening on %ls", kPipeName);
    // The tray may run elevated (installer autostart) while DAWs normally
    // don't. An inherited high-IL pipe would reject medium-IL clients with
    // ERROR_ACCESS_DENIED, so open it with an explicit DACL (everyone, this
    // session only by Local\ prefix) and a medium mandatory label with
    // no-write-up: medium and high clients can connect either way.
    SECURITY_ATTRIBUTES sa = {};
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;WD)S:(ML;;NW;;;ME)",
            SDDL_REVISION_1, &sd, nullptr)) {
        dbglog::Writef("pipe: SDDL convert failed gle=%lu", GetLastError());
    }
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = sd;
    sa.bInheritHandle = FALSE;
    while (g_serverRun.load()) {
        HANDLE pipe = CreateNamedPipeW(
            kPipeName,
            PIPE_ACCESS_DUPLEX,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
            PIPE_UNLIMITED_INSTANCES,
            sizeof(PipePacket) * 4,
            sizeof(PipePacket) * 4,
            0, sd ? &sa : nullptr);
        if (pipe == INVALID_HANDLE_VALUE) {
            dbglog::Writef("pipe: CreateNamedPipe failed gle=%lu", GetLastError());
            Sleep(500);
            continue;
        }
        BOOL connected = ConnectNamedPipe(pipe, nullptr) ? TRUE
                         : (GetLastError() == ERROR_PIPE_CONNECTED ? TRUE : FALSE);
        if (!g_serverRun.load()) { CloseHandle(pipe); break; }
        if (!connected) {
            CloseHandle(pipe);
            continue;
        }
        auto* cs = new ConnState();
        cs->pipe = pipe;
        cs->engine = g_engine;
        std::thread(ConnectionThread, cs).detach();
    }
    if (sd) LocalFree(sd);
}

} // namespace

void StartIpcServer(WasapiEngine* engine) {
    g_engine = engine;
    g_serverRun.store(true);
    g_listenThread = std::thread(ListenThread);
}

void StopIpcServer() {
    g_serverRun.store(false);
    // Wake the blocking ConnectNamedPipe by connecting to ourselves
    HANDLE h = CreateFileW(kPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    if (g_listenThread.joinable()) g_listenThread.join();
}
