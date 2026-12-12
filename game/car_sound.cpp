#include "car_sound.h"

#include "../engine/core/math.h"

#include <algorithm>
#include <cstring>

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

bool decodeWav(const uint8_t* d, size_t size, SoundClip& out) {
    auto u16 = [&](size_t o) { return (uint32_t)d[o] | ((uint32_t)d[o + 1] << 8); };
    auto u32 = [&](size_t o) { return u16(o) | (u16(o + 2) << 16); };
    if (size < 12 || memcmp(d, "RIFF", 4) != 0 || memcmp(d + 8, "WAVE", 4) != 0) return false;
    int fmt = 0, channels = 0, bits = 0, rate = 0;
    size_t pos = 12;
    while (pos + 8 <= size) {
        uint32_t len = u32(pos + 4);
        size_t body = pos + 8;
        if (body + len > size) len = (uint32_t)(size - body);
        if (memcmp(d + pos, "fmt ", 4) == 0 && len >= 16) {
            fmt = (int)u16(body);
            channels = (int)u16(body + 2);
            rate = (int)u32(body + 4);
            bits = (int)u16(body + 14);
            if (fmt == 0xFFFE && len >= 26) fmt = (int)u16(body + 24);  // WAVE_FORMAT_EXTENSIBLE: sub-format
        } else if (memcmp(d + pos, "data", 4) == 0) {
            if (channels <= 0 || rate <= 0 || !(fmt == 1 || fmt == 3)) return false;
            int bytes = bits / 8;
            if (bytes <= 0 || (fmt == 3 && bits != 32)) return false;
            size_t frames = len / (size_t)(bytes * channels);
            out.pcm.resize(frames);
            out.rate = rate;
            const uint8_t* p = d + body;
            for (size_t f = 0; f < frames; f++) {
                float sum = 0;
                for (int c = 0; c < channels; c++, p += bytes) {
                    float v;
                    if (fmt == 3) { float x; memcpy(&x, p, 4); v = x; }
                    else if (bytes == 1) v = (p[0] - 128) / 128.0f;
                    else if (bytes == 2) v = (int16_t)(p[0] | (p[1] << 8)) / 32768.0f;
                    else if (bytes == 3) v = (float)((int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) >> 8) / 8388608.0f;
                    else v = (float)(int32_t)(p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24)) / 2147483648.0f;
                    sum += v;
                }
                out.pcm[f] = sum / channels;
            }
            return out.ok();
        }
        pos = body + len + (len & 1);
    }
    return false;
}

void makeLoop(SoundClip& c, int fade) {
    int n = (int)c.pcm.size();
    if (fade <= 0 || n < fade * 3) return;
    // Blend the tail into the head with an equal-power fade, then drop the tail.
    for (int i = 0; i < fade; i++) {
        float t = (i + 0.5f) / fade;
        float a = std::sin(t * PI * 0.5f), b = std::cos(t * PI * 0.5f);
        c.pcm[i] = c.pcm[i] * a + c.pcm[n - fade + i] * b;
    }
    c.pcm.resize(n - fade);
}

void CarSound::setClip(int id, SoundClip clip, float baseRpm) {
    if (id < 0 || id >= CLIP_COUNT) return;
    clips_[id] = std::move(clip);
    if (id == CLIP_ENGINE && baseRpm > 0) engineBaseRpm_ = baseRpm;
}

