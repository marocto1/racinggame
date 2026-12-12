#pragma once
// Real-time synthesised car audio: engine (firing pulses through exhaust
// resonators), tyre squeal, surface rumble, wind and impacts.
#include <cstdint>

struct CarSoundInput {
    float rpm = 900, throttle = 0;
    float speed = 0;          // m/s
    float squeal = 0;         // 0..1 tyre slip on asphalt
    float rumble = 0;         // 0..1 driving on grass/gravel
    float impact = 0;         // wall hit speed this frame (m/s)
    bool interior = false;    // cockpit camera: more engine, less tyre/wind
    float rain = 0;           // 0..1 rain on the car
};

class CarSound {
public:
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
};
