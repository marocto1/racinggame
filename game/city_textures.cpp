// Procedural textures for the night city: streets, pavements, building facades,
// shop fronts, neon signs and billboards. All generated at start-up, no files.
// Facades, shop fronts, signs and billboards are drawn with texture mode 3, so the
// bright parts of the picture (lit windows, neon tubes, lit adverts) glow.
#include <algorithm>
#include <cstring>

#include "../engine/core/math.h"
#include "../engine/render/font_data.h"
#include "textures.h"

namespace {

float tNoise(float x, float y, int period) {
    int xi = (int)std::floor(x), yi = (int)std::floor(y);
    float fx = x - xi, fy = y - yi;
    fx = fx * fx * (3 - 2 * fx);
    fy = fy * fy * (3 - 2 * fy);
    auto h = [&](int a, int b) { return hash2(((a % period) + period) % period, ((b % period) + period) % period); };
    return lerpf(lerpf(h(xi, yi), h(xi + 1, yi), fx), lerpf(h(xi, yi + 1), h(xi + 1, yi + 1), fx), fy);
}
float tFbm(float x, float y, int period, int oct) {
    float s = 0, a = 0.5f, n = 0;
    for (int i = 0; i < oct; i++) {
        s += tNoise(x, y, period) * a;
        n += a;
        x *= 2; y *= 2; period *= 2; a *= 0.5f;
    }
    return s / n;
}

TextureImage alloc(int w, int h) {
    TextureImage t;
    t.w = w; t.h = h;
    t.rgba.assign((size_t)w * h * 4, 255);
    return t;
}
void put(TextureImage& t, int x, int y, float r, float g, float b) {
    size_t o = ((size_t)y * t.w + x) * 4;
    t.rgba[o] = (uint8_t)clampf(r, 0, 255);
    t.rgba[o + 1] = (uint8_t)clampf(g, 0, 255);
    t.rgba[o + 2] = (uint8_t)clampf(b, 0, 255);
    t.rgba[o + 3] = 255;
}
void putv(TextureImage& t, int x, int y, Vec3 c) { put(t, x, y, c.x * 255, c.y * 255, c.z * 255); }

float asphaltV(int x, int y, int W, float scale) {
    float n = tFbm(x / (64.0f * scale), y / (64.0f * scale), std::max(1, (int)(W / (64 * scale))), 5);
    float fine = hash2(x, y);
    float v = 58 + (n - 0.5f) * 26 + (fine - 0.5f) * 22;
    if (fine > 0.985f) v += 34;
    if (fine < 0.02f) v -= 20;
    return v;
}

// ------------------------------------------------------------------ font
int glyphIndex(uint32_t cp) {
    for (int g = 0; g < FONT_GLYPHS; g++)
        if (FONT_CODEPOINTS[g] == cp) return g;
    return -1;
}
std::vector<uint32_t> decodeUtf8(const char* s) {
    std::vector<uint32_t> out;
    const unsigned char* p = (const unsigned char*)s;
    while (*p) {
        uint32_t cp = *p++;
        if (cp >= 0xC0) {
            int extra = cp >= 0xF0 ? 3 : (cp >= 0xE0 ? 2 : 1);
            cp &= (0x3F >> extra);
            for (int k = 0; k < extra && *p; k++) cp = (cp << 6) | (*p++ & 0x3F);
        }
        out.push_back(cp);
    }
    return out;
}
// Bilinear sample of the glyph mask (0..1) at font-pixel coordinates inside a cell.
float glyphSample(int g, float fx, float fy) {
    if (g < 0) return 0;
    int gx = (g % FONT_COLS) * FONT_CELL_W, gy = (g / FONT_COLS) * FONT_CELL_H;
    auto px = [&](int x, int y) -> float {
        if (x < 0 || y < 0 || x >= FONT_CELL_W || y >= FONT_CELL_H) return 0;
        return FONT_PIXELS[(gy + y) * FONT_TEX_W + gx + x] / 255.0f;
    };
    fx -= 0.5f; fy -= 0.5f;
    int x0 = (int)std::floor(fx), y0 = (int)std::floor(fy);
    float tx = fx - x0, ty = fy - y0;
    return lerpf(lerpf(px(x0, y0), px(x0 + 1, y0), tx), lerpf(px(x0, y0 + 1), px(x0 + 1, y0 + 1), tx), ty);
}
// Renders a text mask into a w x h float buffer, centred, as large as fits.
std::vector<float> textMask(const char* text, int w, int h, float fill = 0.78f) {
    std::vector<float> m((size_t)w * h, 0.0f);
    std::vector<uint32_t> cps = decodeUtf8(text);
    if (cps.empty()) return m;
    float tw = (float)cps.size() * FONT_CELL_W, th = (float)FONT_CELL_H;
    float s = std::min(w * fill / tw, h * fill / th);
    float ox = (w - tw * s) * 0.5f, oy = (h - th * s) * 0.5f;
    std::vector<int> gl;
    for (uint32_t c : cps) gl.push_back(glyphIndex(c));
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float fx = (x + 0.5f - ox) / s, fy = (y + 0.5f - oy) / s;
            if (fx < 0 || fy < 0 || fx >= tw || fy >= th) continue;
            int ci = (int)(fx / FONT_CELL_W);
            m[(size_t)y * w + x] = glyphSample(gl[ci], fx - ci * FONT_CELL_W, fy);
        }
    return m;
}
std::vector<float> boxBlur(const std::vector<float>& src, int w, int h, int r) {
    std::vector<float> tmp(src.size()), out(src.size());
    for (int y = 0; y < h; y++) {
        float acc = 0;
        for (int x = -r; x <= r; x++) acc += src[(size_t)y * w + std::clamp(x, 0, w - 1)];
        for (int x = 0; x < w; x++) {
            tmp[(size_t)y * w + x] = acc / (2 * r + 1);
            acc += src[(size_t)y * w + std::min(x + r + 1, w - 1)] - src[(size_t)y * w + std::max(x - r, 0)];
        }
    }
    for (int x = 0; x < w; x++) {
        float acc = 0;
        for (int y = -r; y <= r; y++) acc += tmp[(size_t)std::clamp(y, 0, h - 1) * w + x];
        for (int y = 0; y < h; y++) {
            out[(size_t)y * w + x] = acc / (2 * r + 1);
            acc += tmp[(size_t)std::min(y + r + 1, h - 1) * w + x] - tmp[(size_t)std::max(y - r, 0) * w + x];
        }
    }
    return out;
}

}  // namespace

