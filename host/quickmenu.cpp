#include "quickmenu.hpp"

#include <algorithm>
#include <cstring>

namespace quickmenu {
namespace {

// The font: 5 x 8 pixels per letter, printable ASCII (32 to 126), drawn for this project (no font file, no licence to carry). One letter a
// line, its 8 rows from the top separated by spaces, '#' a lit pixel. Capitals and digits use rows 0 to 6; row 7 is for the tails of
// g, j, p, q, y and the comma.
constexpr const char *kFont[95] = {
    "..... ..... ..... ..... ..... ..... ..... .....",  // space
    "..#.. ..#.. ..#.. ..#.. ..#.. ..... ..#.. .....",  // !
    ".#.#. .#.#. ..... ..... ..... ..... ..... .....",  // "
    ".#.#. .#.#. ##### .#.#. ##### .#.#. .#.#. .....",  // #
    "..#.. .#### #.#.. .###. ..#.# ####. ..#.. .....",  // $
    "##... ##..# ...#. ..#.. .#... #..## ...## .....",  // %
    ".##.. #..#. #.#.. .#... #.#.# #..#. .##.# .....",  // &
    "..#.. ..#.. ..... ..... ..... ..... ..... .....",  // '
    "...#. ..#.. .#... .#... .#... ..#.. ...#. .....",  // (
    ".#... ..#.. ...#. ...#. ...#. ..#.. .#... .....",  // )
    "..... ..#.. #.#.# .###. #.#.# ..#.. ..... .....",  // *
    "..... ..#.. ..#.. ##### ..#.. ..#.. ..... .....",  // +
    "..... ..... ..... ..... ..... .##.. ..#.. .#...",  // ,
    "..... ..... ..... ##### ..... ..... ..... .....",  // -
    "..... ..... ..... ..... ..... .##.. .##.. .....",  // .
    "..... ....# ...#. ..#.. .#... #.... ..... .....",  // /
    ".###. #...# #..## #.#.# ##..# #...# .###. .....",  // 0
    "..#.. .##.. ..#.. ..#.. ..#.. ..#.. .###. .....",  // 1
    ".###. #...# ....# ...#. ..#.. .#... ##### .....",  // 2
    "##### ...#. ..#.. ...#. ....# #...# .###. .....",  // 3
    "...#. ..##. .#.#. #..#. ##### ...#. ...#. .....",  // 4
    "##### #.... ####. ....# ....# #...# .###. .....",  // 5
    "..##. .#... #.... ####. #...# #...# .###. .....",  // 6
    "##### ....# ...#. ..#.. .#... .#... .#... .....",  // 7
    ".###. #...# #...# .###. #...# #...# .###. .....",  // 8
    ".###. #...# #...# .#### ....# ...#. .##.. .....",  // 9
    "..... .##.. .##.. ..... .##.. .##.. ..... .....",  // :
    "..... .##.. .##.. ..... .##.. ..#.. .#... .....",  // ;
    "...#. ..#.. .#... #.... .#... ..#.. ...#. .....",  // <
    "..... ..... ##### ..... ##### ..... ..... .....",  // =
    ".#... ..#.. ...#. ....# ...#. ..#.. .#... .....",  // >
    ".###. #...# ....# ...#. ..#.. ..... ..#.. .....",  // ?
    ".###. #...# ....# .##.# #.#.# #.#.# .###. .....",  // @
    ".###. #...# #...# ##### #...# #...# #...# .....",  // A
    "####. #...# #...# ####. #...# #...# ####. .....",  // B
    ".###. #...# #.... #.... #.... #...# .###. .....",  // C
    "####. #...# #...# #...# #...# #...# ####. .....",  // D
    "##### #.... #.... ####. #.... #.... ##### .....",  // E
    "##### #.... #.... ####. #.... #.... #.... .....",  // F
    ".###. #...# #.... #.### #...# #...# .#### .....",  // G
    "#...# #...# #...# ##### #...# #...# #...# .....",  // H
    ".###. ..#.. ..#.. ..#.. ..#.. ..#.. .###. .....",  // I
    "..### ...#. ...#. ...#. ...#. #..#. .##.. .....",  // J
    "#...# #..#. #.#.. ##... #.#.. #..#. #...# .....",  // K
    "#.... #.... #.... #.... #.... #.... ##### .....",  // L
    "#...# ##.## #.#.# #.#.# #...# #...# #...# .....",  // M
    "#...# #...# ##..# #.#.# #..## #...# #...# .....",  // N
    ".###. #...# #...# #...# #...# #...# .###. .....",  // O
    "####. #...# #...# ####. #.... #.... #.... .....",  // P
    ".###. #...# #...# #...# #.#.# #..#. .##.# .....",  // Q
    "####. #...# #...# ####. #.#.. #..#. #...# .....",  // R
    ".#### #.... #.... .###. ....# ....# ####. .....",  // S
    "##### ..#.. ..#.. ..#.. ..#.. ..#.. ..#.. .....",  // T
    "#...# #...# #...# #...# #...# #...# .###. .....",  // U
    "#...# #...# #...# #...# #...# .#.#. ..#.. .....",  // V
    "#...# #...# #...# #.#.# #.#.# #.#.# .#.#. .....",  // W
    "#...# #...# .#.#. ..#.. .#.#. #...# #...# .....",  // X
    "#...# #...# .#.#. ..#.. ..#.. ..#.. ..#.. .....",  // Y
    "##### ....# ...#. ..#.. .#... #.... ##### .....",  // Z
    ".###. .#... .#... .#... .#... .#... .###. .....",  // [
    "..... #.... .#... ..#.. ...#. ....# ..... .....",  // backslash
    ".###. ...#. ...#. ...#. ...#. ...#. .###. .....",  // ]
    "..#.. .#.#. #...# ..... ..... ..... ..... .....",  // ^
    "..... ..... ..... ..... ..... ..... ##### .....",  // _
    ".#... ..#.. ..... ..... ..... ..... ..... .....",  // `
    "..... ..... .###. ....# .#### #...# .#### .....",  // a
    "#.... #.... #.##. ##..# #...# #...# ####. .....",  // b
    "..... ..... .###. #.... #.... #...# .###. .....",  // c
    "....# ....# .##.# #..## #...# #...# .#### .....",  // d
    "..... ..... .###. #...# ##### #.... .###. .....",  // e
    "..##. .#..# .#... ###.. .#... .#... .#... .....",  // f
    "..... ..... .#### #...# #...# .#### ....# .###.",  // g
    "#.... #.... #.##. ##..# #...# #...# #...# .....",  // h
    "..#.. ..... .##.. ..#.. ..#.. ..#.. .###. .....",  // i
    "...#. ..... ..##. ...#. ...#. ...#. #..#. .##..",  // j
    "#.... #.... #..#. #.#.. ##... #.#.. #..#. .....",  // k
    ".##.. ..#.. ..#.. ..#.. ..#.. ..#.. .###. .....",  // l
    "..... ..... ##.#. #.#.# #.#.# #.#.# #.#.# .....",  // m
    "..... ..... #.##. ##..# #...# #...# #...# .....",  // n
    "..... ..... .###. #...# #...# #...# .###. .....",  // o
    "..... ..... ####. #...# #...# ####. #.... #....",  // p
    "..... ..... .#### #...# #...# .#### ....# ....#",  // q
    "..... ..... #.##. ##..# #.... #.... #.... .....",  // r
    "..... ..... .###. #.... .###. ....# ####. .....",  // s
    ".#... .#... ###.. .#... .#... .#..# ..##. .....",  // t
    "..... ..... #...# #...# #...# #..## .##.# .....",  // u
    "..... ..... #...# #...# #...# .#.#. ..#.. .....",  // v
    "..... ..... #...# #...# #.#.# #.#.# .#.#. .....",  // w
    "..... ..... #...# .#.#. ..#.. .#.#. #...# .....",  // x
    "..... ..... #...# #...# #...# .#### ....# .###.",  // y
    "..... ..... ##### ...#. ..#.. .#... ##### .....",  // z
    "...#. ..#.. ..#.. .#... ..#.. ..#.. ...#. .....",  // {
    "..#.. ..#.. ..#.. ..#.. ..#.. ..#.. ..#.. .....",  // |
    ".#... ..#.. ..#.. ...#. ..#.. ..#.. .#... .....",  // }
    "..... ..... .#... #.#.# ...#. ..... ..... .....",  // ~
};

// The letters of Spanish beyond ASCII, in the same 5 x 8 style (the accent in rows 0 and 1 above a small letter), for the Spanish menu.
struct Extra {
    unsigned code;  // Unicode
    const char *glyph;
};
constexpr Extra kExtra[] = {
    {0xE1, "...#. ..#.. .###. ....# .#### #...# .#### ....."},  // á
    {0xE9, "...#. ..#.. .###. #...# ##### #.... .###. ....."},  // é
    {0xED, "...#. ..#.. .##.. ..#.. ..#.. ..#.. .###. ....."},  // í
    {0xF3, "...#. ..#.. .###. #...# #...# #...# .###. ....."},  // ó
    {0xFA, "...#. ..#.. #...# #...# #...# #..## .##.# ....."},  // ú
    {0xFC, ".#.#. ..... #...# #...# #...# #..## .##.# ....."},  // ü
    {0xF1, ".##.# #..#. #.##. ##..# #...# #...# #...# ....."},  // ñ
    {0xD1, ".##.# #..#. #...# ##..# #.#.# #..## #...# ....."},  // Ñ
    {0xC1, "...#. ..#.. .###. #...# ##### #...# #...# ....."},  // Á
    {0xC9, "...#. ..#.. ##### #.... ####. #.... ##### ....."},  // É
    {0xBF, "..#.. ..... ..#.. .#... #.... #...# .###. ....."},  // ¿
    {0xA1, "..#.. ..... ..#.. ..#.. ..#.. ..#.. ..#.. ....."},  // ¡
};

bool g_spanish = false;

const char *glyph_of(unsigned code) {
    if (code >= 32 && code <= 126) return kFont[code - 32];
    for (const Extra &e : kExtra)
        if (e.code == code) return e.glyph;
    return kFont['?' - 32];
}

// UTF-8 to Unicode, one letter at a time (the menu's strings only use one- and two-byte letters)
std::vector<unsigned> letters(const std::string &s) {
    std::vector<unsigned> out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c >= 0xC0 && c < 0xE0 && i + 1 < s.size()) {
            out.push_back(((c & 0x1Fu) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu));
            ++i;
        } else {
            out.push_back(c);
        }
    }
    return out;
}

