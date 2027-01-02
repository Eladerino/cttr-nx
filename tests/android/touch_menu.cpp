// The touch board (host/touchboard.inl, Menu::touch) on a computer: every tab opened, every row reached by dragging and tapped, the
// arrows, the lists, the question and the ways out, on five screen shapes and in both languages. With a folder as its argument it
// also writes pictures of the tabs. Built with QM_PREVIEW_ANDROID by scripts/test-android-touch.sh.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>
#define private public  // the test looks at where the drawing put things
#include "quickmenu.hpp"
#undef private

using namespace quickmenu;
using Phase = Menu::TouchPhase;
using On = Menu::Finger::On;

static int checks = 0, failed = 0;
static std::string where;
static void check(bool ok, const std::string &what) {
    ++checks;
    if (ok) return;
    ++failed;
    std::printf("FAIL %s (%s)\n", what.c_str(), where.c_str());
}

struct Rig {
    Menu m;
    Values v;
    Picture p;
    int w, h;
    double t = 10;
    Rig(int w, int h) : w(w), h(h) {
        v.look = "Sharp + smooth edges", v.version = "0.1.4", v.session = "Renderer in force: GPU, scale 2x", v.scale_now = v.scale_next = 2, v.pace = "30";
        for (int i = 0; i < touch_settings::kCount; ++i) v.touch_more[i] = touch_settings::kTable[i].start;
        m.set_touch_ui(true);
        m.open();
        draw();
    }
    void draw() { m.draw(w, h, v, p); }
    Menu::TouchAct at(Phase ph, float x, float y) {
        const Menu::TouchAct a = m.touch(ph, x, y, t);
        t += 0.016;
        draw();
        return a;
    }
    Menu::TouchAct tap(float x, float y) {
        at(Phase::down, x, y);
        return at(Phase::up, x, y);
    }
    const Menu::Area *area(On on, int index = 0) const {
        for (const Menu::Area &a : m.areas_)
            if (a.on == on && a.index == index) return &a;
        return nullptr;
    }
    Menu::TouchAct tap(On on, int index = 0) {
        const Menu::Area *a = area(on, index);
        check(a != nullptr, "there is something to tap");
        return a ? tap((a->x0 + a->x1) / 2, (a->y0 + a->y1) / 2) : Menu::TouchAct{};
    }
    // the middle of a row's name: past the arrows
    Menu::TouchAct tap_name(int index) {
        const Menu::Area *a = area(On::row, index);
        check(a != nullptr, "the row is on the board");
        return a ? tap(a->x0 + (a->x1 - a->x0) * 0.2f, (a->y0 + a->y1) / 2) : Menu::TouchAct{};
    }
    void drag(float units) {  // up the list by so many units, slowly: no run after it
        const Menu::Area *a = area(On::list);
        const float x = (a->x0 + a->x1) / 2, y = (a->y0 + a->y1) / 2;
        at(Phase::down, x, y);
        for (int i = 1; i <= 20; ++i) at(Phase::move, x, y - units * h / 720.0f * i / 20);
        t += 1;
        at(Phase::up, x, y - units * h / 720.0f);
    }
    void picture(const std::string &file) const {
        FILE *f = std::fopen(file.c_str(), "wb");
        if (!f) return;
        std::fprintf(f, "P6\n%d %d\n255\n", w, h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const int px = x - p.x, py = y - p.y;
                const std::uint32_t c = px >= 0 && py >= 0 && px < p.width && py < p.height ? p.rgba[static_cast<std::size_t>(py) * p.width + px] : 0;
                const unsigned a = c >> 24, back[3] = {96u + 40u * y / h, 150u, 200u - 110u * y / h};
                for (int k = 0; k < 3; ++k) std::fputc(static_cast<int>((back[k] * (255 - a) + ((c >> (8 * k)) & 255) * a) / 255), f);
            }
        std::fclose(f);
    }
};

