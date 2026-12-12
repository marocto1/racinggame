#include "platform.h"

#include <windows.h>
#include <shellapi.h>
#include <xinput.h>

#include <cstdio>

namespace {

Platform* g_platform = nullptr;

Key mapVK(int vk) {
    switch (vk) {
        case 'W': return KEY_W; case 'A': return KEY_A; case 'S': return KEY_S; case 'D': return KEY_D;
        case 'Q': return KEY_Q; case 'E': return KEY_E; case 'R': return KEY_R; case 'C': return KEY_C;
        case 'M': return KEY_M; case 'N': return KEY_N; case 'H': return KEY_H; case 'L': return KEY_L;
        case 'T': return KEY_T; case 'P': return KEY_P; case 'G': return KEY_G;
        case VK_UP: return KEY_UP; case VK_DOWN: return KEY_DOWN; case VK_LEFT: return KEY_LEFT; case VK_RIGHT: return KEY_RIGHT;
        case VK_SPACE: return KEY_SPACE; case VK_SHIFT: return KEY_SHIFT; case VK_CONTROL: return KEY_CTRL;
        case VK_ESCAPE: return KEY_ESCAPE; case VK_RETURN: return KEY_ENTER; case VK_TAB: return KEY_TAB;
        case VK_F1: return KEY_F1; case VK_F2: return KEY_F2; case VK_F3: return KEY_F3; case VK_F4: return KEY_F4;
        case VK_F11: return KEY_F11; case VK_F12: return KEY_F12;
        case '1': return KEY_1; case '2': return KEY_2; case '3': return KEY_3; case '4': return KEY_4;
        case VK_BACK: return KEY_BACKSPACE;
    }
    return KEY_UNKNOWN;
}

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Platform* p = g_platform;
    switch (msg) {
        case WM_INPUT: {
            RAWINPUT ri;
            UINT size = sizeof(ri);
            if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) != (UINT)-1 &&
                ri.header.dwType == RIM_TYPEMOUSE && !(ri.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) && p)
                p->onRawMouse(ri.data.mouse.lLastX, ri.data.mouse.lLastY);
            break;
        }
        case WM_KEYDOWN: case WM_SYSKEYDOWN:
            if (p) p->onKey((int)wp, true);
            if (wp == VK_F10 || wp == VK_MENU) return 0;  // don't open the system menu
            break;
        case WM_KEYUP: case WM_SYSKEYUP:
            if (p) p->onKey((int)wp, false);
            break;
        case WM_CHAR:
            if (p) p->onChar((unsigned)wp);
            return 0;
        case WM_MOUSEWHEEL:
            if (p) p->onWheel(GET_WHEEL_DELTA_WPARAM(wp) / 120.0f);
            return 0;
        case WM_SIZE:
            if (p) p->onSize(LOWORD(lp), HIWORD(lp), wp == SIZE_MINIMIZED);
            return 0;
        case WM_KILLFOCUS:
            if (p) p->onFocusLost();
            break;
        case WM_CLOSE:
            if (p) p->requestQuit();
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

typedef DWORD(WINAPI* XInputGetStateFn)(DWORD, XINPUT_STATE*);
XInputGetStateFn g_xinputGetState = nullptr;

float stick(SHORT v, SHORT dead) {
    float f = v / 32767.0f;
    float d = dead / 32767.0f;
    if (f > -d && f < d) return 0;
    f = (f > 0 ? f - d : f + d) / (1.0f - d);
    return f < -1 ? -1 : (f > 1 ? 1 : f);
}

}  // namespace

bool Platform::init(const wchar_t* title, int w, int h) {
    g_platform = this;
    SetProcessDPIAware();
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc = {sizeof(wc)};
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    wc.lpszClassName = L"DriftEngineWindow";
    RegisterClassExW(&wc);

    RECT r = {0, 0, w, h};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, title, WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT,
                                r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);
    if (!hwnd) return false;
    hwnd_ = hwnd;
    RECT cr;
    GetClientRect(hwnd, &cr);
    width_ = cr.right - cr.left;
    height_ = cr.bottom - cr.top;

    RAWINPUTDEVICE rid = {0x01, 0x02, 0, hwnd};  // generic desktop / mouse
    RegisterRawInputDevices(&rid, 1, sizeof(rid));

    const char* xinputDlls[] = {"xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll"};
    for (const char* dll : xinputDlls) {
        HMODULE m = LoadLibraryA(dll);
        if (m) {
            xinput_ = m;
            g_xinputGetState = (XInputGetStateFn)(void*)GetProcAddress(m, "XInputGetState");
            break;
        }
    }

    LARGE_INTEGER f, s;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&s);
    freq_ = f.QuadPart;
    start_ = s.QuadPart;
    return true;
}