// ------------------------------------------------------------------ street
// 16 m wide, 16 m long tile: u across (edge lines, dashed lane lines at 1/4 and
// 3/4, double yellow line in the middle), v along the street.
TextureImage makeStreetTexture() {
    const int W = 512, H = 512;  // 32 px per metre
    TextureImage t = alloc(W, H);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            float u = (x + 0.5f) / W, vm = (y + 0.5f) / H * 16.0f;
            float v = asphaltV(x, y, W, 1.0f);
            // patches of newer asphalt, cracks, oil in the middle of the lanes
            float patch = tFbm(x / 96.0f, y / 96.0f, 5, 3);
            if (patch > 0.62f) v -= 9;
            float crack = std::fabs(tFbm(x / 40.0f + 3, y / 40.0f, 12, 4) - 0.5f);
            if (crack < 0.012f) v -= 22;
            for (float lane : {0.125f, 0.375f, 0.625f, 0.875f}) {
                float d = std::fabs(u - lane);
                if (d < 0.03f) v -= (1.0f - d / 0.03f) * 7 * tFbm(x / 8.0f, y / 64.0f, 64, 2);
            }
            float r = v, g = v, b = v * 1.04f + 2;
            float wear = tFbm(x / 6.0f, y / 6.0f, 85, 3);
            auto paint = [&](float pr, float pg, float pb) {
                float k = 0.55f + 0.45f * smoothstepf(0.25f, 0.6f, wear);
                r = lerpf(r, pr, k); g = lerpf(g, pg, k); b = lerpf(b, pb, k);
            };
            if ((u > 0.03f && u < 0.042f) || (u > 0.958f && u < 0.97f)) paint(205, 205, 200);
            bool dash = std::fmod(vm, 8.0f) < 3.0f;
            if (dash && ((u > 0.245f && u < 0.255f) || (u > 0.745f && u < 0.755f))) paint(200, 200, 195);
            if ((u > 0.488f && u < 0.496f) || (u > 0.504f && u < 0.512f)) paint(200, 160, 40);
            put(t, x, y, r, g, b);
        }
    return t;
}

