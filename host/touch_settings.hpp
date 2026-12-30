#pragma once

// The Android touch pad's settings beyond the first three (touch, touch_right and touch_opacity have lines of their own in
// keymap.hpp): one table that keys.ini, the quick menu, the seam (android/android_touch.cpp) and the app all go by, so a setting is
// added in one place here and one in TouchSettings.java. scripts/test-android-touch.sh fails when the two differ.

namespace touch_settings {

enum Id : int { kSize, kSwap, kPress, kStick, kStickSize, kFollow, kHide, kSwipeSpeed, kTilt, kCount };

struct Setting {
    const char *key;      // the keys.ini line (letters only where the reader looks it up: "touch_size" is "touchsize")
    int start;            // the value until the player picks one
    int steps;            // how many values there are
    const char *word[4];  // what the line says for each
    const char *en[4];    // what the menu says
    const char *es[4];
};

inline constexpr Setting kTable[kCount] = {
    {"touch_size", 1, 4, {"small", "normal", "large", "largest"}, {"Small", "Normal", "Large", "Largest"}, {"Pequeño", "Normal", "Grande", "Muy grande"}},
    {"touch_swap", 0, 2, {"off", "on"}, {"Off", "On"}, {"No", "Sí"}},
    {"touch_press", 1, 2, {"off", "on"}, {"Off", "On"}, {"No", "Sí"}},
    {"touch_stick", 0, 2, {"floating", "fixed"}, {"Floating", "Fixed"}, {"Flotante", "Fijo"}},
    {"touch_stick_size", 1, 4, {"small", "normal", "large", "largest"}, {"Small", "Normal", "Large", "Largest"}, {"Pequeño", "Normal", "Grande", "Muy grande"}},
    {"touch_follow", 1, 2, {"off", "on"}, {"Off", "On"}, {"No", "Sí"}},
    {"touch_hide", 0, 2, {"off", "on"}, {"Off", "On"}, {"No", "Sí"}},
    {"touch_swipe_speed", 1, 4, {"slow", "normal", "fast", "fastest"}, {"Slow", "Normal", "Fast", "Fastest"}, {"Lento", "Normal", "Rápido", "Muy rápido"}},
    {"touch_tilt", 0, 4, {"off", "gentle", "normal", "quick"}, {"Off", "Gentle", "Normal", "Quick"}, {"No", "Suave", "Normal", "Rápido"}},
};

inline constexpr int clamped(int id, int value) { return value < 0 || value >= kTable[id].steps ? kTable[id].start : value; }

}  // namespace touch_settings
