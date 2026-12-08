#include "ipc_server.h"
#include "bridge_ipc.h"
#include "wasapi_engine.h"
#include "mixer_gui.h"
#include "debug_log.h"
#include <avrt.h>
#include <thread>
#include <atomic>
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
    dbglog::Writef("pump: enter (pid=%u)", b->layout->pid);
    while (b->pumpRun.load()) {
        bool any = false;
        // engine capture -> shared input rings (consumed later by the DAW)
        for (int i = 0; i < kBridgeInputs; ++i) {
            size_t got;
            while ((got = engine->PopAsioInputFrames(i, tmp.data(), 1024)) > 0) {
                ShmRingWrite(b->layout->in[i], tmp.data(), got);
                any = true;
            }
        }
        // shared output rings (written by the DAW) -> engine render
        for (int o = 0; o < kBridgeOutputs; ++o) {
            size_t got;
            while ((got = ShmRingRead(b->layout->out[o], tmp.data(), 1024)) > 0) {
                engine->PushAsioOutputFrames(o, tmp.data(), got);
                any = true;
            }
        }
        if (!any) Sleep(1);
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
        if (pkt.msg == kMsgAttach) {
            dbglog::Writef("pipe: ATTACH pid=%u shm=%ls", pkt.pid, pkt.shmName);
            DestroyBridge(cs); // one bridge per connection; a re-attach replaces it
            BridgeEntry* b = new BridgeEntry();
            b->mapFile = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, pkt.shmName);
            if (b->mapFile) {
                b->layout = static_cast<BridgeLayout*>(
                    MapViewOfFile(b->mapFile, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(BridgeLayout)));
            }
            bool ok = b->layout && b->layout->magic == kBridgeMagic &&
                      b->layout->version == kBridgeVersion;
            PipePacket reply = {};
            reply.msg = kMsgAttachOk;
            reply.pid = GetCurrentProcessId();
            reply.ok = ok ? 1 : 0;
            DWORD written = 0;
            if (!WriteFile(pipe, &reply, sizeof(reply), &written, nullptr) || !ok) {
                if (b->layout) dbglog::Writef("pipe: ATTACH rejected (bad mapping)");
                DestroyBridge(cs);
                if (!WriteFile(pipe, &reply, sizeof(reply), &written, nullptr)) break;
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
    while (g_serverRun.load()) {
        HANDLE pipe = CreateNamedPipeW(
            kPipeName,
            PIPE_ACCESS_DUPLEX,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
            PIPE_UNLIMITED_INSTANCES,
            sizeof(PipePacket) * 4,
            sizeof(PipePacket) * 4,
            0, nullptr);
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
