#pragma once
// Real-time car audio. With the recorded samples loaded (assets/sounds, see
// THIRD_PARTY_NOTICES.txt) the engine, tyre skid and impacts are real recordings,
// pitched and mixed by rpm, load and slip; wind, rain and gravel rumble stay
// synthesised. Without the files everything is synthesised as before.
#include <cstdint>
#include <vector>

struct CarSoundInput {
    float rpm = 900, throttle = 0;
    float speed = 0;          // m/s
    float squeal = 0;         // 0..1 tyre slip on asphalt
    float rumble = 0;         // 0..1 driving on grass/gravel
    float impact = 0;         // wall hit speed this frame (m/s)
    bool interior = false;    // cockpit camera: more engine, less tyre/wind
    float rain = 0;           // 0..1 rain on the car
};

// A mono clip in -1..1. loopStart/loopEnd mark a seamless loop (crossfaded at load).
struct SoundClip {
    std::vector<float> pcm;
    int rate = 44100;
    bool ok() const { return pcm.size() > 64; }
};

// Decodes a PCM WAV file (8/16/24-bit int or 32-bit float, any channel count -> mono).
bool decodeWav(const uint8_t* data, size_t size, SoundClip& out);
// Makes a clip loop without a click: the last `fade` samples are blended into the start.
void makeLoop(SoundClip& c, int fade);

class CarSound {
public:
    enum Clip { CLIP_ENGINE = 0, CLIP_SKID, CLIP_IMPACT, CLIP_COUNT };
    void setClip(int id, SoundClip clip, float baseRpm = 0);  // baseRpm: engine rpm the recording was made at
    bool hasClip(int id) const { return clips_[id].ok(); }
    void generate(float* out, int n, int sampleRate, const CarSoundInput& in);

private:
    struct Biquad {
        float b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        void bandpass(float f, float q, float sr);
        void lowpass(float f, float q, float sr);
        float run(float x) {
            float y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
    };
    float rand1();  // -1..1
    float phase_ = 0, prevPhase_ = 0;
    float rpm_ = 900, thr_ = 0, speed_ = 0, squeal_ = 0, rumble_ = 0, rain_ = 0;
    float sqPhase_ = 0, vib_ = 0;
    float impactEnv_ = 0, popEnv_ = 0;
    float decelTimer_ = 0;
    uint32_t seed_ = 12345;
    Biquad exhLow_, exhHigh_, intake_, squealBp_, rumbleLp_, windLp_, impactLp_, master_, rainBp_, roofLp_;
    float dropEnv_ = 0;

    // Recorded clips.
    SoundClip clips_[CLIP_COUNT];
    float engineBaseRpm_ = 1800;
    double engPos_ = 0, skidPos_ = 0, impPos_ = -1;
    float impGain_ = 0, impPitch_ = 1, impCooldown_ = 0;
    float skidGain_ = 0;
    Biquad engOffLp_, engOnHp_, engBody_;
    float sampleAt(const SoundClip& c, double pos) const;  // looping, linear interpolation
};
