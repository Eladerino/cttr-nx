#pragma once

// The quick menu (F1, or Select then Start / Guide on a controller): a panel drawn over the game picture in the window, while the game
// waits. This file only knows the entries, the highlight and how the panel looks; host/window.cpp opens it, holds the game, feeds it the
// keys and does what an entry asks for. The panel is a picture made here on the CPU at the window's own resolution, anti-aliased, with
// text set in the console's own system font on Switch (a desktop font on other systems, the built-in 5 x 8 pixel font when none loads).
// The window lays it over the game's picture: the deko3d or WebGPU present pass (runtime/src/gs/gpu/overlay.hpp) or the SDL renderer.
// The game itself, its saved pictures and its save states never see it.

#include "touch_settings.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace quickmenu {

// The menu's language: "es" Spanish, anything else English (PS2_MENU_LANG; the window sets it once at the start).
void set_language(const std::string &code);
bool spanish();
// English or Spanish, as set_language chose (the strings are UTF-8; the font has the accented letters of Spanish)
inline const char *tr(const char *english, const char *spanish_text) { return spanish() ? spanish_text : english; }

enum class Command {
    none, resume, save, load, look, scale, sharp_2d, fullscreen, keys, quit,
    deadzone, invert,  // controller: the sticks' dead zone, the right stick turned round
                            // (deadzone and invert are class A: live g_keys + immediate keys.ini rewrite)
    button_layout,  // controller: the face buttons by label or by position (the game's button prompts follow, at once)
    reverb, widescreen, pace, deinterlace,  // config.txt rows (game and display pages): they take effect at the next start
    renderer, mipmaps, decode,              // config.txt rows (graphics page): the same
    gpu_clock,     // graphics page (Switch): the GPU clock, applied at once and kept in config.txt (PS2_GPU_MHZ)
    gpu_stat, raster_skip, dec_stat, vu_interp, vu_check,  // config.txt rows (developer page): the same
    // cheats page (class C: session-only, default OFF, no config keys — host/cheats.hpp). The warnings row is the
    // page's only persisted row (PS2_CHEAT_WARNINGS, default on); the hold rows are live flags, the rest one-shot.
    cheat_warnings, cheat_coins_hold, cheat_coins_max, cheat_crystals, cheat_movies,
    cheat_tracks, cheat_arenas, cheat_dieoramas, cheat_vehicles, cheat_psp,  // completion (progress): one-shot + own confirmation
    session,       // the developer page's read-only line: what this run is
    change_keys,   // the main menu's entry that opens the keys page (the menu switches page by itself)
    key_edit,      // keys page: the highlighted line waits for a key (capturing() is true from now on)
    key_defaults,  // keys page: put back the default keys (asked once, like Quit)
    // rows added with the overhaul: fps_overlay and rumble are live (config.txt keeps them); prompts and audio_stretch take
    // effect at the next start; menu_language applies at once
    fps_overlay,    // PS2_FPS_OVERLAY: the frame rate in a corner of the screen while playing
    rumble,         // PS2_RUMBLE: controller vibration (default on)
    prompts,        // PS2_TEXSWAP: the Switch button prompts in the game's own menus (default on)
    audio_stretch,  // PS2_AUDIO_STRETCH: when the game slows down, its sound is stretched (default) or played with gaps
    menu_language,  // PS2_MENU_LANG: English or Spanish for this menu
    menu_style,     // PS2_MENU_STYLE: this menu's look, Standard or Signboard ("cartoon" in config.txt), applies at once
    update_check,   // info page: check for, download or apply an update (the label is the updater's state text)
    update_later,   // info page: put off an update that is ready to apply (shown only while one is)
    // the controller page's touch rows (Android only, class A like deadzone: live g_keys + immediate keys.ini
    // rewrite; android/android_touch.cpp carries the values to the app, which polls them by revision)
    touch_on,       // the on-screen pad is shown (its menu button always is)
    touch_right,    // what the screen's right side does: 0 swipe, 1 a right stick, 2 nothing
    touch_opacity,  // how solid the pad is drawn, percent
    touch_edit,     // asks the app to open the pad's layout editor (the menu closes behind it)
    touch_area,     // the same for the area the floating left stick starts in
    share_logs,     // info page (Android): the last runs' logs to the phone's share sheet
    share_recordings,  // the same page, while the speed log is on: the vector programs the library lacks, for the next one
    save_out,       // info page (Android): a copy of the memory card to a place the player picks
    save_in,        // info page (Android): a memory card file to play on with, from the next start
    // the rest of the pad's settings, in touch_settings::Id's order (host/touch_settings.hpp)
    touch_size, touch_swap, touch_press, touch_stick, touch_stick_size, touch_follow, touch_hide, touch_swipe_speed, touch_tilt,
    touch_reach, touch_dead, touch_curve, touch_shake, touch_look, touch_names, touch_race, touch_gas,
    // more of Android's own
    touch_reset,    // every row of the touch page and the pad's layout, back to how they came (asked once, like Quit)
    restart,        // the game ends and starts again, for the rows that wait for that (asked once); shown while one does
    speed_log,      // PS2_FRAME_TIMER: where each refresh's time goes, written to the log from the next start
    strong_edges, full_colours,  // PS2_STRONG_EDGES, PS2_FULL_COLOURS: how the picture looks (ps2/video.hpp); apply at once
    picture_fill,   // PS2_PICTURE_FILL: the whole picture with bars, stretched, or cut to fill the screen; applies at once
    // which button of a controller works each of the PS2 pad's, in keymap::kPadMapKey's order
    pad_cross, pad_circle, pad_square, pad_triangle, pad_l1, pad_r1, pad_l2, pad_r2, pad_l3, pad_r3,
    pad_reset,      // those ten back to how they came (asked once)
    chip_draw       // PS2_GPU_HW: the graphics chip's own rasterizer draws the shapes, as on the Switch, from the next start
};