// the width of a line in letters (not bytes)
int width_of(const std::string &s) { return static_cast<int>(letters(s).size()); }

// The pages and their rows (MENU-DESIGN.md §3). A row with a head text instead of a command is a section head:
// shown, never highlighted. The settings rows write the stores the design's inventory names — keys.ini rows are
// the engine's own (look, scale, sharp, vsync, invert), config.txt rows go through the campaign config layer
// and take effect at the next start. The keys page keeps its own machinery below; Change keys and Show keys are
// not listed on the Switch pages (the pad layout is fixed), and Full screen is a host-window concept there.
struct Entry {
    Command cmd;
    const char *head;      // a section head's text, or nullptr for an entry
    const char *head_es;   // the same, in Spanish
    const char *key;       // the program's key for the same thing, shown dim at the right end of the entry
};
constexpr Entry kGamePage[] = {{Command::resume, nullptr, nullptr, "F1"}, {Command::save, nullptr, nullptr, "F5"},
                               {Command::load, nullptr, nullptr, "F8"},   {Command::none, "SOUND", "SONIDO", ""},
                               {Command::reverb, nullptr, nullptr, ""},   {Command::quit, nullptr, nullptr, ""}};
constexpr Entry kDisplayPage[] = {{Command::widescreen, nullptr, nullptr, ""}, {Command::vsync, nullptr, nullptr, ""},
                                  {Command::look, nullptr, nullptr, "F2"},     {Command::pace, nullptr, nullptr, ""},
                                  {Command::deinterlace, nullptr, nullptr, ""}};
