#pragma once
#include <windows.h>
#include <string>

// Sent by the update checker to the tray window when a newer GitHub tag
// exists. wParam = major, HIWORD(lParam) = minor, LOWORD(lParam) = patch.
#define WM_APP_UPDATEFOUND (WM_APP + 2)
// Sent by BeginSelfUpdate: installer downloaded and launched (the setup will
// restart the tray), or the download failed. No payload.
#define WM_APP_UPDATE_LAUNCHED (WM_APP + 3)
#define WM_APP_UPDATE_FAILED (WM_APP + 4)

void CheckForUpdateAsync(HWND notifyWnd, bool force);
const wchar_t* UpdateReleasesUrl();

// One-click self-update: downloads Patchbay-Setup-<ver>.exe from the GitHub
// release in a background thread, then runs it silently (/S /D=<folder of the
// running tray>, so the update always lands on the live installation). The
// setup kills this process, replaces the files and restarts the tray.
// Progress/failure is reported as balloons on the stored notify window
// (CheckForUpdateAsync's window, or the one passed here).
void BeginSelfUpdate(HWND notifyWnd, const int ver[3]);

// Synchronous download used by BeginSelfUpdate; exported for the standalone
// updater test. Returns the full path of the downloaded setup.
bool DownloadUpdateInstaller(const int ver[3], std::wstring& outFile);

// Synchronous variant used by the panel's File > Update menu: blocks until
// the check finishes and reports the outcome for direct UI feedback.
struct UpdateCheckInfo {
    bool online = false;    // reached GitHub (or the debug simulation)
    bool haveRemote = false;
    bool newer = false;
    int remote[3] = { 0, 0, 0 };
};
UpdateCheckInfo CheckForUpdateSync(bool force);