// The row's place in touch_settings::kTable, or -1 for a row that is not one of those.
constexpr int touch_more_id(Command c) {
    const int id = static_cast<int>(c) - static_cast<int>(Command::touch_size);
    return id >= 0 && id < touch_settings::kCount ? id : -1;
}
static_assert(touch_more_id(Command::touch_tilt) == touch_settings::kTilt && touch_more_id(Command::touch_gas) == touch_settings::kGas);
// The row's place in keymap::kPadMapKey, or -1.
constexpr int pad_map_id(Command c) {
    const int id = static_cast<int>(c) - static_cast<int>(Command::pad_cross);
    return id >= 0 && id < 10 ? id : -1;
}
// The rows that ask once: the first press arms them, the second goes ahead.
constexpr bool asks_once(Command c) { return c == Command::quit || c == Command::restart || c == Command::touch_reset || c == Command::pad_reset; }

// What the entries show; the window fills it in before each drawing.
struct Values {
    std::string look;       // "Sharp + smooth edges"
    int scale_now = 1;      // the inner resolution the game runs at
    int scale_next = 1;     // the one written in keys.ini for the next start
    int scale_most = 4;     // the largest the graphics chip can hold
    bool scale_locked = false;  // PS2_SCALE is set: keys.ini does not count
    int sharp_now = 1, sharp_next = 1;  // the 2D art filter (0 soft, 1 sharp, 2 sharpest): this run's, and keys.ini's for the next start
    bool sharp_locked = false;  // PS2_SHARP_2D is set
    bool fullscreen = false;
    int deadzone = 0;        // percent
    int invert = 0;          // 0 no, 1 x, 2 y, 3 both
    int button_layout = 1;   // 1 by position (Cross = B, the default), 0 by label (Cross = A)
    // the touch rows (Android only; filled from g_keys on Android, never shown elsewhere)
    int touch_on = 1;        // the on-screen pad: 0 never, 1 unless a controller is connected, 2 always
    int touch_right = 0;     // 0 swipe, 1 a right stick, 2 nothing
    int touch_opacity = 80;  // percent
    int touch_more[touch_settings::kCount] = {};  // touch_settings::Id
    int pad_map[10] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};  // the controller's button for each (keymap::kPadMapWord)
    bool strong_edges_on = false, full_colours_on = false;
    int picture_fill = 0;    // 0 the whole picture, 1 stretched, 2 cut
    bool restart_wanted = false;  // a changed row waits for the next start
    bool speed_log_on = false;
    bool chip_draw_on = false;
    bool testing = false;    // PS2_MENU_TESTING=1: the rows for testing are shown even with all of them as they came
    // the config.txt rows (class B: the value in the file, for the next start; the window reads them per drawing)
    bool reverb_on = true;        // PS2_SPU2_REVERB: the sound's reverb
    bool widescreen_on = true;    // PS2_WIDESCREEN: the entry's --widescreen flag
    std::string pace;             // PS2_PACE: "30" native, "60" double
    bool deinterlace_on = true;   // PS2_NO_DEINTERLACE, inverted: the field blending of interlaced pictures
    bool renderer_gpu = true;     // PS2_GS: the GPU painter, or the CPU software one
    bool mipmaps_on = true;       // PS2_MIPMAP
    bool decode_on = true;        // PS2_DECODE: the texture decode cache's planning
    std::string gpu_mhz;          // PS2_GPU_MHZ: "" the system's own clock (stock), else 460 / 768 / 921
    std::string gpu_mhz_now;      // READ-BACK (Step 4, not in vuprof-tree): the GPU clock running now in MHz, "" when unknown
    bool gpu_stat_on = false;     // PS2_GPU_STAT (developer): the frame-rate readout
    bool raster_skip_on = false;  // PS2_RASTER_SKIP (developer, diagnostic)
    bool dec_stat_on = false;     // PS2_DECODE_CACHE_STAT (developer)
    bool vu_interp_on = false;    // PS2_VU_INTERPRET (developer): the VU1 interpreter fallback
    bool vu_check_on = false;     // PS2_VU_CHECK (developer): check compiled VU1 programs against the interpreter
    // the cheats page (class C: session-only, default OFF, no config keys — host/cheats.hpp). The flags are
    // filled from the cheat module's in-memory state, never from a config key; the warnings row is the page's
    // only persisted row (PS2_CHEAT_WARNINGS, default on).
    bool cheat_warnings_on = true;   // the CHEAT WARNINGS row (persisted, default on)
    bool cheat_coins_hold_on = false;  // infinite coins (place-1 hold)
    bool cheat_movies_on = false;      // unlock all movies (place-1 hold)
    Command cheat_armed = Command::none;  // the progress row armed for its second press (Quit-arm pattern)
    std::string session;          // the developer page's read-only line: the renderer in force and the scale
    bool fps_on = false;          // PS2_FPS_OVERLAY
    bool rumble_on = true;        // PS2_RUMBLE
    bool prompts_on = true;       // PS2_TEXSWAP (anything but "0")
    bool audio_stretch_on = true; // PS2_AUDIO_STRETCH (anything but "0")
    std::string status;           // a short answer to the last change ("Coins set to 9,999,999"), shown in the footer; "" none
    std::string update_label;     // the updater's row label ("Check for updates", "Download 0.2.0"); "" hides the row (no updater built in)
    std::string update_help;      // the updater's own help for its row, by state (empty: the menu's generic text)
    std::string update_text;      // its state ("Checking...", "Up to date", "Downloading 42%"), shown in the row's chip
    std::string version;          // this build's version, for the info page
    bool update_later_on = false; // an update is ready to apply: the Later row is shown
    bool menu_signboard = false;  // PS2_MENU_STYLE=cartoon: the Signboard look ("cartoon" kept from the older Cartoon look)
    // the keys page: one row per button (label and its keys, in the order of keys.ini) and a message line (what the last change did)
    struct KeyRow {
        std::string label, keys;
    };
    std::vector<KeyRow> key_rows;
    std::string key_note;
};

