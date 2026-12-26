#include "log.h"
#include <windows.h>
#include <cstdio>
#include <cstdarg>
#include <mutex>
#include <string>

static std::mutex g_log_mutex;
static std::wstring g_log_path;

void LogInit() {
    wchar_t temp[MAX_PATH]{};
    DWORD n = GetTempPathW(MAX_PATH, temp);
    g_log_path.assign(temp, n);
    g_log_path += L"robrun_cheat.log";
}

void Log(const char* fmt, ...) {
    if (g_log_path.empty()) LogInit();

    char msg[1024]{};
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    SYSTEMTIME st{};
    GetLocalTime(&st);
    char line[1200]{};
    std::snprintf(line, sizeof(line), "[%02d:%02d:%02d] %s\n", st.wHour, st.wMinute, st.wSecond, msg);

    std::lock_guard<std::mutex> lock(g_log_mutex);
    FILE* f = nullptr;
    if (_wfopen_s(&f, g_log_path.c_str(), L"a") == 0 && f) {
        std::fputs(line, f);
        std::fclose(f);
    }
}
