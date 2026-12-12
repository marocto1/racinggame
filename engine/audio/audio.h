#pragma once
// Streaming audio output (XAudio2 on Windows, AAudio on Android). The game synthesises samples
// itself (engine, tyres, wind) and pushes them here every frame.

#include <atomic>

class AudioDevice {
public:
    ~AudioDevice() { shutdown(); }
    // Opens the device on a background thread so a slow or hung audio driver
    // never blocks start-up; ok() becomes true once the device is ready.
    void initAsync(int sampleRate = 44100);
    bool init(int sampleRate = 44100);
    void shutdown();
    bool ok() const { return state_.load() == 2; }
    int sampleRate() const { return rate_; }
    // Number of mono samples to synthesise now to keep the queue topped up.
    int samplesWanted() const;
    // Queues mono float samples in -1..1 (copied).
    void submit(const float* samples, int count);
    void setVolume(float v);
    // App sent to background / brought back (Android); no-op elsewhere.
    void setPaused(bool paused);

private:
    void* lib_ = nullptr;
    void* xa_ = nullptr;
    void* master_ = nullptr;
    void* voice_ = nullptr;
    int rate_ = 44100;
    static const int BLOCK = 1024;
    static const int BLOCKS = 6;
    float* ring_ = nullptr;  // BLOCKS * BLOCK
    int next_ = 0;
    float pending_[BLOCK];
    int pendingCount_ = 0;
    std::atomic<int> state_{0};  // 0 idle, 1 opening, 2 ready, 3 failed
    void* thread_ = nullptr;
    void* impl_ = nullptr;  // backend data (Android)
#ifdef _WIN32
    static unsigned long __stdcall threadMain(void* self);
#endif
    void release();
};