float CarSound::sampleAt(const SoundClip& c, double pos) const {
    size_t n = c.pcm.size();
    double wrapped = std::fmod(pos, (double)n);
    if (wrapped < 0) wrapped += n;
    size_t i = (size_t)wrapped;
    float f = (float)(wrapped - i);
    float a = c.pcm[i % n], b = c.pcm[(i + 1) % n];
    return a + (b - a) * f;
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

        const bool recEngine = clips_[CLIP_ENGINE].ok(), recSkid = clips_[CLIP_SKID].ok(), recImpact = clips_[CLIP_IMPACT].ok();
        if (recEngine) {
            engOffLp_.lowpass(900.0f + rpm_ * 0.25f, 0.7f, (float)sr);  // closed throttle: duller, quieter
            engBody_.lowpass(160.0f + rpm_ * 0.03f, 0.9f, (float)sr);    // a little extra low end on load
        }
        // Engine pitch: the recording is played faster with rpm; a slightly flatter curve than
        // linear keeps the top end from sounding thin.
        float engRate = std::pow(std::max(rpm_, 300.0f) / engineBaseRpm_, 0.82f) * clips_[CLIP_ENGINE].rate / sr;
        float skidTarget = squeal_;
        float skidRate = (0.9f + 0.18f * squeal_) * clips_[CLIP_SKID].rate / sr;
        if (recImpact && in.impact > 1.5f && start == 0 && impCooldown_ <= 0) {
            impPos_ = 0;
            impGain_ = clampf(in.impact / 9.0f, 0.25f, 1.3f);
            impPitch_ = (0.85f + 0.3f * (rand1() * 0.5f + 0.5f)) * clips_[CLIP_IMPACT].rate / sr;
            impCooldown_ = 0.12f;
        }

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
            if (recEngine) {
                float raw = sampleAt(clips_[CLIP_ENGINE], engPos_);
                engPos_ += engRate;
                if (engPos_ > 1e7) engPos_ = std::fmod(engPos_, (double)clips_[CLIP_ENGINE].pcm.size());
                float off = engOffLp_.run(raw);
                float on = raw + engBody_.run(raw) * 0.6f;
                float mixT = 0.15f + 0.85f * thr_;
                float vol = 0.55f + 0.25f * thr_ + 0.2f * clampf(rpm_ / 7000.0f, 0, 1);
                eng = (on * mixT + off * (1 - mixT) * 0.8f) * vol * 1.6f + pop * 0.45f;
            }

            vib_ += TAU * 7.0f * dt;
            sqPhase_ += TAU * (720.0f + 90.0f * std::sin(vib_ * 0.5f)) * dt;
            float sq = (std::sin(sqPhase_) * 0.5f + squealBp_.run(rand1()) * 2.0f) * squeal_ * 0.32f * tyreGain;
            if (recSkid) {
                skidGain_ += (skidTarget - skidGain_) * 0.0015f;
                sq = sampleAt(clips_[CLIP_SKID], skidPos_) * skidGain_ * 3.2f * tyreGain;
                skidPos_ += skidRate;
                if (skidPos_ > 1e7) skidPos_ = std::fmod(skidPos_, (double)clips_[CLIP_SKID].pcm.size());
            }
            float rb = rumbleLp_.run(rand1()) * rumble_ * 1.4f * tyreGain;
            float wind = windLp_.run(rand1()) * clampf(speed_ / 60.0f, 0, 1) * clampf(speed_ / 60.0f, 0, 1) * 0.5f * tyreGain;
            float imp = impactLp_.run(rand1()) * impactEnv_ * 3.0f;
            impactEnv_ *= 0.9993f;
            if (recImpact) {
                imp = 0;
                const SoundClip& ic = clips_[CLIP_IMPACT];
                if (impPos_ >= 0) {
                    if (impPos_ < ic.pcm.size() - 1) imp = sampleAt(ic, impPos_) * impGain_ * 1.4f;
                    impPos_ += impPitch_;
                    if (impPos_ >= ic.pcm.size() - 1) impPos_ = -1;
                }
            }

            // Rain: a hiss outside, drumming on the roof inside.
            if (rain_ > 0.01f && rand1() > 1.0f - 0.004f * rain_) dropEnv_ = 1.0f;
            float drops = roofLp_.run(rand1() * dropEnv_) * (in.interior ? 1.6f : 0.5f);
            dropEnv_ *= 0.985f;
            float rainS = (rainBp_.run(rand1()) * (in.interior ? 0.12f : 0.35f) + drops) * rain_;
            float s = master_.run(eng * engineGain + sq + rb + wind + imp + rainS);
            out[i] = recEngine ? std::tanh(s * 1.15f) * 0.9f : std::tanh(s * 2.4f) * 0.85f;
            if (sqPhase_ > TAU * 1000) sqPhase_ -= TAU * 1000;
            if (vib_ > TAU * 1000) vib_ -= TAU * 1000;
        }
        decelTimer_ -= (float)(end - start) / sr;
        impCooldown_ -= (float)(end - start) / sr;
    }
}
