#pragma once
// On-screen touch controls for phones: buttons and pedals that react to
// several fingers at once, tilt steering, and a small on-screen keyboard.
// Coordinates are UI units (screen pixels divided by the UI scale).
#include <string>
#include <vector>

#include "engine/core/math.h"
#include "engine/platform/platform.h"

class Renderer;

struct TouchButton {
    float x = 0, y = 0, w = 0, h = 0;
    std::string label;
    bool held = false;     // a finger is on it now
    bool tapped = false;   // a finger landed on it this frame
    bool active = false;   // highlighted state (toggle buttons)
    bool contains(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

class TouchControls {
public:
    // Rebuild the button list every frame (layout depends on screen and state).
    void clear() { buttons_.clear(); }
    int add(float x, float y, float w, float h, const std::string& label, bool active = false);
    TouchButton& operator[](int i) { return buttons_[i]; }
    // Hit-tests the current touches against the buttons.
    void update(const InputState& in, float uiScale);
    void draw(Renderer& r, float alpha = 1.0f) const;
    // A finger that landed this frame anywhere (UI units). Returns false if none.
    bool tapAt(float& x, float& y) const;
    bool anyTouch() const { return anyTouch_; }

    // Tilt steering: -1..1 from the accelerometer (landscape, phone held like a wheel).
    float tiltSteer(const InputState& in, float dt);
    void calibrateTilt(const InputState& in);
    float tiltRange = 0.42f;  // radians of tilt for full lock (~24°)

private:
    std::vector<TouchButton> buttons_;
    std::vector<Vec2> taps_;
    bool anyTouch_ = false;
    float tiltZero_ = 0, tiltSmooth_ = 0;
};

// Simple on-screen keyboard for the nickname and IP fields.
class OnScreenKeyboard {
public:
    bool open = false;
    bool cyrillic = false, shift = false;
    // 1) add the keys to the touch controls (bottom part of a W x H UI screen)
    void layout(TouchControls& tc, float W, float H);
    // 2) after TouchControls::update: what was typed this frame
    void read(TouchControls& tc, std::string& typed, bool& backspace, bool& done);
    // Panel behind the keys with the field being edited.
    void drawPanel(Renderer& r, float W, float H, const std::string& title, const std::string& value) const;

private:
    std::vector<int> keyIds_;
    std::vector<std::string> keyText_;
    int shiftId_ = -1, langId_ = -1, spaceId_ = -1, bsId_ = -1, doneId_ = -1;
};