// The panel: straight (not premultiplied) RGBA, one std::uint32_t per pixel with red in the low byte, placed at x, y in window pixels.
struct Picture {
    std::vector<std::uint32_t> rgba;
    int width = 0, height = 0, x = 0, y = 0;
};

// A centred confirm/cancel dialog (design report #18). The widget carries no content: the caller supplies the
// title, body and button labels at open_modal() time. Focus trap: while it is open, move/page_step/choose/side/
// select_at do nothing and pad input must be routed to modal_move/modal_choose/modal_cancel (window.cpp).
enum class ModalChoice { none, confirm, cancel };

// The rows of a tab that can be highlighted now, in order, and how many tabs there are (tests/android/touch_menu.cpp).
std::vector<Command> rows_of_page(int page, const Values &v);
extern const int kTabs;

class Menu {
public:
    bool is_open() const { return open_; }
    void open();
    void close() { open_ = false; }
    // up (-1) and down (+1). A fresh press goes round at the ends; a held direction's repeats (repeat = true) stop at the
    // first and last rows, so holding down runs to the bottom and stays there instead of cycling through the page.
    void move(int delta, bool repeat = false);
    Command choose();                          // Enter, Cross, a click: what the highlighted entry does (Quit asks once: the first time it only arms itself)
    // left and right: the entries that go through values (look, resolution), else none. An on/off row is set by the direction
    // (left off, right on), so a press toward the state it already has does nothing.
    Command side(int step = 1) const;
    bool quit_armed() const { return quit_armed_; }
    bool select_at(int x, int y);
    // --- the keys page (Change keys): the same panel, one line per button ---
    bool on_keys_page() const { return page_ == Page::keys; }
    void set_key_rows(int count) { key_rows_ = count; }  // how many lines the page has (the window knows)
    bool capturing() const { return capturing_; }        // a line waits for the next key or mouse button
    int key_row() const { return selected_; }            // the highlighted line (a button of the controller, in the order of keys.ini)
    void stop_capture() { capturing_ = false; }
    bool back();                                         // from the keys page to the main page; false when already there              // the mouse: highlight the entry under the pointer (window pixels); false when none is
    void page_step(int delta);                 // L and R (or Tab): the next or previous page; the keys page stays put
    // --- centred modal widget (design report #18): caution stripe + focus trap, no content of its own ---
    void open_modal(const std::string &title, const std::string &body, const std::string &confirm_label, const std::string &cancel_label);
    void close_modal();                     // closes without a choice (caller discards)
    bool modal_open() const { return modal_.open; }
    ModalChoice modal_choose();             // A: activate the focused button, close, return the choice
    void modal_move(int delta);             // Left/Right: toggle the focused button
    ModalChoice modal_cancel();             // B: close, return cancel
    bool modal_rect(int &x, int &y, int &w, int &h) const;  // last drawn modal rect, window px; false when closed/not drawn
    // --- cheats page (Step 5): the gate modal's GO BACK target, and the progress-row arm ---
    bool on_cheats_page() const { return page_ == Page::cheats; }
    Command cheat_armed_cmd() const { return cheat_armed_; }  // the progress row armed for its second press, or none
    void return_to_previous_page();  // GO BACK from the gate modal: back to the page stepped from
    void draw(int window_width, int window_height, const Values &values, Picture &out);
    // --- the touch board (set by the window on Android only, host/touchboard.inl): the Signboard's look on a board of its own at
    // the right of the screen, sized for fingers, with the game still in sight beside it. A controller works it too. Choice rows with
    // a real list of values open a picker. Never set on Switch or desktop, where nothing changes.
    void set_touch_ui(bool on) { touch_ui_ = on; }
    enum class TouchPhase { down, move, up, cancel };
    struct TouchAct {               // what a finger did, for the window to carry out
        bool repaint = false;       // the board looks different now
        bool close = false;         // the cross, or the game beside the board
        bool paged = false;         // another tab opened
        int answer = 0;             // the question's button: 1 confirm, -1 cancel (its focus is on that button)
        Command command = Command::none;  // a row's command to run,
        int step = 0;               // this way,
        int pick = -1;              // or, for a pick from a row's list, the value chosen
    };
    TouchAct touch(TouchPhase phase, float x, float y, double seconds);  // one finger, in window pixels; seconds from any clock
    bool dropdown_open() const { return dropdown_.open; }
    Command dropdown_command() const { return dropdown_.cmd; }
    bool dropdown_begin();          // open the picker for the highlighted row; false when the row has none
    void dropdown_move(int delta);  // Up/Down inside the picker
    int dropdown_pick();            // choose the highlighted option: closes, returns its index (-1 when closed)
    void dropdown_cancel();         // close without choosing
    // True while a motion (the opening fade, the highlight gliding to a new row, a page change) has not settled: the window
    // draws the panel again on its next pass until it has.
    bool animating() const;
    // A small panel with one line of text at the top of the window (for a few seconds after the menu is closed: "Saved", "Loaded")
    static void draw_note(int window_width, int window_height, const std::string &text, Picture &out);
    // The frame rate counter (the Show frame rate row): a small plate in the top left corner while the game runs
    static void draw_fps(int window_width, int window_height, double fps, Picture &out);
    // The same on Android: the new pictures a second (0: not known, left out) and the game's speed, 100 at full speed. The counter above
    // counts screen refreshes, so a 30 picture game at full speed reads 60 there, and the first phone run took 30 for 60 because of it.
    static void draw_speed(int window_width, int window_height, double pictures, int percent, Picture &out);

private:
    bool open_ = false;
    int selected_ = 0;
    int selected_per_page_[7] = {};  // remembered focus row per tab page (game..cheats, polish #3); reset by open()
    Command armed_ = Command::none;  // which row quit_armed_ is about (asks_once())
    bool armed(Command c) const { return quit_armed_ && armed_ == c; }
    bool quit_armed_ = false;  // Quit was chosen once; the next Enter ends the game, anything else takes it back
    Command cheat_armed_ = Command::none;  // a progress cheat row was chosen once; the next Enter fires it (Quit-arm pattern)
#if defined(__ANDROID__) || defined(QM_PREVIEW_ANDROID)
    enum class Page { game, video, touch, pad, cheats, info, keys } page_ = Page::game;
#else
    enum class Page { game, display, graphics, controller, developer, info, cheats, keys } page_ = Page::game;
#endif
    Page prev_page_ = Page::game;  // the page stepped from (the gate modal's GO BACK target)
    Page keys_parent_ = Page::game;  // the page the keys page was opened from, for back()
    int main_selected_ = 0;    // the opening page's highlight while the keys page is shown
    int key_rows_ = 0, top_ = 0;  // keys page: number of lines, first line shown
    int keys_shown_ = 0;       // lines the last drawing showed
    bool capturing_ = false;
    bool defaults_armed_ = false;  // "Put back the default keys" was chosen once
    void fit();                // scrolls the keys page so that the highlighted line is shown
    int page_index() const { return static_cast<int>(page_); }  // the tab pages come first, in enum order
    int count() const;         // lines that can be highlighted on the current page
    void draw_keys(int window_width, int window_height, const Values &values, Picture &out);
    // Centred modal widget (design report #18): the dialog state, and the draw call used by Menu::draw().
    struct Modal {
        bool open = false;
        std::string title, body, confirm_label, cancel_label;
        int focus = 0;  // 0 confirm button, 1 cancel button
        int rx = 0, ry = 0, rw = 0, rh = 0;  // last drawn rect, window px
    };
    Modal modal_;
    void draw_modal(Picture &out, float u, float px, float py, float pw, float ph);
    void draw_signboard(int window_width, int window_height, const Values &values, Picture &out);  // the Signboard look
    // where the last drawing put the entries, for the mouse: one rectangle per highlightable line, in window pixels
    struct Hit {
        int x, y, w, h, index;
    };
    std::vector<Hit> hits_;
    Values last_values_;  // the values of the last drawing (side() reads the on/off rows' state from them)
    // motion: the highlight's drawn position glides toward its row; the panel fades in on open; a page change fades its rows in
    double band_y_ = -1.0, band_target_ = 0.0;
    double opened_at_ = 0.0, page_at_ = 0.0, drawn_at_ = 0.0;
    int band_page_ = -1;
    int scroll_ = 0;  // rows pane: the first content pixel shown, when a page is taller than its pane
    bool touch_ui_ = false;  // the touch board; see set_touch_ui
    void draw_touchboard(int window_width, int window_height, const Values &values, Picture &out);
    struct Finger {
        enum class On { outside, board, list, row, less, more, tab, close, option, yes, no } on = On::outside;
        bool down = false, dragging = false;
        bool spent = false;              // it only stopped a running list
        int index = 0, side = 0;         // which row, tab or value; -1 and 1 on a value's arrows
        float x0 = 0, y0 = 0, last_y = 0;
        double last_t = 0, list0 = 0, drag_speed = 0;
        double speed = 0, ran_at = 0;    // the list running on after a flick, units a second
    };
    Finger finger_;
    struct Area {                        // what the last drawing put where, window pixels
        Finger::On on;
        int index;
        float x0, y0, x1, y1;
    };
    std::vector<Area> areas_;
    double list_at_ = 0, unit_ = 1;      // the list's first unit shown; window pixels in a unit
    bool show_selected_ = false;         // the highlight moved by a controller: scroll to it
    struct Dropdown {
        bool open = false;
        Command cmd = Command::none;
        std::vector<std::string> options;
        int index = 0;                    // the highlighted option
    };
    Dropdown dropdown_;
};

}  // namespace quickmenu
