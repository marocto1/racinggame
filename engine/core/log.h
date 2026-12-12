#pragma once
// Minimal engine log: appends lines to drift_log.txt next to the executable
// (unbuffered, so the file is useful even after a crash or hang).
#include <cstdarg>
#include <cstdio>

inline FILE*& logFile() {
    static FILE* f = nullptr;
    return f;
}
inline void logOpen(const char* path) {
    logFile() = fopen(path, "w");
    if (logFile()) setvbuf(logFile(), nullptr, _IONBF, 0);
}
inline void logf(const char* fmt, ...) {
    FILE* f = logFile();
    if (!f) return;
    va_list a;
    va_start(a, fmt);
    vfprintf(f, fmt, a);
    va_end(a);
    fputc('\n', f);
}
