// PatchbayTray.exe — the patchbay host process.
//
// Runs at Windows logon (HKCU Run). Owns the WASAPI engine and the patchbay
// state, renders/captures continuously regardless of whether any DAW is
// running, and serves the ASIO driver DLL over shared memory + a named pipe.
// Tray icon: double-click opens the mixer panel; right-click gives a menu.

#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <thread>
#include "wasapi_engine.h"
#include "mixer_gui.h"
#include "ipc_server.h"
#include "debug_log.h"

namespace {

constexpr UINT WM_TRAYICON = WM_APP + 1;
constexpr wchar_t kMutexName[] = L"Local\\PatchbayTraySingleInstance";
constexpr wchar_t kClassName[] = L"PatchbayTrayMsgWnd";

NOTIFYICONDATAW g_nid = {};
WasapiEngine* g_engine = nullptr;

void OpenPanel() {
    WasapiEngine* engine = g_engine;
    std::thread([engine]() {
        ShowMixerWindow(nullptr, engine);
    }).detach();
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_TRAYICON) {
        if (lParam == WM_LBUTTONDBLCLK) {
            OpenPanel();
        } else if (lParam == WM_RBUTTONUP) {
            POINT pt;
            GetCursorPos(&pt);
            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, 1, L"Abrir Patchbay");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING, 2, L"Sair");
            SetForegroundWindow(hwnd);
            int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd, nullptr);
            DestroyMenu(menu);
            if (cmd == 1) OpenPanel();
            if (cmd == 2) {
                dbglog::Writef("tray: exit requested");
                PostQuitMessage(0);
            }
        }
        return 0;
    }
    if (msg == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int) {
    HANDLE mutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        dbglog::Writef("tray: already running, exiting");
        return 0;
    }

    dbglog::Writef("tray: starting");

    // Audio host: keep above normal applications (REALTIME would starve the
    // OS and needs admin; HIGH_PRIORITY_CLASS + MMCSS "Pro Audio" is the
    // standard combination for professional audio hosts).
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);

    g_engine = &WasapiEngine::Instance();
    LoadLastPatchIfAny(g_engine);
    g_engine->Start(48000, 256);
    dbglog::Writef("tray: engine started (running=%d)", (int)g_engine->IsRunning());

    StartIpcServer(g_engine);

    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = kClassName;
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(0, kClassName, L"PatchbayTray", 0, 0, 0, 0, 0,
                                HWND_MESSAGE, nullptr, hInst, nullptr);

    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon = LoadIconW(nullptr, (LPCWSTR)IDI_APPLICATION);
    wcscpy_s(g_nid.szTip, L"Patchbay (ASIO Mixer 6Ch)");
    Shell_NotifyIconW(NIM_ADD, &g_nid);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    Shell_NotifyIconW(NIM_DELETE, &g_nid);
    StopIpcServer();
    g_engine->Stop();
    dbglog::Writef("tray: stopped");
    return 0;
}
