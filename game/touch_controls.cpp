#include "touch_controls.h"

#include <cmath>

#include "engine/render/renderer.h"

int TouchControls::add(float x, float y, float w, float h, const std::string& label, bool active) {
    TouchButton b;
    b.x = x; b.y = y; b.w = w; b.h = h;
    b.label = label;
    b.active = active;
    buttons_.push_back(b);
    return (int)buttons_.size() - 1;
}

void TouchControls::update(const InputState& in, float s) {
    taps_.clear();
    anyTouch_ = false;
    for (const Touch& t : in.touches) {
        if (t.id < 0) continue;
        float x = t.x / s, y = t.y / s;
        if (t.began) taps_.push_back({x, y});
        if (t.down) anyTouch_ = true;
        for (TouchButton& b : buttons_) {
            if (!b.contains(x, y)) continue;
            if (t.down) b.held = true;
            if (t.began) b.tapped = true;
        }
    }
}

bool TouchControls::tapAt(float& x, float& y) const {
    if (taps_.empty()) return false;
    x = taps_[0].x;
    y = taps_[0].y;
    return true;
}

void TouchControls::draw(Renderer& r, float alpha) const {
    for (const TouchButton& b : buttons_) {
        float a = (b.held ? 0.55f : 0.28f) * alpha;
        Vec4 fill = b.active ? Vec4{1.0f, 0.78f, 0.25f, a} : Vec4{0.08f, 0.08f, 0.1f, a};
        r.drawRect(b.x, b.y, b.w, b.h, fill);
        Vec4 edge{1, 1, 1, 0.35f * alpha};
        r.drawRect(b.x, b.y, b.w, 2, edge);
        r.drawRect(b.x, b.y + b.h - 2, b.w, 2, edge);
        r.drawRect(b.x, b.y, 2, b.h, edge);
        r.drawRect(b.x + b.w - 2, b.y, 2, b.h, edge);
        if (b.label.empty()) continue;
        float scale = b.h > 120 ? 1.3f : (b.h > 70 ? 1.0f : 0.85f);
        float tw = r.textWidth(b.label.c_str(), scale);
        while (tw > b.w - 12 && scale > 0.5f) { scale -= 0.05f; tw = r.textWidth(b.label.c_str(), scale); }
        float th = 22.0f * scale;
        r.drawText(b.x + (b.w - tw) * 0.5f, b.y + (b.h - th) * 0.5f - 2 * scale, b.label.c_str(), scale, {1, 1, 1, 0.92f * alpha});
    }
}

static float rollAngle(const InputState& in) {
    // Gravity reaction in screen axes: (0, +g) when the phone is level.
    return std::atan2(-in.accel.x, std::max(1.0f, in.accel.y + 0.0f * in.accel.z));
}

void TouchControls::calibrateTilt(const InputState& in) {
    if (!in.hasAccel) return;
    tiltZero_ = rollAngle(in);
    tiltSmooth_ = 0;
}

float TouchControls::tiltSteer(const InputState& in, float dt) {
    if (!in.hasAccel) return 0;
    float a = wrapAngle(rollAngle(in) - tiltZero_);
    float v = a / tiltRange;
    const float dead = 0.04f;
    v = std::fabs(v) < dead ? 0.0f : (v - std::copysign(dead, v)) / (1.0f - dead);
    v = clampf(v, -1, 1);
    tiltSmooth_ += (v - tiltSmooth_) * expApproach(18.0f, dt);
    return tiltSmooth_;
}

// ---------------------------------------------------------------- keyboard

static std::vector<std::string> splitUtf8(const char* s) {
    std::vector<std::string> out;
    for (const unsigned char* p = (const unsigned char*)s; *p;) {
        int n = *p >= 0xF0 ? 4 : (*p >= 0xE0 ? 3 : (*p >= 0xC0 ? 2 : 1));
        out.emplace_back((const char*)p, n);
        p += n;
    }
    return out;
}