static void walk(int w, int h) {
    Rig r(w, h);
    r.v.testing = r.v.restart_wanted = true;  // every row there is
    r.draw();
    check(r.p.x + r.p.width == w && r.p.height == h && r.p.x > w / 6, "the board is at the right, the game is in sight at the left");
    const double finger = 44.0 * h / 720;  // the least a target may measure
    std::set<Command> met;
    for (int tab = 0; r.area(On::tab, tab); ++tab) {
        check(r.tap(On::tab, tab).paged == (tab != 0) && r.m.page_index() == tab, "tab " + std::to_string(tab) + " opens");
        const Menu::Area *t = r.area(On::tab, tab);
        check(t->x1 - t->x0 >= finger && t->y1 - t->y0 >= finger, "a tab is wide enough");
        const int rows = r.m.count();
        for (int i = 0; i < rows; ++i) {
            for (int tries = 0; tries < 30; ++tries) {  // drag until the whole row is there
                const Menu::Area *a = r.area(On::row, i);
                if (a && a->y1 - a->y0 > 66.0 * h / 720) break;
                r.drag(60);
            }
            const Menu::Area *a = r.area(On::row, i);
            check(a && a->y1 - a->y0 > 66.0 * h / 720, "row " + std::to_string(i) + " of tab " + std::to_string(tab) + " is reached by dragging");
            if (!a) continue;
            for (const On arrow : {On::less, On::more})
                if (const Menu::Area *b = r.area(arrow, i)) check(b->x1 - b->x0 >= finger && b->y1 - b->y0 >= finger, "an arrow is large enough");
            Menu::TouchAct act = r.tap_name(i);
            check(r.m.selected_ == i, "a tapped row is the highlighted one");
            if (r.m.dropdown_open()) {
                const Command c = r.m.dropdown_command();
                met.insert(c);
                const int n = static_cast<int>(r.m.dropdown_.options.size());
                const Menu::Area *last = r.area(On::option, n - 1);
                check(last && last->y1 <= h && last->y1 - last->y0 >= finger, "every value of a list is on the screen");
                act = r.tap(On::option, n - 1);
                check(act.command == c && act.pick == n - 1 && !r.m.dropdown_open(), "a value picked");
                continue;
            }
            if (act.command == Command::none) {  // asks once
                act = r.tap_name(i);
                check(act.command != Command::none, "asked once, the second tap does it");
            }
            met.insert(act.command);
            if (r.area(On::less, i) && act.step) {
                const Menu::TouchAct less = r.tap(On::less, i), more = r.tap(On::more, i);
                check(less.command == act.command && more.command == act.command, "the arrows are the same row's");
            }
        }
        r.drag(-3000);
        check(r.m.list_at_ == 0, "dragged back to the top");
    }
    for (int c = static_cast<int>(Command::touch_size); c <= static_cast<int>(Command::pad_reset); ++c) check(met.count(static_cast<Command>(c)) == 1, "Android row " + std::to_string(c) + " is on a tab");
    for (const Command c : {Command::resume, Command::save, Command::load, Command::quit, Command::scale, Command::pace, Command::look, Command::touch_on, Command::touch_edit, Command::touch_area,
                            Command::rumble, Command::share_logs, Command::save_out, Command::save_in, Command::cheat_tracks, Command::vu_check, Command::menu_language})
        check(met.count(c) == 1, "row " + std::to_string(static_cast<int>(c)) + " is on a tab");
}

// What a phone has no use for is not on it, and what does nothing now is out of the way.
static void rows_shown() {
    where = "rows";
    const auto on = [](const Values &v) {
        std::set<Command> all;
        for (int page = 0; page < kTabs; ++page)
            for (const Command c : rows_of_page(page, v)) all.insert(c);
        return all;
    };
    Rig r(1280, 720);
    std::set<Command> now = on(r.v);
    for (const Command c : {Command::renderer, Command::decode, Command::gpu_stat, Command::raster_skip, Command::dec_stat, Command::vu_interp, Command::vu_check, Command::prompts,
                            Command::button_layout, Command::update_check, Command::menu_style, Command::gpu_clock, Command::change_keys, Command::fullscreen, Command::restart})
        check(now.count(c) == 0, "row " + std::to_string(static_cast<int>(c)) + " is not on a phone");
    r.v.vu_check_on = true;
    check(on(r.v).count(Command::vu_check) == 1, "a testing switch left on can be found and switched off");
    r.v.vu_check_on = false, r.v.restart_wanted = true;
    check(on(r.v).count(Command::restart) == 1, "Restart shows while a row waits for it");
    r.v.touch_more[touch_settings::kRace] = 0;
    check(on(r.v).count(Command::touch_gas) == 0, "no race buttons, no gas");
    check(on(r.v).count(Command::share_recordings) == 0, "recordings are for whoever logs the speed");
    r.v.speed_log_on = true;
    check(on(r.v).count(Command::share_recordings) == 1, "and there then");
    r.v.speed_log_on = false;
    r.v.scale_most = 3;
    r.draw();
    r.tap(On::tab, 1), r.tap_name(1);
    check(r.m.dropdown_open() && r.m.dropdown_.options.size() == 3, "the resolutions stop at what the chip holds");
}

// The rows that ask: one question at a time, and going elsewhere takes it back.
static void questions() {
    where = "questions";
    Rig r(1280, 720);
    r.v.restart_wanted = true;
    r.draw();
    int restart = -1, quit = -1;
    const std::vector<Command> rows = rows_of_page(0, r.v);
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        if (rows[static_cast<std::size_t>(i)] == Command::restart) restart = i;
        if (rows[static_cast<std::size_t>(i)] == Command::quit) quit = i;
    }
    check(r.tap_name(restart).command == Command::none && r.m.armed(Command::restart) && !r.m.armed(Command::quit), "Restart asks, for itself alone");
    check(r.tap_name(quit).command == Command::none && r.m.armed(Command::quit) && !r.m.armed(Command::restart), "Quit asks anew");
    check(r.tap_name(quit).command == Command::quit, "and then goes ahead");
}

