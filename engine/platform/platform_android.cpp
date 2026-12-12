// Android platform (NativeActivity + android_native_app_glue): window
// lifecycle, multitouch, accelerometer, back button, APK assets.
#include "platform.h"

#include <android/asset_manager.h>
#include <android/native_activity.h>
#include <android/sensor.h>
#include <android/window.h>
#include <android_native_app_glue.h>
#include <jni.h>
#include <time.h>
#include <unistd.h>

#include <cstring>

#include "../core/log.h"

namespace {
android_app* g_app = nullptr;

struct AndroidData {
    ASensorManager* sensors = nullptr;
    const ASensor* accel = nullptr;
    ASensorEventQueue* queue = nullptr;
    bool focused = false, resumed = false;
    bool lost = false, ready = false;
    int rotation = 1;  // Surface.ROTATION_90
    float rawAccel[3] = {0, 9.8f, 0};
    bool backPressed = false;
    Touch touches[MAX_TOUCHES];
    double startSec = 0;
};

double nowSec() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}

int displayRotation(ANativeActivity* act) {
    JNIEnv* env = nullptr;
    if (act->vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return 1;
    int rot = 1;
    jclass actCls = env->GetObjectClass(act->clazz);
    jmethodID getWM = env->GetMethodID(actCls, "getWindowManager", "()Landroid/view/WindowManager;");
    jobject wm = getWM ? env->CallObjectMethod(act->clazz, getWM) : nullptr;
    if (wm) {
        jclass wmCls = env->FindClass("android/view/WindowManager");
        jmethodID getDisp = env->GetMethodID(wmCls, "getDefaultDisplay", "()Landroid/view/Display;");
        jobject disp = env->CallObjectMethod(wm, getDisp);
        if (disp) {
            jclass dCls = env->FindClass("android/view/Display");
            jmethodID getRot = env->GetMethodID(dCls, "getRotation", "()I");
            rot = env->CallIntMethod(disp, getRot);
        }
    }
    if (env->ExceptionCheck()) { env->ExceptionClear(); rot = 1; }
    return rot;
}

void onCmd(android_app* app, int32_t cmd) {
    if (app->userData) ((Platform*)app->userData)->onAndroidCmd(cmd);
}
// ALooper_pollAll is deprecated (it can miss wake-ups); poll one event at a time.
int pollEvent(int timeoutMs, android_poll_source** src) {
    int events = 0, id;
    do { id = ALooper_pollOnce(timeoutMs, nullptr, &events, (void**)src); } while (id == ALOOPER_POLL_CALLBACK);
    return id;
}

int32_t onInput(android_app* app, AInputEvent* e) {
    return app->userData ? ((Platform*)app->userData)->onAndroidInput(e) : 0;
}
}  // namespace

void platformSetAndroidApp(void* app) { g_app = (android_app*)app; }

bool Platform::init(const wchar_t*, int, int) {
    AndroidData* d = new AndroidData();
    impl_ = d;
    g_app->userData = this;
    g_app->onAppCmd = onCmd;
    g_app->onInputEvent = onInput;
    ANativeActivity_setWindowFlags(g_app->activity, AWINDOW_FLAG_KEEP_SCREEN_ON | AWINDOW_FLAG_FULLSCREEN, 0);
    d->sensors = ASensorManager_getInstance();
    if (d->sensors) {
        d->accel = ASensorManager_getDefaultSensor(d->sensors, ASENSOR_TYPE_ACCELEROMETER);
        d->queue = ASensorManager_createEventQueue(d->sensors, g_app->looper, LOOPER_ID_USER, nullptr, nullptr);
    }
    d->rotation = displayRotation(g_app->activity);
    d->startSec = nowSec();
    // Wait until the window exists: the renderer needs it.
    while (!g_app->window && !g_app->destroyRequested) {
        android_poll_source* src = nullptr;
        if (pollEvent(-1, &src) >= 0 && src) src->process(g_app, src);
    }
    if (!g_app->window) return false;
    hwnd_ = g_app->window;
    width_ = ANativeWindow_getWidth(g_app->window);
    height_ = ANativeWindow_getHeight(g_app->window);
    d->ready = false;  // the renderer is created on this window directly
    logf("android window %dx%d rotation %d", width_, height_, d->rotation);
    return true;
}

