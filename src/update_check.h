#pragma once
#include <windows.h>

// Sent by the update checker to the tray window when a newer GitHub tag
// exists. wParam = major, HIWORD(lParam) = minor, LOWORD(lParam) = patch.
#define WM_APP_UPDATEFOUND (WM_APP + 2)

void CheckForUpdateAsync(HWND notifyWnd, bool force);
const wchar_t* UpdateReleasesUrl();

// Synchronous variant used by the panel's File > Update menu: blocks until
// the check finishes and reports the outcome for direct UI feedback.
struct UpdateCheckInfo {
    bool online = false;    // reached GitHub (or the debug simulation)
    bool haveRemote = false;
    bool newer = false;
    int remote[3] = { 0, 0, 0 };
};
UpdateCheckInfo CheckForUpdateSync(bool force);
