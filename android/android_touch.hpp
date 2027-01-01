#pragma once

// The Android touch pad's native half (work item 3): the seam between the app's
// Java pad (android/java/org/cttrnx/test/: PadModel, TouchPadView) and the
// host's pad path, in the shape the sibling ports settled on (SPM's
// android_bridge.cpp is the model): the Java side owns the fingers and the
// drawing, this side owns the state the game reads and the settings values,
// and the two meet through a handful of JNI calls on CttrActivity.
//
// The state is in the pad's own terms. Buttons are host/window.cpp's PS2
// Button mask bits (kSelect..kSquare): the pad's glyphs ARE the PS2 buttons,
// so the mask the Java model builds is the mask poll_port() merges, with no
// second translation and no layout swap (the button_layout row governs the
// physical pads and the game's prompts; a labelled on-screen button is the
// button it labels). The sticks are -1..1, y down. The swipe channel is how far the
// camera's fingers have travelled since the start, kept apart from the drawn right stick so the Touch camera row can choose
// between them (and Off) without either side knowing about the other; host/swipe_turn.hpp turns the camera by that travel. A total,
// not a step: however seldom the window thread looks, nothing the finger did is lost.
//
// JNI posts state and flags from the app's threads; everything that touches
// the game or the menu is consumed by the window thread in window.cpp's
// poll(), the thread that already owns both.

#include <cstdint>

#include "../host/touch_settings.hpp"

namespace android_touch {

// What the Java pad holds now.
struct State {
    std::uint32_t buttons = 0;   // window.cpp's Button mask (host/window.cpp)
    float lx = 0, ly = 0;        // the left stick
    float rx = 0, ry = 0;        // the drawn right stick (Touch camera: Stick)
    double sx = 0, sy = 0;       // all the travel of the swipe fingers so far, in screen heights (Touch camera: Swipe)
    bool swipe_held = false;     // a swipe drag is down now
    float tilt = 0;              // the phone turned like a wheel, -1 (left) to 1 (right); 0 while Tilt to steer is off
};

State snapshot();

// The menu flags, each consumed exactly once by the window thread.
bool take_menu_button();             // the pad's MENU button: toggle the quick menu
bool take_menu_back();               // the app's Back while the menu is open: one page back, else close

// The finger on the menu while it is open, one event a call and in order: the pad stands aside then, and the first finger down is
// the menu's until it lifts. False when there is none.
struct Pointer {
    enum Phase : int { kDown = 0, kMove = 1, kUp = 2, kCancel = 3 };
    int phase = kCancel;
    float x = 0, y = 0;   // fractions of the window
    double seconds = 0;   // when the finger did it, not when it was taken: a flick's speed is made from it
};
bool take_menu_pointer(Pointer &out);

// Whether the quick menu is open, kept by window.cpp's open_menu/close_menu
// so the app can show the pad's menu face (and route Back) while it is up.
void set_menu_open(bool open);
bool menu_open();

// The settings the native side owns (keys.ini, through window.cpp's g_keys).
// window.cpp publishes them at load and whenever a touch row changes; the
// publish bumps the revision when a value actually moved, and the app polls
// by revision (SPM's nativeTouchSettings shape). The controller flag is not
// a setting: it is whether a real controller is on the first port right
// now, published as it comes and goes, so the app can put the pad's
// controls away while one is in use (its menu button stays). `more` is the
// rest of the pad's settings, touch_settings::kCount of them.
void publish_settings(bool on, int right_mode, int opacity, bool controller, const int *more);
unsigned settings_revision();

// What the menu asks the app to do, picked up by the app's poll (SPM's
// nativeTakeRequest shape). One at a time.
enum Request : int { kNoRequest = 0, kEditLayout = 1, kEditArea = 2, kShareLogs = 3, kSaveOut = 4, kSaveIn = 5, kResetLayout = 6, kRestart = 7, kShareRecordings = 8 };
void ask(int request);
int take_request();

// The game's vibration on the phone itself, for a player on the touch pad:
// 0 to 255 for `ms`, 0 stops it. Window thread only (it calls the app).
void phone_rumble(int strength, int ms);

}  // namespace android_touch