// Concrete paving slabs, 4 m tile, with dark joints and stains.
TextureImage makeSidewalkTexture() {
    const int W = 256;
    TextureImage t = alloc(W, W);
    for (int y = 0; y < W; y++)
        for (int x = 0; x < W; x++) {
            float n = tFbm(x / 32.0f, y / 32.0f, 8, 4);
            float s = hash2(x * 7, y * 3);
            int sx = x / 64, sy = y / 64;
            float slab = hash2(sx + 11, sy + 5) * 14;
            float v = 112 + (n - 0.5f) * 30 + (s - 0.5f) * 14 + slab;
            if (x % 64 < 2 || y % 64 < 2) v -= 38;
            float stain = tFbm(x / 20.0f + 5, y / 20.0f, 13, 3);
            if (stain > 0.66f) v -= 18;
            put(t, x, y, v, v * 0.99f, v * 0.97f);
        }
    return t;
}

// Flat roof: dark bitumen with gravel.
TextureImage makeRoofTexture() {
    const int W = 256;
    TextureImage t = alloc(W, W);
    for (int y = 0; y < W; y++)
        for (int x = 0; x < W; x++) {
            float n = tFbm(x / 24.0f, y / 24.0f, 11, 4);
            float s = hash2(x, y);
            float v = 46 + (n - 0.5f) * 24 + (s - 0.5f) * 22;
            put(t, x, y, v, v, v * 1.02f);
        }
    return t;
}

