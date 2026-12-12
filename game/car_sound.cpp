#include "car_sound.h"

#include "../engine/core/math.h"

void CarSound::Biquad::bandpass(float f, float q, float sr) {
    float w = TAU * clampf(f, 20, sr * 0.45f) / sr, alpha = std::sin(w) / (2 * q), a0 = 1 + alpha;
    b0 = alpha / a0; b1 = 0; b2 = -alpha / a0;
    a1 = -2 * std::cos(w) / a0; a2 = (1 - alpha) / a0;
}

void CarSound::Biquad::lowpass(float f, float q, float sr) {
    float w = TAU * clampf(f, 20, sr * 0.45f) / sr, alpha = std::sin(w) / (2 * q), c = std::cos(w), a0 = 1 + alpha;
    b0 = (1 - c) * 0.5f / a0; b1 = (1 - c) / a0; b2 = b0;
    a1 = -2 * c / a0; a2 = (1 - alpha) / a0;
}

float CarSound::rand1() {
    seed_ ^= seed_ << 13; seed_ ^= seed_ >> 17; seed_ ^= seed_ << 5;
    return (seed_ & 0xFFFFFF) / 8388608.0f - 1.0f;
}

void CarSound::generate(float* out, int n, int sr, const CarSoundInput& in) {
    const int BLOCK = 64;
    const float cylAmp[4] = {1.0f, 0.86f, 0.94f, 0.80f};
    for (int start = 0; start < n; start += BLOCK) {
        int end = start + BLOCK < n ? start + BLOCK : n;
        // Smooth parameters per block to avoid zipper noise.
        float k = 0.25f;
        float prevThr = thr_;
        rpm_ += (in.rpm - rpm_) * k;
        thr_ += (in.throttle - thr_) * 0.15f;
        speed_ += (in.speed - speed_) * k;
        squeal_ += (in.squeal - squeal_) * 0.12f;
        rumble_ += (in.rumble - rumble_) * 0.12f;
        rain_ += (in.rain - rain_) * 0.05f;
        rainBp_.bandpass(2600.0f, 0.6f, (float)sr);
        roofLp_.lowpass(900.0f, 0.8f, (float)sr);
        if (in.impact > 1.5f && start == 0) impactEnv_ = std::fmin(1.0f, impactEnv_ + in.impact / 12.0f);
        // Overrun pops when lifting off at high rpm.
        if (prevThr > 0.5f && in.throttle < 0.1f && rpm_ > 4500) decelTimer_ = 0.6f;

        float fire = rpm_ / 30.0f;  // 4 cylinders, 4-stroke
        exhLow_.bandpass(70.0f + fire * 0.55f, 1.6f, (float)sr);
        exhHigh_.bandpass(700.0f + thr_ * 900.0f + rpm_ * 0.05f, 3.0f, (float)sr);
        intake_.lowpass(220.0f + rpm_ * 0.06f, 0.9f, (float)sr);
        squealBp_.bandpass(780.0f + 60.0f * std::sin(vib_), 9.0f, (float)sr);
        rumbleLp_.lowpass(140.0f, 0.8f, (float)sr);
        windLp_.lowpass(300.0f + speed_ * 12.0f, 0.7f, (float)sr);
        impactLp_.lowpass(160.0f, 1.2f, (float)sr);
        master_.lowpass(in.interior ? 5500.0f : 9000.0f, 0.7f, (float)sr);

        float load = 0.6f + 0.4f * thr_;
        float engineGain = in.interior ? 1.25f : 1.0f;
        float tyreGain = in.interior ? 0.55f : 1.0f;
        for (int i = start; i < end; i++) {
            float dt = 1.0f / sr;
            phase_ += rpm_ / 120.0f * dt;  // engine cycle (two revolutions)
            float excite = 0;
            for (int c = 0; c < 4; c++) {
                float ev = c * 0.25f;
                float a = prevPhase_ - std::floor(prevPhase_), b = phase_ - std::floor(phase_);
                bool crossed = (a < ev && b >= ev) || (b < a && (ev >= a || ev < b));
                if (crossed) excite += cylAmp[c] * load * (0.9f + 0.2f * rand1());
            }
            prevPhase_ = phase_;
            if (phase_ > 1000.0f) { phase_ -= 1000.0f; prevPhase_ -= 1000.0f; }
            excite += rand1() * 0.015f * load;
            if (decelTimer_ > 0 && rand1() > 0.9996f) popEnv_ = 1.0f;
            float pop = popEnv_ * rand1();
            popEnv_ *= 0.996f;

            float low = exhLow_.run(excite * 9.0f);
            float high = exhHigh_.run(excite * 3.0f) * (0.25f + 0.6f * thr_);
            float body = intake_.run(excite * 4.0f);
            float eng = std::tanh((low + high + body) * (1.3f + thr_ * 1.2f)) * 0.55f + pop * 0.5f;

            vib_ += TAU * 7.0f * dt;
            sqPhase_ += TAU * (720.0f + 90.0f * std::sin(vib_ * 0.5f)) * dt;
            float sq = (std::sin(sqPhase_) * 0.5f + squealBp_.run(rand1()) * 2.0f) * squeal_ * 0.32f * tyreGain;
            float rb = rumbleLp_.run(rand1()) * rumble_ * 1.4f * tyreGain;
            float wind = windLp_.run(rand1()) * clampf(speed_ / 60.0f, 0, 1) * clampf(speed_ / 60.0f, 0, 1) * 0.5f * tyreGain;
            float imp = impactLp_.run(rand1()) * impactEnv_ * 3.0f;
            impactEnv_ *= 0.9993f;

            // Rain: a hiss outside, drumming on the roof inside.
            if (rain_ > 0.01f && rand1() > 1.0f - 0.004f * rain_) dropEnv_ = 1.0f;
            float drops = roofLp_.run(rand1() * dropEnv_) * (in.interior ? 1.6f : 0.5f);
            dropEnv_ *= 0.985f;
            float rainS = (rainBp_.run(rand1()) * (in.interior ? 0.12f : 0.35f) + drops) * rain_;
            float s = master_.run(eng * engineGain + sq + rb + wind + imp + rainS);
            out[i] = std::tanh(s * 2.4f) * 0.85f;
            if (sqPhase_ > TAU * 1000) sqPhase_ -= TAU * 1000;
            if (vib_ > TAU * 1000) vib_ -= TAU * 1000;
        }
        decelTimer_ -= (float)(end - start) / sr;
    }
}
