#include "audio.h"

#include <windows.h>
#include <xaudio2.h>

#include <cstring>

typedef HRESULT(WINAPI* XAudio2CreateFn)(IXAudio2**, UINT32, XAUDIO2_PROCESSOR);

unsigned long __stdcall AudioDevice::threadMain(void* self) {
    AudioDevice* a = (AudioDevice*)self;
    bool okay = a->init(a->rate_);
    a->state_.store(okay ? 2 : 3);
    return 0;
}

void AudioDevice::initAsync(int sampleRate) {
    if (state_.load() != 0) return;
    rate_ = sampleRate;
    state_.store(1);
    thread_ = CreateThread(nullptr, 0, (LPTHREAD_START_ROUTINE)&AudioDevice::threadMain, this, 0, nullptr);
    if (!thread_) state_.store(3);
}

bool AudioDevice::init(int sampleRate) {
    rate_ = sampleRate;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const char* dlls[] = {"xaudio2_9.dll", "xaudio2_8.dll"};
    XAudio2CreateFn create = nullptr;
    for (const char* d : dlls) {
        HMODULE m = LoadLibraryA(d);
        if (!m) continue;
        create = (XAudio2CreateFn)(void*)GetProcAddress(m, "XAudio2Create");
        if (create) { lib_ = m; break; }
        FreeLibrary(m);
    }
    if (!create) return false;
    IXAudio2* xa = nullptr;
    if (FAILED(create(&xa, 0, XAUDIO2_DEFAULT_PROCESSOR))) { release(); return false; }
    xa_ = xa;
    IXAudio2MasteringVoice* master = nullptr;
    if (FAILED(xa->CreateMasteringVoice(&master, 2, sampleRate, 0, nullptr, nullptr, AudioCategory_GameEffects))) {
        release();
        return false;
    }
    master_ = master;
    WAVEFORMATEX wf = {};
    wf.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    wf.nChannels = 1;
    wf.nSamplesPerSec = sampleRate;
    wf.wBitsPerSample = 32;
    wf.nBlockAlign = 4;
    wf.nAvgBytesPerSec = sampleRate * 4;
    IXAudio2SourceVoice* v = nullptr;
    if (FAILED(xa->CreateSourceVoice(&v, &wf, 0, XAUDIO2_DEFAULT_FREQ_RATIO, nullptr, nullptr, nullptr))) {
        release();
        return false;
    }
    voice_ = v;
    ring_ = new float[BLOCKS * BLOCK];
    memset(ring_, 0, sizeof(float) * BLOCKS * BLOCK);
    v->Start(0, 0);
    return true;
}

void AudioDevice::shutdown() {
    // If the device is still opening (driver stuck), leave it alone: the OS
    // reclaims everything when the process exits.
    if (state_.load() == 1) return;
    if (thread_) { WaitForSingleObject((HANDLE)thread_, INFINITE); CloseHandle((HANDLE)thread_); thread_ = nullptr; }
    release();
    state_.store(0);
}

void AudioDevice::release() {
    if (voice_) { ((IXAudio2SourceVoice*)voice_)->Stop(0, 0); ((IXAudio2SourceVoice*)voice_)->DestroyVoice(); voice_ = nullptr; }
    if (master_) { ((IXAudio2MasteringVoice*)master_)->DestroyVoice(); master_ = nullptr; }
    if (xa_) { ((IXAudio2*)xa_)->Release(); xa_ = nullptr; }
    if (lib_) { FreeLibrary((HMODULE)lib_); lib_ = nullptr; }
    delete[] ring_;
    ring_ = nullptr;
}

int AudioDevice::samplesWanted() const {
    if (!ok()) return 0;
    XAUDIO2_VOICE_STATE st;
    ((IXAudio2SourceVoice*)voice_)->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
    int target = 4;  // ~93 ms of audio queued
    int missing = target - (int)st.BuffersQueued;
    if (missing <= 0) return 0;
    return missing * BLOCK - pendingCount_;
}

void AudioDevice::submit(const float* s, int n) {
    if (!ok()) return;
    IXAudio2SourceVoice* v = (IXAudio2SourceVoice*)voice_;
    while (n > 0) {
        int take = BLOCK - pendingCount_;
        if (take > n) take = n;
        memcpy(pending_ + pendingCount_, s, take * sizeof(float));
        pendingCount_ += take;
        s += take;
        n -= take;
        if (pendingCount_ == BLOCK) {
            float* dst = ring_ + next_ * BLOCK;
            memcpy(dst, pending_, sizeof(pending_));
            XAUDIO2_BUFFER b = {};
            b.AudioBytes = BLOCK * sizeof(float);
            b.pAudioData = (const BYTE*)dst;
            v->SubmitSourceBuffer(&b, nullptr);
            next_ = (next_ + 1) % BLOCKS;
            pendingCount_ = 0;
        }
    }
}

void AudioDevice::setVolume(float vol) {
    if (ok()) ((IXAudio2SourceVoice*)voice_)->SetVolume(vol, 0);
}

void AudioDevice::setPaused(bool) {}
