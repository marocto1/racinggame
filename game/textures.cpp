#include "textures.h"

#include <algorithm>

#include "../engine/core/math.h"

namespace {

// Tileable value noise: lattice coordinates wrap at `period`.
float tileNoise(float x, float y, int period) {
    int xi = (int)std::floor(x), yi = (int)std::floor(y);
    float fx = x - xi, fy = y - yi;
    fx = fx * fx * (3 - 2 * fx);
    fy = fy * fy * (3 - 2 * fy);
    auto h = [&](int a, int b) { return hash2(((a % period) + period) % period, ((b % period) + period) % period); };
    return lerpf(lerpf(h(xi, yi), h(xi + 1, yi), fx), lerpf(h(xi, yi + 1), h(xi + 1, yi + 1), fx), fy);
}
float tileFbm(float x, float y, int period, int oct) {
    float s = 0, a = 0.5f, n = 0;
    for (int i = 0; i < oct; i++) {
        s += tileNoise(x, y, period) * a;
        n += a;
        x *= 2; y *= 2; period *= 2; a *= 0.5f;
    }
    return s / n;
}

void put(TextureImage& t, int x, int y, float r, float g, float b) {
    size_t o = ((size_t)y * t.w + x) * 4;
    t.rgba[o] = (uint8_t)clampf(r, 0, 255);
    t.rgba[o + 1] = (uint8_t)clampf(g, 0, 255);
    t.rgba[o + 2] = (uint8_t)clampf(b, 0, 255);
    t.rgba[o + 3] = 255;
}

TextureImage alloc(int w, int h) {
    TextureImage t;
    t.w = w; t.h = h;
    t.rgba.assign((size_t)w * h * 4, 255);
    return t;
}

float asphalt(int x, int y, int W, Rng& rng) {
    float n = tileFbm(x / 64.0f, y / 64.0f, W / 64, 5);
    float fine = hash2(x, y);
    float v = 70 + (n - 0.5f) * 30 + (fine - 0.5f) * 26;
    if (fine > 0.985f) v += 40;   // light aggregate
    if (fine < 0.02f) v -= 25;    // dark pits
    (void)rng;
    return v;
}

}  // namespace

TextureImage makeRoadTexture() {
    const int W = 512, H = 512;
    TextureImage t = alloc(W, H);
    Rng rng(7);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            float u = (x + 0.5f) / W;
            float v = asphalt(x, y, W, rng);
            // Darker, polished racing line in the middle of the track.
            float line = std::exp(-std::pow((u - 0.5f) / 0.18f, 2.0f));
            v -= line * 10;
            // Tyre marks.
            float marks = tileFbm(x / 16.0f, y / 128.0f, 32, 3);
            v -= std::max(0.0f, marks - 0.62f) * 60 * line;
            float r = v, g = v, b = v * 1.03f + 2;
            // White edge lines.
            bool edge = (u > 0.022f && u < 0.048f) || (u > 0.952f && u < 0.978f);
            if (edge) {
                float wear = tileFbm(x / 8.0f, y / 8.0f, 64, 3);
                float w = 210 - wear * 50;
                r = g = b = w;
            }
            put(t, x, y, r, g, b);
        }
    return t;
}

TextureImage makeAsphaltTexture() {
    const int W = 256;
    TextureImage t = alloc(W, W);
    Rng rng(9);
    for (int y = 0; y < W; y++)
        for (int x = 0; x < W; x++) {
            float v = asphalt(x, y, W, rng) + 6;
            put(t, x, y, v, v, v * 1.03f);
        }
    return t;
}

TextureImage makeGrassTexture() {
    const int W = 256;
    TextureImage t = alloc(W, W);
    for (int y = 0; y < W; y++)
        for (int x = 0; x < W; x++) {
            float n = tileFbm(x / 32.0f, y / 32.0f, W / 32, 5);
            float blade = hash2(x * 3, y);
            float dry = tileFbm(x / 64.0f + 10, y / 64.0f, W / 64, 3);
            float r = 62 + n * 34 + blade * 16 + dry * 30;
            float g = 84 + n * 42 + blade * 18 + dry * 14;
            float b = 44 + n * 18 + blade * 8 + dry * 6;
            put(t, x, y, r, g, b);
        }
    return t;
}

TextureImage makeGravelTexture() {
    const int W = 256;
    TextureImage t = alloc(W, W);
    for (int y = 0; y < W; y++)
        for (int x = 0; x < W; x++) {
            float n = tileFbm(x / 16.0f, y / 16.0f, W / 16, 4);
            float s = hash2(x, y);
            float v = 150 + (n - 0.5f) * 60 + (s - 0.5f) * 50;
            put(t, x, y, v * 1.05f, v * 0.98f, v * 0.86f);
        }
    return t;
}

TextureImage makeConcreteTexture() {
    const int W = 256;
    TextureImage t = alloc(W, W);
    for (int y = 0; y < W; y++)
        for (int x = 0; x < W; x++) {
            float n = tileFbm(x / 32.0f, y / 32.0f, W / 32, 5);
            float s = hash2(x, y);
            float v = 165 + (n - 0.5f) * 40 + (s - 0.5f) * 14;
            if (x % 128 == 0) v -= 40;  // expansion joint
            put(t, x, y, v, v, v * 0.98f);
        }
    return t;
}
