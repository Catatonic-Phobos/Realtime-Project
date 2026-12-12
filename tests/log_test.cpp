// The log must be silent by default, write errors, and rotate.
#define NOMINMAX
#include "debug_log.h"
#include <cstdio>

static long long SizeOf(const std::wstring& p) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &d)) return -1;
    return ((long long)d.nFileSizeHigh << 32) | d.nFileSizeLow;
}

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    SetEnvironmentVariableA("TEMP", argv[1]);              // scratch folder, never the real one
    const std::wstring log = dbglog::TempPath(L"patchbay_debug.log");
    DeleteFileW(log.c_str()); DeleteFileW((log + L".1").c_str());
    DeleteFileW(dbglog::TempPath(L"patchbay_verbose.flag").c_str());

    int fails = 0;
    for (int i = 0; i < 1000; ++i) dbglog::Writef("normal trace line %d", i);
    if (SizeOf(log) != -1) { printf("FAIL: Writef wrote while not verbose (%lld bytes)\n", SizeOf(log)); ++fails; }

    dbglog::Errorf("something failed %d", 1);
    if (SizeOf(log) <= 0) { printf("FAIL: Errorf wrote nothing\n"); ++fails; }

    for (int i = 0; i < 20000; ++i) dbglog::Errorf("error line number %d with some padding to make it longer than before", i);
    const long long a = SizeOf(log), b = SizeOf(log + L".1");
    printf("after 20000 errors: log %lld bytes, backup %lld bytes\n", a, b);
    if (a > 600 * 1024) { printf("FAIL: log did not rotate\n"); ++fails; }
    if (b <= 0) { printf("FAIL: no backup file\n"); ++fails; }
    printf(fails ? "log tests FAILED\n" : "log: all checks passed\n");
    return fails ? 1 : 0;
}