void Platform::shutdown() {
    AndroidData* d = (AndroidData*)impl_;
    if (d) {
        if (d->queue) ASensorManager_destroyEventQueue(d->sensors, d->queue);
        delete d;
        impl_ = nullptr;
    }
    g_app->activity->vm->DetachCurrentThread();
}

void Platform::onAndroidCmd(int cmd) {
    AndroidData* d = (AndroidData*)impl_;
    switch (cmd) {
        case APP_CMD_INIT_WINDOW:
            if (g_app->window && g_app->window != hwnd_) { hwnd_ = g_app->window; d->ready = true; }
            else if (g_app->window && minimized_) d->ready = true;
            if (g_app->window) {
                width_ = ANativeWindow_getWidth(g_app->window);
                height_ = ANativeWindow_getHeight(g_app->window);
            }
            minimized_ = false;
            break;
        case APP_CMD_TERM_WINDOW:
            d->lost = true;
            minimized_ = true;
            break;
        case APP_CMD_WINDOW_RESIZED:
        case APP_CMD_CONFIG_CHANGED:
        case APP_CMD_CONTENT_RECT_CHANGED:
            if (g_app->window) {
                int w = ANativeWindow_getWidth(g_app->window), h = ANativeWindow_getHeight(g_app->window);
                if (w != width_ || h != height_) { width_ = w; height_ = h; resized_ = true; }
            }
            d->rotation = displayRotation(g_app->activity);
            break;
        case APP_CMD_GAINED_FOCUS:
            d->focused = true;
            if (d->accel && d->queue) {
                ASensorEventQueue_enableSensor(d->queue, d->accel);
                ASensorEventQueue_setEventRate(d->queue, d->accel, 1000000 / 60);
            }
            break;
        case APP_CMD_LOST_FOCUS:
            d->focused = false;
            if (d->accel && d->queue) ASensorEventQueue_disableSensor(d->queue, d->accel);
            for (Touch& t : d->touches) t = Touch();
            break;
        case APP_CMD_RESUME: d->resumed = true; break;
        case APP_CMD_PAUSE: d->resumed = false; break;
        case APP_CMD_DESTROY: quit_ = true; break;
    }
}