void Platform::shutdown() {
    setMouseCaptured(false);
    if (hwnd_) DestroyWindow((HWND)hwnd_);
    hwnd_ = nullptr;
    if (xinput_) FreeLibrary((HMODULE)xinput_);
    xinput_ = nullptr;
    g_platform = nullptr;
}

bool Platform::pump() {
    rawDX_ = rawDY_ = 0;
    wheelAccum_ = 0;
    textAccum_.clear();
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) quit_ = true;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    bool hasFocus = focused();
    for (int k = 0; k < KEY_COUNT; k++) {
        bool d = hasFocus && keys_[k];
        input_.pressed[k] = d && !prevKeys_[k];
        input_.down[k] = d;
        prevKeys_[k] = d;
    }
    input_.mouseDX = hasFocus ? (float)rawDX_ : 0;
    input_.mouseDY = hasFocus ? (float)rawDY_ : 0;
    input_.wheel = wheelAccum_;
    input_.text = hasFocus ? textAccum_ : std::string();
    input_.mouseL = hasFocus && (GetAsyncKeyState(VK_LBUTTON) & 0x8000);
    input_.mouseR = hasFocus && (GetAsyncKeyState(VK_RBUTTON) & 0x8000);
    input_.mouseM = hasFocus && (GetAsyncKeyState(VK_MBUTTON) & 0x8000);
    pollGamepad();
    if (captured_ && hasFocus) {  // keep the hidden cursor inside the window
        RECT r;
        GetClientRect((HWND)hwnd_, &r);
        POINT c = {(r.right - r.left) / 2, (r.bottom - r.top) / 2};
        MapWindowPoints((HWND)hwnd_, nullptr, (POINT*)&r, 2);
        ClipCursor(&r);
        ClientToScreen((HWND)hwnd_, &c);
        SetCursorPos(c.x, c.y);
    }
    return !quit_;
}

void Platform::pollGamepad() {
    GamepadState& g = input_.pad;
    g = GamepadState{};
    if (!g_xinputGetState) return;
    XINPUT_STATE st;
    if (g_xinputGetState(0, &st) != ERROR_SUCCESS) return;
    const XINPUT_GAMEPAD& p = st.Gamepad;
    g.connected = true;
    g.lx = stick(p.sThumbLX, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE);
    g.ly = stick(p.sThumbLY, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE);
    g.rx = stick(p.sThumbRX, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE);
    g.ry = stick(p.sThumbRY, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE);
    g.lt = p.bLeftTrigger / 255.0f;
    g.rt = p.bRightTrigger / 255.0f;
    g.a = p.wButtons & XINPUT_GAMEPAD_A;
    g.b = p.wButtons & XINPUT_GAMEPAD_B;
    g.x = p.wButtons & XINPUT_GAMEPAD_X;
    g.y = p.wButtons & XINPUT_GAMEPAD_Y;
    g.lb = p.wButtons & XINPUT_GAMEPAD_LEFT_SHOULDER;
    g.rb = p.wButtons & XINPUT_GAMEPAD_RIGHT_SHOULDER;
    g.start = p.wButtons & XINPUT_GAMEPAD_START;
    g.back = p.wButtons & XINPUT_GAMEPAD_BACK;
}

bool Platform::consumeResize() {
    bool r = resized_;
    resized_ = false;
    return r;
}

bool Platform::focused() const { return GetForegroundWindow() == (HWND)hwnd_; }

void Platform::setMouseCaptured(bool on) {
    if (on == captured_ || !hwnd_) return;
    captured_ = on;
    ShowCursor(on ? FALSE : TRUE);
    if (on) {
        RECT r;
        GetClientRect((HWND)hwnd_, &r);
        MapWindowPoints((HWND)hwnd_, nullptr, (POINT*)&r, 2);
        ClipCursor(&r);
    } else {
        ClipCursor(nullptr);
    }
}