static void fingers(int w, int h) {
    Rig r(w, h);
    r.tap(On::tab, 2);
    // a drag chooses nothing
    const int was = r.m.selected_;
    const Menu::Area a = *r.area(On::row, 1);
    const float x = (a.x0 + a.x1) / 2, y = (a.y0 + a.y1) / 2, unit = h / 720.0f;
    r.at(Phase::down, x, y);
    r.at(Phase::move, x, y - 40 * unit);
    r.at(Phase::move, x, y);
    check(r.at(Phase::up, x, y).command == Command::none && r.m.selected_ == was, "a drag back to where it began chooses nothing");
    // a flick runs on, and a finger stops it without choosing
    r.at(Phase::down, x, y + 100 * unit);
    for (int i = 1; i <= 6; ++i) r.at(Phase::move, x, y + (100 - 30 * i) * unit);
    r.at(Phase::up, x, y - 80 * unit);
    check(r.m.animating(), "a flick runs on");
    const Menu::TouchAct stop = r.tap(x, y);
    check(!r.m.animating() && stop.command == Command::none && !r.m.dropdown_open(), "a finger stops it and chooses nothing");
    // sliding off a row lets it go
    r.drag(-3000);
    const Menu::Area b = *r.area(On::row, 0);
    r.at(Phase::down, b.x0 + 60 * unit, b.y0 + 20 * unit);
    check(r.at(Phase::cancel, 0, 0).command == Command::none && !r.m.finger_.down, "a cancelled finger does nothing");
    // a controller's move brings the row into sight
    for (int i = 0; i < r.m.count() - 1; ++i) {
        r.m.move(1);
        r.draw();
        const Menu::Area *s = r.area(On::row, r.m.selected_);
        check(s && s->y1 - s->y0 > 66 * unit, "the highlighted row is in sight");
    }
    // the ways out
    check(r.tap(On::close).close, "the cross");
    check(r.tap(10, h / 2.0f).close, "beside the board");
    const Menu::Area *l = r.area(On::board);
    check(!r.tap((l->x0 + l->x1) / 2, l->y1 - 6 * unit).close, "the board's own wood is not a way out");
    // the list of values
    r.drag(-3000);
    r.tap_name(1);
    check(r.m.dropdown_open(), "Button size opens its list");
    check(!r.tap(10, h / 2.0f).close && !r.m.dropdown_open(), "beside the board puts the list away first");
    // the question
    r.m.open_modal("BEFORE YOU CHEAT", "Cheats change the game's live state. Most are session-only and vanish when the game closes, but map jumps can move your story progress, and the game may offer to save it that way. Back up your save first, or use a separate save for cheat runs.", "A I UNDERSTAND", "B GO BACK");
    r.draw();
    check(!r.tap(10, h / 2.0f).close && r.m.modal_open(), "the question stays until it is answered");
    check(r.tap(On::no).answer == -1 && r.m.modal_choose() == ModalChoice::cancel, "go back");
    r.m.open_modal("T", "B", "A YES", "B NO");
    r.draw();
    check(r.tap(On::yes).answer == 1 && r.m.modal_choose() == ModalChoice::confirm, "I understand");
}

// "part 3 10": every tenth of the screens and languages, from the fourth on, so that a script can run them side by side.
int main(int argc, char **argv) {
    int part = 0, parts = 1, at = 0;
    if (std::getenv("PICTURES")) part = parts = 99;  // (the pictures alone)
    if (argc == 4 && std::string(argv[1]) == "part") part = std::atoi(argv[2]), parts = std::atoi(argv[3]), argc = 1;
    for (const char *language : {"en", "es"}) {
        set_language(language);
        for (const auto &[w, h] : {std::pair<int, int>{2340, 1080}, {1920, 1080}, {1280, 720}, {2560, 1600}, {2176, 1812}}) {
            if (at++ % parts != part) continue;
            where = std::string(language) + " " + std::to_string(w) + "x" + std::to_string(h);
            walk(w, h);
            fingers(w, h);
        }
    }
    set_language("en");
    if (part == 0) rows_shown(), questions();
    if (argc > 1) {
        const std::string to = std::string(argv[1]) + "/";
        set_language("en");
        Rig r(2340, 1080);
        r.picture(to + "game.ppm");
        const char *const names[] = {"game", "video", "touch", "pad", "cheats", "info"};
        for (int i = 1; i < 6; ++i) r.tap(On::tab, i), r.picture(to + names[i] + ".ppm");
        r.tap(On::tab, 1), r.tap_name(1), r.picture(to + "list.ppm");
        r.m.dropdown_cancel();
        r.m.open_modal("BEFORE YOU CHEAT", "Cheats change the game's live state. Most are session-only and vanish when the game closes, but map jumps can move your story progress, and the game may offer to save it that way. Back up your save first, or use a separate save for cheat runs.", "A I UNDERSTAND", "B GO BACK");
        r.draw(), r.picture(to + "question.ppm");
    }
    std::printf("touch menu: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