constexpr Entry kGraphicsPage[] = {{Command::renderer, nullptr, nullptr, ""}, {Command::scale, nullptr, nullptr, ""},
                                   {Command::mipmaps, nullptr, nullptr, ""}, {Command::sharp_2d, nullptr, nullptr, ""},
                                   {Command::decode, nullptr, nullptr, ""}};
constexpr Entry kControllerPage[] = {{Command::invert, nullptr, nullptr, ""}, {Command::button_layout, nullptr, nullptr, ""}};
constexpr Entry kDeveloperPage[] = {{Command::gpu_stat, nullptr, nullptr, ""}, {Command::raster_skip, nullptr, nullptr, ""},
                                    {Command::dec_stat, nullptr, nullptr, ""}, {Command::vu_interp, nullptr, nullptr, ""},
                                    {Command::log_copy, nullptr, nullptr, ""}, {Command::none, "SESSION", "SESION", ""},
                                    {Command::session, nullptr, nullptr, ""}};
struct PageTable {
    const char *tab;
    const Entry *rows;
    int count;
};
constexpr PageTable kPages[] = {{"GAME", kGamePage, static_cast<int>(sizeof(kGamePage) / sizeof(kGamePage[0]))},
                                {"DISPLAY", kDisplayPage, static_cast<int>(sizeof(kDisplayPage) / sizeof(kDisplayPage[0]))},
                                {"GRAPHICS", kGraphicsPage, static_cast<int>(sizeof(kGraphicsPage) / sizeof(kGraphicsPage[0]))},
                                {"CONTROLLER", kControllerPage, static_cast<int>(sizeof(kControllerPage) / sizeof(kControllerPage[0]))},
                                {"DEVELOPER", kDeveloperPage, static_cast<int>(sizeof(kDeveloperPage) / sizeof(kDeveloperPage[0]))}};
constexpr int kPageCount = static_cast<int>(sizeof(kPages) / sizeof(kPages[0]));

const char *page_tab(int page) { return kPages[page].tab; }
int page_row_count(int page) { return kPages[page].count; }
bool page_row_is_head(int page, int row) { return kPages[page].rows[row].head != nullptr; }
const char *page_row_head(int page, int row) { return spanish() ? kPages[page].rows[row].head_es : kPages[page].rows[row].head; }
Command page_row_command(int page, int row) { return kPages[page].rows[row].cmd; }
const char *page_row_key(int page, int row) { return kPages[page].rows[row].key; }
int page_selectable_count(int page) {
    int n = 0;
    for (int r = 0; r < kPages[page].count; ++r)
        if (!kPages[page].rows[r].head) ++n;
    return n;
}
int page_row_of_selectable(int page, int sel) {
    int seen = -1;
    for (int r = 0; r < kPages[page].count; ++r)
        if (!kPages[page].rows[r].head && ++seen == sel) return r;
    return 0;
}
int page_selectable_of_row(int page, int row) {
    int seen = -1;
    for (int r = 0; r <= row; ++r)
        if (!kPages[page].rows[r].head) ++seen;
    return seen;
}
constexpr int kVisibleRows = 11;  // lines of the keys page shown at once; the page scrolls
constexpr int kKeysPageChars = 58;

