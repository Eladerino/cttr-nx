#include "quickmenu.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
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
// the engine's own (look, scale, sharp, invert), config.txt rows go through the campaign config layer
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
constexpr Entry kDisplayPage[] = {{Command::widescreen, nullptr, nullptr, ""},
                                  {Command::look, nullptr, nullptr, "F2"},     {Command::pace, nullptr, nullptr, ""},
                                  {Command::deinterlace, nullptr, nullptr, ""}, {Command::menu_style, nullptr, nullptr, ""}};
// GRAPHICS section heads (design depth §2): RENDERER covers renderer / scale / gpu_clock (the clock is a hardware
// control, not picture-shaping, so it moves up from last to third); PICTURE covers mipmaps / sharp_2d / decode.
// Heads reuse the existing Entry shape (Command::none + head/head_es), exactly like GAME's SOUND and DEVELOPER's SESSION.
constexpr Entry kGraphicsPage[] = {{Command::none, "RENDERER", "RENDERER", ""},
                                   {Command::renderer, nullptr, nullptr, ""}, {Command::scale, nullptr, nullptr, ""},
                                   {Command::gpu_clock, nullptr, nullptr, ""},
                                   {Command::none, "PICTURE", "PICTURE", ""},
                                   {Command::mipmaps, nullptr, nullptr, ""}, {Command::sharp_2d, nullptr, nullptr, ""},
                                   {Command::decode, nullptr, nullptr, ""}};
// CONTROLLER rows are class A (immediate + write-through): menu_command() updates g_keys at once and
// rewrites keys.ini at once, and the pad path reads g_keys live every poll, so the running game feels
// the change at once. (The class-B config.txt rows, by contrast, take effect at the next start.)
constexpr Entry kControllerPage[] = {{Command::deadzone, nullptr, nullptr, ""}, {Command::invert, nullptr, nullptr, ""},
                                     {Command::button_layout, nullptr, nullptr, ""}};
constexpr Entry kDeveloperPage[] = {{Command::gpu_stat, nullptr, nullptr, ""}, {Command::raster_skip, nullptr, nullptr, ""},
                                    {Command::dec_stat, nullptr, nullptr, ""}, {Command::vu_interp, nullptr, nullptr, ""},
                                    {Command::vu_check, nullptr, nullptr, ""}, {Command::none, "SESSION", "SESION", ""},
                                    {Command::session, nullptr, nullptr, ""}};
// CHEATS page (Step 5, last page after DEVELOPER; #22 added in stage-menu6): the 9 verified-address rows
// (verification §3) plus the CHEAT WARNINGS row. WARNINGS is the page's only persisted row; SESSION CHEATS
// are the hold/set rows; COMPLETION (PROGRESS) are the one-shot progress writes, each with its own
// confirmation. 13 entries (3 heads), so the page bottom is 202 font px — the tallest page, which sets
// body_h in draw(). Blocked rows are NOT here: #1-6 (flag addresses unknown), #7/#15 (excluded),
// #17-21 (addresses unknown). #22 (PSP content unlock) is the last COMPLETION row: a CHEATS row,
// NOT install-time — its install-time patches_run.txt line is removed (see
// extractor/src/setup_core.cpp) and this one-shot row owns it now.
constexpr Entry kCheatsPage[] = {{Command::none, "WARNINGS", "ADVERTENCIAS", ""},
                                 {Command::cheat_warnings, nullptr, nullptr, ""},
                                 {Command::none, "SESSION CHEATS", "TRUCOS DE SESION", ""},
                                 {Command::cheat_coins_hold, nullptr, nullptr, ""},
                                 {Command::cheat_coins_max, nullptr, nullptr, ""},
                                 {Command::cheat_crystals, nullptr, nullptr, ""},
                                 {Command::cheat_movies, nullptr, nullptr, ""},
                                 {Command::none, "COMPLETION (PROGRESS)", "COMPLETADO (PROGRESO)", ""},
                                 {Command::cheat_tracks, nullptr, nullptr, ""},
                                 {Command::cheat_arenas, nullptr, nullptr, ""},
                                 {Command::cheat_dieoramas, nullptr, nullptr, ""},
                                 {Command::cheat_vehicles, nullptr, nullptr, ""},
                                 {Command::cheat_psp, nullptr, nullptr, ""}};
struct PageTable {
    const char *tab;
    const Entry *rows;
    int count;
};
constexpr PageTable kPages[] = {{"GAME", kGamePage, static_cast<int>(sizeof(kGamePage) / sizeof(kGamePage[0]))},
                                {"DISPLAY", kDisplayPage, static_cast<int>(sizeof(kDisplayPage) / sizeof(kDisplayPage[0]))},
                                {"GRAPHICS", kGraphicsPage, static_cast<int>(sizeof(kGraphicsPage) / sizeof(kGraphicsPage[0]))},
                                {"CONTROLLER", kControllerPage, static_cast<int>(sizeof(kControllerPage) / sizeof(kControllerPage[0]))},
                                {"DEVELOPER", kDeveloperPage, static_cast<int>(sizeof(kDeveloperPage) / sizeof(kDeveloperPage[0]))},
                                {"CHEATS", kCheatsPage, static_cast<int>(sizeof(kCheatsPage) / sizeof(kCheatsPage[0]))}};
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
// the v2 Pit Lane skin (OVERLAY-SKIN-SPEC.md §1.1): charcoal / orange / amber. Panel keeps alpha 238: it floats over the live game picture.
constexpr std::uint32_t kPanel = rgba(20, 24, 29, 238), kPanel2 = rgba(28, 35, 43, 255), kFrame = rgba(255, 122, 26, 255),
                        kFrameDark = rgba(179, 79, 10, 255), kTitle = rgba(242, 245, 247, 255), kAccent = rgba(255, 122, 26, 255),
                        kAmber = rgba(255, 179, 71, 255), kText = rgba(215, 222, 229, 255), kBar = rgba(49, 66, 77, 255),
                        kBarTop = rgba(58, 77, 90, 255), kBarBottom = rgba(42, 56, 68, 255),  // Direction A: the band gradient (mock #3A4D5A -> #2A3844)
                        kBarText = rgba(242, 245, 247, 255), kDim = rgba(144, 159, 170, 255), kMuted = rgba(120, 131, 141, 255),
                        kHintText = rgba(185, 197, 206, 255), kEdge = rgba(49, 66, 77, 255), kTabBg = rgba(35, 43, 51, 255),
                        kTabHole = rgba(11, 13, 16, 255), kTabHoleEdge = rgba(74, 90, 102, 255), kChipBg = rgba(42, 51, 61, 255),
                        kBadgeBg = rgba(74, 46, 18, 255), kWumpaRed = rgba(227, 62, 43, 255), kWumpaLight = rgba(255, 138, 112, 255),
                        kWumpaDark = rgba(183, 42, 27, 255), kLeaf = rgba(88, 185, 71, 255), kClear = rgba(0, 0, 0, 0);
// The Cartoon look (PS2_MENU_STYLE=cartoon) adds only these: a warm dusk purple behind everything, a dark brown ink
// for every outline (the bold cartoon keyline), a cream sign for help, and a yellow-to-orange band for the selected row.
// All drawn by the port; nothing here is sampled from the game.
constexpr std::uint32_t kToonSkyTop = rgba(70, 46, 128, 246), kToonSkyBottom = rgba(34, 30, 86, 246), kToonSpot = rgba(84, 60, 146, 246),
                        kToonInk = rgba(44, 20, 12, 255), kToonShade = rgba(18, 10, 30, 200), kToonRows = rgba(50, 34, 100, 255),
                        kToonCream = rgba(255, 243, 214, 255), kToonCreamDark = rgba(232, 208, 160, 255), kToonBrown = rgba(78, 44, 24, 255),
                        kToonTan = rgba(150, 110, 78, 255), kToonYellow = rgba(255, 214, 58, 255), kToonOrange = rgba(255, 138, 28, 255),
                        kToonLabel = rgba(248, 240, 255, 255), kToonLilac = rgba(204, 190, 240, 255), kToonTab = rgba(104, 74, 164, 255),
                        kToonRed = rgba(222, 62, 40, 255), kToonRust = rgba(190, 78, 12, 255), kToonShine = rgba(255, 255, 255, 255),
                        kCrate = rgba(196, 122, 52, 255), kCrateDark = rgba(110, 58, 22, 255), kCrateLight = rgba(236, 170, 92, 255);

// --- Wumpa selection marker: loaded at runtime from the user's own game files ---
// No bundled art: the marker is the game's own hud_wpn_icon_wumpa.png, read out of the
// disc image the launcher already passes to the engine (switch_entry.cpp hands it over as
// the --disc argument, "/switch/cttr-ps2/games/cttr_us/disc.iso" — there is no environment
// key for it, so that path is the default here; PS2_DISC is only an optional override).
// Reference: ISO /ADVENT/ADVENT1.RCF, Cement entry hash 0e015d29, texture
// hud_wpn_icon_wumpa.png, 32x32, 8-bit palettized, Pure3D chunks 0x19001 (Image descriptor)
// + 0x19002 (Image Data: 16-byte header + P3DI + u32 ver + w + h + bpp + f1 + f2 + palette +
// pixel indices, row-major), palette 1024 B, RGBA order, alpha 7-bit 0..128 (128 = opaque).
// Cement: header @0x20 version 0x1000102, @0x38 entry count N, @0x3c entries of 12 B
// (u32 hash, u32 offset, u32 size), offsets relative to the RCF start.
// The 32x32 carries a stipple overlay, so the icon is de-stippled the same way the desk
// reconstruction was: colour from the fully-opaque (a=128) pixels only, output alpha =
// opaque coverage box-averaged 32x32 -> 21x21, thresholded (0 below 0.15 coverage, 255
// above 0.60, linear ramp between), then a core+dilation cleanup (solid core flood-filled
// from the disc centre, keep = core + 1-px ring, isolated speckles outside zeroed).
// Any failure (no disc, ISO walk fails, entry/texture not found, decode fails) falls back
// to the drawn marker in Canvas::wumpa(). The load is attempted once and cached (success
// or failure) — the disc is never re-read every frame. Only standard headers; the ISO walk
// is minimal and inline here (the extractor's iso9660 reader is not among the NRO's host
// sources, so reusing it would need a build-list change).
constexpr int kWumpaIconW = 21;
constexpr int kWumpaIconH = 21;
constexpr std::uint32_t kWumpaCementHash = 0x0e015d29u;

