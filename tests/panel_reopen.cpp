// Opens and closes the panel several times in one process, like the tray does.
// Prints a symbolized stack if it crashes. The audio engine is never started.
#define NOMINMAX
#include <windows.h>
#include <dbghelp.h>
#include <cstdio>
#include <thread>
#include "wasapi_engine.h"
#include "mixer_gui.h"
#include "midi_engine.h"

static LONG CALLBACK OnCrash(EXCEPTION_POINTERS* ep) {
    if (ep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    static bool once = false;
    if (once) return EXCEPTION_CONTINUE_SEARCH;
    once = true;
    HANDLE proc = GetCurrentProcess();
    SymSetOptions(SYMOPT_LOAD_LINES);
    SymInitialize(proc, nullptr, TRUE);
    void* frames[32];
    const USHORT n = CaptureStackBackTrace(0, 32, frames, nullptr);
    printf("ACCESS VIOLATION\n");
    for (USHORT i = 0; i < n; ++i) {
        char buf[sizeof(SYMBOL_INFO) + 256] = {};
        auto* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 255;
        IMAGEHLP_LINE64 line = { sizeof(line) };
        DWORD disp = 0;
        const bool hasSym = SymFromAddr(proc, (DWORD64)frames[i], nullptr, sym);
        const bool hasLine = SymGetLineFromAddr64(proc, (DWORD64)frames[i], &disp, &line);
        printf("  %s  %s:%lu\n", hasSym ? sym->Name : "?", hasLine ? line.FileName : "",
               hasLine ? line.LineNumber : 0);
    }
    fflush(stdout);
    ExitProcess(3);
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    AddVectoredExceptionHandler(1, OnCrash);
    WasapiEngine& engine = WasapiEngine::Instance();
    static MidiEngine midi;
    SetMixerMidiEngine(&midi);

    for (int round = 1; round <= 5; ++round) {
        std::thread panel([&] { ShowMixerWindow(nullptr, &engine); });
        HWND hwnd = nullptr;
        for (int i = 0; i < 200 && !hwnd; ++i) { Sleep(20); hwnd = FindWindowExW(nullptr, nullptr, L"AsioMixer6ChWindow", nullptr);
            DWORD pid = 0; if (hwnd) GetWindowThreadProcessId(hwnd, &pid);
            while (hwnd && pid != GetCurrentProcessId()) { hwnd = FindWindowExW(nullptr, hwnd, L"AsioMixer6ChWindow", nullptr); if (hwnd) GetWindowThreadProcessId(hwnd, &pid); } }
        if (!hwnd) { printf("round %d: no window\n", round); ExitProcess(2); }
        Sleep(500);
        printf("round %d: painted, maximized=%d\n", round, IsZoomed(hwnd));
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
        panel.join();
    }
    printf("OK: reopened 5 times\n");
    return 0;
}
