// Android audio output through AAudio (Android 8+). The game pushes mono
// samples into a ring buffer; AAudio's callback thread pulls them out.
#include "audio.h"

#include <aaudio/AAudio.h>

#include <atomic>
#include <cstring>
#include <thread>

#include "../core/log.h"

namespace {
struct Ring {
    static const int SIZE = 16384;  // power of two
    float data[SIZE];
    std::atomic<uint32_t> write{0}, read{0};
    std::atomic<float> volume{1.0f};
    AAudioStream* stream = nullptr;
    int fill() const { return (int)(write.load() - read.load()); }
};

aaudio_data_callback_result_t dataCallback(AAudioStream*, void* user, void* audioData, int32_t frames) {
    Ring* r = (Ring*)user;
    float* out = (float*)audioData;
    uint32_t rd = r->read.load(std::memory_order_relaxed);
    uint32_t wr = r->write.load(std::memory_order_acquire);
    float vol = r->volume.load(std::memory_order_relaxed);
    for (int i = 0; i < frames; i++) {
        float s = 0;
        if (rd != wr) { s = r->data[rd & (Ring::SIZE - 1)]; rd++; }
        out[i] = s * vol;
    }
    r->read.store(rd, std::memory_order_release);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}
}  // namespace

void AudioDevice::initAsync(int sampleRate) {
    if (state_.load() != 0) return;
    state_.store(1);
    std::thread([this, sampleRate] { state_.store(init(sampleRate) ? 2 : 3); }).detach();
}

bool AudioDevice::init(int sampleRate) {
    rate_ = sampleRate;
    Ring* r = new Ring();
    memset(r->data, 0, sizeof(r->data));
    AAudioStreamBuilder* b = nullptr;
    if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) { delete r; return false; }
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setChannelCount(b, 1);
    AAudioStreamBuilder_setSampleRate(b, sampleRate);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setDataCallback(b, dataCallback, r);
    aaudio_result_t res = AAudioStreamBuilder_openStream(b, &r->stream);
    AAudioStreamBuilder_delete(b);
    if (res != AAUDIO_OK) { logf("AAudio open failed: %s", AAudio_convertResultToText(res)); delete r; return false; }
    rate_ = AAudioStream_getSampleRate(r->stream);
    if (AAudioStream_requestStart(r->stream) != AAUDIO_OK) { AAudioStream_close(r->stream); delete r; return false; }
    impl_ = r;
    logf("AAudio: %d Hz, burst %d", rate_, AAudioStream_getFramesPerBurst(r->stream));
    return true;
}

void AudioDevice::shutdown() {
    if (state_.load() == 1) return;
    release();
    state_.store(0);
}

void AudioDevice::release() {
    Ring* r = (Ring*)impl_;
    if (!r) return;
    AAudioStream_requestStop(r->stream);
    AAudioStream_close(r->stream);
    delete r;
    impl_ = nullptr;
}

int AudioDevice::samplesWanted() const {
    Ring* r = (Ring*)impl_;
    if (!r || state_.load() != 2) return 0;
    int target = rate_ / 12;  // ~85 ms queued
    int want = target - r->fill();
    return want > 0 ? want : 0;
}

void AudioDevice::submit(const float* s, int n) {
    Ring* r = (Ring*)impl_;
    if (!r || state_.load() != 2) return;
    uint32_t wr = r->write.load(std::memory_order_relaxed);
    int space = Ring::SIZE - r->fill();
    if (n > space) n = space;
    for (int i = 0; i < n; i++) r->data[(wr + i) & (Ring::SIZE - 1)] = s[i];
    r->write.store(wr + n, std::memory_order_release);
}

void AudioDevice::setVolume(float v) {
    if (Ring* r = (Ring*)impl_) r->volume.store(v);
}

void AudioDevice::setPaused(bool paused) {
    Ring* r = (Ring*)impl_;
    if (!r || state_.load() != 2) return;
    if (paused) AAudioStream_requestPause(r->stream);
    else { r->read.store(r->write.load()); AAudioStream_requestStart(r->stream); }
}
