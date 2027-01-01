#pragma once

// The keyboard and mouse layout of a window run (docs/keys.md): which key or mouse button works which button of the console's
// controller, the key file the player can edit (keys.ini), and the key card (the quick menu's Keys entry) made from what is in force.

#include "touch_settings.hpp"

#include <string>
#include <vector>

namespace keymap {

// What a key can do. The first 16 are the pad's buttons in the order of the controller layout in window.cpp.
enum Action {
    DpadUp, DpadDown, DpadLeft, DpadRight,
    LeftUp, LeftDown, LeftLeft, LeftRight,      // left stick, pushed all the way
    RightUp, RightDown, RightLeft, RightRight,  // right stick, pushed all the way
    Cross, Circle, Square, Triangle,
    L1, R1, L2, R2, L3, R3,
    Start, Select,
    Roll,  // while held, the direction keys of the left stick push the right stick as well (God of War's evade roll)
    Rage,  // L3 and R3 pressed together, which one key can do and two keys can hardly
    Help,  // a key for the key card (none by default; the quick menu's Keys entry shows it)
    Menu,  // another key for the quick menu (none by default; F1 always opens it), host/quickmenu.cpp
    ActionCount
};

// An input is a number: a keyboard scancode (SDL's, below 512: the key by its place on the keyboard), or one of these.
constexpr int kMouseLeft = 1000, kMouseMiddle = 1001, kMouseRight = 1002, kMouseX1 = 1003, kMouseX2 = 1004;
constexpr int kWheelUp = 1010, kWheelDown = 1011;

// The controller's buttons on Android, one line each in keys.ini ("pad_cross = a"). A button is named by its place on an Xbox pad,
// which is how SDL reports every pad: a is the bottom one, b the right, x the left, y the top, whatever is printed on them. The first
// choice is the same place on both, so the n-th PS2 button starts on the n-th name.
constexpr int kPadMapCount = 10;
inline constexpr const char *kPadMapKey[kPadMapCount] = {"pad_cross", "pad_circle", "pad_square", "pad_triangle", "pad_l1", "pad_r1", "pad_l2", "pad_r2", "pad_l3", "pad_r3"};
inline constexpr const char *kPadMapWord[kPadMapCount] = {"a", "b", "x", "y", "lb", "rb", "lt", "rt", "ls", "rs"};

struct Config {
    std::vector<int> inputs[ActionCount];
    int mouse_stick = 0;       // 0 the mouse moves no stick, 1 it pushes the left stick, 2 the right stick
    double mouse_speed = 1.0;  // 0.1 to 10
    int mouse_invert = 0;      // 0 none, 1 left-right, 2 up-down, 3 both
    double mouse_deadzone = 0; // 0 to 0.9: how far the stick jumps out as soon as the mouse moves
    int look = -1;             // the picture look (F2) written in keys.ini, -1 when the file has no 'look' line
    int scale = 0;             // the inner resolution (1 to 4 times the console's) used at the next start, 0 when the file has no 'scale' line
    int sharp_2d = -1;         // how upscaled 2D art is filtered (0 soft, 1 sharp, 2 sharpest) at the next start, -1 when the file has no line
    std::string pace;          // the picture pace ('30', '60', 'off', ...; ps2/pace.hpp) used at the next start, "" when the file has no 'pace' line
    int vsync = -1;            // 1 on (the picture waits for the screen's refresh: no tearing), 0 off, -1 when the file has no line (off)
    int stick_deadzone = 0;    // 0 to 40 percent: a controller's stick closer to the middle than that counts as the middle (both sticks)
    int right_invert = 0;      // the controller's right stick turned round: 0 no, 1 left-right, 2 up-down, 3 both (the camera in most games)
    int button_layout = 1;     // the face buttons: 1 by position, the default (Cross on B, Circle on A, Square on Y, Triangle on X,
                               // where a PlayStation pad has them); 0 by label (Cross on A, Circle on B, Square on X, Triangle on Y)
                               // (Cross on the bottom button B, Circle on A, Square on Y, Triangle on X). The button prompts follow it.
    // The Android touch pad (read on Android only; the quick menu's Controller page writes them there, class A like the
    // dead zone: live in this struct and in keys.ini at once). On other platforms the lines are parsed and ignored.
    int touch_on = 1;          // 'touch': 1 the on-screen pad is shown unless a controller is connected, 2 always, 0 never (its menu button still is)
    int touch_right = 0;       // 'touch_right': what the screen's right side does: 0 swipe (a drag there works the right
                               // stick), 1 a right stick drawn on the screen, 2 nothing
    int touch_opacity = 80;    // 'touch_opacity': how solid the pad is drawn, 25 to 100 percent
    int pad_map[kPadMapCount];  // 'pad_cross' ...: which button of a controller works each of the PS2 pad's (Android only; kPadMapKey, kPadMapWord)
    int touch_more[touch_settings::kCount];  // the rest of the pad's settings, by touch_settings::Id
    Config() {
        for (int i = 0; i < touch_settings::kCount; ++i) touch_more[i] = touch_settings::kTable[i].start;
        for (int i = 0; i < kPadMapCount; ++i) pad_map[i] = i;
    }
};

// The picture looks the F2 key goes through. The number is also the video option bits (ps2/video.hpp): bit 0 smooth edges, bit 1 soft, bit 2 sharp (look 4: cubic enlargement + light sharpening; look 5 = sharp + smooth edges).
constexpr int kLookCount = 6;
constexpr int kDefaultLook = 5;
const char *look_name(int look);           // "Soft + smooth edges", for the title and the key card
const char *look_word(int look);           // the word written in keys.ini
// keys.ini text with its 'look' line set to `look` (other lines untouched; the line is added at the end when missing)
std::string with_look(const std::string &file_text, int look);
// the same for the 'scale' line (the quick menu's resolution, used when the game starts the next time)
std::string with_scale(const std::string &file_text, int scale);
// the same for the 'sharp_2d' line (the quick menu's 2D art filter, used when the game starts the next time)
std::string with_sharp_2d(const std::string &file_text, int sharp);
const char *sharp_2d_word(int sharp);  // "soft", "sharp", "sharpest"
// the same for 'vsync', 'stick_deadzone' and 'right_invert' (the quick menu's controller and screen lines)
std::string with_vsync(const std::string &file_text, int vsync);
std::string with_stick_deadzone(const std::string &file_text, int percent);
std::string with_right_invert(const std::string &file_text, int invert);
const char *invert_word(int invert);  // "off", "x", "y", "both"
std::string with_button_layout(const std::string &file_text, int layout);
const char *button_layout_word(int layout);  // "labels", "positions"
// the same for the touch pad's lines (the quick menu's Controller page on Android)
std::string with_touch(const std::string &file_text, int on);  // 0 off, 1 on, 2 always
const char *touch_right_word(int mode);  // "swipe", "stick", "off"
std::string with_touch_right(const std::string &file_text, int mode);
std::string with_touch_opacity(const std::string &file_text, int percent);
std::string with_pad_map(const std::string &file_text, int which, int button);
std::string with_touch_more(const std::string &file_text, int id, int value);  // id: touch_settings::Id

const char *action_name(int action);  // the word used in keys.ini

// The quick menu's "Change keys" page (docs/keys.md): one line for every button of the controller and for roll and rage, in the order of
// keys.ini (the actions 0 to kChangeableCount - 1; help and menu are left to the file).
constexpr int kChangeableCount = Rage + 1;
const char *action_label(int action);                      // "Square", "Left stick Up", "Rage (L3 + R3)"
std::string keys_text(const Config &config, int action);   // "Left Mouse", "Space, Enter, Keypad Enter", "none"
// keys.ini text with the line of `action` set to the keys in `config` (other lines, comments included, untouched; the line is added at the end when missing)
std::string with_inputs(const std::string &file_text, int action, const std::vector<int> &inputs);
// Gives `input` (a key or mouse button) to `action`, which loses the keys it had. A button that already had `input` swaps: it gets the keys
// `action` had. Returns false and a reason in `message` when the input belongs to the program. Otherwise `message` says what happened and
// `changed` holds every action whose keys are different now (the one asked for first).
bool assign_input(Config &config, int action, int input, std::vector<int> &changed, std::string &message);
// The keys of the controller's buttons, roll and rage back to the defaults (the mouse and picture lines are not touched). `changed` as above.
void restore_default_inputs(Config &config, std::vector<int> &changed);
Config defaults();

// Reads the text of a key file on top of `config` (which starts as defaults()). Every problem becomes a line in `problems`; the
// line it is about is ignored, the rest still counts.
void parse(const std::string &text, Config &config, std::vector<std::string> &problems);

std::string input_name(int input);              // "Left Shift", "Left Mouse"
std::string default_file_text();                // keys.ini as written on the first start
std::string card_text(const Config &config);    // the lines of the key card
// the program's own keys cannot be given to the game: F1, F2, F5, F8, F9, F11
bool is_reserved(int input);

}  // namespace keymap
