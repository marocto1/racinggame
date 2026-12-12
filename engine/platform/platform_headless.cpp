// Headless desktop platform (Linux): no window, no input. Used to run the
// game with the OpenGL ES renderer on Mesa for automated screenshots.
#include "platform.h"

#include <time.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <fstream>

namespace {
double nowSec() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}
double g_start = nowSec();

std::string exeDir() {
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return "";
    std::string s(buf, n);
    size_t slash = s.find_last_of('/');
    return slash == std::string::npos ? "" : s.substr(0, slash + 1);
}
}  // namespace

bool Platform::init(const wchar_t*, int w, int h) { width_ = w; height_ = h; return true; }
void Platform::shutdown() {}
bool Platform::pump() {
    input_.text.clear();
    for (int k = 0; k < KEY_COUNT; k++) input_.pressed[k] = false;
    for (Touch& t : input_.touches) t.began = false;
    return !quit_;
}
void Platform::pollGamepad() {}
bool Platform::consumeResize() { bool r = resized_; resized_ = false; return r; }
bool Platform::focused() const { return true; }
void Platform::setMouseCaptured(bool on) { captured_ = on; }
void Platform::toggleFullscreen() {}
void Platform::setTitle(const wchar_t*) {}
double Platform::time() const { return nowSec() - g_start; }
void Platform::onRawMouse(long, long) {}
void Platform::onKey(int, bool) {}
void Platform::onSize(int, int, bool) {}
void Platform::onFocusLost() {}
void Platform::onChar(unsigned) {}
bool Platform::surfaceLost() { return false; }
bool Platform::surfaceReady() { return false; }
void Platform::onAndroidCmd(int) {}
int Platform::onAndroidInput(void*) { return 0; }

std::vector<std::string> platformArgs() {
    std::vector<std::string> out;
    std::ifstream f("/proc/self/cmdline", std::ios::binary);
    std::string a;
    while (std::getline(f, a, '\0')) out.push_back(a);
    return out;
}

bool platformReadFile(const std::string& path, std::vector<uint8_t>& out) {
    FILE* f = fopen((exeDir() + path).c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    out.resize(n > 0 ? n : 0);
    bool ok = n <= 0 || fread(out.data(), 1, out.size(), f) == out.size();
    fclose(f);
    return ok;
}

void platformSleep(int ms) { usleep(ms * 1000); }

std::string platformTimestamp() {
    time_t t = time(nullptr);
    tm lt;
    localtime_r(&t, &lt);
    char b[32];
    strftime(b, sizeof(b), "%Y%m%d_%H%M%S", &lt);
    return b;
}

uint32_t platformTicks() { return (uint32_t)(nowSec() * 1000.0); }

// "--mobile" on the command line makes the desktop build show the phone UI.
bool platformIsMobile() {
    static int v = -1;
    if (v < 0) {
        v = 0;
        for (const std::string& a : platformArgs()) if (a == "--mobile") v = 1;
    }
    return v == 1;
}
