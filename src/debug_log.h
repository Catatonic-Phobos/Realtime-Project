#pragma once
// Lightweight append-only debug logger -> %TEMP%\patchbay_debug.log
#include <windows.h>
#include <cstdio>
#include <cstdarg>
#include <mutex>
#include <chrono>

namespace dbglog {

inline void Writef(const char* fmt, ...) {
    static std::mutex s_mutex;
    char msg[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    wchar_t tempDir[MAX_PATH] = {0};
    if (!GetEnvironmentVariableW(L"TEMP", tempDir, MAX_PATH)) {
        GetWindowsDirectoryW(tempDir, MAX_PATH);
    }
    std::wstring path = std::wstring(tempDir) + L"\\patchbay_debug.log";

    auto now = std::chrono::system_clock::now();
    std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tmv;
    localtime_s(&tmv, &t);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                  now.time_since_epoch()).count() % 1000;

    char line[1200];
    int n = snprintf(line, sizeof(line), "[%02d:%02d:%02d.%03d][%lu] %s\r\n",
                     tmv.tm_hour, tmv.tm_min, tmv.tm_sec, (int)ms,
                     (unsigned long)GetCurrentThreadId(), msg);

    std::lock_guard<std::mutex> lk(s_mutex);
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(h, line, (DWORD)n, &written, nullptr);
        CloseHandle(h);
    }
}

} // namespace dbglog
