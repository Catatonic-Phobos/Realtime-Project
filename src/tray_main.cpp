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
#include "midi_engine.h"
#include "midi_panel.h"
#include "ipc_server.h"
#include "update_check.h"
#include "version.h"
#include "debug_log.h"
#include "i18n.h"

namespace {

constexpr UINT WM_TRAYICON = WM_APP + 1;
constexpr wchar_t kMutexName[] = L"Local\\PatchbayTraySingleInstance";
constexpr wchar_t kClassName[] = L"PatchbayTrayMsgWnd";

NOTIFYICONDATAW g_nid = {};
WasapiEngine* g_engine = nullptr;
bool g_updateAvailable = false;
wchar_t g_updateVersion[32] = L"";
int g_updateVer[3] = {0, 0, 0};

void OpenPanel() {
    dbglog::Writef("tray: open panel requested");
    WasapiEngine* engine = g_engine;
    std::thread([engine]() {
        ShowMixerWindow(nullptr, engine);
    }).detach();
}

void ShowTrayBalloon(const wchar_t* title, const wchar_t* body) {
    NOTIFYICONDATAW nid = g_nid;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_INFO;
    nid.uTimeout = 15000;
    wcsncpy_s(nid.szInfoTitle, title, _TRUNCATE); // never die on a long text
    wcsncpy_s(nid.szInfo, body, _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void StartSelfUpdate() {
    wchar_t body[160];
    swprintf_s(body, TR(T_BalloonDownloading), g_updateVer[0], g_updateVer[1], g_updateVer[2]);
    ShowTrayBalloon(TR(T_BalloonTitle), body);
    BeginSelfUpdate(nullptr, g_updateVer);
}

// Startup (and manual check) prompt. Opening the panel never asks, so the
// update can not interrupt the audio in the middle of a session.
void AskToUpdate() {
    static bool asking = false; // the modal loop still dispatches messages
    if (asking) return;
    asking = true;
    wchar_t body[512];
    swprintf_s(body, TR(T_UpdNew), g_updateVer[0], g_updateVer[1], g_updateVer[2],
               PATCHBAY_VERSION_W);
    int answer = MessageBoxW(nullptr, body, TR(T_UpdTitle),
                             MB_YESNO | MB_ICONQUESTION | MB_TOPMOST | MB_SETFOREGROUND);
    asking = false;
    if (answer == IDYES) StartSelfUpdate();
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_TRAYICON) {
        if (lParam == WM_LBUTTONUP || lParam == WM_LBUTTONDBLCLK) {
            OpenPanel();
        } else if (lParam == WM_RBUTTONUP) {
            POINT pt;
            GetCursorPos(&pt);
            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, 1, TR(T_TrayOpen));
            if (g_updateAvailable) {
                wchar_t item[96];
                swprintf_s(item, TR(T_TrayInstall), g_updateVer[0], g_updateVer[1], g_updateVer[2]);
                AppendMenuW(menu, MF_STRING, 4, item);
            }
            AppendMenuW(menu, MF_STRING, 3, TR(T_TrayCheck));
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING, 2, TR(T_TrayExit));
            SetForegroundWindow(hwnd);
            int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd, nullptr);
            DestroyMenu(menu);
            if (cmd == 1) OpenPanel();
            if (cmd == 3) CheckForUpdateAsync(hwnd, true);
            if (cmd == 4) StartSelfUpdate();
            if (cmd == 2) {
                dbglog::Writef("tray: exit requested");
                PostQuitMessage(0);
            }
        }
        return 0;
    }
    if (msg == WM_APP_UPDATEFOUND) {
        g_updateAvailable = true;
        g_updateVer[0] = (int)wParam;
        g_updateVer[1] = LOWORD(lParam);
        g_updateVer[2] = HIWORD(lParam);
        swprintf_s(g_updateVersion, L"v%d.%d.%d", g_updateVer[0], g_updateVer[1], g_updateVer[2]);
        dbglog::Writef("tray: update found %ls", g_updateVersion);
        AskToUpdate();
        return 0;
    }
    if (msg == WM_APP_UPDATE_LAUNCHED) {
        ShowTrayBalloon(TR(T_BalloonTitle), TR(T_BalloonInstalling));
        dbglog::Writef("tray: update downloaded, installer running");
        return 0;
    }
    if (msg == WM_APP_UPDATE_FAILED) {
        ShowTrayBalloon(TR(T_BalloonTitle), TR(T_BalloonDlFailed));
        dbglog::Errorf("tray: update download failed");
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

    LoadLangPref(); // shared with the panel; tray menus/balloons use it too

    // Audio host: keep above normal applications (REALTIME would starve the
    // OS and needs admin; HIGH_PRIORITY_CLASS + MMCSS "Pro Audio" is the
    // standard combination for professional audio hosts).
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);

    g_engine = &WasapiEngine::Instance();
    // Fresh start (no saved patch): open every endpoint Windows exposes.
    // With a save, the patch defines the layout and the hot-plug watcher
    // only reconciles devices that come and go afterwards.
    if (!LoadLastPatchIfAny(g_engine)) g_engine->PopulateAllEndpoints();
    g_engine->Start(48000, 256);
    dbglog::Writef("tray: engine started (running=%d)", (int)g_engine->IsRunning());

    StartIpcServer(g_engine);

    // MIDI runs on its own threads; a failure there never touches the audio
    static MidiEngine midi;
    LoadMidiState(midi);
    midi.Start();
    SetMixerMidiEngine(&midi);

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
    g_nid.hIcon = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                    GetSystemMetrics(SM_CYSMICON), LR_SHARED);
    wcscpy_s(g_nid.szTip, L"REALTIMEProject");
    Shell_NotifyIconW(NIM_ADD, &g_nid);

    // Non-blocking GitHub update check. Runs on every open of the tray
    // (logon or manual start), per spec; the network call is cheap and the
    // panel's File > Update covers manual checks too.
    CheckForUpdateAsync(hwnd, true);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    Shell_NotifyIconW(NIM_DELETE, &g_nid);
    StopIpcServer();
    midi.Stop();
    g_engine->Stop();
    dbglog::Writef("tray: stopped");
    return 0;
}