std::uint32_t rd32le(const unsigned char *p) {
    return static_cast<std::uint32_t>(p[0]) | static_cast<std::uint32_t>(p[1]) << 8 |
           static_cast<std::uint32_t>(p[2]) << 16 | static_cast<std::uint32_t>(p[3]) << 24;
}
bool read_at(std::FILE *f, long off, unsigned char *dst, std::size_t n) {
    if (std::fseek(f, off, SEEK_SET) != 0) return false;
    return std::fread(dst, 1, n, f) == n;
}
// Case-insensitive compare of an ISO9660 name (trailing ";1" stripped) against a segment.
bool iso_name_eq(const unsigned char *name, std::size_t len, const char *seg) {
    std::size_t n = len;
    if (n > 2 && name[n - 2] == ';' && name[n - 1] == '1') n -= 2;
    std::size_t i = 0;
    for (; seg[i] != '\0'; ++i) {
        if (i >= n) return false;
        unsigned char a = name[i], b = static_cast<unsigned char>(seg[i]);
        if (a >= 'a' && a <= 'z') a -= 'a' - 'A';
        if (b >= 'a' && b <= 'z') b -= 'a' - 'A';
        if (a != b) return false;
    }
    return i == n;
}
// Walk the ISO9660 directory tree for a path (e.g. ADVENT / ADVENT1.RCF). Returns the
// file's byte offset and size in the image. Only the primary volume descriptor is read;
// directory extents are bounded so a damaged image cannot ask for a huge allocation.
bool iso_find(std::FILE *f, const char *const *segs, int nseg, long &out_off, long &out_size) {
    unsigned char pvd[2048];
    if (!read_at(f, 16L * 2048, pvd, sizeof pvd)) return false;
    if (pvd[0] != 1 || std::memcmp(pvd + 1, "CD001", 5) != 0) return false;
    long dir_off = static_cast<long>(rd32le(pvd + 156 + 2));
    long dir_size = static_cast<long>(rd32le(pvd + 156 + 10));
    for (int s = 0; s < nseg; ++s) {
        if (dir_off < 0 || dir_size <= 0 || dir_size > 1024L * 1024) return false;
        std::vector<unsigned char> dir(static_cast<std::size_t>(dir_size));
        if (!read_at(f, dir_off * 2048, dir.data(), dir.size())) return false;
        bool found = false;
        long ent_off = 0, ent_size = 0;
        bool ent_dir = false;
        std::size_t pos = 0;
        while (pos < dir.size()) {
            const unsigned char len = dir[pos];
            if (len == 0) {  // padding: skip to the next sector boundary
                pos = (pos / 2048 + 1) * 2048;
                continue;
            }
            if (len < 33 || pos + len > dir.size()) return false;
            const std::size_t name_len = dir[pos + 32];
            if (33 + name_len > len) return false;
            if (name_len == 1 && (dir[pos + 33] == 0 || dir[pos + 33] == 1)) { pos += len; continue; }  // "." / ".."
            if (iso_name_eq(dir.data() + pos + 33, name_len, segs[s])) {
                ent_off = static_cast<long>(rd32le(dir.data() + pos + 2));
                ent_size = static_cast<long>(rd32le(dir.data() + pos + 10));
                ent_dir = (dir[pos + 25] & 0x02) != 0;
                found = true;
                break;
            }
            pos += len;
        }
        if (!found) return false;
        if (s + 1 < nseg && !ent_dir) return false;
        dir_off = ent_off;
        dir_size = ent_size;
    }
    if (dir_off < 0 || dir_size < 0) return false;
    out_off = dir_off * 2048;
    out_size = dir_size;
    return true;
}
// De-stipple the decoded 32x32 RGBA (alpha 7-bit, 0..128) down to the 21x21 marker slot.
void wumpa_destipple(const unsigned char *px32, std::uint32_t *out21) {
    struct Pix { double r, g, b, a; };
    Pix out[kWumpaIconW * kWumpaIconH];
    for (int oy = 0; oy < kWumpaIconH; ++oy) {
        const double y0 = oy * 32.0 / kWumpaIconH, y1 = (oy + 1) * 32.0 / kWumpaIconH;
        for (int ox = 0; ox < kWumpaIconW; ++ox) {
            const double x0 = ox * 32.0 / kWumpaIconW, x1 = (ox + 1) * 32.0 / kWumpaIconW;
            double sr = 0, sg = 0, sb = 0, cov = 0, area = 0;
            for (int iy = static_cast<int>(y0); iy < 32 && iy <= static_cast<int>(y1); ++iy) {
                const double wy = std::min(y1, iy + 1.0) - std::max(y0, static_cast<double>(iy));
                if (wy <= 0) continue;
                for (int ix = static_cast<int>(x0); ix < 32 && ix <= static_cast<int>(x1); ++ix) {
                    const double wx = std::min(x1, ix + 1.0) - std::max(x0, static_cast<double>(ix));
                    if (wx <= 0) continue;
                    const double wgt = wx * wy;
                    area += wgt;
                    const unsigned char *p = px32 + (static_cast<std::size_t>(iy) * 32 + static_cast<std::size_t>(ix)) * 4;
                    if (p[3] == 128) {
                        sr += p[0] * wgt;
                        sg += p[1] * wgt;
                        sb += p[2] * wgt;
                        cov += wgt;
                    }
                }
            }
            const double c = area > 0 ? cov / area : 0;
            double a8;
            if (c < 0.15) a8 = 0;
            else if (c > 0.60) a8 = 255;
            else a8 = std::floor(255.0 * (c - 0.15) / 0.45 + 0.5);
            Pix &o = out[static_cast<std::size_t>(oy) * kWumpaIconW + static_cast<std::size_t>(ox)];
            o.r = cov > 0 ? sr / cov : 0;
            o.g = cov > 0 ? sg / cov : 0;
            o.b = cov > 0 ? sb / cov : 0;
            o.a = a8;
        }
    }
    // Core = flood-fill over alpha >= 128 from the disc centre (8-neighbour); the seed
    // stays queued even when the centre pixel itself is below 128, so the core is the
    // solid region reachable from the centre. Keep = core + 1-px ring (alpha > 10);
    // anything else with alpha > 10 is an isolated speckle and is zeroed.
    bool core[kWumpaIconW * kWumpaIconH] = {};
    bool keep[kWumpaIconW * kWumpaIconH] = {};
    int stack[kWumpaIconW * kWumpaIconH];
    int top = 0;
    stack[top++] = 10 * kWumpaIconW + 10;
    if (out[10 * kWumpaIconW + 10].a >= 128) core[10 * kWumpaIconW + 10] = true;
    while (top > 0) {
        const int cur = stack[--top];
        const int cx = cur % kWumpaIconW, cy = cur / kWumpaIconW;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                if (dx == 0 && dy == 0) continue;
                const int nx = cx + dx, ny = cy + dy;
                if (nx < 0 || nx >= kWumpaIconW || ny < 0 || ny >= kWumpaIconH) continue;
                const int ni = ny * kWumpaIconW + nx;
                if (!core[ni] && out[static_cast<std::size_t>(ni)].a >= 128) {
                    core[ni] = true;
                    stack[top++] = ni;
                }
            }
    }
    for (int i = 0; i < kWumpaIconW * kWumpaIconH; ++i) {
        if (!core[i]) continue;
        keep[i] = true;
        const int cx = i % kWumpaIconW, cy = i / kWumpaIconW;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                const int nx = cx + dx, ny = cy + dy;
                if (nx < 0 || nx >= kWumpaIconW || ny < 0 || ny >= kWumpaIconH) continue;
                const int ni = ny * kWumpaIconW + nx;
                if (out[static_cast<std::size_t>(ni)].a > 10) keep[ni] = true;
            }
    }
    for (int i = 0; i < kWumpaIconW * kWumpaIconH; ++i) {
        Pix &o = out[static_cast<std::size_t>(i)];
        if (o.a > 10 && !keep[i]) o = Pix{0, 0, 0, 0};
        out21[i] = rgba(static_cast<int>(std::floor(o.r + 0.5)), static_cast<int>(std::floor(o.g + 0.5)),
                        static_cast<int>(std::floor(o.b + 0.5)), static_cast<int>(o.a));
    }
}
// Decode hud_wpn_icon_wumpa.png out of the driving-HUD .p3d held in one Cement entry.
// Chunk walk: top-level (u32 id, u32 size incl. header) pairs; a 0x19001 Image descriptor
// immediately followed by a 0x19002 Image Data chunk is a texture, and the descriptor
// carries the name (length byte at +12, name at +13, then 7 u32s: f1, w, h, bpp, a, b, c).
// Image Data: "P3DI" at +16, palette at +44 (1024 B for 8-bit), pixel indices after it.
bool wumpa_decode_p3d(const std::vector<unsigned char> &p3d, std::uint32_t *out21) {
    struct Chunk { std::size_t off; std::uint32_t id; };
    std::vector<Chunk> cl;
    std::size_t j = 0;
    while (j + 8 <= p3d.size()) {
        const std::uint32_t cid = rd32le(p3d.data() + j);
        const std::uint32_t csize = rd32le(p3d.data() + j + 4);
        if (csize < 8 || j + csize > p3d.size()) break;
        cl.push_back(Chunk{j, cid});
        j += csize;
    }
    for (std::size_t idx = 0; idx + 1 < cl.size(); ++idx) {
        if (cl[idx].id != 0x19001u || cl[idx + 1].id != 0x19002u) continue;
        const std::size_t dpos = cl[idx].off, cpos = cl[idx + 1].off;
        if (dpos + 13 > p3d.size()) continue;
        const std::size_t ln = p3d[dpos + 12];
        if (dpos + 13 + ln + 28 > p3d.size()) continue;
        std::string name(reinterpret_cast<const char *>(p3d.data() + dpos + 13), ln);
        const std::size_t nul = name.find('\0');
        if (nul != std::string::npos) name.resize(nul);  // name field may be NUL-padded
        if (name != "hud_wpn_icon_wumpa.png") continue;
        const std::size_t base = dpos + 13 + ln;
        const std::uint32_t w = rd32le(p3d.data() + base + 4);
        const std::uint32_t h = rd32le(p3d.data() + base + 8);
        const std::uint32_t bpp = rd32le(p3d.data() + base + 12);
        if (w != 32 || h != 32 || bpp != 8) return false;
        if (cpos + 44 + 1024 + 1024 > p3d.size()) return false;
        if (std::memcmp(p3d.data() + cpos + 16, "P3DI", 4) != 0) return false;
        unsigned char px32[32 * 32 * 4];
        const unsigned char *pal = p3d.data() + cpos + 44;
        const unsigned char *pix = pal + 1024;
        for (int i = 0; i < 32 * 32; ++i) {
            const unsigned char *e = pal + static_cast<std::size_t>(pix[i]) * 4;
            px32[static_cast<std::size_t>(i) * 4 + 0] = e[0];
            px32[static_cast<std::size_t>(i) * 4 + 1] = e[1];
            px32[static_cast<std::size_t>(i) * 4 + 2] = e[2];
            px32[static_cast<std::size_t>(i) * 4 + 3] = e[3];
        }
        wumpa_destipple(px32, out21);
        return true;
    }
    return false;
}
// Find the Cement entry by hash, read the .p3d, decode the texture. False on any failure.
bool wumpa_load_from_disc(std::FILE *f, std::uint32_t *out21) {
    static const char *const segs[] = {"ADVENT", "ADVENT1.RCF"};
    long rcf_off = 0, rcf_size = 0;
    if (!iso_find(f, segs, 2, rcf_off, rcf_size)) return false;
    if (rcf_size < 0x40) return false;
    unsigned char head[0x40];
    if (!read_at(f, rcf_off, head, sizeof head)) return false;
    if (rd32le(head + 0x20) != 0x1000102u) return false;
    const std::uint32_t count = rd32le(head + 0x38);
    if (count == 0 || count > 100000) return false;
    std::vector<unsigned char> table(static_cast<std::size_t>(count) * 12);
    if (!read_at(f, rcf_off + 0x3c, table.data(), table.size())) return false;
    long ent_off = -1, ent_size = -1;
    for (std::uint32_t i = 0; i < count; ++i) {
        const unsigned char *e = table.data() + static_cast<std::size_t>(i) * 12;
        if (rd32le(e) == kWumpaCementHash) {
            ent_off = static_cast<long>(rd32le(e + 4));
            ent_size = static_cast<long>(rd32le(e + 8));
            break;
        }
    }
    if (ent_off < 0 || ent_size <= 0 || ent_size > 64L * 1024 * 1024) return false;
    if (ent_off + ent_size > rcf_size) return false;
    std::vector<unsigned char> p3d(static_cast<std::size_t>(ent_size));
    if (!read_at(f, rcf_off + ent_off, p3d.data(), p3d.size())) return false;
    return wumpa_decode_p3d(p3d, out21);
}
bool wumpa_try_load(std::uint32_t *out21) {
    const char *paths[3];
    int npaths = 0;
    if (const char *env = std::getenv("PS2_DISC")) paths[npaths++] = env;
    paths[npaths++] = "/switch/cttr-ps2/games/cttr_us/disc.iso";
    paths[npaths++] = "sdmc:/switch/cttr-ps2/games/cttr_us/disc.iso";
    for (int i = 0; i < npaths; ++i) {
        std::FILE *f = std::fopen(paths[i], "rb");
        if (!f) continue;
        const bool ok = wumpa_load_from_disc(f, out21);
        std::fclose(f);
        if (ok) return true;
    }
    return false;
}
// Lazy, cached load: attempted once (success or failure), then the cached result is used.
const std::uint32_t *wumpa_icon() {
    struct State {
        bool attempted = false, ok = false;
        std::uint32_t icon[kWumpaIconW * kWumpaIconH] = {};
    };
    static State st;
    if (!st.attempted) {
        st.attempted = true;
        st.ok = wumpa_try_load(st.icon);
    }
    return st.ok ? st.icon : nullptr;
}