static std::string upperUtf8(const std::string& c) {
    if (c.size() == 1 && c[0] >= 'a' && c[0] <= 'z') return std::string(1, (char)(c[0] - 32));
    // Cyrillic а..п = D0 B0..BF -> D0 90..9F; р..я = D1 80..8F -> D0 A0..AF; ё = D1 91 -> D0 81
    if (c.size() == 2) {
        unsigned char a = c[0], b = c[1];
        if (a == 0xD0 && b >= 0xB0 && b <= 0xBF) return std::string{(char)0xD0, (char)(b - 0x20)};
        if (a == 0xD1 && b >= 0x80 && b <= 0x8F) return std::string{(char)0xD0, (char)(b + 0x20)};
        if (a == 0xD1 && b == 0x91) return std::string{(char)0xD0, (char)0x81};
    }
    return c;
}

void OnScreenKeyboard::layout(TouchControls& tc, float W, float H) {
    keyIds_.clear();
    keyText_.clear();
    const char* rowsLat[] = {"1234567890", "qwertyuiop", "asdfghjkl:", "zxcvbnm.-_"};
    const char* rowsCyr[] = {"1234567890", "йцукенгшщзх", "фывапролджэ", "ячсмитьбюё."};
    const char** rows = cyrillic ? rowsCyr : rowsLat;
    float top = H * 0.42f, kh = (H - top - 16) / 5.0f;
    for (int r = 0; r < 4; r++) {
        std::vector<std::string> keys = splitUtf8(rows[r]);
        float kw = std::min(W / 12.0f, (W - 40) / (float)keys.size());
        float x0 = (W - kw * keys.size()) * 0.5f;
        for (size_t k = 0; k < keys.size(); k++) {
            std::string label = shift ? upperUtf8(keys[k]) : keys[k];
            keyIds_.push_back(tc.add(x0 + k * kw + 3, top + r * kh + 3, kw - 6, kh - 6, label));
            keyText_.push_back(label);
        }
    }
    float y = top + 4 * kh + 3, bh = kh - 6;
    shiftId_ = tc.add(W * 0.05f, y, W * 0.12f, bh, "Aa", shift);
    langId_ = tc.add(W * 0.18f, y, W * 0.12f, bh, cyrillic ? "ENG" : "РУС");
    spaceId_ = tc.add(W * 0.31f, y, W * 0.30f, bh, "пробел");
    bsId_ = tc.add(W * 0.62f, y, W * 0.15f, bh, "стереть");
    doneId_ = tc.add(W * 0.78f, y, W * 0.17f, bh, "Готово", true);
}

void OnScreenKeyboard::read(TouchControls& tc, std::string& typed, bool& backspace, bool& done) {
    typed.clear();
    backspace = done = false;
    if (keyIds_.empty()) return;
    for (size_t k = 0; k < keyIds_.size(); k++)
        if (tc[keyIds_[k]].tapped) { typed += keyText_[k]; shift = false; }
    if (tc[spaceId_].tapped) typed += " ";
    if (tc[shiftId_].tapped) shift = !shift;
    if (tc[langId_].tapped) cyrillic = !cyrillic;
    if (tc[bsId_].tapped) backspace = true;
    if (tc[doneId_].tapped) done = true;
}

void OnScreenKeyboard::drawPanel(Renderer& r, float W, float H, const std::string& title, const std::string& value) const {
    float top = H * 0.42f;
    r.drawRect(0, 0, W, top - 110, {0, 0, 0, 0.55f});
    r.drawRect(0, top - 110, W, H - top + 110, {0.02f, 0.02f, 0.03f, 1.0f});
    r.drawText(40, top - 100, title.c_str(), 0.9f, {1.0f, 0.78f, 0.25f, 1});
    r.drawRect(36, top - 66, W - 72, 52, {1, 1, 1, 0.12f});
    r.drawText(50, top - 56, (value + "_").c_str(), 1.2f, {1, 1, 1, 1});
}
