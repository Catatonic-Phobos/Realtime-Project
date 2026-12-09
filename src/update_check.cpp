#include "update_check.h"
#include "version.h"
#include "debug_log.h"

#include <winhttp.h>
#include <shellapi.h>
#include <shlobj.h>
#include <string>
#include <thread>
#include <fstream>
#include <ctime>

namespace {

constexpr wchar_t kGithubHost[] = L"api.github.com";
constexpr wchar_t kTagsPath[] = L"/repos/Catatonic-Phobos/Realtime-Project/tags";
constexpr wchar_t kReleasesUrl[] = L"https://github.com/Catatonic-Phobos/Realtime-Project/releases";
constexpr wchar_t kDownloadHost[] = L"github.com";
constexpr int kUpdateCheckIntervalSeconds = 6 * 3600;

// Window that receives WM_APP_UPDATE_* balloons (the tray registers itself
// at startup; the panel's File > Update dialogs reuse it).
HWND g_notifyWnd = nullptr;

std::wstring AppDataPatchbayDir() {
    wchar_t appData[MAX_PATH] = {0};
    if (!SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData)) {
        GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH);
    }
    std::wstring dir = std::wstring(appData) + L"\\Patchbay";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

// "v1.2.3" / "1.2" / "v1.1.1-beta" -> {1,2,3}. Returns false when no digits.
bool ParseVersionTag(const std::string& tag, int out[3]) {
    out[0] = out[1] = out[2] = 0;
    size_t i = 0;
    if (i < tag.size() && (tag[i] == 'v' || tag[i] == 'V')) ++i;
    int idx = 0;
    bool got = false;
    while (i < tag.size() && idx < 3) {
        if (tag[i] >= '0' && tag[i] <= '9') {
            int n = 0;
            while (i < tag.size() && tag[i] >= '0' && tag[i] <= '9') {
                n = n * 10 + (tag[i] - '0');
                ++i;
            }
            out[idx++] = n;
            got = true;
        } else if (tag[i] == '.' || tag[i] == '-' || tag[i] == '+') {
            ++i;
        } else {
            break; // pre-release suffix like "rc1": stop, keep what we have
        }
    }
    return got;
}

// Extracts every "name": "..." value (the tags array) and keeps the largest
// version found. Simple and dependency-free; the payload is tiny.
bool LatestTagFromJson(const std::string& json, int outVer[3]) {
    bool found = false;
    size_t pos = 0;
    while (true) {
        pos = json.find("\"name\"", pos);
        if (pos == std::string::npos) break;
        pos = json.find('"', pos + 6);
        if (pos == std::string::npos) break;
        ++pos;
        size_t end = json.find('"', pos);
        if (end == std::string::npos) break;
        std::string tag = json.substr(pos, end - pos);
        pos = end + 1;

        int v[3];
        if (ParseVersionTag(tag, v)) {
            if (!found) {
                outVer[0] = v[0]; outVer[1] = v[1]; outVer[2] = v[2];
                found = true;
                continue;
            }
            for (int c = 0; c < 3; ++c) {
                if (v[c] != outVer[c]) {
                    if (v[c] > outVer[c]) { outVer[0]=v[0]; outVer[1]=v[1]; outVer[2]=v[2]; }
                    break;
                }
            }
        }
    }
    return found;
}