int Platform::onAndroidInput(void* ev) {
    AndroidData* d = (AndroidData*)impl_;
    AInputEvent* e = (AInputEvent*)ev;
    if (AInputEvent_getType(e) == AINPUT_EVENT_TYPE_KEY) {
        int code = AKeyEvent_getKeyCode(e);
        if (code == AKEYCODE_BACK) {
            if (AKeyEvent_getAction(e) == AKEY_EVENT_ACTION_UP) d->backPressed = true;
            return 1;  // handled: the game shows its pause menu instead of closing
        }
        return 0;
    }
    if (AInputEvent_getType(e) != AINPUT_EVENT_TYPE_MOTION) return 0;
    int32_t action = AMotionEvent_getAction(e);
    int32_t kind = action & AMOTION_EVENT_ACTION_MASK;
    size_t idx = (action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
    auto slotFor = [&](int id, bool create) -> Touch* {
        for (Touch& t : d->touches) if (t.id == id) return &t;
        if (!create) return nullptr;
        for (Touch& t : d->touches) if (t.id < 0) { t.id = id; return &t; }
        return nullptr;
    };
    size_t count = AMotionEvent_getPointerCount(e);
    switch (kind) {
        case AMOTION_EVENT_ACTION_DOWN:
        case AMOTION_EVENT_ACTION_POINTER_DOWN: {
            int id = AMotionEvent_getPointerId(e, idx);
            if (Touch* t = slotFor(id, true)) {
                t->x = AMotionEvent_getX(e, idx);
                t->y = AMotionEvent_getY(e, idx);
                t->down = true;
                t->began = true;
            }
            break;
        }
        case AMOTION_EVENT_ACTION_MOVE:
            for (size_t i = 0; i < count; i++)
                if (Touch* t = slotFor(AMotionEvent_getPointerId(e, i), false)) {
                    t->x = AMotionEvent_getX(e, i);
                    t->y = AMotionEvent_getY(e, i);
                }
            break;
        case AMOTION_EVENT_ACTION_UP:
        case AMOTION_EVENT_ACTION_POINTER_UP:
            if (Touch* t = slotFor(AMotionEvent_getPointerId(e, idx), false)) t->down = false;
            break;
        case AMOTION_EVENT_ACTION_CANCEL:
            for (Touch& t : d->touches) t.down = false;
            break;
    }
    return 1;
}

bool Platform::pump() {
    AndroidData* d = (AndroidData*)impl_;
    // Released touches from the previous frame free their slot now, so a
    // quick tap is still seen for one frame.
    for (Touch& t : d->touches) {
        if (!t.down && t.id >= 0 && !t.began) t = Touch();
        t.began = false;
    }
    android_poll_source* src = nullptr;
    int id;
    // Block while in the background so the phone can sleep.
    while ((id = pollEvent(minimized_ ? 250 : 0, &src)) >= 0) {
        if (src) src->process(g_app, src);
        if (id == LOOPER_ID_USER && d->queue) {
            ASensorEvent se;
            while (ASensorEventQueue_getEvents(d->queue, &se, 1) > 0) memcpy(d->rawAccel, se.acceleration.v, sizeof(d->rawAccel));
        }
        if (g_app->destroyRequested) { quit_ = true; break; }
    }
    input_.pressed[KEY_ESCAPE] = false;
    input_.text.clear();
    input_.mouseDX = input_.mouseDY = input_.wheel = 0;
    for (int k = 0; k < MAX_TOUCHES; k++) input_.touches[k] = d->touches[k];
    for (const Touch& t : d->touches) if (t.id >= 0) input_.hasTouch = true;
    // Accelerometer in screen axes (x right, y up) for the current rotation.
    float ax = d->rawAccel[0], ay = d->rawAccel[1], az = d->rawAccel[2];
    switch (d->rotation) {
        case 0: input_.accel = {ax, ay, az}; break;
        case 1: input_.accel = {-ay, ax, az}; break;
        case 2: input_.accel = {-ax, -ay, az}; break;
        default: input_.accel = {ay, -ax, az}; break;
    }
    input_.hasAccel = d->accel != nullptr;
    input_.back = d->backPressed;
    d->backPressed = false;
    return !quit_;
}

bool Platform::surfaceLost() {
    AndroidData* d = (AndroidData*)impl_;
    bool r = d->lost;
    d->lost = false;
    return r;
}

bool Platform::surfaceReady() {
    AndroidData* d = (AndroidData*)impl_;
    bool r = d->ready && g_app->window;
    if (r) { d->ready = false; hwnd_ = g_app->window; }
    return r;
}

void Platform::pollGamepad() {}
bool Platform::consumeResize() { bool r = resized_; resized_ = false; return r; }
bool Platform::focused() const { return impl_ && ((AndroidData*)impl_)->focused; }
void Platform::setMouseCaptured(bool) {}
void Platform::toggleFullscreen() {}
void Platform::setTitle(const wchar_t*) {}
double Platform::time() const { return impl_ ? nowSec() - ((AndroidData*)impl_)->startSec : 0.0; }
void Platform::onRawMouse(long, long) {}
void Platform::onKey(int, bool) {}
void Platform::onSize(int, int, bool) {}
void Platform::onFocusLost() {}
void Platform::onChar(unsigned) {}

std::vector<std::string> platformArgs() { return {"drift"}; }

bool platformReadFile(const std::string& path, std::vector<uint8_t>& out) {
    AAsset* a = AAssetManager_open(g_app->activity->assetManager, path.c_str(), AASSET_MODE_BUFFER);
    if (!a) return false;
    size_t n = AAsset_getLength(a);
    out.resize(n);
    bool ok = AAsset_read(a, out.data(), n) == (int)n;
    AAsset_close(a);
    return ok;
}

void platformSleep(int ms) { usleep(ms * 1000); }

std::string platformTimestamp() {
    time_t t = ::time(nullptr);
    tm lt;
    localtime_r(&t, &lt);
    char b[32];
    strftime(b, sizeof(b), "%Y%m%d_%H%M%S", &lt);
    return b;
}

uint32_t platformTicks() { return (uint32_t)(nowSec() * 1000.0); }
bool platformIsMobile() { return true; }
