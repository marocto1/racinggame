// Offline check of the car audio: loads the recorded clips from assets/sounds, plays a scripted
// run (idle, full-throttle pull to the limiter, lift-off, a skid, a wall hit) and checks the mix
// stays finite, below clipping and audible, and that the engine pitch follows rpm.
// Writes the run to the WAV given as the first argument (optional), to listen to.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "../game/car_sound.h"

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL: " __VA_ARGS__); printf("\n"); failures++; } } while (0)

static bool loadFile(const char* path, std::vector<uint8_t>& out) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    out.resize(n > 0 ? n : 0);
    bool ok = fread(out.data(), 1, out.size(), f) == out.size();
    fclose(f);
    return ok;
}

// Zero-crossing rate of a low-passed signal: a rough pitch measure.
static float zcr(const std::vector<float>& x, size_t a, size_t b, int sr) {
    float lp = 0, prev = 0;
    int crossings = 0;
    for (size_t i = a; i < b; i++) {
        lp += (x[i] - lp) * 0.08f;
        if ((lp >= 0) != (prev >= 0)) crossings++;
        prev = lp;
    }
    return crossings * 0.5f * sr / float(b - a);
}

int main(int argc, char** argv) {
    const int sr = 44100;
    CarSound snd;
    const char* files[3] = {"assets/sounds/engine.wav", "assets/sounds/skid.wav", "assets/sounds/impact.wav"};
    for (int i = 0; i < 3; i++) {
        std::vector<uint8_t> bytes;
        SoundClip c;
        bool ok = loadFile(files[i], bytes) && decodeWav(bytes.data(), bytes.size(), c);
        CHECK(ok, "cannot load %s", files[i]);
        if (!ok) continue;
        if (i < 2) makeLoop(c, 4096);
        printf("%s: %.2f s, %d Hz\n", files[i], c.pcm.size() / float(c.rate), c.rate);
        snd.setClip(i, c, i == 0 ? 1800.0f : 0.0f);
    }

    const float T = 12.0f;
    std::vector<float> out((size_t)(T * sr));
    const int block = 735;  // 60 fps
    float rpm = 900;
    std::vector<float> rpmAt(out.size());
    for (size_t s = 0; s < out.size(); s += block) {
        float t = s / float(sr);
        CarSoundInput in;
        in.throttle = (t > 1.5f && t < 6.0f) ? 1.0f : 0.0f;
        float target = in.throttle > 0 ? 7600.0f : 900.0f;
        rpm += (target - rpm) * (in.throttle > 0 ? 0.012f : 0.03f);
        in.rpm = rpm;
        in.speed = std::min(40.0f, t * 5.0f);
        in.squeal = (t > 7.0f && t < 9.0f) ? 0.9f : 0.0f;
        in.impact = (t > 10.0f && t < 10.02f) ? 8.0f : 0.0f;
        int n = (int)std::min<size_t>(block, out.size() - s);
        snd.generate(&out[s], n, sr, in);
        for (int i = 0; i < n; i++) rpmAt[s + i] = rpm;
    }
    float peak = 0, rms = 0;
    bool finite = true;
    for (float v : out) { peak = std::max(peak, std::fabs(v)); rms += v * v; finite = finite && std::isfinite(v); }
    rms = std::sqrt(rms / out.size());
    float pIdle = zcr(out, (size_t)(0.3f * sr), (size_t)(1.3f * sr), sr);
    float pHigh = zcr(out, (size_t)(4.8f * sr), (size_t)(5.8f * sr), sr);
    printf("mix: peak %.2f, rms %.3f; engine pitch idle %.0f Hz (%.0f rpm), pull %.0f Hz (%.0f rpm)\n", peak, rms, pIdle,
           rpmAt[(size_t)(0.8f * sr)], pHigh, rpmAt[(size_t)(5.3f * sr)]);
    CHECK(finite, "NaN in the mix");
    CHECK(peak < 1.0f && rms > 0.03f, "mix level off (peak %.2f, rms %.3f)", peak, rms);
    CHECK(pHigh > pIdle * 1.8f, "engine pitch does not follow rpm");

    if (argc > 1) {
        FILE* f = fopen(argv[1], "wb");
        if (f) {
            unsigned data = (unsigned)out.size() * 2, riff = 36 + data, fmtLen = 16, byteRate = sr * 2;
            unsigned short pcm = 1, ch = 1, align = 2, bits = 16;
            fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&fmtLen, 4, 1, f);
            fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&sr, 4, 1, f); fwrite(&byteRate, 4, 1, f);
            fwrite(&align, 2, 1, f); fwrite(&bits, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
            for (float v : out) { short s = (short)std::lround(std::max(-1.0f, std::min(1.0f, v)) * 32767); fwrite(&s, 2, 1, f); }
            fclose(f);
            printf("wrote %s\n", argv[1]);
        }
    }
    printf(failures ? "FAILED (%d failures)\n" : "ALL OK\n", failures);
    return failures ? 1 : 0;
}