bool HttpsGet(const wchar_t* host, const wchar_t* path, std::string& body) {
    bool ok = false;
    HINTERNET hSession = WinHttpOpen(L"Patchbay-Updater/" PATCHBAY_VERSION_W,
                                     WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return false;
    WinHttpSetTimeouts(hSession, 8000, 8000, 8000, 8000);
    HINTERNET hConnect = WinHttpConnect(hSession, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET hRequest = nullptr;
    if (hConnect) {
        hRequest = WinHttpOpenRequest(hConnect, L"GET", path, nullptr,
                                      WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                      WINHTTP_FLAG_SECURE);
    }
    if (hRequest) {
        WinHttpAddRequestHeaders(hRequest,
            L"User-Agent: Patchbay-Updater\r\nAccept: application/vnd.github+json\r\n",
            (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);
        if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                               WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(hRequest, nullptr)) {
            DWORD status = 0, size = sizeof(status);
            if (WinHttpQueryHeaders(hRequest,
                                    WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                                    WINHTTP_HEADER_NAME_BY_INDEX) && status == 200) {
                char buf[8192];
                DWORD read = 0;
                while (WinHttpReadData(hRequest, buf, sizeof(buf), &read) && read) {
                    body.append(buf, read);
                    if (body.size() > 4 * 1024 * 1024) break;
                }
                ok = true;
            } else {
                dbglog::Writef("update: HTTP status %lu (repo private ou sem tags?)", status);
            }
        }
    }
    if (hRequest) WinHttpCloseHandle(hRequest);
    if (hConnect) WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok;
}

// Downloads the release asset into dest, streaming to "<dest>.part" and
// renaming when complete (a crash never leaves a half Setup in place).
// The redirect from github.com to the CDN is followed by WinHTTP by default.
bool HttpsDownloadToFile(const wchar_t* host, const wchar_t* path,
                         const std::wstring& dest, std::wstring& outFile) {
    HINTERNET hSession = WinHttpOpen(L"Patchbay-Updater/" PATCHBAY_VERSION_W,
                                     WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return false;
    // Generous receive timeout: the setup is ~24 MB and connections drop.
    WinHttpSetTimeouts(hSession, 10000, 10000, 10000, 30000);
    HINTERNET hConnect = WinHttpConnect(hSession, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET hRequest = nullptr;
    if (hConnect) {
        hRequest = WinHttpOpenRequest(hConnect, L"GET", path, nullptr,
                                      WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                      WINHTTP_FLAG_SECURE);
    }
    bool ok = false;
    if (hRequest) {
        WinHttpAddRequestHeaders(hRequest,
            L"User-Agent: Patchbay-Updater\r\n",
            (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);
        if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                               WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(hRequest, nullptr)) {
            DWORD status = 0, size = sizeof(status);
            if (WinHttpQueryHeaders(hRequest,
                                    WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                                    WINHTTP_HEADER_NAME_BY_INDEX) && status == 200) {
                std::wstring part = dest + L".part";
                HANDLE hFile = CreateFileW(part.c_str(), GENERIC_WRITE, 0,
                                           nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (hFile != INVALID_HANDLE_VALUE) {
                    char buf[65536];
                    DWORD read = 0;
                    LARGE_INTEGER total = {};
                    ok = true;
                    while (WinHttpReadData(hRequest, buf, sizeof(buf), &read) && read) {
                        DWORD written = 0;
                        if (!WriteFile(hFile, buf, read, &written, nullptr) || written != read) {
                            ok = false;
                            break;
                        }
                        total.QuadPart += written;
                    }
                    CloseHandle(hFile);
                    // Sanity: the real setup is ~24 MB; anything smaller is an
                    // error page, not an installer.
                    if (ok && total.QuadPart > 1024 * 1024 &&
                        MoveFileExW(part.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                        outFile = dest;
                    } else {
                        ok = false;
                        DeleteFileW(part.c_str());
                    }
                }
            } else {
                dbglog::Writef("update: asset HTTP status %lu (release sem asset?)", status);
            }
        }
    }
    if (hRequest) WinHttpCloseHandle(hRequest);
    if (hConnect) WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok;
}

bool ShouldCheckNow(bool force) {
    std::wstring stamp = AppDataPatchbayDir() + L"\\update_check.txt";
    if (force) return true;
    std::wifstream in(stamp);
    long long last = 0;
    if (in.is_open()) in >> last;
    long long now = (long long)time(nullptr);
    return (now - last) >= kUpdateCheckIntervalSeconds;
}

void WriteCheckStamp() {
    std::wofstream out(AppDataPatchbayDir() + L"\\update_check.txt");
    if (out.is_open()) out << (long long)time(nullptr);
}

} // namespace

const wchar_t* UpdateReleasesUrl() {
    return kReleasesUrl;
}

// Core check shared by the async (tray balloon) and sync (File > Update) paths.
static void RunUpdateCheck(bool force, bool& online, bool& haveRemote, int remote[3]) {
    online = haveRemote = false;
    remote[0] = remote[1] = remote[2] = 0;

    if (!force && !ShouldCheckNow(false)) {
        dbglog::Writef("update: skipped (checked recently)");
        return;
    }

    // Debug hook: PATCHBAY_FORCE_UPDATE=1 simulates a newer release
    // without touching the network (used to verify the balloon).
    wchar_t env[8] = {0};
    if (GetEnvironmentVariableW(L"PATCHBAY_FORCE_UPDATE", env, 8) && env[0] == L'1') {
        remote[0] = 99; remote[1] = 0; remote[2] = 0;
        haveRemote = online = true;
        dbglog::Writef("update: PATCHBAY_FORCE_UPDATE=1 -> simulating v99.0.0");
    } else {
        std::string body;
        if (HttpsGet(kGithubHost, kTagsPath, body)) {
            online = true;
            haveRemote = LatestTagFromJson(body, remote);
            if (!haveRemote) dbglog::Writef("update: no tags found on GitHub");
        } else {
            dbglog::Writef("update: could not reach GitHub (offline?)");
        }
    }

    WriteCheckStamp();
}

UpdateCheckInfo CheckForUpdateSync(bool force) {
    UpdateCheckInfo info;
    RunUpdateCheck(force, info.online, info.haveRemote, info.remote);
    if (info.haveRemote) {
        int local[3] = { PATCHBAY_VERSION_A, PATCHBAY_VERSION_B, PATCHBAY_VERSION_C };
        for (int c = 0; c < 3; ++c) {
            if (info.remote[c] != local[c]) { info.newer = (info.remote[c] > local[c]); break; }
        }
    }
    return info;
}

void CheckForUpdateAsync(HWND notifyWnd, bool force) {
    g_notifyWnd = notifyWnd;
    std::thread([notifyWnd, force]() {
        bool online = false, haveRemote = false;
        int remote[3] = {0, 0, 0};
        RunUpdateCheck(force, online, haveRemote, remote);
        if (!haveRemote) return;
        int local[3] = { PATCHBAY_VERSION_A, PATCHBAY_VERSION_B, PATCHBAY_VERSION_C };
        bool newer = false;
        for (int c = 0; c < 3; ++c) {
            if (remote[c] != local[c]) { newer = (remote[c] > local[c]); break; }
        }
        if (newer) {
            dbglog::Writef("update: v%d.%d.%d available -> recommending", remote[0], remote[1], remote[2]);
            PostMessageW(notifyWnd, WM_APP_UPDATEFOUND, remote[0], MAKELPARAM(remote[1], remote[2]));
        } else {
            dbglog::Writef("update: local v%d.%d.%d is up to date", local[0], local[1], local[2]);
        }
    }).detach();
}

bool DownloadUpdateInstaller(const int ver[3], std::wstring& outFile) {
    wchar_t path[160];
    swprintf_s(path,
        L"/Catatonic-Phobos/Realtime-Project/releases/download/v%d.%d.%d/"
        L"Patchbay-Setup-%d.%d.%d.exe",
        ver[0], ver[1], ver[2], ver[0], ver[1], ver[2]);

    wchar_t temp[MAX_PATH] = {0};
    GetTempPathW(MAX_PATH, temp);
    std::wstring dest = std::wstring(temp)
        + L"Patchbay-Setup-" + std::to_wstring(ver[0]) + L"."
        + std::to_wstring(ver[1]) + L"." + std::to_wstring(ver[2]) + L".exe";
    dbglog::Writef("update: downloading %ls", path);
    return HttpsDownloadToFile(kDownloadHost, path, dest, outFile);
}

void BeginSelfUpdate(HWND notifyWnd, const int ver[3]) {
    if (notifyWnd) g_notifyWnd = notifyWnd;
    int v[3] = { ver[0], ver[1], ver[2] };
    std::thread([v]() {
        std::wstring file;
        if (!DownloadUpdateInstaller(v, file)) {
            dbglog::Writef("update: download failed");
            if (g_notifyWnd) PostMessageW(g_notifyWnd, WM_APP_UPDATE_FAILED, 0, 0);
            return;
        }
        if (g_notifyWnd) PostMessageW(g_notifyWnd, WM_APP_UPDATE_LAUNCHED, 0, 0);
        // Install exactly on top of the running copy (F:\APPS\Patchbay or
        // wherever this exe lives). /S = silent; /D must stay last and
        // unquoted (NSIS takes the rest of the command line as the dir).
        wchar_t exe[MAX_PATH] = {0};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring dir(exe);
        size_t slash = dir.find_last_of(L'\\');
        if (slash != std::wstring::npos) dir.resize(slash);
        std::wstring args = L"/S /D=" + dir;
        dbglog::Writef("update: running %ls %ls", file.c_str(), args.c_str());
        ShellExecuteW(nullptr, L"open", file.c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
    }).detach();
}