constexpr std::uint32_t rgba(int r, int g, int b, int a) {
    return static_cast<std::uint32_t>(r) | static_cast<std::uint32_t>(g) << 8 | static_cast<std::uint32_t>(b) << 16 | static_cast<std::uint32_t>(a) << 24;
}
// the colours of NyxBorn's launcher (and GitHub profile): GitHub's dark background, purple frame and bar, lilac text
constexpr std::uint32_t kPanel = rgba(13, 17, 23, 238), kFrame = rgba(168, 85, 247, 255), kTitle = rgba(192, 132, 252, 255),
                        kText = rgba(233, 213, 255, 255), kBar = rgba(168, 85, 247, 250), kBarText = rgba(255, 255, 255, 255),
                        kDim = rgba(139, 148, 158, 255), kBarDim = rgba(46, 16, 101, 255);
// the pixel-art touches: the title band (dark to mid purple), the stars on it, the shadow under the letters, the dashed lines
constexpr std::uint32_t kDeep = rgba(46, 16, 101, 255), kBandLow = rgba(88, 28, 135, 255), kStar = rgba(233, 213, 255, 255),
                        kLine = rgba(48, 54, 61, 255), kClear = rgba(0, 0, 0, 0);

std::uint32_t mix(std::uint32_t a, std::uint32_t b, int t, int n) {  // a to b, step t of n
    std::uint32_t out = 0;
    for (int sh = 0; sh < 32; sh += 8) {
        const int ca = static_cast<int>((a >> sh) & 0xFFu), cb = static_cast<int>((b >> sh) & 0xFFu);
        out |= static_cast<std::uint32_t>(ca + (cb - ca) * t / std::max(1, n)) << sh;
    }
    return out;
}

struct Canvas {
    Picture &p;
    void fill(int x, int y, int w, int h, std::uint32_t color) {
        const int x0 = std::max(0, x), y0 = std::max(0, y), x1 = std::min(p.width, x + w), y1 = std::min(p.height, y + h);
        for (int j = y0; j < y1; ++j) std::fill(p.rgba.begin() + j * p.width + x0, p.rgba.begin() + j * p.width + x1, color);
    }
    // the panel's frame: thick pixels in purple, with the corners cut off like an old console menu
    void frame_box(int s) {
        const int f = std::max(3, s + s / 2);
        fill(0, 0, p.width, f, kFrame);
        fill(0, p.height - f, p.width, f, kFrame);
        fill(0, 0, f, p.height, kFrame);
        fill(p.width - f, 0, f, p.height, kFrame);
        for (const int cx : {0, p.width - f})
            for (const int cy : {0, p.height - f}) fill(cx, cy, f, f, kClear);
    }
    // the title band: the purple of the launcher's sky in a few flat steps, with a handful of one-pixel stars
    void band(int y0, int h, int s) {
        const int f = std::max(3, s + s / 2), steps = 4;
        for (int i = 0; i < steps; ++i) fill(f, y0 + h * i / steps, p.width - 2 * f, h * (i + 1) / steps - h * i / steps, mix(kDeep, kBandLow, i, steps - 1));
        static const int kStars[][2] = {{7, 2}, {19, 5}, {31, 1}, {44, 4}, {58, 2}, {71, 6}, {83, 3}, {96, 1}, {109, 5}, {121, 2}, {134, 4}, {147, 1}};
        const int across = p.width / s;
        for (const auto &st : kStars) {
            const int sx = across - 4 - st[0] * across / 150;  // from the right, so the title on the left keeps clear
            if (sx * s <= p.width / 2 || st[1] * s >= h - 2 * s) continue;
            const int px = sx * s, py = y0 + st[1] * s, d = std::max(2, s);
            fill(px, py, d, d, kStar);
            if ((st[0] + st[1]) % 3 == 0) {  // every third one twinkles: a little cross
                fill(px - d, py, d, d, kTitle); fill(px + d, py, d, d, kTitle);
                fill(px, py - d, d, d, kTitle); fill(px, py + d, d, d, kTitle);
            }
        }
    }
    // the highlighted line: purple getting lighter to the right, in flat steps, and a pixel arrow in front of the text
    void bar(int x, int y, int w, int h, int s) {
        const int steps = 8;
        for (int i = 0; i < steps; ++i) fill(x + w * i / steps, y, w * (i + 1) / steps - w * i / steps, h, mix(kDeep, kBar, i + 2, steps + 1));
        const int ax = x + s, cy = y + h / 2;
        for (int k = 0; k < 3; ++k) fill(ax + k * s, cy - (5 - 2 * k) * s / 2, s, (5 - 2 * k) * s, kBarText);
    }
    // a dashed line, like the track line at the bottom of the launcher's header
    void dashes(int x, int y, int w, int s) {
        const int t = std::max(1, s / 2), d = 3 * s;
        for (int i = 0; x + i * d < x + w; ++i) fill(x + i * d, y, std::min(d, x + w - (x + i * d)), t, (i % 2) ? kLine : kFrame);
    }
    // letters with a shadow one font pixel down and right, so they read over any game picture
    void text_shadow(int x, int y, int s, const std::string &line, std::uint32_t color) {
        const int o = std::max(1, s / 2);
        text(x + o, y + o, s, line, kDeep);
        text(x, y, s, line, color);
    }
    // one letter is 5 x 8 pixels of the font, each `s` x `s` screen pixels; a letter is 6 font pixels wide with its gap
    void text(int x, int y, int s, const std::string &line, std::uint32_t color) {
        for (unsigned c : letters(line)) {
            const char *glyph = glyph_of(c);
            for (int row = 0; row < 8; ++row)
                for (int col = 0; col < 5; ++col)
                    if (glyph[row * 6 + col] == '#') fill(x + col * s, y + row * s, s, s, color);
            x += 6 * s;
        }
    }
};

