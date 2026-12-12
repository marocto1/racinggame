#pragma once
// Platform layer: window, input, timing. Implemented for Win32, Android
// (NativeActivity) and a headless desktop variant used by the Linux test build.
#include <cstdint>
#include <string>
#include <vector>

enum Key : int {
    KEY_UNKNOWN = 0,
    KEY_W, KEY_A, KEY_S, KEY_D, KEY_Q, KEY_E, KEY_R, KEY_C, KEY_M, KEY_N, KEY_H, KEY_L, KEY_T, KEY_P, KEY_G,
    KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT,
    KEY_SPACE, KEY_SHIFT, KEY_CTRL, KEY_ESCAPE, KEY_ENTER, KEY_TAB,
    KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F11, KEY_F12,
    KEY_1, KEY_2, KEY_3, KEY_4, KEY_BACKSPACE,
    KEY_COUNT
};

struct Vec3f { float x = 0, y = 0, z = 0; };

struct GamepadState {
    bool connected = false;
    float lx = 0, ly = 0, rx = 0, ry = 0;  // -1..1
    float lt = 0, rt = 0;                  // 0..1
    bool a = false, b = false, x = false, y = false;
    bool lb = false, rb = false, start = false, back = false;
};

struct Touch {
    int id = -1;           // pointer id, -1 = unused slot
    float x = 0, y = 0;    // pixels from the top-left corner
    bool down = false;
    bool began = false;    // went down this frame
};
constexpr int MAX_TOUCHES = 10;

struct InputState {
    bool down[KEY_COUNT] = {};
    bool pressed[KEY_COUNT] = {};  // went down this frame
    float mouseDX = 0, mouseDY = 0, wheel = 0;
    bool mouseL = false, mouseR = false, mouseM = false;
    std::string text;  // characters typed this frame (UTF-8)
    GamepadState pad;
    Touch touches[MAX_TOUCHES];
    bool hasTouch = false;      // a touch screen was used
    Vec3f accel{0, 0, 0};       // accelerometer, m/s^2, in screen axes (x right, y up)
    bool hasAccel = false;
    bool back = false;          // Android back button pressed this frame
};

class Platform {
public:
    bool init(const wchar_t* title, int width, int height);
    void shutdown();
    // Pumps messages and refreshes input. Returns false when the app should quit.
    bool pump();
    const InputState& input() const { return input_; }
    void* nativeWindow() const { return hwnd_; }
    int width() const { return width_; }
    int height() const { return height_; }
    bool consumeResize();
    bool minimized() const { return minimized_; }
    bool focused() const;
    void setMouseCaptured(bool on);
    bool mouseCaptured() const { return captured_; }
    void toggleFullscreen();
    void setTitle(const wchar_t* t);
    double time() const;  // seconds since init
    void requestQuit() { quit_ = true; }

    // Internal, used by the window procedure.
    void onRawMouse(long dx, long dy);
    void onKey(int vk, bool down);
    void onSize(int w, int h, bool minimized);
    void onWheel(float d) { wheelAccum_ += d; }
    void onFocusLost();
    void onChar(unsigned c);
    // Mobile: the window can go away (app in background) and come back.
    bool surfaceLost();   // true once when the window was destroyed
    bool surfaceReady();  // true once when a new window is available
    void* impl_ = nullptr;  // backend data (Android)
    void onAndroidCmd(int cmd);
    int onAndroidInput(void* event);

private:
    void pollGamepad();
    void* hwnd_ = nullptr;
    int width_ = 1280, height_ = 720;
    bool resized_ = false, minimized_ = false, quit_ = false, captured_ = false, fullscreen_ = false;
    long rawDX_ = 0, rawDY_ = 0;
    float wheelAccum_ = 0;
    std::string textAccum_;
    bool keys_[KEY_COUNT] = {};
    bool prevKeys_[KEY_COUNT] = {};
    InputState input_;
    long long freq_ = 1, start_ = 0;
    long windowedRect_[4] = {};
    unsigned long windowedStyle_ = 0;
    void* xinput_ = nullptr;
};

// Platform services used by the game.
std::vector<std::string> platformArgs();                                  // UTF-8 command line
bool platformReadFile(const std::string& path, std::vector<uint8_t>& out); // game data (next to the exe / APK assets)
void platformSleep(int ms);
std::string platformTimestamp();                                          // e.g. 20261212_093700
uint32_t platformTicks();
bool platformIsMobile();
#ifdef __ANDROID__
void platformSetAndroidApp(void* app);
#endif