// ------------------------------------------------------------------ facades
// 8 window columns x 8 floors (3 m x 3.5 m each, 24 x 28 m per tile).
// style 0: glass office tower, 1: concrete apartments, 2: brick, 3: dark panels
// with vertical light strips.
TextureImage makeFacadeTexture(int style, uint32_t seed) {
    const int W = 512, H = 512, CW = 64, CH = 64;
    TextureImage t = alloc(W, H);
    Rng rng(seed * 7919u + 13u);
    // lit state and light colour per window
    struct Win { bool lit; Vec3 col; float blind; int kind; };
    Win win[8][8];
    for (int fy = 0; fy < 8; fy++)
        for (int fx = 0; fx < 8; fx++) {
            Win& w = win[fy][fx];
            float litP = style == 0 ? 0.34f : (style == 3 ? 0.24f : 0.3f);
            w.lit = rng.f() < litP;
            float k = rng.f();
            if (k < 0.5f) w.col = {1.0f, 0.78f, 0.45f};        // warm bulbs
            else if (k < 0.78f) w.col = {0.95f, 0.92f, 0.82f}; // neutral
            else if (k < 0.92f) w.col = {0.72f, 0.86f, 1.0f};  // cool office / TV
            else w.col = {1.0f, 0.55f, 0.35f};                 // orange lamp
            if (style == 0 && rng.f() < 0.6f) w.col = {0.86f, 0.93f, 1.0f};
            w.blind = rng.f();
            w.kind = (int)(rng.f() * 3);
        }
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            int fx = x / CW, fy = y / CH;
            float lx = (x % CW + 0.5f) / CW, ly = (y % CH + 0.5f) / CH;  // 0..1 inside the cell, ly down
            const Win& w = win[fy][fx];
            float n = tFbm(x / 32.0f, y / 32.0f, 16, 4);
            float grit = hash2(x * 3 + 1, y * 5 + 2);
            Vec3 wall, frame;
            float wx0, wx1, wy0, wy1;  // window rectangle inside the cell
            switch (style) {
            case 0:
                wall = Vec3{0.10f, 0.12f, 0.15f} * (0.85f + n * 0.3f);
                frame = {0.16f, 0.17f, 0.19f};
                wx0 = 0.04f; wx1 = 0.96f; wy0 = 0.08f; wy1 = 0.78f;
                break;
            case 1:
                wall = Vec3{0.34f, 0.32f, 0.30f} * (0.8f + n * 0.35f) + Vec3{grit, grit, grit} * 0.03f;
                frame = {0.22f, 0.21f, 0.2f};
                wx0 = 0.2f; wx1 = 0.8f; wy0 = 0.22f; wy1 = 0.78f;
                break;
            case 2: {
                float row = std::floor(y / 6.0f);
                float bx = std::fmod(x + (std::fmod(row, 2.0f) ? 6.0f : 0.0f), 12.0f);
                bool mortar = (y % 6 == 0) || bx < 1.0f;
                float b = hash2((int)((x + (std::fmod(row, 2.0f) ? 6 : 0)) / 12), (int)row);
                wall = mortar ? Vec3{0.28f, 0.26f, 0.24f} : Vec3{0.36f + b * 0.1f, 0.16f + b * 0.04f, 0.11f} * (0.8f + n * 0.3f);
                frame = {0.3f, 0.29f, 0.27f};
                wx0 = 0.24f; wx1 = 0.76f; wy0 = 0.2f; wy1 = 0.8f;
                break;
            }
            default:
                wall = Vec3{0.07f, 0.07f, 0.08f} * (0.9f + n * 0.25f);
                frame = {0.12f, 0.12f, 0.13f};
                wx0 = 0.12f; wx1 = 0.88f; wy0 = 0.15f; wy1 = 0.85f;
                break;
            }
            Vec3 c = wall;
            bool inWin = lx > wx0 && lx < wx1 && ly > wy0 && ly < wy1;
            bool inFrame = lx > wx0 - 0.03f && lx < wx1 + 0.03f && ly > wy0 - 0.03f && ly < wy1 + 0.03f;
            if (inFrame && !inWin) c = frame;
            if (style == 1 && ly > 0.8f && ly < 0.9f && lx > 0.12f && lx < 0.88f) c = Vec3{0.25f, 0.24f, 0.23f};  // balcony slab
            if (inWin) {
                float gx = (lx - wx0) / (wx1 - wx0), gy = (ly - wy0) / (wy1 - wy0);
                if (w.lit) {
                    // interior: brighter at the top, a blind or curtain, a silhouette now and then
                    Vec3 l = w.col * (0.78f + 0.22f * (1.0f - gy));
                    if (w.kind == 1 && gy < w.blind * 0.6f) l = l * (0.55f + 0.1f * std::sin(gy * 90.0f));
                    if (w.kind == 2 && gx > 0.15f && gx < 0.35f && gy > 0.45f) l = l * 0.35f;
                    if (style == 0 && std::fmod(gx * 4.0f, 1.0f) < 0.04f) l = l * 0.5f;  // mullions
                    c = l;
                } else {
                    // dark glass reflecting the sky glow
                    float refl = 0.05f + 0.06f * (1.0f - gy) + n * 0.03f;
                    c = Vec3{refl * 0.8f, refl * 0.9f, refl * 1.2f};
                    if (style == 0 && std::fmod(gx * 4.0f, 1.0f) < 0.04f) c = frame;
                }
            }
            if (style == 3 && (lx < 0.04f) && fx % 2 == 0) c = Vec3{0.5f, 0.85f, 1.0f};  // LED strip
            if (style == 0 && ly > 0.86f) c = Vec3{0.07f, 0.08f, 0.1f};                    // spandrel
            putv(t, x, y, c);
        }
    return t;
}