std::string entry_text(Command c, const Values &v, bool quit_armed) {
    const std::string next_start = tr("  at the next start", "  al reiniciar");
    const std::string on = tr("on", "sí"), off = tr("off", "no");
    switch (c) {
    case Command::resume: return tr("Resume", "Continuar");
    case Command::save: return tr("Quick save", "Guardado rápido");
    case Command::load: return tr("Quick load", "Carga rápida");
    case Command::look: return tr("Picture look:  < ", "Estilo de imagen:  < ") + v.look + " >";
    case Command::scale: {
        const std::string now = std::to_string(v.scale_now) + "x";
        if (v.scale_locked) return tr("Resolution: ", "Resolución: ") + now + tr(" (set by PS2_SCALE)", " (fijada por PS2_SCALE)");
        return tr("Resolution:  < ", "Resolución:  < ") + std::to_string(v.scale_next) + "x >" + (v.scale_next != v.scale_now ? next_start : "");
    }
    case Command::sharp_2d: {
        static const char *const kNames[] = {"soft", "sharp", "sharpest"};
        static const char *const kNamesEs[] = {"suave", "nítido", "muy nítido"};
        const auto name = [](int n) { return (spanish() ? kNamesEs : kNames)[n >= 0 && n <= 2 ? n : 1]; };
        if (v.sharp_locked) return tr("Text and menus: ", "Textos y menús: ") + std::string(name(v.sharp_now)) + tr(" (set by PS2_SHARP_2D)", " (fijado por PS2_SHARP_2D)");
        return tr("Text and menus:  < ", "Textos y menús:  < ") + std::string(name(v.sharp_next)) + " >" + (v.sharp_next != v.sharp_now ? next_start : "");
    }
    case Command::vsync:
        return tr("Vertical sync:  < ", "Sincronización vertical:  < ") + (v.vsync_next ? on : off) + " >" + (v.vsync_next != v.vsync_now ? next_start : "");
    case Command::fullscreen: return tr("Full screen: ", "Pantalla completa: ") + (v.fullscreen ? on : off);
    case Command::deadzone: return tr("Stick dead zone:  < ", "Zona muerta de sticks:  < ") + std::to_string(v.deadzone) + "% >";
    case Command::invert: {
        static const char *const kEn[] = {"off", "left-right", "up-down", "both"};
        static const char *const kEs[] = {"no", "horizontal", "vertical", "ambos"};
        const int n = v.invert >= 0 && v.invert <= 3 ? v.invert : 0;
        return tr("Invert right stick:  < ", "Invertir stick derecho:  < ") + std::string(spanish() ? kEs[n] : kEn[n]) + " >";
    }
    case Command::button_layout:
        return tr("Button layout:  < ", "Botones:  < ") +
               std::string(v.button_layout == 1 ? tr("PlayStation positions (B = Cross)", "posiciones PlayStation (B = Cruz)")
                                                : tr("Switch labels (A = Cross)", "letras de Switch (A = Cruz)")) + " >";
    case Command::reverb: return tr("Sound reverb:  < ", "Reverberación:  < ") + (v.reverb_on ? on : off) + " >" + next_start;
    case Command::widescreen: return tr("Widescreen:  < ", "Pantalla panorámica:  < ") + (v.widescreen_on ? on : off) + " >" + next_start;
    case Command::pace:
        return tr("Frame rate:  < ", "Fotogramas:  < ") + std::string(v.pace == "60" ? tr("Double 60", "Dobles 60") : tr("Native 30", "Nativos 30")) + " >" + next_start;
    case Command::deinterlace: return tr("Deinterlacing:  < ", "Desentrelazado:  < ") + (v.deinterlace_on ? on : off) + " >" + next_start;
    case Command::renderer: return tr("Renderer:  < ", "Renderizador:  < ") + std::string(v.renderer_gpu ? "GPU" : tr("CPU software", "CPU por programa")) + " >" + next_start;
    case Command::mipmaps: return tr("Mipmaps:  < ", "Mipmaps:  < ") + (v.mipmaps_on ? on : off) + " >" + next_start;
    case Command::decode: return tr("Texture decode:  < ", "Decodificar texturas:  < ") + (v.decode_on ? on : off) + " >" + next_start;
    case Command::gpu_stat: return tr("Frame-rate readout:  < ", "Medidor de fotogramas:  < ") + (v.gpu_stat_on ? on : off) + " >" + next_start;
    case Command::raster_skip: return tr("Raster skip:  < ", "Saltar rasterizado:  < ") + (v.raster_skip_on ? on : off) + " >" + next_start;
    case Command::dec_stat: return tr("Decode cache stats:  < ", "Estadísticas de la caché:  < ") + (v.dec_stat_on ? on : off) + " >" + next_start;
    case Command::vu_interp: return tr("VU1 interpreter fallback:  < ", "VU1 por intérprete:  < ") + (v.vu_interp_on ? on : off) + " >" + next_start;
    case Command::log_copy: return tr("Keep log copy:  < ", "Guardar copia del registro:  < ") + (v.log_copy_on ? on : off) + " >" + next_start;
    case Command::session: return v.session;
    case Command::keys: return tr("Show keys", "Ver teclas");
    case Command::change_keys: return tr("Change keys", "Cambiar teclas");
    case Command::quit: return quit_armed ? tr("Really quit?  Enter / Cross again", "¿Salir de verdad?  Enter / X otra vez") : tr("Quit the game", "Salir del juego");
    default: return "";
    }
}

}  // namespace