struct Canvas {
    Picture &p;
    void fill(int x, int y, int w, int h, std::uint32_t color) {
        const int x0 = std::max(0, x), y0 = std::max(0, y), x1 = std::min(p.width, x + w), y1 = std::min(p.height, y + h);
        for (int j = y0; j < y1; ++j) std::fill(p.rgba.begin() + j * p.width + x0, p.rgba.begin() + j * p.width + x1, color);
    }
    // the panel's frame: thick pixels in purple, with the corners cut off like an old console menu
    void frame_box(int s) {
        const int f = s;  // E12: 2 window px at s = 2, matching the mock's 2 px border
        fill(0, 0, p.width, f, kFrame);
        fill(0, p.height - f, p.width, f, kFrame);
        fill(0, 0, f, p.height, kFrame);
        fill(p.width - f, 0, f, p.height, kFrame);
        for (const int cx : {0, p.width - f})
            for (const int cy : {0, p.height - f}) fill(cx, cy, f, f, kClear);
    }
    // the highlighted line: a flat band (E7). No gradient, no arrow, anywhere (MENU-DESIGN.md §5).
    void bar(int x, int y, int w, int h, int s) {
        (void)s;
        fill(x, y, w, h, kBar);
    }
    // a stadium capsule: the end-cap circle equation, one 1-px row at a time, so the
    // silhouette is exact to (x, y, w, h) — disc() + fill() cannot hit an even height
    // exactly (a r=14 disc spans 29 rows, one stray row below the band), so the rows
    // are computed directly from the same circle equation. Each row spans the middle
    // fill plus the two cap circles at pixel-centre distance; with two colours the
    // rows interpolate top -> bottom (the band's stepped gradient). h must be even
    // (callers use 20/24/28); w must exceed h. All capsule colours are opaque.
    void capsule(int x, int y, int w, int h, std::uint32_t top, std::uint32_t bottom) {
        const int r = h / 2;
        for (int j = 0; j < h; ++j) {
            const double dy = (j + 0.5) - r;
            const double s = std::sqrt(std::max(0.0, static_cast<double>(r * r) - dy * dy));
            const int x0 = std::min(x + r, static_cast<int>(std::ceil(x + r - s - 0.5)));
            const int x1 = std::max(x + w - r, static_cast<int>(std::floor(x + w - r + s - 0.5)) + 1);
            const int t = h > 1 ? j : 0, d = h > 1 ? h - 1 : 1;
            const auto mix = [&](int a, int b) { return (a * (d - t) + b * t) / d; };
            const std::uint32_t col = static_cast<std::uint32_t>(mix(static_cast<int>(top & 0xFFu), static_cast<int>(bottom & 0xFFu))) |
                                      static_cast<std::uint32_t>(mix(static_cast<int>((top >> 8) & 0xFFu), static_cast<int>((bottom >> 8) & 0xFFu))) << 8 |
                                      static_cast<std::uint32_t>(mix(static_cast<int>((top >> 16) & 0xFFu), static_cast<int>((bottom >> 16) & 0xFFu))) << 16 |
                                      static_cast<std::uint32_t>(255) << 24;
            fill(x0, y + j, x1 - x0, 1, col);
        }
    }
    void capsule(int x, int y, int w, int h, std::uint32_t color) { capsule(x, y, w, h, color, color); }
    // a dashed line, alternating dark and orange (the keys page's separators)
    void dashes(int x, int y, int w, int s) {
        const int t = std::max(1, s / 2), d = 3 * s;
        for (int i = 0; x + i * d < x + w; ++i) fill(x + i * d, y, std::min(d, x + w - (x + i * d)), t, (i % 2) ? kEdge : kFrame);
    }
    // a filled disc, window-px centre and radius (lamps, tab holes)
    void disc(int cx, int cy, int r, std::uint32_t color) {
        for (int dy = -r; dy <= r; ++dy) {
            const int dx = static_cast<int>(std::sqrt(static_cast<double>(r * r - dy * dy)));
            fill(cx - dx, cy + dy, 2 * dx + 1, 1, color);
        }
    }
    // a filled ellipse, window-px centre and radii (the drawn Wumpa fallback)
    void ellipse(int cx, int cy, int rx, int ry, std::uint32_t color) {
        for (int dy = -ry; dy <= ry; ++dy) {
            const double f = std::sqrt(1.0 - static_cast<double>(dy * dy) / static_cast<double>(ry * ry));
            const int dx = static_cast<int>(rx * f);
            fill(cx - dx, cy + dy, 2 * dx + 1, 1, color);
        }
    }
    // a filled convex polygon, scanline fill. Points are window-px (x, y) pairs (the drawn Wumpa fallback's leaf).
    void poly(const int (*pts)[2], int n, std::uint32_t color) {
        int ymin = pts[0][1], ymax = pts[0][1];
        for (int i = 1; i < n; ++i) { ymin = std::min(ymin, pts[i][1]); ymax = std::max(ymax, pts[i][1]); }
        for (int y = ymin; y <= ymax; ++y) {
            int xmin = 0, xmax = 0;
            bool hit = false;
            for (int i = 0; i < n; ++i) {
                const int j = (i + 1) % n;
                const int y0 = pts[i][1], y1 = pts[j][1];
                if ((y0 <= y && y < y1) || (y1 <= y && y < y0)) {
                    const int x = pts[i][0] + (pts[j][0] - pts[i][0]) * (y - y0) / (y1 - y0);
                    if (!hit) { xmin = xmax = x; hit = true; }
                    xmin = std::min(xmin, x); xmax = std::max(xmax, x);
                }
            }
            if (hit) fill(xmin, y, xmax - xmin + 1, 1, color);
        }
    }
    // a dashed outline, 2 window px thick, 3 font px on / 3 font px off, gaps left unpainted (§1.5)
    void dash_rect(int x, int y, int w, int h, int s, std::uint32_t color) {
        const int d = 3 * s, t = 2;
        for (int i = 0, xx = x; xx < x + w; ++i, xx += d) {  // top and bottom edges
            if (i % 2) continue;
            const int seg = std::min(d, x + w - xx);
            fill(xx, y, seg, t, color);
            fill(xx, y + h - t, seg, t, color);
        }
        for (int i = 0, yy = y; yy < y + h; ++i, yy += d) {  // left and right edges
            if (i % 2) continue;
            const int seg = std::min(d, y + h - yy);
            fill(x, yy, t, seg, color);
            fill(x + w - t, yy, t, seg, color);
        }
    }
    // a 1:1 RGBA blit with per-pixel src-over blending (straight alpha, 8-bit
    // alpha already), clipped to the Picture like fill() — the real Wumpa marker
    // art (stage-menu6). Fully transparent source pixels leave the destination
    // untouched, so the panel behind the marker shows through the icon's corners.
    void blit(int dx, int dy, const std::uint32_t *icon, int iw, int ih) {
        const int x0 = std::max(0, dx), y0 = std::max(0, dy);
        const int x1 = std::min(p.width, dx + iw), y1 = std::min(p.height, dy + ih);
        for (int j = y0; j < y1; ++j) {
            for (int i = x0; i < x1; ++i) {
                const std::uint32_t s = icon[static_cast<std::size_t>(j - dy) * static_cast<std::size_t>(iw) + static_cast<std::size_t>(i - dx)];
                const int sa = static_cast<int>((s >> 24) & 0xFF);
                if (sa == 0) continue;
                const std::size_t at = static_cast<std::size_t>(j) * static_cast<std::size_t>(p.width) + static_cast<std::size_t>(i);
                if (sa == 255) { p.rgba[at] = s; continue; }
                const std::uint32_t d = p.rgba[at];
                const int da = static_cast<int>((d >> 24) & 0xFF);
                const auto blend = [](int sc, int dc, int a) { return (sc * a + dc * (255 - a)) / 255; };
                const int r = blend(static_cast<int>(s & 0xFF), static_cast<int>(d & 0xFF), sa);
                const int g = blend(static_cast<int>((s >> 8) & 0xFF), static_cast<int>((d >> 8) & 0xFF), sa);
                const int b = blend(static_cast<int>((s >> 16) & 0xFF), static_cast<int>((d >> 16) & 0xFF), sa);
                const int a = sa + da * (255 - sa) / 255;
                p.rgba[at] = static_cast<std::uint32_t>(r) | static_cast<std::uint32_t>(g) << 8 |
                             static_cast<std::uint32_t>(b) << 16 | static_cast<std::uint32_t>(a) << 24;
            }
        }
    }
    // the Wumpa selection marker (21 x 21 at the drawn fruit's box, top-left
    // (x + s, y + 2 * s); the menu runs at s = 2, so no resampling). The icon is loaded
    // at runtime from the user's own disc (see wumpa_icon() above) and blitted 1:1.
    // When the load fails — no disc on the host, the entry/texture is not found, the
    // decode fails — the marker is the drawn fruit from MENU-DESIGN.md §5 (red fruit
    // with a leaf; its colours are the skin's own, unlike the game's orange icon).
    // The start lights keep kWumpaRed/kLeaf as lamp colours either way.
    void wumpa(int x, int y, int s) {
        if (const std::uint32_t *icon = wumpa_icon()) {
            blit(x + s, y + 2 * s, icon, kWumpaIconW, kWumpaIconH);
            return;
        }
        const int cx = x + 6 * s, cy = y + 6 * s;
        ellipse(cx, cy + s, 5 * s, 5 * s, kWumpaRed);
        ellipse(cx + 2 * s, cy + 2 * s, 3 * s, 2 * s, kWumpaDark);
        ellipse(cx - 2 * s, cy - 2 * s, 2 * s, s, kWumpaLight);
        const int leaf[][2] = {{cx + 2 * s, cy - 6 * s}, {cx + 6 * s, cy - 7 * s}, {cx + 5 * s, cy - 3 * s}, {cx + s, cy - 4 * s}};
        poly(leaf, 4, kLeaf);
    }
    // letters with a shadow one font pixel down and right, so they read over any game picture
    void text_shadow(int x, int y, int s, const std::string &line, std::uint32_t color) {
        const int o = std::max(1, s / 2);
        text(x + o, y + o, s, line, kTabHole);  // kTabHole is the text-shadow colour (§1.1)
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
    // --- Cartoon look helpers ---
    // A rounded box, filled one row at a time from the corner circle (radius r), with a top-to-bottom colour mix.
    void round_fill(int x, int y, int w, int h, int r, std::uint32_t top, std::uint32_t bottom) {
        r = std::max(0, std::min(r, std::min(w, h) / 2));
        for (int j = 0; j < h; ++j) {
            int inset = 0;
            const int k = j < r ? r - j : (j >= h - r ? j - (h - r) + 1 : 0);
            if (k > 0) inset = r - static_cast<int>(std::sqrt(std::max(0.0, static_cast<double>(r * r) - (k - 0.5) * (k - 0.5))));
            const int d = h > 1 ? h - 1 : 1;
            const auto mix = [&](int sh) {
                const int a = static_cast<int>((top >> sh) & 0xFFu), b = static_cast<int>((bottom >> sh) & 0xFFu);
                return static_cast<std::uint32_t>((a * (d - j) + b * j) / d) << sh;
            };
            fill(x + inset, y + j, w - 2 * inset, 1, mix(0) | mix(8) | mix(16) | mix(24));
        }
    }
    void round_fill(int x, int y, int w, int h, int r, std::uint32_t color) { round_fill(x, y, w, h, r, color, color); }
    // The cartoon box: a soft shadow down-right, a dark ink outline t thick, then the face. Every panel, tab and chip
    // in the Cartoon look is one of these, which is most of what makes it read hand-inked rather than ruled.
    void toon_box(int x, int y, int w, int h, int r, int t, std::uint32_t face_top, std::uint32_t face_bottom, int shadow) {
        if (shadow > 0) round_fill(x + shadow, y + shadow, w, h, r, kToonShade);
        round_fill(x, y, w, h, r, kToonInk);
        round_fill(x + t, y + t, w - 2 * t, h - 2 * t, std::max(0, r - t), face_top, face_bottom);
    }
    void toon_box(int x, int y, int w, int h, int r, int t, std::uint32_t face, int shadow) { toon_box(x, y, w, h, r, t, face, face, shadow); }
    // Bubble letters: every lit pixel of the 5 x 8 font becomes a disc, so the pixel font reads as fat, rounded, inked
    // lettering. Three passes: a shadow, the ink outline, then the face. `bounce` lifts every other letter by that many
    // window px and `tilt` (window px per letter) walks the baseline up or down, for the hand-lettered wobble.
    // Advance stays 6 font px, so width_of() still measures it.
    void bubble(int x, int y, int s, const std::string &line, std::uint32_t face, int bounce = 0, int tilt = 0) {
        const int rf = std::max(1, s * 6 / 10), ri = rf + std::max(1, s / 2), sh = std::max(1, s / 2);
        for (int pass = 0; pass < 3; ++pass) {
            int lx = x, i = 0;
            for (unsigned c : letters(line)) {
                const char *glyph = glyph_of(c);
                const int ly = y + ((i % 2) ? -bounce : 0) + i * tilt;
                for (int row = 0; row < 8; ++row)
                    for (int col = 0; col < 5; ++col) {
                        if (glyph[row * 6 + col] != '#') continue;
                        const int cx = lx + col * s + s / 2, cy = ly + row * s + s / 2;
                        if (pass == 0) disc(cx + sh, cy + sh, ri, kToonShade);
                        else if (pass == 1) disc(cx, cy, ri, kToonInk);
                        else {  // the face: the pixel square plus a disc, so neighbouring pixels always merge (no dotted look)
                            fill(lx + col * s, ly + row * s, s, s, face);
                            disc(cx, cy, rf, face);
                        }
                    }
                lx += 6 * s;
                ++i;
            }
        }
    }
    // a lamp with an ink ring and a white glint, top-left (the start lights, toon style)
    void toon_lamp(int cx, int cy, int r, std::uint32_t color, int s) {
        disc(cx, cy, r + std::max(1, s / 2), kToonInk);
        disc(cx, cy, r, color);
        disc(cx - r / 3, cy - r / 3, std::max(1, r / 3), kToonShine);
    }
    // a little wooden crate, inked (the tab's page number sits on it)
    void crate(int bx, int by, int bw, int s) {
        round_fill(bx, by, bw, bw, s, kToonInk);
        round_fill(bx + s / 2 + 1, by + s / 2 + 1, bw - s - 2, bw - s - 2, s / 2, kCrate);
        fill(bx + s, by + s, bw - 2 * s, std::max(1, s / 2), kCrateLight);
        fill(bx + s, by + bw / 2, bw - 2 * s, std::max(1, s / 3), kCrateDark);
        for (const int cx : {bx + s, bx + bw - 2 * s})
            for (const int cy : {by + s, by + bw - 2 * s}) fill(cx, cy, s, s, kCrateDark);
    }
};

// The skin splits each row into a label, an optional value chip and an optional RESTART badge (§1.8 / E9).
// entry_text() used to return one combined string ("Renderer:  < GPU >  at the next start"); the label part
// lives here now, the value part in entry_value(), and the badge in has_restart_badge(). No row, key or value
// semantics change: the same strings, the same next/now comparisons, only the layout differs.
std::string entry_label(Command c, const Values &v, bool quit_armed) {
    switch (c) {
    case Command::resume: return tr("Resume", "Continuar");
    case Command::save: return tr("Quick save", "Guardado rápido");
    case Command::load: return tr("Quick load", "Carga rápida");
    case Command::look: return tr("Picture look", "Estilo de imagen");
    case Command::scale: return tr("Resolution", "Resolución");
    case Command::sharp_2d: return tr("Text and menus", "Textos y menús");
    case Command::fullscreen: return tr("Full screen", "Pantalla completa");
    case Command::deadzone: return tr("Stick dead zone", "Zona muerta de sticks");
    case Command::invert: return tr("Invert right stick", "Invertir stick derecho");
    case Command::button_layout: return tr("Button layout", "Botones");
    case Command::reverb: return tr("Sound reverb", "Reverberación");
    case Command::widescreen: return tr("Widescreen", "Pantalla panorámica");
    case Command::pace: return tr("Frame rate", "Fotogramas");
    case Command::deinterlace: return tr("Deinterlacing", "Desentrelazado");
    case Command::menu_style: return tr("Menu look", "Estilo del menú");
    case Command::renderer: return tr("Renderer", "Renderizador");
    case Command::mipmaps: return tr("Mipmaps", "Mipmaps");
    case Command::decode: return tr("Texture decode", "Decodificar texturas");
    case Command::gpu_clock: return tr("GPU clock", "Reloj de GPU");
    case Command::gpu_stat: return tr("Frame-rate readout", "Medidor de fotogramas");
    case Command::raster_skip: return tr("Raster skip", "Saltar rasterizado");
    case Command::dec_stat: return tr("Decode cache stats", "Estadísticas de la caché");
    case Command::vu_interp: return tr("VU1 interpreter fallback", "VU1 por intérprete");
    case Command::vu_check: return tr("VU check", "Comprobación VU");
    // Cheats page (Step 5): the progress rows show their armed question while armed (Quit-arm pattern —
    // the first press arms, the second fires); every other row shows its plain label.
    case Command::cheat_warnings: return tr("Cheat warnings", "Avisos de trucos");
    case Command::cheat_coins_hold: return tr("Infinite coins", "Monedas infinitas");
    case Command::cheat_coins_max: return tr("Max coins", "Monedas al máximo");
    case Command::cheat_crystals: return tr("All Power Crystals", "Todos los cristales de poder");
    case Command::cheat_movies: return tr("Unlock all movies", "Todas las películas");
    case Command::cheat_tracks:
        return v.cheat_armed == c ? tr("Really unlock all tracks?  Cross again", "¿Completar los circuitos?  X otra vez")
                                  : tr("All tracks completed", "Circuitos completados");
    case Command::cheat_arenas:
        return v.cheat_armed == c ? tr("Really unlock all arenas?  Cross again", "¿Completar las arenas?  X otra vez")
                                  : tr("All arenas completed", "Arenas completadas");
    case Command::cheat_dieoramas:
        return v.cheat_armed == c ? tr("Really collect all Die-O-Ramas?  Cross again", "¿Recoger los Die-O-Ramas?  X otra vez")
                                  : tr("All Die-O-Ramas collected", "Die-O-Ramas recogidos");
    case Command::cheat_vehicles:
        return v.cheat_armed == c ? tr("Really unlock all vehicles?  Cross again", "¿Desbloquear los vehículos?  X otra vez")
                                  : tr("All vehicles unlocked", "Vehículos desbloqueados");
    case Command::cheat_psp:
        return v.cheat_armed == c ? tr("Really unlock PSP content?  Cross again", "¿Desbloquear el contenido de PSP?  X otra vez")
                                  : tr("PSP content unlock", "Contenido de PSP");
    case Command::session: return v.session;
    case Command::keys: return tr("Show keys", "Ver teclas");
    case Command::change_keys: return tr("Change keys", "Cambiar teclas");
    case Command::quit: return quit_armed ? tr("Really quit?  Cross again", "¿Salir de verdad?  X otra vez") : tr("Quit the game", "Salir del juego");
    default: return "";
    }
}

std::string entry_value(Command c, const Values &v) {
    const std::string on = tr("on", "sí"), off = tr("off", "no");
    switch (c) {
    case Command::look: return "< " + v.look + " >";
    case Command::scale: {
        const std::string now = std::to_string(v.scale_now) + "x";
        if (v.scale_locked) return now + tr(" (set by PS2_SCALE)", " (fijada por PS2_SCALE)");
        return "< " + std::to_string(v.scale_next) + "x >";
    }
    case Command::sharp_2d: {
        static const char *const kNames[] = {"soft", "sharp", "sharpest"};
        static const char *const kNamesEs[] = {"suave", "nítido", "muy nítido"};
        const auto name = [](int n) { return (spanish() ? kNamesEs : kNames)[n >= 0 && n <= 2 ? n : 1]; };
        if (v.sharp_locked) return std::string(name(v.sharp_now)) + tr(" (set by PS2_SHARP_2D)", " (fijado por PS2_SHARP_2D)");
        return "< " + std::string(name(v.sharp_next)) + " >";
    }
    case Command::fullscreen: return v.fullscreen ? on : off;
    case Command::deadzone: return "< " + std::to_string(v.deadzone) + "% >";
    case Command::invert: {
        static const char *const kEn[] = {"off", "left-right", "up-down", "both"};
        static const char *const kEs[] = {"no", "horizontal", "vertical", "ambos"};
        const int n = v.invert >= 0 && v.invert <= 3 ? v.invert : 0;
        return "< " + std::string(spanish() ? kEs[n] : kEn[n]) + " >";
    }
    case Command::button_layout:
        return "< " + std::string(v.button_layout == 1 ? tr("PlayStation positions", "Posiciones PlayStation") : tr("Switch labels", "Letras de Switch")) + " >";
    case Command::reverb: return "< " + (v.reverb_on ? on : off) + " >";
    case Command::widescreen: return "< " + (v.widescreen_on ? on : off) + " >";
    case Command::pace: return "< " + std::string(v.pace == "60" ? tr("Double 60", "Dobles 60") : tr("Native 30", "Nativos 30")) + " >";
    case Command::deinterlace: return "< " + (v.deinterlace_on ? on : off) + " >";
    case Command::menu_style: return "< " + std::string(v.menu_cartoon ? tr("Cartoon", "Animado") : tr("Classic", "Clásico")) + " >";
    case Command::renderer: return "< " + std::string(v.renderer_gpu ? "GPU" : tr("CPU software", "CPU por programa")) + " >";
    case Command::mipmaps: return "< " + (v.mipmaps_on ? on : off) + " >";
    case Command::decode: return "< " + (v.decode_on ? on : off) + " >";
    case Command::gpu_clock: {
        const std::string want = v.gpu_mhz.empty() ? std::string(tr("Stock", "De serie")) : v.gpu_mhz + " MHz";
        if (!v.gpu_mhz_now.empty() && v.gpu_mhz_now != v.gpu_mhz) return "< " + want + " > (" + tr("now ", "ahora ") + v.gpu_mhz_now + " MHz)";
        return "< " + want + " >";
    }
    case Command::gpu_stat: return "< " + (v.gpu_stat_on ? on : off) + " >";
    case Command::raster_skip: return "< " + (v.raster_skip_on ? on : off) + " >";
    case Command::dec_stat: return "< " + (v.dec_stat_on ? on : off) + " >";
    case Command::vu_interp: return "< " + (v.vu_interp_on ? on : off) + " >";
    case Command::vu_check: return "< " + (v.vu_check_on ? on : off) + " >";
    // Cheats page (Step 5): the two hold rows and the warnings row are CHECK rows with a value chip; the
    // one-shot rows are BUTTON rows with no chip (their action fires on choose()).
    case Command::cheat_warnings: return "< " + (v.cheat_warnings_on ? on : off) + " >";
    case Command::cheat_coins_hold: return "< " + (v.cheat_coins_hold_on ? on : off) + " >";
    case Command::cheat_movies: return "< " + (v.cheat_movies_on ? on : off) + " >";
    default: return "";
    }
}

// True for every class-B row (takes effect at the next start) and for scale / sharp_2d only while next != now.
// (gpu_clock is class B for persistence but applies at once, so it has no badge.)
// No cheat row has a badge: the warnings row is a live preference (it takes effect at the next page entry,
// not the next start) and every cheat toggle is session-only and live, never next-start.
// The badge replaces the old "  at the next start" / "  al reiniciar" suffix; the help panel's warn line uses the same predicate.
bool has_restart_badge(Command c, const Values &v) {
    switch (c) {
    case Command::reverb: case Command::widescreen: case Command::pace: case Command::deinterlace:
    case Command::renderer: case Command::mipmaps: case Command::decode:
    case Command::gpu_stat: case Command::raster_skip: case Command::dec_stat: case Command::vu_interp: case Command::vu_check:
        return true;
    case Command::scale: return !v.scale_locked && v.scale_next != v.scale_now;
    case Command::sharp_2d: return !v.sharp_locked && v.sharp_next != v.sharp_now;
    default: return false;
    }
}

// Help text for the help panel (spec §5; EN definitive, ES draft as written). One entry per Command; the SESSION row
// is special-cased in draw() (its body is Values::session, E10) and has no entry here.
std::string help_text(Command c) {
    switch (c) {
    case Command::resume: return tr("Back to the game. Nothing is changed.", "Vuelve al juego. No se cambia nada.");
    case Command::save: return tr("Save the game now. One slot.", "Guarda la partida ahora. Un hueco.");
    case Command::load: return tr("Load the quick save. Unsaved progress is lost.", "Carga el guardado rápido. Se pierde lo no guardado.");
    case Command::reverb: return tr("Echo in the game's sound. Off sounds drier, with no echo in big rooms.", "Eco en el sonido del juego. Sin él suena más seco, sin eco en las salas grandes.");
    case Command::quit: return tr("Quit the game. Press again to confirm.", "Salir del juego. Pulsa otra vez para confirmar.");
    case Command::widescreen: return tr("Wide screen picture. Off shows the game in 4:3 with bars at the sides.", "Imagen panorámica. Sin ella el juego se ve en 4:3, con barras a los lados.");
    case Command::look: return tr("How the picture is smoothed. Applies at once.", "Cómo se suaviza la imagen. Se aplica al momento.");
    case Command::pace: return tr("Native 30 is the safe speed. Double 60 needs twice the work.", "Nativos 30 es la velocidad segura. Dobles 60 necesita el doble de trabajo.");
    case Command::deinterlace: return tr("Smooths interlaced pictures.", "Suaviza las imágenes entrelazadas.");
    case Command::menu_style: return tr("How this menu looks. Cartoon is rounder, warmer and bouncier, with help on a cream sign. Changes at once.",
                                        "Cómo se ve este menú. Animado es más redondo, cálido y alegre, con la ayuda en un cartel crema. Cambia al momento.");
    case Command::renderer: return tr("GPU draws with the deko painter. CPU software is the compatibility fallback: complete, and much slower.", "La GPU dibuja con el pintor deko. CPU por programa es la alternativa de compatibilidad: completa, y mucho más lenta.");
    case Command::scale: return tr("Inner resolution. 1x is the safe value.", "Resolución interna. 1x es el valor seguro.");
    case Command::mipmaps: return tr("Smaller copies of textures for far away.", "Copias pequeñas de las texturas para lo lejano.");
    case Command::sharp_2d: return tr("How sharp text and menus look.", "Cómo de nítidos se ven los textos y menús.");
    case Command::decode: return tr("Decode textures ahead of time.", "Decodifica las texturas por adelantado.");
    case Command::gpu_clock: return tr("GPU clock, applied at once and kept for the next start. Stock is the safe value. 460 and up also bring memory to 1600 MHz. The bracketed rate is the clock running now.", "Reloj de GPU, se aplica al momento y se guarda para el próximo inicio. De serie es el valor seguro. 460 y más también suben la memoria a 1600 MHz. Entre paréntesis, el reloj que corre ahora.");
    case Command::invert: return tr("Turn the right stick round.", "Invierte el stick derecho.");
    case Command::button_layout:
        return tr("Switch labels: A is Cross. PlayStation positions: B is Cross. The button prompts follow at once.",
                  "Letras de Switch: A es Cruz. Posiciones PlayStation: B es Cruz. Los iconos de botones cambian al momento.");
    case Command::deadzone: return tr("How far a stick can drift before it counts as moved.", "Cuánto puede desviarse el stick antes de contar.");
    case Command::gpu_stat: return tr("Show the frame rate on screen.", "Muestra los fotogramas en pantalla.");
    case Command::raster_skip: return tr("Diagnostic: skips drawing, so the game turns invisible on purpose.", "Diagnóstico: salta el dibujo, así el juego se vuelve invisible a propósito.");
    case Command::dec_stat: return tr("Show how the texture decode cache is doing.", "Muestra cómo va la caché de decodificación.");
    case Command::vu_interp: return tr("Run VU1 on the interpreter. Slow, for testing.", "Ejecuta VU1 con el intérprete. Lento, para pruebas.");
    case Command::vu_check: return tr("Check compiled VU1 programs against the interpreter, every 64th sampled program. Slow, for testing.", "Comprueba los programas VU1 compilados contra el intérprete, cada 64 programas. Lento, para pruebas.");
    // Cheats page (Step 5; EN definitive, ES draft as written). Session-only is marked here per row, as well
    // as in the section heads and the gate modal text. The progress rows say plainly that they write progress
    // the game can save and that turning them off does not undo it. (#8 vs #9: turning Infinite coins off
    // after Max coins leaves the max in place until it is spent — the hold only holds while it is on.)
    case Command::cheat_warnings: return tr("Show the warning when the Cheats page is opened: back up your save, or use a separate save for cheat runs. Turn it off and the warning stays away; the confirmations on progress cheats remain either way.", "Muestra el aviso al abrir la página de trucos: haz una copia de tu partida o usa otra partida para jugar con trucos. Si lo apagas, el aviso no vuelve; las confirmaciones de los trucos de progreso siguen ahí.");
    case Command::cheat_coins_hold: return tr("Coins are held at 65,535 while this is on. This session only. Turning this off after Max coins leaves the max in place until it is spent.", "Las monedas se quedan en 65.535 mientras está activado. Solo esta sesión. Si lo apagas después de Monedas al máximo, el máximo se queda hasta gastarlo.");
    case Command::cheat_coins_max: return tr("Set coins to 9,999,999, once. This session only; spending them afterwards is normal.", "Pon las monedas en 9.999.999, una vez. Solo esta sesión; gastarlas después es normal.");
    case Command::cheat_crystals: return tr("Set Power Crystals to 142, once. This session only.", "Pon los cristales de poder en 142, una vez. Solo esta sesión.");
    case Command::cheat_movies: return tr("All cutscenes unlocked while this is on. This session only.", "Todas las escenas desbloqueadas mientras está activado. Solo esta sesión.");
    case Command::cheat_tracks: return tr("Marks all 15 tracks complete. This writes progress the game can save; turning this off does not undo it.", "Marca los 15 circuitos como completados. Esto escribe progreso que el juego puede guardar; apagarlo no lo deshace.");
    case Command::cheat_arenas: return tr("Marks all 4 arenas complete. This writes progress the game can save; turning this off does not undo it.", "Marca las 4 arenas como completadas. Esto escribe progreso que el juego puede guardar; apagarlo no lo deshace.");
    case Command::cheat_dieoramas: return tr("Collects all 34 Die-O-Ramas. This writes progress the game can save; turning this off does not undo it.", "Recoge los 34 Die-O-Ramas. Esto escribe progreso que el juego puede guardar; apagarlo no lo deshace.");
    case Command::cheat_vehicles: return tr("Unlocks all 8 vehicles. This writes progress the game can save; turning this off does not undo it.", "Desbloquea los 8 vehículos. Esto escribe progreso que el juego puede guardar; apagarlo no lo deshace.");
    case Command::cheat_psp: return tr("Unlocks the PSP cars, battle arenas and co-op. This writes progress the game can save; turning this off does not undo it.", "Desbloquea los coches, arenas y modo cooperativo de PSP. Esto escribe progreso que el juego puede guardar; apagarlo no lo deshace.");
    default: return "";
    }
}

// Word-wrap for the help panel: split on spaces, break lines at max_chars characters (E10).
std::vector<std::string> wrap(const std::string &text, int max_chars) {
    std::vector<std::string> lines;
    std::string cur;
    std::size_t i = 0;
    while (i < text.size()) {
        const std::size_t sp = text.find(' ', i);
        const std::string word = text.substr(i, sp == std::string::npos ? sp : sp - i);
        if (!cur.empty() && width_of(cur) + 1 + width_of(word) > max_chars) { lines.push_back(cur); cur.clear(); }
        if (!cur.empty()) cur += ' ';
        cur += word;
        if (sp == std::string::npos) break;
        i = sp + 1;
    }
    if (!cur.empty()) lines.push_back(cur);
    return lines;
}

// Upper-case a label for the help heading (E10). The font has Á É Ñ in capitals but not Í Ó Ú Ü, so those
// fold to plain I O U instead of rendering as the '?' fallback glyph (G5).
std::string upper_label(const std::string &s) {
    std::string out;
    for (unsigned code : letters(s)) {
        unsigned up = code;
        if (code >= 'a' && code <= 'z') up = code - 'a' + 'A';
        else if (code == 0xE1) up = 0xC1;        // á -> Á (in the font)
        else if (code == 0xE9) up = 0xC9;        // é -> É (in the font)
        else if (code == 0xED) up = 'I';         // í -> I (no Í glyph)
        else if (code == 0xF3) up = 'O';         // ó -> O (no Ó glyph)
        else if (code == 0xFA) up = 'U';         // ú -> U (no Ú glyph)
        else if (code == 0xFC) up = 'U';         // ü -> U (no Ü glyph)
        else if (code == 0xF1) up = 0xD1;        // ñ -> Ñ (in the font)
        if (up < 0x80) out += static_cast<char>(up);
        else { out += static_cast<char>(0xC0 | (up >> 6)); out += static_cast<char>(0x80 | (up & 0x3F)); }
    }
    return out;
}

// Font-px offset of a row's top within the rows panel's content area, counting the half-row of air before
// every section head except a head in the first row (E8). draw() and select_at() share it so the mouse
// hit-test tracks the drawn rows exactly. (bar_h is 14 font px, matching draw(); top padding is 6.)
int row_top_offset(int page, int row) {
    int off = 6 + row * 14;
    for (int h = 1; h <= row; ++h)
        if (page_row_is_head(page, h)) off += 7;
    return off;
}

// Font-px height of the rows/help body, fixed at the tallest page (CHEATS, bottom 202) so `s` is 2 on every page (draw()).
constexpr int kBodyH = 202;

// Direction A: the rows are vertically centred in the body — the content block (first row top 6 to last row
// bottom) sits symmetric in kBodyH. draw() adds this to every row_top_offset(); select_at() needs no change
// (entry_y_ carries it, so the relative hit-test is unchanged).
int page_centre_offset(int page) {
    const int rows = page_row_count(page);
    const int content_h = row_top_offset(page, rows - 1) + 14 - 6;
    return (kBodyH - content_h) / 2 - 6;
}

// Direction A: the page intro at the foot of the help panel (OVERLAY-HELP-TEXT.md, EN definitive + ES draft).
const char *page_intro(int page) {
    switch (page) {
    case 0: return tr("Session and save: continue, save, load, and quit.", "Sesión y partida: continuar, guardar, cargar y salir.");
    case 1: return tr("Screen and signal: how the game looks on your TV.", "Pantalla y señal: cómo se ve el juego en tu televisor.");
    case 2: return tr("Engine and picture quality: how the game is drawn.", "Motor y calidad de imagen: cómo se dibuja el juego.");
    case 3: return tr("Pad: how the right stick responds.", "Mando: cómo responde el stick derecho.");
    case 4: return tr("Development tools: for testing only. Everything off by default.", "Herramientas de desarrollo: solo para pruebas. Todo apagado por defecto.");
    default: return tr("Cheats: session-only changes to the game's live state. Back up your save first.", "Trucos: cambios solo para esta sesión en el estado del juego. Haz una copia de tu partida primero.");
    }
}

// The progress rows (Step 5): one-shot writes the game can save. They keep their own confirmations even
// when CHEAT WARNINGS is off (JSRF map-jump rule, adapted): choose() arms on first press, fires on second.
bool is_progress_cheat(Command c) {
    switch (c) {
    case Command::cheat_tracks: case Command::cheat_arenas: case Command::cheat_dieoramas: case Command::cheat_vehicles: case Command::cheat_psp:
        return true;
    default: return false;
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
    cheat_armed_ = Command::none;  // no progress row stays armed across a fresh open
    prev_page_ = Page::game;
    modal_.open = false;  // a fresh open has no modal up
    page_ = Page::game;
    capturing_ = false;
    defaults_armed_ = false;
    top_ = 0;
    selected_ = 0;  // always starts on Resume, so a second press of the key that opened it gives the game back
    for (int &saved : selected_per_page_) saved = 0;  // a fresh open starts every page at its first row
}

void Menu::move(int delta) {
    if (modal_.open) return;  // focus trap: the modal owns the pad while it is open
    quit_armed_ = false;
    cheat_armed_ = Command::none;  // moving disarms a progress row, like it disarms Quit
    defaults_armed_ = false;
    const int n = count();
    selected_ = (selected_ + delta % n + n) % n;
    if (page_ == Page::keys) fit();
}

void Menu::page_step(int delta) {
    if (page_ == Page::keys) return;
    if (modal_.open) return;  // focus trap: the modal owns the pad while it is open
    quit_armed_ = false;
    cheat_armed_ = Command::none;  // changing page disarms a progress row, like it disarms Quit
    defaults_armed_ = false;
    prev_page_ = page_;  // the page stepped from (the gate modal's GO BACK target)
    selected_per_page_[page_index()] = selected_;  // remember where this page was left (polish #3)
    page_ = static_cast<Page>((page_index() + delta % kPageCount + kPageCount) % kPageCount);
    selected_ = std::clamp(selected_per_page_[page_index()], 0, count() - 1);  // restore where the new page was left
}

// GO BACK from the gate modal: back to the page stepped from, with the same focus save/restore as page_step().
void Menu::return_to_previous_page() {
    if (page_ == Page::keys) return;
    quit_armed_ = false;
    cheat_armed_ = Command::none;
    defaults_armed_ = false;
    const Page back_to = prev_page_;
    prev_page_ = page_;
    selected_per_page_[page_index()] = selected_;
    page_ = back_to;
    selected_ = std::clamp(selected_per_page_[page_index()], 0, count() - 1);
}

Command Menu::choose() {
    if (modal_.open) return Command::none;  // focus trap: the modal owns the pad while it is open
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
    if (is_progress_cheat(c)) {  // Step 5: a progress row asks once (Quit-arm pattern) — first press arms,
        if (cheat_armed_ != c) {  // second press fires; moving or changing page disarms (move/page_step).
            cheat_armed_ = c;
            return Command::none;
        }
        cheat_armed_ = Command::none;
        return c;
    }
    if (c != Command::quit) return c;
    if (quit_armed_) return c;
    quit_armed_ = true;  // asks once
    return Command::none;
}

// --- centred modal widget (design report #18) ---
// The widget carries no content of its own: open_modal() takes the title, body and button labels, so the cheats
// worker opens it with the "BEFORE YOU CHEAT" text and nothing cheat-shaped lives in this file. Focus starts on
// the confirm button; modal_move() toggles it; modal_choose() (A) activates the focused button and closes;
// modal_cancel() (B) closes with cancel. The caller in window.cpp must route pad input to these while the modal
// is open — move/page_step/choose/side/select_at already refuse while it is open, so a missed route cannot move
// the menu underneath; that routing plus these guards together are the focus trap.
void Menu::open_modal(const std::string &title, const std::string &body, const std::string &confirm_label, const std::string &cancel_label) {
    modal_.open = true;
    modal_.title = title;
    modal_.body = body;
    modal_.confirm_label = confirm_label;
    modal_.cancel_label = cancel_label;
    modal_.focus = 0;  // focus starts on the confirm button
    modal_.rw = 0;     // rect invalid until drawn
}

void Menu::close_modal() { modal_.open = false; }

void Menu::modal_move(int delta) {
    if (!modal_.open) return;
    modal_.focus = (modal_.focus + delta % 2 + 2) % 2;
}

ModalChoice Menu::modal_choose() {
    if (!modal_.open) return ModalChoice::none;
    const ModalChoice out = modal_.focus == 0 ? ModalChoice::confirm : ModalChoice::cancel;
    modal_.open = false;
    return out;
}

ModalChoice Menu::modal_cancel() {
    if (!modal_.open) return ModalChoice::none;
    modal_.open = false;
    return ModalChoice::cancel;
}

bool Menu::modal_rect(int &x, int &y, int &w, int &h) const {
    if (!modal_.open || modal_.rw <= 0) return false;  // valid only after a draw with the modal open
    x = modal_.rx;
    y = modal_.ry;
    w = modal_.rw;
    h = modal_.rh;
    return true;
}

Command Menu::side() const {
    if (modal_.open) return Command::none;  // focus trap: the modal owns the pad while it is open
    if (page_ == Page::keys) return Command::none;
    const Command c = page_row_command(page_index(), page_row_of_selectable(page_index(), selected_));
    switch (c) {
    case Command::look: case Command::scale: case Command::sharp_2d: case Command::fullscreen:
    case Command::deadzone: case Command::invert: case Command::button_layout:
    case Command::reverb: case Command::widescreen: case Command::pace: case Command::deinterlace: case Command::menu_style:
    case Command::renderer: case Command::mipmaps: case Command::decode: case Command::gpu_clock:
    case Command::gpu_stat: case Command::raster_skip: case Command::dec_stat: case Command::vu_interp: case Command::vu_check:
    case Command::cheat_warnings: case Command::cheat_coins_hold: case Command::cheat_movies:  // cheats page CHECK rows cycle; the one-shot rows are choose()-only
        return c;
    default: return Command::none;
    }
}

bool Menu::select_at(int x, int y) {
    if (modal_.open) return false;  // focus trap: clicks under the modal select nothing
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
    const int page = page_index(), rows = page_row_count(page);
    if (entry_h_ <= 0 || x < entry_x_ || x >= entry_x_ + entry_w_ || y < entry_y_) return false;
    const int rel = y - entry_y_;
    for (int r = 0; r < rows; ++r) {
        const int top = row_top_offset(page, r) * entry_h_ / 14;  // offsets are font px; entry_h_ is bar_h * s
        if (rel < top || rel >= top + entry_h_) continue;
        if (page_row_is_head(page, r)) return false;
        const int now = page_selectable_of_row(page, r);
        if (now != selected_) quit_armed_ = false;
        selected_ = now;
        return true;
    }
    return false;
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
    c.frame_box(s);
    const auto fit_text = [](const std::string &t, std::size_t max) { return t.size() <= max ? t : t.substr(0, max - 3) + "..."; };
    const int text_x = (pad + bar_pad) * s, inner_w = out.width - 2 * pad * s;
    int y = pad * s;
    c.text_shadow(text_x, y, s, kTitleText, kBarText);
    if (n > shown) {
        const std::string where = std::to_string(top_ + 1) + "-" + std::to_string(top_ + shown) + tr(" of ", " de ") + std::to_string(n);
        c.text(out.width - text_x - width_of(where) * 6 * s + s, y, s, where, kTitle);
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

void Menu::draw_modal(Picture &out, int s) {
    Canvas c{out};
    const int units_w = out.width / s;
    const int modal_w = units_w * 64 / 100;  // JSRF: 64% of the panel width
    const int inner_chars = (modal_w - 2 - 2 * 6) / 6;  // 1-font-px border + 6-font-px pads each side
    const std::vector<std::string> lines = wrap(modal_.body, inner_chars);
    const int modal_h = 1 + 6 + 4 + 8 + 6 + 10 * static_cast<int>(lines.size()) + 6 + 10 + 8 + 1;
    const int mx = (out.width - modal_w * s) / 2, my = (out.height - modal_h * s) / 2;
    modal_.rx = out.x + mx;
    modal_.ry = out.y + my;
    modal_.rw = modal_w * s;
    modal_.rh = modal_h * s;
    // Border: 1-font-px (s window px) kFrame ring; fill kPanel. No blend (renderer limits); the buttons below are capsules (Direction A).
    c.fill(mx, my, modal_w * s, modal_h * s, kFrame);
    c.fill(mx + s, my + s, modal_w * s - 2 * s, modal_h * s - 2 * s, kPanel);
    const int sx = mx + s, sw = modal_w * s - 2 * s;
    int y = my + s;
    // Caution stripe: two 3-font-px rows of 6-font-px amber/dark segments, the second row offset 3 font px so the
    // bands read diagonal (stepped fill rects; the poly() diagonal is the same pattern unstepped).
    const auto seg = [&](int x, int yy, int w, std::uint32_t col) {
        const int x0 = std::max(x, sx), x1 = std::min(x + w, sx + sw);
        if (x1 > x0) c.fill(x0, yy, x1 - x0, 3 * s, col);
    };
    for (int base = sx; base < sx + sw; base += 12 * s) {
        seg(base, y, 6 * s, kAmber);
        seg(base + 6 * s, y, 6 * s, kTabHole);
        seg(base, y + 3 * s, 3 * s, kTabHole);
        seg(base + 3 * s, y + 3 * s, 6 * s, kAmber);
        seg(base + 9 * s, y + 3 * s, 3 * s, kTabHole);
    }
    y += 6 * s + 4 * s;
    // Title, centred, kTitle at 1x.
    c.text(mx + (modal_w * s - width_of(modal_.title) * 6 * s) / 2, y, s, modal_.title, kTitle);
    y += 8 * s + 6 * s;
    // Body, wrapped, kHintText.
    const int ix = mx + (1 + 6) * s;
    for (const std::string &line : lines) {
        c.text(ix, y, s, line, kHintText);
        y += 10 * s;
    }
    y += 6 * s;
    // Two buttons, centred as a pair: focused = kAccent fill + kPanel text; other = kTabBg fill + kHintText text
    // with a 1 px kEdge border. Labels are drawn verbatim as the caller supplied them.
    const int bw0 = (width_of(modal_.confirm_label) * 6 + 2 * 5) * s;
    const int bw1 = (width_of(modal_.cancel_label) * 6 + 2 * 5) * s;
    const int gap = 6 * s;
    int bx = mx + (modal_w * s - bw0 - gap - bw1) / 2;
    const auto button = [&](int w, const std::string &label, bool focused) {
        if (focused) {
            c.capsule(bx, y, w, 10 * s, kAccent);
            c.text(bx + 5 * s, y + s, s, label, kPanel);
        } else {
            c.capsule(bx, y, w, 10 * s, kEdge);
            c.capsule(bx + 1, y + 1, w - 2, 10 * s - 2, kTabBg);
            c.text(bx + 5 * s, y + s, s, label, kHintText);
        }
        bx += w + gap;
    };
    button(bw0, modal_.confirm_label, modal_.focus == 0);
    button(bw1, modal_.cancel_label, modal_.focus == 1);
}

void Menu::draw(int window_width, int window_height, const Values &values, Picture &out) {
    if (page_ == Page::keys) {
        draw_keys(window_width, window_height, values, out);
        return;
    }
    if (values.menu_cartoon) {  // the Cartoon look (PS2_MENU_STYLE=cartoon) is its own painter over the same geometry
        draw_cartoon(window_width, window_height, values, out);
        return;
    }
    const int page = page_index(), rows = page_row_count(page), sel_row = page_row_of_selectable(page, selected_);
    // Geometry in font pixels (E6): the panel is content-sized and centred. Rows panel 60% of content, help the
    // rest with an 8-font-px gap; body height is fixed at the tallest page (13 rows: CHEATS, bottom 202) so `s`
    // is 2 on every page (G2) — units_h 287, panel 1136x574 at 1280x720. DEVELOPER (9 rows, bottom 139) is no
    // longer the tallest page; the rule is unchanged, only the tallest page moved. The three inter-section gaps
    // below (header/lights/tabs) are 2 font px, not 6: the 13th CHEATS row takes body_h 188 -> 202, and at 6 the
    // panel would be units_h 299, so 576/299 = 1 and `s` would drop to 1 at 720p; at 2 the panel is units_h 287
    // and 576/287 = 2, so `s` stays 2 (one font px of slack — the next added row needs a new geometry decision).
    // GRAPHICS has the RENDERER / PICTURE heads (kPages); GAME has SOUND, DEVELOPER has SESSION, CHEATS has
    // WARNINGS / SESSION CHEATS / COMPLETION (PROGRESS).
    const int pad = 8, bar_h = 14, bar_pad = 5, content_w = 552, rows_w = 331, gap_cols = 8, help_w = content_w - rows_w - gap_cols,
              sub_pad = 4, body_h = kBodyH;
    const int units_w = 2 * pad + content_w;
    const int units_h = pad + 16 + 2 + 12 + 2 + 12 + 2 + body_h + 6 + 1 + 6 + 10 + pad;
    const int s = std::clamp(std::min(window_height * 4 / 5 / units_h, window_width * 23 / 25 / units_w), 1, 6);
    out.width = units_w * s;
    out.height = units_h * s;
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(0, (window_height - out.height) / 2);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, kPanel);
    Canvas c{out};
    c.frame_box(s);
    const int text_x = (pad + bar_pad) * s;
    int y = pad * s;
    // Header (E3): title at 2x scale, CTTR near-white, NX orange; the entrant line on the same baseline.
    c.text(text_x, y, 2 * s, "CTTR", kTitle);
    c.text(text_x + width_of("CTTR ") * 6 * 2 * s, y, 2 * s, "NX", kAccent);
    c.text(text_x + width_of("CTTR NX") * 6 * 2 * s + 7 * s, y + 8 * s, s, "OFFICIAL ENTRY - SETTINGS", kDim);
    y += 16 * s + 2 * s;
    // Pit start lights (E3): dark housing, three flat lamps (no glow: D1), hairline rule to the panel's right inner edge.
    {
        const int hx = text_x, hy = y, hw = 39 * s, hh = 12 * s, lamp_r = 7 * s / 2, cy = hy + hh / 2;
        c.capsule(hx, hy, hw, hh, kEdge);
        c.capsule(hx + 1, hy + 1, hw - 2, hh - 2, kTabHole);
        const int cx0 = hx + 5 * s + lamp_r;
        c.disc(cx0, cy, lamp_r, kWumpaRed);
        c.disc(cx0 + 11 * s, cy, lamp_r, kAmber);
        c.disc(cx0 + 22 * s, cy, lamp_r, kLeaf);
        c.fill(hx + hw + 6 * s, cy, out.width - pad * s - (hx + hw + 6 * s), 1, kEdge);
    }
    y += 12 * s + 2 * s;
    // Page tabs (E5): punched-tag pills, hole + ring, active orange with dark text.
    {
        int tx = text_x;
        for (int p = 0; p < kPageCount; ++p) {
            const std::string tab = page_tab(p);
            const bool active = p == page;
            const int pill_w = (14 + width_of(tab) * 6 + 14) * s, pill_h = 12 * s;
            c.capsule(tx, y, pill_w, pill_h, active ? kFrameDark : kEdge);
            c.capsule(tx + 1, y + 1, pill_w - 2, pill_h - 2, active ? kAccent : kTabBg);
            c.disc(tx + 7 * s, y + 6 * s, 7 * s / 2, active ? kFrameDark : kTabHoleEdge);
            c.disc(tx + 7 * s, y + 6 * s, 5 * s / 2, kTabHole);
            c.text(tx + 14 * s, y + 2 * s, s, tab, active ? kPanel : kDim);
            tx += pill_w + 5 * s;
        }
    }
    y += 12 * s + 2 * s;
    // Body (E6): rows sub-panel + help sub-panel, kPanel2 fill with a true dashed kEdge border (§1.5).
    const int body_y = y, body_x = pad * s;
    const int rows_x = body_x, rows_w_px = rows_w * s;
    const int help_x = body_x + (rows_w + gap_cols) * s, help_w_px = help_w * s;
    c.fill(rows_x, body_y, rows_w_px, body_h * s, kPanel2);
    c.dash_rect(rows_x, body_y, rows_w_px, body_h * s, s, kEdge);
    c.fill(help_x, body_y, help_w_px, body_h * s, kPanel2);
    c.dash_rect(help_x, body_y, help_w_px, body_h * s, s, kEdge);
    const int rows_ix = rows_x + sub_pad * s, rows_iw = rows_w_px - 2 * sub_pad * s;
    const int row_text_x = rows_ix + 22 * s, marker_x = rows_ix + 4 * s;
    const int centre = page_centre_offset(page);  // Direction A: rows vertically centred in the body
    entry_x_ = out.x + rows_ix;
    entry_y_ = out.y + body_y + (row_top_offset(page, 0) + centre) * s;
    entry_w_ = rows_iw;
    entry_h_ = bar_h * s;
    for (int r = 0; r < rows; ++r) {
        const int ry = body_y + (row_top_offset(page, r) + centre) * s;
        if (page_row_is_head(page, r)) {
            c.text(rows_ix, ry + 3 * s, s, page_row_head(page, r), kAccent);  // heads sit at the rows-panel margin (SPM pattern)
            continue;
        }
        const Command cmd = page_row_command(page, r);
        const bool lit = r == sel_row;
        if (lit) c.capsule(rows_ix + 2, ry + 2, rows_iw, bar_h * s, kTabHole);  // band shadow, 2 px down-right behind the band (JSRF +2u), capsule like the band (mock ::before)
        if (lit) c.capsule(rows_ix, ry, rows_iw, bar_h * s, kBarTop, kBarBottom);  // Direction A: capsule band + stepped vertical gradient (mock #3A4D5A -> #2A3844)
        if (lit) {  // orange chunk at the band head (JSRF 3u): the band's left 3 font px, its left edge following the capsule curve (mock border-radius 999px 0 0 999px)
            const int cr = bar_h * s / 2;  // 14 window px
            for (int j = 0; j < bar_h * s; ++j) {
                const double dy = (j + 0.5) - cr;
                const double cap = std::sqrt(std::max(0.0, static_cast<double>(cr * cr) - dy * dy));
                const int left = static_cast<int>(std::ceil(rows_ix + cr - cap - 0.5));
                if (left < rows_ix + 3 * s) c.fill(left, ry + j, rows_ix + 3 * s - left, 1, kAccent);
            }
        }
        if (lit) c.wumpa(marker_x, ry + (bar_h - 13) * s / 2, s);  // 13-font-px marker, centred on the 14-font-px row
        const std::string label = entry_label(cmd, values, quit_armed_);
        const std::string value = entry_value(cmd, values);
        const bool badge = has_restart_badge(cmd, values);
        const std::string key = page_row_key(page, r);
        const int right = rows_ix + rows_iw;
        int chip_right = right;
        if (!key.empty()) {
            const int key_w = static_cast<int>(key.size()) * 6 * s;
            c.text(right - key_w + s, ry + 3 * s, s, key, lit ? kBarText : kDim);
            chip_right = right - key_w - 2 * s;  // E9: the key wins; the chip shifts left by the key width
        }
        if (!value.empty()) {
            const int chip_w = (width_of(value) * 6 + 2 * 5) * s;
            const int chip_x = chip_right - chip_w;
            c.capsule(chip_x, ry + 2 * s, chip_w, 10 * s, kEdge);
            c.capsule(chip_x + 1, ry + 2 * s + 1, chip_w - 2, 10 * s - 2, kChipBg);
            c.text(chip_x + 5 * s, ry + 3 * s, s, value, kAmber);
            chip_right = chip_x - 2 * s;
        }
        if (badge) {
            const int badge_w = (7 * 6 + 2 * 5) * s;
            const int badge_x = chip_right - badge_w;
            c.capsule(badge_x, ry + 2 * s, badge_w, 10 * s, kBadgeBg);
            c.text(badge_x + 5 * s, ry + 3 * s, s, "RESTART", kAmber);
        }
        c.text(row_text_x, ry + 3 * s, s, label, lit ? kBarText : (cmd == Command::session ? kMuted : kText));
    }
    // Help panel (E10): heading = the selected row's label in caps; body wrapped; amber warn line for class-B rows.
    {
        const Command sel_cmd = page_row_command(page, sel_row);
        const int help_ix = help_x + sub_pad * s, help_iw = help_w_px - 2 * sub_pad * s;
        int hy = body_y + 6 * s;
        std::string heading, body;
        if (sel_cmd == Command::session) {
            heading = tr("SESSION", "SESION");
            body = values.session;
        } else {
            heading = upper_label(entry_label(sel_cmd, values, quit_armed_));
            body = help_text(sel_cmd);
        }
        c.text(help_ix, hy, s, heading, kTitle);
        hy += 8 * s + 4 * s;
        for (const std::string &line : wrap(body, help_iw / (6 * s))) {
            c.text(help_ix, hy, s, line, kHintText);
            hy += 10 * s;
        }
        if (has_restart_badge(sel_cmd, values)) {
            // The EN warn line is 36 letters, wider than the help panel's 34-letter inner width: wrap it like the body.
            hy += 2 * s;
            for (const std::string &line : wrap(tr("Takes effect when the game restarts.", "Se aplica al reiniciar."), help_iw / (6 * s))) {
                c.text(help_ix, hy, s, line, kAmber);
                hy += 10 * s;
            }
        }
        // Page intro at the foot (Direction A, mock .help .intro): hairline + page name in kAccent + wrapped intro in kDim,
        // fixed to the panel's foot (bottom margin 6 font px). The help body above never reaches it: the longest help
        // block is ~74 font px (renderer: heading + 4-line body + warn), the intro starts no higher than 149 font px.
        {
            const std::vector<std::string> ilines = wrap(page_intro(page), help_iw / (6 * s));
            const int intro_h = 1 + 4 * s + 8 * s + 4 * s + 10 * s * static_cast<int>(ilines.size());
            int iy = body_y + body_h * s - 6 * s - intro_h;
            c.fill(help_ix, iy, help_iw, 1, kEdge);
            iy += 1 + 4 * s;
            c.text(help_ix, iy, s, page_tab(page), kAccent);
            iy += 8 * s + 4 * s;
            for (const std::string &line : ilines) {
                c.text(help_ix, iy, s, line, kDim);
                iy += 10 * s;
            }
        }
    }
    // Footer chips (E11 + Step 3): A SELECT / B BACK / L R PAGES / + CLOSE, plus the D-pad bindings
    // menu_event() honours in window.cpp (D-pad up/down move, D-pad left/right adjust the value). The pad
    // layout is fixed, so the chips are fixed strings — verified against menu_event(), not copied from the
    // PC keyboard hint. The keys page's bindings differ, but it is unlisted on Switch, so no chip changes
    // with the page. The divider is solid kEdge: the Picture overwrites pixels, it does not blend, so the
    // mock's 55%-alpha rule has no honest equivalent here.
    y = body_y + body_h * s + 6 * s;
    c.fill(pad * s, y, content_w * s, 1, kEdge);
    y += 1 + 6 * s;
    {
        static const char *const kChips[][2] = {{"A", "SELECT"}, {"B", "BACK"}, {"L R", "PAGES"}, {"+", "CLOSE"}, {"D-PAD", "MOVE"}, {"< >", "ADJUST"}};
        int cx = text_x;
        const auto chip = [&](const std::string &key, const std::string &label) {
            const int cw = (width_of(key + " " + label) * 6 + 2 * 5) * s;
            c.capsule(cx, y, cw, 10 * s, kTabBg);
            c.text(cx + 5 * s, y + s, s, key, kAccent);
            c.text(cx + 5 * s + width_of(key + " ") * 6 * s, y + s, s, label, kHintText);
            cx += cw + 5 * s;
        };
        for (const auto &chip_def : kChips) chip(chip_def[0], chip_def[1]);
        if (quit_armed_) chip("A", "CONFIRM");  // contextual chip (#21a): while Quit is armed, A confirms the quit
    }
    // Centred modal widget (#18): drawn last, over the menu, only while open. Content comes from open_modal();
    // the cheats worker opens it with the "BEFORE YOU CHEAT" text. Input stays trapped (see the guards in
    // move/page_step/choose/side/select_at) until modal_choose()/modal_cancel() closes it.
    if (modal_.open) draw_modal(out, s);
}

// The Cartoon look. Every position here is draw()'s (the same constants and the same row/tab arithmetic), so a row,
// a tab or a tap lands in the same place in either look and select_at() needs nothing new; only the paint differs.
// Where draw() rules lines and squares, this inks rounded shapes with a soft drop shadow, letters the headings in
// fat bubble type that bounces a little, and warms the palette from charcoal to dusk purple, orange and cream.
void Menu::draw_cartoon(int window_width, int window_height, const Values &values, Picture &out) {
    const int page = page_index(), rows = page_row_count(page), sel_row = page_row_of_selectable(page, selected_);
    const int pad = 8, bar_h = 14, bar_pad = 5, content_w = 552, rows_w = 331, gap_cols = 8, help_w = content_w - rows_w - gap_cols,
              sub_pad = 4, body_h = kBodyH;
    const int units_w = 2 * pad + content_w;
    const int units_h = pad + 16 + 2 + 12 + 2 + 12 + 2 + body_h + 6 + 1 + 6 + 10 + pad;
    const int s = std::clamp(std::min(window_height * 4 / 5 / units_h, window_width * 23 / 25 / units_w), 1, 6);
    out.width = units_w * s;
    out.height = units_h * s;
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(0, (window_height - out.height) / 2);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, kClear);
    Canvas c{out};
    // The panel: a fat orange frame inked inside and out, round-cornered, over a dusk-purple sky with a few soft spots.
    const int corner = 9 * s;
    c.round_fill(0, 0, out.width, out.height, corner, kToonInk);
    c.round_fill(s / 2 + 1, s / 2 + 1, out.width - s - 2, out.height - s - 2, corner - s / 2, kToonYellow, kToonOrange);
    const int inner = 2 * s;
    c.round_fill(inner, inner, out.width - 2 * inner, out.height - 2 * inner, corner - 2 * s, kToonInk);
    const int sky = inner + s / 2 + 1;
    c.round_fill(sky, sky, out.width - 2 * sky, out.height - 2 * sky, corner - 3 * s, kToonSkyTop, kToonSkyBottom);
    {  // big faint spots, fixed places: texture without a grid (they sit behind everything and keep contrast low)
        static const int kSpots[][3] = {{538, 32, 22}, {470, 277, 7}, {372, 28, 9}};  // each kept inside the sky
        for (const auto &sp : kSpots) c.disc(sp[0] * s, sp[1] * s, sp[2] * s, kToonSpot);
    }
    const int text_x = (pad + bar_pad) * s;
    int y = pad * s;
    // Header: CTTR NX in bouncing bubble letters, the entrant line in lilac on the same baseline.
    c.bubble(text_x, y, 2 * s, "CTTR", kToonYellow, s);
    c.bubble(text_x + width_of("CTTR ") * 6 * 2 * s, y, 2 * s, "NX", kToonOrange, s);
    c.text(text_x + width_of("CTTR NX") * 6 * 2 * s + 7 * s, y + 8 * s, s, "OFFICIAL ENTRY - SETTINGS", kToonLilac);
    y += 16 * s + 2 * s;
    // Start lights: an inked pill with three glinting lamps, then a dotted trail to the panel's edge.
    {
        const int hx = text_x, hy = y, hw = 39 * s, hh = 12 * s, lamp_r = 7 * s / 2, cy = hy + hh / 2;
        c.toon_box(hx, hy, hw, hh, hh / 2, std::max(1, s / 2), kToonRows, s / 2);
        const int cx0 = hx + 5 * s + lamp_r;
        c.toon_lamp(cx0, cy, lamp_r, kWumpaRed, s);
        c.toon_lamp(cx0 + 11 * s, cy, lamp_r, kToonYellow, s);
        c.toon_lamp(cx0 + 22 * s, cy, lamp_r, kLeaf, s);
        for (int x = hx + hw + 7 * s; x < out.width - pad * s; x += 5 * s) c.disc(x, cy, std::max(1, s * 3 / 4), kToonOrange);
    }
    y += 12 * s + 2 * s;
    // Page tabs: inked tags on alternating little hops; the active one sits up a pixel, orange, with its crate.
    {
        int tx = text_x;
        for (int p = 0; p < kPageCount; ++p) {
            const std::string tab = page_tab(p);
            const bool active = p == page;
            const int pill_w = (14 + width_of(tab) * 6 + 14) * s, pill_h = 12 * s;
            const int hop = active ? -s : ((p % 2) ? s / 2 : 0);
            c.toon_box(tx, y + hop, pill_w, pill_h, 4 * s, std::max(1, s / 2), active ? kToonYellow : kToonTab, active ? kToonOrange : kToonTab,
                       active ? s : s / 2);
            c.crate(tx + 2 * s, y + hop + s, 10 * s, s);
            c.text(tx + 4 * s + s / 2, y + hop + 2 * s, s, std::to_string(p + 1), kToonCream);
            c.text(tx + 14 * s, y + hop + 2 * s, s, tab, active ? kToonInk : kToonLabel);
            tx += pill_w + 5 * s;
        }
    }
    y += 12 * s + 2 * s;
    // Body: the rows on an inked purple card, the help on a cream sign.
    const int body_y = y, body_x = pad * s;
    const int rows_x = body_x, rows_w_px = rows_w * s;
    const int help_x = body_x + (rows_w + gap_cols) * s, help_w_px = help_w * s;
    c.toon_box(rows_x, body_y, rows_w_px, body_h * s, 6 * s, std::max(1, s / 2), kToonRows, s);
    c.toon_box(help_x, body_y, help_w_px, body_h * s, 6 * s, std::max(1, s / 2), kToonCream, kToonCreamDark, s);
    const int rows_ix = rows_x + sub_pad * s, rows_iw = rows_w_px - 2 * sub_pad * s;
    const int row_text_x = rows_ix + 22 * s, marker_x = rows_ix + 4 * s;
    const int centre = page_centre_offset(page);
    entry_x_ = out.x + rows_ix;
    entry_y_ = out.y + body_y + (row_top_offset(page, 0) + centre) * s;
    entry_w_ = rows_iw;
    entry_h_ = bar_h * s;
    for (int r = 0; r < rows; ++r) {
        const int ry = body_y + (row_top_offset(page, r) + centre) * s;
        if (page_row_is_head(page, r)) {
            c.bubble(rows_ix, ry + 3 * s, s, page_row_head(page, r), kToonYellow, s / 2);
            continue;
        }
        const Command cmd = page_row_command(page, r);
        const bool lit = r == sel_row;
        if (lit) c.toon_box(rows_ix, ry, rows_iw, bar_h * s, bar_h * s / 2, std::max(1, s / 2), kToonYellow, kToonOrange, s);
        if (lit) c.wumpa(marker_x, ry + (bar_h - 13) * s / 2, s);
        const std::string label = entry_label(cmd, values, quit_armed_);
        const std::string value = entry_value(cmd, values);
        const bool badge = has_restart_badge(cmd, values);
        const std::string key = page_row_key(page, r);
        const int right = rows_ix + rows_iw - 2 * s;
        int chip_right = right;
        if (!key.empty()) {
            const int key_w = static_cast<int>(key.size()) * 6 * s;
            c.text(right - key_w + s, ry + 3 * s, s, key, lit ? kToonInk : kToonLilac);
            chip_right = right - key_w - 2 * s;
        }
        if (!value.empty()) {
            const int chip_w = (width_of(value) * 6 + 2 * 5) * s;
            const int chip_x = chip_right - chip_w;
            c.toon_box(chip_x, ry + 2 * s, chip_w, 10 * s, 5 * s, std::max(1, s / 2), kToonCream, 0);
            c.text(chip_x + 5 * s, ry + 3 * s, s, value, kToonRust);
            chip_right = chip_x - 2 * s;
        }
        if (badge) {
            const int badge_w = (7 * 6 + 2 * 5) * s;
            const int badge_x = chip_right - badge_w;
            c.toon_box(badge_x, ry + 2 * s, badge_w, 10 * s, 5 * s, std::max(1, s / 2), kToonRed, 0);
            c.text(badge_x + 5 * s, ry + 3 * s, s, "RESTART", kToonCream);
        }
        c.text(row_text_x, ry + 3 * s, s, label, lit ? kToonInk : (cmd == Command::session ? kToonLilac : kToonLabel));
    }
    // Help sign: the row's name in orange bubble letters, then brown ink on cream, the restart note in rust.
    {
        const Command sel_cmd = page_row_command(page, sel_row);
        const int help_ix = help_x + sub_pad * s + s, help_iw = help_w_px - 2 * sub_pad * s - 2 * s;
        int hy = body_y + 6 * s;
        std::string heading, body;
        if (sel_cmd == Command::session) {
            heading = tr("SESSION", "SESION");
            body = values.session;
        } else {
            heading = upper_label(entry_label(sel_cmd, values, quit_armed_));
            body = help_text(sel_cmd);
        }
        c.bubble(help_ix, hy, s, heading, kToonOrange, s / 2);
        hy += 8 * s + 6 * s;
        for (const std::string &line : wrap(body, help_iw / (6 * s))) {
            c.text(help_ix, hy, s, line, kToonBrown);
            hy += 10 * s;
        }
        if (has_restart_badge(sel_cmd, values)) {
            hy += 2 * s;
            for (const std::string &line : wrap(tr("Takes effect when the game restarts.", "Se aplica al reiniciar."), help_iw / (6 * s))) {
                c.text(help_ix, hy, s, line, kToonRust);
                hy += 10 * s;
            }
        }
        {
            const std::vector<std::string> ilines = wrap(page_intro(page), help_iw / (6 * s));
            const int intro_h = 1 + 4 * s + 8 * s + 4 * s + 10 * s * static_cast<int>(ilines.size());
            int iy = body_y + body_h * s - 6 * s - intro_h;
            for (int x = help_ix; x < help_ix + help_iw; x += 4 * s) c.disc(x + s, iy, std::max(1, s / 2), kToonTan);
            iy += 1 + 4 * s;
            c.text(help_ix, iy, s, page_tab(page), kToonRust);
            iy += 8 * s + 4 * s;
            for (const std::string &line : ilines) {
                c.text(help_ix, iy, s, line, kToonTan);
                iy += 10 * s;
            }
        }
    }
    // Footer chips: inked purple pills, the button in yellow.
    y = body_y + body_h * s + 6 * s;
    y += 1 + 6 * s;
    {
        static const char *const kChips[][2] = {{"A", "SELECT"}, {"B", "BACK"}, {"L R", "PAGES"}, {"+", "CLOSE"}, {"D-PAD", "MOVE"}, {"< >", "ADJUST"}};
        int cx = text_x;
        const auto chip = [&](const std::string &key, const std::string &label) {
            const int cw = (width_of(key + " " + label) * 6 + 2 * 5) * s;
            c.toon_box(cx, y - s / 2, cw, 10 * s + s / 2, 5 * s, std::max(1, s / 2), kToonTab, s / 2);
            c.text(cx + 5 * s, y + s, s, key, kToonYellow);
            c.text(cx + 5 * s + width_of(key + " ") * 6 * s, y + s, s, label, kToonLabel);
            cx += cw + 5 * s;
        };
        for (const auto &chip_def : kChips) chip(chip_def[0], chip_def[1]);
        if (quit_armed_) chip("A", "CONFIRM");
    }
    if (modal_.open) draw_modal(out, s);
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
    c.text_shadow(pad * s, pad * s, s, text, kTitle);
}

}  // namespace quickmenu