void Platform::toggleFullscreen() {
    HWND h = (HWND)hwnd_;
    if (!fullscreen_) {
        RECT r;
        GetWindowRect(h, &r);
        windowedRect_[0] = r.left; windowedRect_[1] = r.top; windowedRect_[2] = r.right; windowedRect_[3] = r.bottom;
        windowedStyle_ = GetWindowLongW(h, GWL_STYLE);
        MONITORINFO mi = {sizeof(mi)};
        GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
        SetWindowLongW(h, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(h, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED);
    } else {
        SetWindowLongW(h, GWL_STYLE, windowedStyle_);
        SetWindowPos(h, nullptr, windowedRect_[0], windowedRect_[1], windowedRect_[2] - windowedRect_[0],
                     windowedRect_[3] - windowedRect_[1], SWP_FRAMECHANGED | SWP_NOZORDER);
    }
    fullscreen_ = !fullscreen_;
    if (captured_) { captured_ = false; ShowCursor(TRUE); setMouseCaptured(true); }
}

void Platform::setTitle(const wchar_t* t) { SetWindowTextW((HWND)hwnd_, t); }

double Platform::time() const {
    LARGE_INTEGER n;
    QueryPerformanceCounter(&n);
    return (double)(n.QuadPart - start_) / (double)freq_;
}

void Platform::onRawMouse(long dx, long dy) { rawDX_ += dx; rawDY_ += dy; }

void Platform::onKey(int vk, bool down) {
    Key k = mapVK(vk);
    if (k != KEY_UNKNOWN) keys_[k] = down;
}

void Platform::onSize(int w, int h, bool mini) {
    minimized_ = mini;
    if (!mini && w > 0 && h > 0 && (w != width_ || h != height_)) {
        width_ = w;
        height_ = h;
        resized_ = true;
    }
}

void Platform::onFocusLost() {
    for (bool& k : keys_) k = false;
    if (captured_) { ClipCursor(nullptr); }
}

void Platform::onChar(unsigned c) {
    if (c < 32 || c == 127 || (c >= 0xD800 && c <= 0xDFFF)) return;  // control keys, surrogates
    if (c < 0x80) textAccum_ += (char)c;
    else if (c < 0x800) { textAccum_ += (char)(0xC0 | (c >> 6)); textAccum_ += (char)(0x80 | (c & 63)); }
    else { textAccum_ += (char)(0xE0 | (c >> 12)); textAccum_ += (char)(0x80 | ((c >> 6) & 63)); textAccum_ += (char)(0x80 | (c & 63)); }
}

bool Platform::surfaceLost() { return false; }
bool Platform::surfaceReady() { return false; }

std::vector<std::string> platformArgs() {
    std::vector<std::string> out;
    int n = 0;
    LPWSTR* w = CommandLineToArgvW(GetCommandLineW(), &n);
    if (!w) return out;
    for (int i = 0; i < n; i++) {
        int len = WideCharToMultiByte(CP_UTF8, 0, w[i], -1, nullptr, 0, nullptr, nullptr);
        std::string s(len > 0 ? len - 1 : 0, '\0');
        if (len > 1) WideCharToMultiByte(CP_UTF8, 0, w[i], -1, &s[0], len, nullptr, nullptr);
        out.push_back(s);
    }
    LocalFree(w);
    return out;
}

static std::wstring exeDirW() {
    wchar_t buf[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring w(buf, n);
    size_t slash = w.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"" : w.substr(0, slash + 1);
}

bool platformReadFile(const std::string& path, std::vector<uint8_t>& out) {
    int len = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    std::wstring wp(len > 0 ? len - 1 : 0, L'\0');
    if (len > 1) MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, &wp[0], len);
    FILE* f = _wfopen((exeDirW() + wp).c_str(), L"rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    out.resize(sz > 0 ? (size_t)sz : 0);
    bool ok = sz <= 0 || fread(out.data(), 1, out.size(), f) == out.size();
    fclose(f);
    return ok;
}

void platformSleep(int ms) { Sleep(ms); }

std::string platformTimestamp() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    char b[32];
    snprintf(b, sizeof(b), "%04d%02d%02d_%02d%02d%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return b;
}

uint32_t platformTicks() { return GetTickCount(); }
bool platformIsMobile() { return false; }