void set_language(const std::string &code) { g_spanish = code.size() >= 2 && (code[0] == 'e' || code[0] == 'E') && (code[1] == 's' || code[1] == 'S'); }
bool spanish() { return g_spanish; }

int Menu::count() const { return page_ == Page::keys ? key_rows_ + 2 : page_selectable_count(page_index()); }

void Menu::fit() {
    const int shown = std::min(key_rows_, kVisibleRows);
    if (selected_ < key_rows_) {
        if (selected_ < top_) top_ = selected_;
        if (selected_ >= top_ + shown) top_ = selected_ - shown + 1;
    }
    top_ = std::clamp(top_, 0, std::max(0, key_rows_ - shown));
}

bool Menu::back() {
    if (page_ != Page::keys) return false;
    page_ = keys_parent_;
    selected_ = main_selected_;
    capturing_ = false;
    defaults_armed_ = false;
    return true;
}

void Menu::open() {
    open_ = true;
    quit_armed_ = false;
    page_ = Page::game;
    capturing_ = false;
    defaults_armed_ = false;
    top_ = 0;
    selected_ = 0;  // always starts on Resume, so a second press of the key that opened it gives the game back
}

void Menu::move(int delta) {
    quit_armed_ = false;
    defaults_armed_ = false;
    const int n = count();
    selected_ = (selected_ + delta % n + n) % n;
    if (page_ == Page::keys) fit();
}

void Menu::page_step(int delta) {
    if (page_ == Page::keys) return;
    quit_armed_ = false;
    defaults_armed_ = false;
    page_ = static_cast<Page>((page_index() + delta % kPageCount + kPageCount) % kPageCount);
    selected_ = 0;
}

Command Menu::choose() {
    if (page_ == Page::keys) {
        if (selected_ < key_rows_) {
            capturing_ = true;
            return Command::key_edit;
        }
        if (selected_ == key_rows_) {
            if (!defaults_armed_) {
                defaults_armed_ = true;  // asks once
                return Command::none;
            }
            defaults_armed_ = false;
            return Command::key_defaults;
        }
        back();
        return Command::none;
    }
    const Command c = page_row_command(page_index(), page_row_of_selectable(page_index(), selected_));
    if (c == Command::change_keys) {
        main_selected_ = selected_;
        keys_parent_ = page_;
        page_ = Page::keys;
        selected_ = 0;
        top_ = 0;
        capturing_ = false;
        defaults_armed_ = false;
        return c;
    }
    if (c != Command::quit) return c;
    if (quit_armed_) return c;
    quit_armed_ = true;  // asks once
    return Command::none;
}

Command Menu::side() const {
    if (page_ == Page::keys) return Command::none;
    const Command c = page_row_command(page_index(), page_row_of_selectable(page_index(), selected_));
    switch (c) {
    case Command::look: case Command::scale: case Command::sharp_2d: case Command::fullscreen: case Command::vsync:
    case Command::deadzone: case Command::invert: case Command::button_layout:
    case Command::reverb: case Command::widescreen: case Command::pace: case Command::deinterlace:
    case Command::renderer: case Command::mipmaps: case Command::decode:
    case Command::gpu_stat: case Command::raster_skip: case Command::dec_stat: case Command::vu_interp: case Command::log_copy:
        return c;
    default: return Command::none;
    }
}