// 16 m x 4.5 m of shop fronts: lit glass, frames, a door, sometimes a closed shutter.
TextureImage makeStorefrontTexture() {
    const int W = 512, H = 144;
    TextureImage t = alloc(W, H);
    Rng rng(4242);
    const int SHOPS = 4;
    Vec3 tint[SHOPS];
    bool shut[SHOPS];
    for (int s = 0; s < SHOPS; s++) {
        float k = rng.f();
        tint[s] = k < 0.3f ? Vec3{1.0f, 0.86f, 0.62f} : (k < 0.6f ? Vec3{0.85f, 0.95f, 1.0f} : (k < 0.8f ? Vec3{1.0f, 0.7f, 0.85f} : Vec3{0.7f, 1.0f, 0.8f}));
        shut[s] = rng.f() < 0.12f;
    }
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            int s = x * SHOPS / W;
            float lx = (x % (W / SHOPS) + 0.5f) / (W / SHOPS), ly = (y + 0.5f) / H;
            float n = tFbm(x / 16.0f, y / 16.0f, 32, 3);
            Vec3 c = Vec3{0.12f, 0.12f, 0.13f} * (0.8f + n * 0.4f);
            bool glass = lx > 0.06f && lx < 0.94f && ly > 0.24f && ly < 0.96f;
            if (ly < 0.2f) c = Vec3{0.06f, 0.06f, 0.07f};  // fascia (signs go here)
            if (glass) {
                if (shut[s]) {
                    float rib = std::fmod(y, 6.0f) < 1.0f ? 0.6f : 1.0f;
                    c = Vec3{0.2f, 0.2f, 0.22f} * rib * (0.8f + n * 0.3f);
                } else {
                    bool door = lx > 0.42f && lx < 0.58f;
                    float shelf = (std::fmod(ly * 9.0f, 1.0f) < 0.08f && !door) ? 0.45f : 1.0f;
                    float fall = 0.75f + 0.25f * (1.0f - ly);
                    float goods = (!door && ly > 0.55f) ? 0.6f + 0.4f * hash2(x / 6, (int)(ly * 9)) : 1.0f;
                    c = tint[s] * (fall * shelf * goods * 0.85f) * (0.55f + 0.45f * tFbm(x / 24.0f, y / 24.0f, 21, 2));
                    if (std::fabs(lx - 0.42f) < 0.008f || std::fabs(lx - 0.58f) < 0.008f) c = Vec3{0.1f, 0.1f, 0.1f};
                }
            }
            putv(t, x, y, c);
        }
    return t;
}

// ------------------------------------------------------------------ signs
// 1024 x 1024 atlas: 2 columns x 8 rows of 512 x 128 cells. Neon words (glowing
// tubes on a dark box) and a few lit light boxes. All names are made up.
const int kSignCount = 16;
static const char* kSignWords[kSignCount] = {
    "NOVA",  "MOTEL", "RAMEN", "24/7",    "BAR",     "HOTEL ORION", "КАФЕ",     "АПТЕКА",
    "CLUB VELVET", "TAXI", "PARKING", "GARAGE 9", "KAIRO", "СТАРТ", "ШАУРМА", "OPEN",
};
static const Vec3 kSignColors[kSignCount] = {
    {1.0f, 0.2f, 0.55f}, {1.0f, 0.25f, 0.15f}, {1.0f, 0.55f, 0.1f}, {0.2f, 1.0f, 0.5f},  {0.25f, 0.6f, 1.0f}, {0.9f, 0.85f, 1.0f},
    {1.0f, 0.75f, 0.2f}, {0.2f, 1.0f, 0.4f},   {0.8f, 0.25f, 1.0f}, {1.0f, 0.85f, 0.1f}, {0.2f, 0.7f, 1.0f},  {1.0f, 0.3f, 0.2f},
    {0.2f, 0.95f, 1.0f}, {0.95f, 0.95f, 1.0f}, {1.0f, 0.6f, 0.15f}, {1.0f, 0.15f, 0.2f},
};
Vec3 signColor(int i) { return kSignColors[((i % kSignCount) + kSignCount) % kSignCount]; }

