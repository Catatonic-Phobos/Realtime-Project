// Time per line of the old logger (open/append/close) in a given folder.
#define NOMINMAX
#include <windows.h>
#include <chrono>
#include <cstdio>
#include <string>
int main(int argc, char** argv) {
    if (argc < 3) return 2;
    std::string dir = argv[1]; const int n = atoi(argv[2]);
    std::string path = dir + "\\cost_test.log";
    DeleteFileA(path.c_str());
    const char line[] = "[00:00:00.000][1234] engine heartbeat: iter=123456 in=3 out=2 activeCaps=3 activeRends=2 lastMaster=95\r\n";
    auto t0 = std::chrono::steady_clock::now();
    double worst = 0;
    for (int i = 0; i < n; ++i) {
        auto a = std::chrono::steady_clock::now();
        HANDLE h = CreateFileA(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD w; WriteFile(h, line, sizeof(line) - 1, &w, nullptr); CloseHandle(h);
        worst = std::max(worst, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count());
    }
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    printf("%s: %d lines, %.2f ms per line on average, worst %.2f ms\n", argv[1], n, ms / n, worst);
}