bool Menu::select_at(int x, int y) {
    if (page_ == Page::keys) {
        if (capturing_ || entry_h_ <= 0 || x < entry_x_ || x >= entry_x_ + entry_w_) return false;
        int now = -1;
        if (y >= rows_y_ && y < rows_y_ + keys_shown_ * entry_h_) now = top_ + (y - rows_y_) / entry_h_;
        else if (y >= footer_y_ && y < footer_y_ + 2 * entry_h_) now = key_rows_ + (y - footer_y_) / entry_h_;
        if (now < 0) return false;
        if (now != selected_) defaults_armed_ = false;
        selected_ = now;
        return true;
    }
    const int rows = page_row_count(page_index());
    if (entry_h_ <= 0 || x < entry_x_ || x >= entry_x_ + entry_w_ || y < entry_y_ || y >= entry_y_ + rows * entry_h_) return false;
    const int row = (y - entry_y_) / entry_h_;
    if (page_row_is_head(page_index(), row)) return false;
    const int now = page_selectable_of_row(page_index(), row);
    if (now != selected_) quit_armed_ = false;
    selected_ = now;
    return true;
}

void Menu::draw_keys(int window_width, int window_height, const Values &values, Picture &out) {
    const std::string kTitleText = tr("Change keys - the game waits", "Cambiar teclas - el juego espera"),
                      kHint = tr("Enter / click: change a key     Esc / Circle: back", "Enter / clic: cambiar una tecla     Esc / Círculo: volver"),
                      kFixed = tr("Not usable: F1 F2 F5 F8 F9 F11 (the program's)", "No se pueden usar: F1 F2 F5 F8 F9 F11 (del programa)"),
                      kCapture = tr("Press a key or mouse button... (Esc: cancel)", "Pulsa una tecla o botón del ratón... (Esc: cancelar)");
    key_rows_ = static_cast<int>(values.key_rows.size());
    fit();
    const int n = key_rows_, shown = std::min(n, kVisibleRows);
    keys_shown_ = shown;
    const int pad = 8, bar_h = 12, bar_pad = 5, label_chars = 18, keys_chars = 30;
    const int units_w = 2 * pad + 2 * bar_pad + kKeysPageChars * 6;
    const int units_h = pad + 8 + 12 + shown * bar_h + 3 + 2 * bar_h + 11 + 12 + 12 + 8 + pad;
    const int s = std::clamp(std::min(window_height * 4 / 5 / units_h, window_width * 23 / 25 / units_w), 1, 6);
    out.width = units_w * s;
    out.height = units_h * s;
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(0, (window_height - out.height) / 2);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, kPanel);
    Canvas c{out};
    c.band(0, (pad + 8 + 5) * s, s);
    c.frame_box(s);
    const auto fit_text = [](const std::string &t, std::size_t max) { return t.size() <= max ? t : t.substr(0, max - 3) + "..."; };
    const int text_x = (pad + bar_pad) * s, inner_w = out.width - 2 * pad * s;
    int y = pad * s;
    c.text_shadow(text_x, y, s, kTitleText, kBarText);
    if (n > shown) {
        const std::string where = std::to_string(top_ + 1) + "-" + std::to_string(top_ + shown) + tr(" of ", " de ") + std::to_string(n);
        c.text(out.width - text_x - width_of(where) * 6 * s + s, y, s, where, kStar);
    }
    y += 8 * s + 6 * s;
    c.dashes(pad * s, y, inner_w, s);
    y += 6 * s;
    entry_x_ = out.x + pad * s;
    entry_w_ = inner_w;
    entry_h_ = bar_h * s;
    rows_y_ = out.y + y;
    const auto line = [&](int index, const std::string &left, const std::string &right) {
        const bool lit = index == selected_;
        if (lit) c.bar(pad * s, y, inner_w, bar_h * s, s);
        if (lit) {
            c.text_shadow(text_x, y + 2 * s, s, left, kBarText);
            if (!right.empty()) c.text_shadow(text_x + (label_chars + 1) * 6 * s, y + 2 * s, s, fit_text(right, keys_chars), kBarText);
        } else {
            c.text(text_x, y + 2 * s, s, left, kText);
            if (!right.empty()) c.text(text_x + (label_chars + 1) * 6 * s, y + 2 * s, s, fit_text(right, keys_chars), kText);
        }
        y += bar_h * s;
    };
    for (int r = 0; r < shown; ++r) {
        const int index = top_ + r;
        const Values::KeyRow &row = values.key_rows[index];
        if (index == selected_ && capturing_) line(index, kCapture, "");
        else line(index, row.label, row.keys);
    }
    y += 3 * s;
    footer_y_ = out.y + y;
    line(n, defaults_armed_ ? tr("Really put back the default keys?  Enter / Cross again", "¿Volver a las teclas de fábrica?  Enter / X otra vez")
                            : tr("Put back the default keys", "Volver a las teclas de fábrica"),
         "");
    line(n + 1, tr("Back", "Volver"), "");
    y += 5 * s;
    c.dashes(pad * s, y, inner_w, s);
    y += 6 * s;
    c.text(text_x, y, s, fit_text(values.key_note, kKeysPageChars), kTitle);
    y += 12 * s;
    c.text(text_x, y, s, kHint, kDim);
    y += 12 * s;
    c.text(text_x, y, s, kFixed, kDim);
}