TextureImage makeSignAtlas() {
    const int W = 1024, H = 1024, CW = 512, CH = 128;
    TextureImage t = alloc(W, H);
    for (int i = 0; i < kSignCount; i++) {
        int cx = (i % 2) * CW, cy = (i / 2) * CH;
        bool box = (i == 3 || i == 7 || i == 9 || i == 14);  // light boxes
        std::vector<float> m = textMask(kSignWords[i], CW, CH, box ? 0.7f : 0.74f);
        std::vector<float> halo = boxBlur(m, CW, CH, 9);
        std::vector<float> halo2 = boxBlur(halo, CW, CH, 9);
        Vec3 col = kSignColors[i];
        for (int y = 0; y < CH; y++)
            for (int x = 0; x < CW; x++) {
                float a = m[(size_t)y * CW + x], h = halo[(size_t)y * CW + x], h2 = halo2[(size_t)y * CW + x];
                float edge = std::min(std::min(x, CW - 1 - x), std::min(y, CH - 1 - y)) / 6.0f;
                Vec3 c;
                if (box) {
                    // white-ish lit panel, coloured border, dark letters
                    c = lerp(Vec3{0.8f, 0.8f, 0.78f}, col, 0.45f) * (0.75f + 0.15f * (1.0f - (float)y / CH));
                    if (edge < 1.5f) c = col * 0.9f;
                    c = lerp(c, Vec3{0.05f, 0.05f, 0.06f}, saturate(a * 1.4f));
                    if (edge < 0.4f) c = {0.08f, 0.08f, 0.09f};
                } else {
                    Vec3 bg = Vec3{0.035f, 0.035f, 0.045f} * (0.8f + 0.4f * hash2(x, y + i * 131));
                    float core = smoothstepf(0.35f, 0.75f, a);
                    Vec3 tube = lerp(col, Vec3{1, 1, 1}, smoothstepf(0.7f, 1.0f, a) * 0.6f);
                    c = bg + col * (h * 0.55f + h2 * 0.35f) * 0.6f;
                    c = lerp(c, tube, core);
                    if (edge < 0.6f) c = {0.15f, 0.15f, 0.16f};  // metal frame of the sign box
                }
                putv(t, cx + x, cy + y, Vec3{saturate(c.x), saturate(c.y), saturate(c.z)});
            }
    }
    return t;
}

// 1024 x 512: four 512 x 256 adverts for rooftop billboards and big screens.
TextureImage makeBillboardTexture() {
    const int W = 1024, H = 512, CW = 512, CH = 256;
    TextureImage t = alloc(W, H);
    struct Ad { const char* top; const char* big; Vec3 a, b, text; };
    const Ad ads[4] = {
        {"ЭНЕРГИЯ НОЧИ", "KAIRO", {0.95f, 0.25f, 0.1f}, {0.25f, 0.02f, 0.12f}, {1, 0.95f, 0.85f}},
        {"ORION MOBILE", "5G", {0.05f, 0.35f, 0.95f}, {0.0f, 0.04f, 0.2f}, {0.9f, 1.0f, 1.0f}},
        {"РАДИО", "101.7 FM", {0.7f, 0.1f, 0.9f}, {0.08f, 0.0f, 0.18f}, {1.0f, 0.9f, 1.0f}},
        {"DRIVE", "VOLTA", {0.1f, 0.85f, 0.6f}, {0.0f, 0.12f, 0.1f}, {0.95f, 1.0f, 0.95f}},
    };
    for (int i = 0; i < 4; i++) {
        int ox = (i % 2) * CW, oy = (i / 2) * CH;
        std::vector<float> top = textMask(ads[i].top, CW, CH / 3, 0.7f);
        std::vector<float> big = textMask(ads[i].big, CW, CH * 2 / 3, 0.82f);
        for (int y = 0; y < CH; y++)
            for (int x = 0; x < CW; x++) {
                float u = (float)x / CW, v = (float)y / CH;
                float g = saturate(u * 0.7f + (1.0f - v) * 0.5f);
                Vec3 c = lerp(ads[i].b, ads[i].a, g * g);
                float stripe = std::fmod(u * 5.0f - v * 2.0f, 1.0f);
                if (stripe < 0.12f) c = c * 1.25f;
                float a = 0;
                if (y < CH / 3) a = top[(size_t)y * CW + x];
                else a = big[(size_t)(y - CH / 3) * CW + x];
                c = lerp(c, ads[i].text, saturate(a * 1.3f));
                float edge = std::min(std::min(x, CW - 1 - x), std::min(y, CH - 1 - y));
                if (edge < 4) c = {0.06f, 0.06f, 0.07f};
                putv(t, ox + x, oy + y, Vec3{saturate(c.x), saturate(c.y), saturate(c.z)});
            }
    }
    return t;
}
