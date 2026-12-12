// Silent audio backend (desktop Linux test builds).
#include "audio.h"

void AudioDevice::initAsync(int sampleRate) { rate_ = sampleRate; state_.store(3); }
bool AudioDevice::init(int sampleRate) { rate_ = sampleRate; return false; }
void AudioDevice::shutdown() {}
void AudioDevice::release() {}
int AudioDevice::samplesWanted() const { return 0; }
void AudioDevice::submit(const float*, int) {}
void AudioDevice::setVolume(float) {}
void AudioDevice::setPaused(bool) {}
