#pragma once

// The quick menu (F1, or Select then Start / Guide on a controller): a panel drawn over the game picture in the window, while the game
// waits. This file only knows the entries, the highlight and how the panel looks; host/window.cpp opens it, holds the game, feeds it the
// keys and does what an entry asks for. The panel is a picture made here on the CPU (a built-in 5 x 8 pixel font, our own), which the
// window lays over the game's picture: the WebGPU present pass (runtime/src/gs/gpu/overlay.hpp) or the SDL renderer. The game itself,
// its saved pictures and its save states never see it.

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
    menu_style,    // display page: this menu's look, Classic or Cartoon (PS2_MENU_STYLE), drawn at once and kept in config.txt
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
    key_defaults   // keys page: put back the default keys (asked once, like Quit)
};

// What the entries show; the window fills it in before each drawing.
struct Values {
    std::string look;       // "Sharp + smooth edges"
    int scale_now = 1;      // the inner resolution the game runs at
    int scale_next = 1;     // the one written in keys.ini for the next start
    bool scale_locked = false;  // PS2_SCALE is set: keys.ini does not count
    int sharp_now = 1, sharp_next = 1;  // the 2D art filter (0 soft, 1 sharp, 2 sharpest): this run's, and keys.ini's for the next start
    bool sharp_locked = false;  // PS2_SHARP_2D is set
    // Switch (deko3d): the inner scale and the 2D sharpening are baked into the precompiled shaders, and the
    // present is one linear blit, so Resolution, Text and menus and Picture look show what is drawn and stay put.
    bool fixed_on_switch = false;
    bool fullscreen = false;
    int deadzone = 0;        // percent
    int invert = 0;          // 0 no, 1 x, 2 y, 3 both
    int button_layout = 0;   // 0 by label (Cross = A), 1 by position (Cross = B)
    // the config.txt rows (class B: the value in the file, for the next start; the window reads them per drawing)
    bool reverb_on = true;        // PS2_SPU2_REVERB: the sound's reverb
    bool widescreen_on = true;    // PS2_WIDESCREEN: the entry's --widescreen flag
    std::string pace;             // PS2_PACE for the next start: "30", "20" or "15" (a cap), "audio", or "off" (the window works it out)
    bool deinterlace_on = true;   // PS2_NO_DEINTERLACE, inverted: the field blending of interlaced pictures
    bool menu_signboard = false;  // PS2_MENU_STYLE=cartoon: the Signboard look (value kept from the Cartoon look); anything else is Classic
    bool renderer_gpu = true;     // PS2_GS: the GPU painter, or the CPU software one
    bool mipmaps_on = true;       // PS2_MIPMAP
    bool decode_on = true;        // PS2_DECODE: the texture decode cache's planning
    std::string gpu_mhz;          // PS2_GPU_MHZ: "" the system's own clock (stock), else 460 / 768 (the menu offers nothing above Nintendo's own modes)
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
    // A confirmation made while the menu is open ("Coins set to 9,999,999"), for a few seconds; "" when none. The window title
    // carries it too, but Switch shows no title, so the page note at the foot of the help shows it in place of the page intro.
    std::string notice;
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

class Menu {
public:
    bool is_open() const { return open_; }
    void open();
    void close() { open_ = false; }
    void move(int delta);                      // up (-1) and down (+1), round at the ends
    Command choose();                          // Enter, Cross, a click: what the highlighted entry does (Quit asks once: the first time it only arms itself)
    Command side() const;                      // left and right: the entries that go through values (look, resolution), else none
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
    // The Signboard look: a wooden sign with its own geometry; same rows and keys, hit areas set the same way (draw() calls it).
    void draw_signboard(int window_width, int window_height, const Values &values, Picture &out);
    // A small panel with one line of text at the top of the window (for a few seconds after the menu is closed: "Saved", "Loaded")
    static void draw_note(int window_width, int window_height, const std::string &text, Picture &out);

private:
    bool open_ = false;
    int selected_ = 0;
    int selected_per_page_[6] = {};  // remembered focus row per tab page (game..cheats, polish #3); reset by open()
    bool quit_armed_ = false;  // Quit was chosen once; the next Enter ends the game, anything else takes it back
    Command cheat_armed_ = Command::none;  // a progress cheat row was chosen once; the next Enter fires it (Quit-arm pattern)
    enum class Page { game, display, graphics, controller, developer, cheats, keys } page_ = Page::game;
    Page prev_page_ = Page::game;  // the page stepped from (the gate modal's GO BACK target)
    Page keys_parent_ = Page::game;  // the page the keys page was opened from, for back()
    int main_selected_ = 0;    // the opening page's highlight while the keys page is shown
    int key_rows_ = 0, top_ = 0;  // keys page: number of lines, first line shown
    int keys_shown_ = 0;       // lines the last drawing showed
    bool capturing_ = false;
    bool defaults_armed_ = false;  // "Put back the default keys" was chosen once
    void fit();                // scrolls the keys page so that the highlighted line is shown
    int page_index() const { return static_cast<int>(page_); }  // the tab pages are 0..5 in enum order; keys is 6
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
    void draw_modal(Picture &out, int s);
    int rows_y_ = 0, footer_y_ = 0;
    // where the last drawing put the entries, for the mouse
    int entry_x_ = 0, entry_y_ = 0, entry_w_ = 0, entry_h_ = 0;
};

}  // namespace quickmenu
