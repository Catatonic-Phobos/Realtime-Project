#pragma once
// Debug logger -> %TEMP%\patchbay_debug.log
//
// Nothing in the program depends on this log. By default only Errorf() writes
// (something failed), so normal operation, and above all the audio threads,
// never touch the disk. Writef() is the verbose trace: it does nothing unless
// the file %TEMP%\patchbay_verbose.flag existed when the process started.
// The log rotates at 512 KB (one backup, patchbay_debug.log.1).
#include <windows.h>
#include <cstdio>
#include <cstdarg>
#include <ctime>
#include <mutex>
#include <string>
#include <chrono>

namespace dbglog {

inline std::wstring TempPath(const wchar_t* name) {
    wchar_t tempDir[MAX_PATH] = {0};
    if (!GetEnvironmentVariableW(L"TEMP", tempDir, MAX_PATH)) {
        GetWindowsDirectoryW(tempDir, MAX_PATH);
    }
    return std::wstring(tempDir) + L"\\" + name;
}

// Decided once per process, on the first call (startup, never an audio thread)
inline bool Verbose() {
    static const bool on = GetFileAttributesW(TempPath(L"patchbay_verbose.flag").c_str()) != INVALID_FILE_ATTRIBUTES;
    return on;
}

inline void Emit(const char* tag, const char* fmt, va_list args) {
    static std::mutex s_mutex;
    char msg[1024];
    vsnprintf(msg, sizeof(msg), fmt, args);

    auto now = std::chrono::system_clock::now();
    std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tmv;
    localtime_s(&tmv, &t);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                  now.time_since_epoch()).count() % 1000;

    char line[1200];
    int n = snprintf(line, sizeof(line), "[%02d:%02d:%02d.%03d][%lu]%s %s\r\n",
                     tmv.tm_hour, tmv.tm_min, tmv.tm_sec, (int)ms,
                     (unsigned long)GetCurrentThreadId(), tag, msg);

    const std::wstring path = TempPath(L"patchbay_debug.log");
    std::lock_guard<std::mutex> lk(s_mutex);
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size = {};
    if (GetFileSizeEx(h, &size) && size.QuadPart > 512 * 1024) {
        CloseHandle(h);
        MoveFileExW(path.c_str(), (path + L".1").c_str(), MOVEFILE_REPLACE_EXISTING);
        h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return;
    }
    DWORD written = 0;
    WriteFile(h, line, (DWORD)n, &written, nullptr);
    CloseHandle(h);
}

// Verbose trace: free when verbose is off (one load of a constant)
inline void Writef(const char* fmt, ...) {
    if (!Verbose()) return;
    va_list args;
    va_start(args, fmt);
    Emit("", fmt, args);
    va_end(args);
}

// Something went wrong: always written
inline void Errorf(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    Emit("[ERR]", fmt, args);
    va_end(args);
}

} // namespace dbglog
