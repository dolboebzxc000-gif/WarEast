#pragma once
#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include <string>

namespace we {

inline const std::string& LogPath() {
    static const std::string path = [] {
        char tmp[MAX_PATH]{};
        DWORD n = GetTempPathA(MAX_PATH, tmp);
        std::string p(tmp, n);
        if (!p.empty() && p.back() != '\\') p.push_back('\\');
        p += "wareast_esp.log";
        return p;
    }();
    return path;
}

inline const char* BuildTag() { return "v14"; }

inline void Log(const char* fmt, ...) {
    char msg[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof msg - 1) n = (int)sizeof msg - 1;

    SYSTEMTIME st{};
    GetLocalTime(&st);
    char line[2304];
    int len = std::snprintf(line, sizeof line, "[%02d:%02d:%02d.%03d] %s\r\n",
                            st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, msg);
    if (len <= 0) return;
    if (len > (int)sizeof line) len = (int)sizeof line;

    HANDLE h = CreateFileA(LogPath().c_str(), FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD wrote = 0;
    WriteFile(h, line, (DWORD)len, &wrote, nullptr);
    CloseHandle(h);
}

} // namespace we