void Menu::draw(int window_width, int window_height, const Values &values, Picture &out) {
    if (page_ == Page::keys) {
        draw_keys(window_width, window_height, values, out);
        return;
    }
    const std::string kTitleText = tr("Quick menu - the game waits", "Menú rápido - el juego espera"),
                      kHint = tr("Enter / Cross: OK     L / R: page     F1 / Esc / Circle: back", "Enter / X: aceptar     L / R: página     F1 / Esc / Círculo: volver   < >: cambiar");
    const int page = page_index(), rows = page_row_count(page), sel_row = page_row_of_selectable(page, selected_);
    std::string lines[8], tabs;
    for (int p = 0; p < kPageCount; ++p) {
        if (p) tabs += "  ";
        tabs += page_tab(p);
    }
    std::size_t chars = static_cast<std::size_t>(std::max({width_of(kTitleText), width_of(kHint), width_of(tabs)}));
    for (int r = 0; r < rows; ++r) {
        if (page_row_is_head(page, r)) continue;
        lines[r] = entry_text(page_row_command(page, r), values, quit_armed_);
        chars = std::max(chars, static_cast<std::size_t>(width_of(lines[r])) + 5);  // room for the dim key at the right end
    }
    // everything in font pixels first; one font pixel is `s` window pixels, as big as fits in about 80 % of the window
    const int pad = 8, bar_h = 14, bar_pad = 5;
    const int units_w = 2 * pad + 2 * bar_pad + static_cast<int>(chars) * 6;
    const int units_h = 2 * pad + 8 + 6 + 8 + 6 + 6 + rows * bar_h + 5 + 6 + 8;
    const int s = std::clamp(std::min(window_height * 4 / 5 / units_h, window_width * 23 / 25 / units_w), 1, 6);
    out.width = units_w * s;
    out.height = units_h * s;
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(0, (window_height - out.height) / 2);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, kPanel);
    Canvas c{out};
    c.band(0, (pad + 8 + 5) * s, s);
    c.frame_box(s);
    int y = pad * s;
    c.text_shadow((pad + bar_pad) * s, y, s, kTitleText, kBarText);
    y += 8 * s + 6 * s;
    // the page tabs: the page being shown in the title's white, the rest dim; L and R move between them
    {
        int tx = (pad + bar_pad) * s;
        for (int p = 0; p < kPageCount; ++p) {
            const std::string tab = page_tab(p);
            c.text_shadow(tx, y, s, tab, p == page ? kBarText : kDim);
            tx += (width_of(tab) + 2) * 6 * s;
        }
    }
    y += 8 * s + 6 * s;
    c.dashes(pad * s, y, out.width - 2 * pad * s, s);
    y += 6 * s;
    entry_x_ = out.x + pad * s;
    entry_y_ = out.y + y;
    entry_w_ = out.width - 2 * pad * s;
    entry_h_ = bar_h * s;
    for (int r = 0; r < rows; ++r) {
        if (page_row_is_head(page, r)) {
            c.text((pad + bar_pad) * s, y + 3 * s, s, page_row_head(page, r), kDim);
            y += bar_h * s;
            continue;
        }
        const bool lit = r == sel_row;
        if (lit) c.bar(pad * s, y, out.width - 2 * pad * s, bar_h * s, s);
        if (lit) c.text_shadow((pad + bar_pad) * s, y + 3 * s, s, lines[r], kBarText);
        else c.text((pad + bar_pad) * s, y + 3 * s, s, lines[r], kText);
        const std::string key = page_row_key(page, r);
        if (!key.empty()) c.text(out.width - (pad + bar_pad) * s - static_cast<int>(key.size()) * 6 * s + s, y + 3 * s, s, key, lit ? kStar : kDim);
        y += bar_h * s;
    }
    y += 5 * s;
    c.dashes(pad * s, y, out.width - 2 * pad * s, s);
    y += 6 * s;
    c.text((pad + bar_pad) * s, y, s, kHint, kTitle);
}

void Menu::draw_note(int window_width, int window_height, const std::string &text, Picture &out) {
    const int pad = 5;
    const int units_w = 2 * pad + width_of(text) * 6, units_h = 2 * pad + 8;
    const int s = std::clamp(std::min(window_height / 240, window_width * 9 / 10 / units_w), 1, 6);
    out.width = units_w * s;
    out.height = units_h * s;
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(0, window_height / 20);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, kPanel);
    Canvas c{out};
    c.frame_box(s);
    c.text_shadow(pad * s, pad * s, s, text, kStar);
}

}  // namespace quickmenu
