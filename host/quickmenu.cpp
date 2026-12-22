#include "quickmenu.hpp"
#include "signboard_raster.hpp"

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
                               {Command::load, nullptr, nullptr, "F8"},   {Command::quit, nullptr, nullptr, ""},
                               {Command::none, "SOUND", "SONIDO", ""},    {Command::reverb, nullptr, nullptr, ""}};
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
        return v.cheat_armed == c ? tr("Really unlock all tracks?  A again", "¿Completar los circuitos?  A otra vez")
                                  : tr("All tracks completed", "Circuitos completados");
    case Command::cheat_arenas:
        return v.cheat_armed == c ? tr("Really unlock all arenas?  A again", "¿Completar las arenas?  A otra vez")
                                  : tr("All arenas completed", "Arenas completadas");
    case Command::cheat_dieoramas:
        return v.cheat_armed == c ? tr("Really collect all Die-O-Ramas?  A again", "¿Recoger los Die-O-Ramas?  A otra vez")
                                  : tr("All Die-O-Ramas collected", "Die-O-Ramas recogidos");
    case Command::cheat_vehicles:
        return v.cheat_armed == c ? tr("Really unlock all vehicles?  A again", "¿Desbloquear los vehículos?  A otra vez")
                                  : tr("All vehicles unlocked", "Vehículos desbloqueados");
    case Command::cheat_psp:
        return v.cheat_armed == c ? tr("Really unlock PSP content?  A again", "¿Desbloquear el contenido de PSP?  A otra vez")
                                  : tr("PSP content unlock", "Contenido de PSP");
    case Command::session: return v.session;
    case Command::keys: return tr("Show keys", "Ver teclas");
    case Command::change_keys: return tr("Change keys", "Cambiar teclas");
    case Command::quit: return quit_armed ? tr("Really quit?  A again", "¿Salir de verdad?  A otra vez") : tr("Quit the game", "Salir del juego");
    default: return "";
    }
}

std::string entry_value(Command c, const Values &v) {
    const std::string on = tr("on", "sí"), off = tr("off", "no");
    switch (c) {
    case Command::look:
        if (v.fixed_on_switch) return v.look + tr(" (fixed on Switch)", " (fija en Switch)");
        return "< " + v.look + " >";
    case Command::scale: {
        const std::string now = std::to_string(v.scale_now) + "x";
        if (v.fixed_on_switch) return now + tr(" (fixed on Switch)", " (fija en Switch)");
        if (v.scale_locked) return now + tr(" (set by PS2_SCALE)", " (fijada por PS2_SCALE)");
        return "< " + std::to_string(v.scale_next) + "x >";
    }
    case Command::sharp_2d: {
        static const char *const kNames[] = {"soft", "sharp", "sharpest"};
        static const char *const kNamesEs[] = {"suave", "nítido", "muy nítido"};
        const auto name = [](int n) { return (spanish() ? kNamesEs : kNames)[n >= 0 && n <= 2 ? n : 1]; };
        if (v.fixed_on_switch) return std::string(name(v.sharp_now)) + tr(" (fixed on Switch)", " (fijo en Switch)");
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
    case Command::pace:
        if (v.pace == "off" || v.pace.empty()) return "< " + off + " >";
        if (v.pace == "audio") return "< " + std::string(tr("by sound", "por sonido")) + " >";
        return "< " + std::string(tr("cap ", "tope ")) + v.pace + " >";
    case Command::deinterlace: return "< " + (v.deinterlace_on ? on : off) + " >";
    case Command::menu_style: return "< " + std::string(v.menu_signboard ? tr("Signboard", "Letrero") : tr("Classic", "Clásico")) + " >";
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
    case Command::scale: return !v.fixed_on_switch && !v.scale_locked && v.scale_next != v.scale_now;
    case Command::sharp_2d: return !v.fixed_on_switch && !v.sharp_locked && v.sharp_next != v.sharp_now;
    default: return false;
    }
}

// Help text for the help panel (spec §5; EN definitive, ES draft as written). One entry per Command; the SESSION row
// is special-cased in draw() (its body is Values::session, E10) and has no entry here.
std::string help_text(Command c, const Values &v) {
    if (v.fixed_on_switch) {
        switch (c) {
        case Command::look: return tr("How the picture is smoothed. Fixed on Switch: the picture is always scaled smoothly.", "Cómo se suaviza la imagen. Fija en Switch: la imagen siempre se escala suave.");
        case Command::scale: return tr("Inner resolution. Fixed at 1x on Switch: the GPU renderer is built for 1x only.", "Resolución interna. Fija en 1x en Switch: el renderizador de GPU solo está hecho para 1x.");
        case Command::sharp_2d: return tr("How sharp text and menus look. Fixed on Switch: the GPU renderer is built with sharp.", "Cómo de nítidos se ven los textos y menús. Fijo en Switch: el renderizador de GPU viene con nítido.");
        default: break;
        }
    }
    switch (c) {
    case Command::resume: return tr("Back to the game. Nothing is changed.", "Vuelve al juego. No se cambia nada.");
    case Command::save: return tr("Save the game now. One slot.", "Guarda la partida ahora. Un hueco.");
    case Command::load: return tr("Load the quick save. Unsaved progress is lost.", "Carga el guardado rápido. Se pierde lo no guardado.");
    case Command::reverb: return tr("Echo in the game's sound. Off sounds drier, with no echo in big rooms.", "Eco en el sonido del juego. Sin él suena más seco, sin eco en las salas grandes.");
    case Command::quit: return tr("Quit the game. Press again to confirm.", "Salir del juego. Pulsa otra vez para confirmar.");
    case Command::widescreen: return tr("Wide screen picture. Off shows the game in 4:3 with bars at the sides.", "Imagen panorámica. Sin ella el juego se ve en 4:3, con barras a los lados.");
    case Command::look: return tr("How the picture is smoothed. Applies at once.", "Cómo se suaviza la imagen. Se aplica al momento.");
    case Command::pace: return tr("Cap 30 holds the game to at most 30 pictures a second. Off holds nothing back.", "Tope 30 limita el juego a 30 imágenes por segundo como mucho. Sin tope no se limita nada.");
    case Command::deinterlace: return tr("Smooths interlaced pictures. Only the CPU software renderer does this so far; the GPU renderer shows one field.", "Suaviza las imágenes entrelazadas. Por ahora solo lo hace el renderizador por CPU; el de GPU muestra un campo.");
    case Command::menu_style: return tr("How this menu looks. Signboard is a wooden sign with hanging tabs and the help on a pinned note. Changes at once.",
                                        "Cómo se ve este menú. Letrero es un cartel de madera con pestañas colgantes y la ayuda en una nota clavada. Cambia al momento.");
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
    case Command::raster_skip: return tr("Diagnostic for the CPU software renderer: skips its drawing, so the game turns invisible on purpose. Does nothing on the GPU renderer.", "Diagnóstico del renderizador por CPU: salta su dibujo, así el juego se vuelve invisible a propósito. No hace nada con el de GPU.");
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
    case 3: return tr("Pad: stick dead zone, right stick direction and button layout.", "Mando: zona muerta, dirección del stick derecho y botones.");
    case 4: return tr("Development tools: for testing only. Everything off by default.", "Herramientas de desarrollo: solo para pruebas. Todo apagado por defecto.");
    default: return tr("Cheats: session rows last this run only. Completion rows write progress the game can save. Back up first.", "Trucos: los de sesión duran solo esta partida; los de completado se pueden guardar. Haz copia antes.");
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

// --- The Signboard look (PS2_MENU_STYLE=cartoon) ---
// A nailed board of red-brown planks with the tabs hanging from a rail, the rows in a routed-out recess and the
// help on a pinned parchment sheet: the game's wooden-sign menus in spirit, drawn entirely by the port (no game
// art is copied or shipped; the only game art on screen is the wumpa cursor, read from the player's own disc as
// before, with our drawn fruit when it is not there). Every position below is written in "board px": pixels of
// the approved 1280 x 720 design, where the board spans (72, 54) to (1208, 664). Pen::X/Y/L turn those into
// panel pixels for the current scale, so the same numbers draw the same board at 720p (s = 2, 1:1) and 1080p
// (s = 3, 1.5x).
namespace sb {
using raster::Mask;
using raster::Pt;

constexpr std::uint32_t kInk = rgba(38, 16, 10, 255), kInk2 = rgba(62, 28, 16, 255), kGrain = rgba(174, 99, 40, 150),
                        kSeam = rgba(98, 33, 20, 255), kNail = rgba(205, 190, 160, 255), kRecess = rgba(70, 26, 16, 255),
                        kGoldT = rgba(255, 226, 70, 255), kGoldB = rgba(250, 168, 0, 255), kGoldD = rgba(160, 96, 0, 255),
                        kCream = rgba(255, 240, 205, 255), kDimCream = rgba(230, 180, 140, 255), kParch = rgba(246, 226, 178, 255),
                        kParchD = rgba(214, 180, 120, 255), kParchInk = rgba(92, 50, 22, 255), kRed = rgba(214, 46, 30, 255),
                        kRedD = rgba(130, 20, 12, 255), kCyan = rgba(90, 214, 246, 255), kLeafG = rgba(88, 185, 71, 255),
                        kRope = rgba(196, 160, 98, 255), kRail = rgba(94, 60, 30, 255), kRailLit = rgba(150, 104, 54, 255),
                        kWhite = rgba(245, 240, 225, 255), kBlack = rgba(24, 20, 18, 255), kShadow = rgba(10, 5, 2, 255);
constexpr std::uint32_t kWood[4] = {rgba(148, 54, 34, 255), rgba(140, 50, 31, 255), rgba(156, 60, 36, 255), rgba(135, 46, 30, 255)};

constexpr double kBX0 = 72, kBY0 = 54, kBX1 = 1208, kBY1 = 664;    // the board
constexpr double kRX = kBX0 + 20, kRW = 676, kBY = kBY0 + 136, kBH = 410;  // the rows recess (the parchment sits right of it)
constexpr double kRailY = kBY0 + 80;
constexpr double kMargin = 40;                                     // room round the board for shadows and the tyre
constexpr int kUnitsW = 608, kUnitsH = 345;                        // panel size in font px (board + margins) / 2
// Tab tilts in degrees, counter-clockwise, one per page: fixed so the tabs hang the same way every time.
constexpr double kTabTilt[kPageCount] = {-0.88, -0.63, 1.36, -0.58, -0.97, 0.8};

inline std::uint32_t with_alpha(std::uint32_t c, int a) { return (c & 0x00FFFFFFu) | static_cast<std::uint32_t>(a) << 24; }

// The title's letters as round-capped strokes on a 5 x 7 grid (every letter the same weight and width).
struct Stroke {
    int n;
    Pt p[8];
};
inline const std::vector<Stroke> &title_glyph(char ch) {
    static const std::vector<Stroke> C{{8, {{5, 1.2}, {4, 0}, {1.2, 0}, {0, 1.2}, {0, 5.8}, {1.2, 7}, {4, 7}, {5, 5.8}}}};
    static const std::vector<Stroke> T{{2, {{0, 0}, {5, 0}}}, {2, {{2.5, 0}, {2.5, 7}}}};
    static const std::vector<Stroke> R{{7, {{0, 7}, {0, 0}, {3.8, 0}, {5, 1.1}, {5, 2.5}, {3.8, 3.6}, {0, 3.6}}}, {2, {{2.6, 3.6}, {5, 7}}}};
    static const std::vector<Stroke> N{{4, {{0, 7}, {0, 0}, {5, 7}, {5, 0}}}};
    static const std::vector<Stroke> X{{2, {{0, 0}, {5, 7}}}, {2, {{5, 0}, {0, 7}}}};
    static const std::vector<Stroke> none;
    switch (ch) {
    case 'C': return C;
    case 'T': return T;
    case 'R': return R;
    case 'N': return N;
    case 'X': return X;
    default: return none;
    }
}

// A flat RGBA layer with its own origin, for the parts that are painted level and then turned (tabs, the
// RESTART stamp, the parchment, the tyre) and for cached bubble lettering.
struct Layer {
    int x = 0, y = 0, w = 0, h = 0;
    std::vector<std::uint32_t> px;
    void reset(int x_, int y_, int w_, int h_) {
        x = x_; y = y_; w = std::max(0, w_); h = std::max(0, h_);
        px.assign(static_cast<std::size_t>(w) * h, 0);
    }
};

// Everything draws through a Pen: board px in, anti-aliased panel pixels out. `ox`/`oy` move the pen into a
// layer (its top-left in panel pixels), so the same calls paint the panel or a layer.
struct Pen {
    raster::Surface S;
    double f;          // panel px per board px (s / 2)
    double ox, oy;     // panel px of board px (0, 0)
    // An optional turn (the pinned parchment's degree): every point is turned about (rcx, rcy) after mapping,
    // counter-clockwise for a positive angle, the same sense as raster::over_rotated().
    double rs = 0, rc = 1, rcx = 0, rcy = 0;
    void turn(double deg, double cx, double cy) {
        rs = std::sin(deg * 3.14159265358979 / 180);
        rc = std::cos(deg * 3.14159265358979 / 180);
        rcx = cx;
        rcy = cy;
    }
    double X(double x) const { return x * f + ox; }
    double Y(double y) const { return y * f + oy; }
    double L(double v) const { return v * f; }
    Pt turned(Pt p) const {
        if (rs == 0) return p;
        const double dx = p.x - rcx, dy = p.y - rcy;
        return {rcx + dx * rc + dy * rs, rcy - dx * rs + dy * rc};
    }
    Pt at(double x, double y) const { return turned({X(x), Y(y)}); }
    std::vector<Pt> map(const std::vector<Pt> &m) const {
        std::vector<Pt> o(m.size());
        for (std::size_t i = 0; i < m.size(); ++i) o[i] = at(m[i].x, m[i].y);
        return o;
    }
    Mask poly_mask(const std::vector<Pt> &m) const {
        const std::vector<Pt> p = map(m);
        Mask k = raster::mask_around(p.data(), static_cast<int>(p.size()), 1);
        raster::cover_poly(k, p.data(), static_cast<int>(p.size()));
        return k;
    }
    void poly(const std::vector<Pt> &m, std::uint32_t c) { S.paint(poly_mask(m), c); }
    Mask line_mask(const std::vector<Pt> &m, double w, bool closed) const {
        const std::vector<Pt> p = map(m);
        Mask k = raster::mask_around(p.data(), static_cast<int>(p.size()), L(w));
        raster::cover_polyline(k, p.data(), static_cast<int>(p.size()), L(w), closed);
        return k;
    }
    void lines(const std::vector<Pt> &m, double w, std::uint32_t c, bool closed = false) { S.paint(line_mask(m, w, closed), c); }
    void line(double x0, double y0, double x1, double y1, double w, std::uint32_t c) { lines({{x0, y0}, {x1, y1}}, w, c); }
    void ellipse(double x0, double y0, double x1, double y1, std::uint32_t c) {  // bounding box, like the design's
        const Pt a = at(x0, y0), b = at(x1, y1);
        Mask k(static_cast<int>(a.x) - 1, static_cast<int>(a.y) - 1, static_cast<int>(b.x - a.x) + 4, static_cast<int>(b.y - a.y) + 4);
        raster::cover_ellipse(k, (a.x + b.x) / 2, (a.y + b.y) / 2, (b.x - a.x) / 2, (b.y - a.y) / 2);
        S.paint(k, c);
    }
    void ring(double cx, double cy, double rx, double ry, double w, std::uint32_t c) {  // an ellipse outline w wide, inside the box
        std::vector<Pt> m;
        for (int i = 0; i < 40; ++i) m.push_back({cx + std::cos(i * 6.2831853 / 40) * (rx - w / 2), cy + std::sin(i * 6.2831853 / 40) * (ry - w / 2)});
        lines(m, w, c, true);
    }
    Mask rrect_mask(double x0, double y0, double x1, double y1, double r) const {
        const Pt a = at(x0, y0), b = at(x1, y1);
        Mask k(static_cast<int>(a.x) - 1, static_cast<int>(a.y) - 1, static_cast<int>(b.x - a.x) + 4, static_cast<int>(b.y - a.y) + 4);
        raster::cover_rrect(k, a.x, a.y, b.x, b.y, L(r));
        return k;
    }
    void rrect(double x0, double y0, double x1, double y1, double r, std::uint32_t c) { S.paint(rrect_mask(x0, y0, x1, y1, r), c); }
    void rrect_v(double x0, double y0, double x1, double y1, double r, std::uint32_t top, std::uint32_t bot) {
        S.paint_v(rrect_mask(x0, y0, x1, y1, r), top, bot, Y(y0), Y(y1));
    }
    // The menu's own 5 x 8 font, one font px = 2 board px. `outline` rings every lit pixel one font px in ink,
    // which is what keeps cream lettering readable on red wood.
    int fpx() const { return std::max(1, static_cast<int>(std::lround(L(2)))); }
    void text(double x, double y, const std::string &line, std::uint32_t c, bool outline = false) {
        const int p = fpx(), x0 = static_cast<int>(std::lround(X(x))), y0 = static_cast<int>(std::lround(Y(y)));
        if (rs != 0) {  // on a turned pen each font pixel is placed at its turned centre, edges anti-aliased
            int lx = x0;
            for (unsigned code : letters(line)) {
                const char *g = glyph_of(code);
                for (int row = 0; row < 8; ++row)
                    for (int col = 0; col < 5; ++col) {
                        if (g[row * 6 + col] != '#') continue;
                        const Pt q = turned({lx + (col + 0.5) * p, y0 + (row + 0.5) * p});
                        S.rect_aa(q.x - p / 2.0, q.y - p / 2.0, q.x + p / 2.0, q.y + p / 2.0, c);
                    }
                lx += 6 * p;
            }
            return;
        }
        for (int pass = outline ? 0 : 1; pass < 2; ++pass) {
            int lx = x0;
            for (unsigned code : letters(line)) {
                const char *g = glyph_of(code);
                for (int row = 0; row < 8; ++row)
                    for (int col = 0; col < 5; ++col) {
                        if (g[row * 6 + col] != '#') continue;
                        if (pass == 0) S.rect(lx + (col - 1) * p, y0 + (row - 1) * p, 3 * p, 3 * p, kInk);
                        else S.rect(lx + col * p, y0 + row * p, p, p, c);
                    }
                lx += 6 * p;
            }
        }
    }
};

inline double text_w(const std::string &s, double px) { return width_of(s) * 6 * px; }

inline std::vector<Pt> wobble_poly(double x0, double y0, double x1, double y1, raster::Rand &rnd, double amt, double step) {
    std::vector<Pt> p;
    for (double x = x0; x < x1; x += step) p.push_back({x, y0 + rnd.uniform(-amt, amt)});
    for (double y = y0; y < y1; y += step) p.push_back({x1 + rnd.uniform(-amt, amt), y});
    for (double x = x1; x > x0; x -= step) p.push_back({x, y1 + rnd.uniform(-amt, amt)});
    for (double y = y1; y > y0; y -= step) p.push_back({x0 + rnd.uniform(-amt, amt), y});
    return p;
}

// A soft drop shadow: the shape's own mask, blurred and painted dark at an offset.
inline void drop_shadow(Pen &pen, Mask m, double dx, double dy, double blur, int alpha) {
    const int r = std::max(1, static_cast<int>(std::lround(pen.L(blur))));
    Mask g(m.x - 3 * r, m.y - 3 * r, m.w + 6 * r, m.h + 6 * r);
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < m.w; ++x) g.a[static_cast<std::size_t>(y + 3 * r) * g.w + x + 3 * r] = m.a[static_cast<std::size_t>(y) * m.w + x];
    raster::blur(g, std::max(1, r - 1));
    pen.S.paint(g, with_alpha(kShadow, alpha), static_cast<int>(std::lround(pen.L(dx))), static_cast<int>(std::lround(pen.L(dy))));
}

// a mask with b's coverage multiplied in (b looked up in panel coordinates)
inline Mask clipped(const Mask &a, const Mask &b) {
    Mask o = a;
    for (int y = 0; y < o.h; ++y)
        for (int x = 0; x < o.w; ++x) {
            std::uint8_t &v = o.a[static_cast<std::size_t>(y) * o.w + x];
            if (v) v = static_cast<std::uint8_t>(v * b.at(o.x + x, o.y + y) / 255);
        }
    return o;
}

// Bubble lettering from the 5 x 8 font: the lit pixels are merged into one smooth blob (blur, then a soft
// threshold), inked round, filled top-to-bottom and given a gleam along the top. Worked at 4x and averaged
// down, so the round edges come out anti-aliased at any scale. Each finished word is cached, since the
// heads and the help heading repeat frame after frame.
inline const Layer &bubble_word(const std::string &word, double px, std::uint32_t top, std::uint32_t bot, std::uint32_t ink) {
    struct Entry {
        std::string word;
        int px100;
        std::uint32_t top, bot, ink;
        Layer layer;
    };
    static std::vector<Entry> cache;
    const int key = static_cast<int>(std::lround(px * 100));
    for (const Entry &e : cache)
        if (e.word == word && e.px100 == key && e.top == top && e.bot == bot && e.ink == ink) return e.layer;
    if (cache.size() > 48) cache.clear();
    const int n = width_of(word), q = 4;
    const double p4 = px * q;  // one font px at 4x
    const int pad = static_cast<int>(std::ceil(3 * p4));
    const int W4 = static_cast<int>(std::ceil(n * 6 * p4)) + 2 * pad, H4 = static_cast<int>(std::ceil(8 * p4)) + 2 * pad;
    Mask m(0, 0, W4, H4);
    int i = 0;
    for (unsigned code : letters(word)) {
        const char *g = glyph_of(code);
        for (int row = 0; row < 8; ++row)
            for (int col = 0; col < 5; ++col) {
                if (g[row * 6 + col] != '#') continue;
                const int x0 = pad + static_cast<int>(std::lround((i * 6 + col) * p4)), y0 = pad + static_cast<int>(std::lround(row * p4));
                const int x1 = pad + static_cast<int>(std::lround((i * 6 + col + 1) * p4)), y1 = pad + static_cast<int>(std::lround((row + 1) * p4));
                for (int y = y0; y < y1; ++y)
                    for (int x = x0; x < x1; ++x) m.a[static_cast<std::size_t>(y) * W4 + x] = 255;
            }
        ++i;
    }
    const auto smooth = [&](Mask k, int grow) {
        if (grow > 0) {
            Mask g = raster::grown(k, grow);
            for (int y = 0; y < H4; ++y)
                for (int x = 0; x < W4; ++x) k.a[static_cast<std::size_t>(y) * W4 + x] = g.at(x, y);
        }
        raster::blur(k, std::max(1, static_cast<int>(std::lround(p4 * 0.42)) - 1));
        for (std::uint8_t &v : k.a) v = static_cast<std::uint8_t>(std::clamp((v - 95) * 255 / 30, 0, 255));
        return k;
    };
    const Mask fill4 = smooth(m, 0), ink4 = smooth(m, static_cast<int>(std::lround(p4 * 0.55)));
    const int W = (W4 + q - 1) / q, H = (H4 + q - 1) / q;
    const auto down = [&](const Mask &k) {
        Mask o(0, 0, W, H);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                int sum = 0;
                for (int j = 0; j < q; ++j)
                    for (int k2 = 0; k2 < q; ++k2) sum += k.at(x * q + k2, y * q + j);
                o.a[static_cast<std::size_t>(y) * W + x] = static_cast<std::uint8_t>(sum / (q * q));
            }
        return o;
    };
    const Mask fill = down(fill4), inked = down(ink4);
    Entry e{word, key, top, bot, ink, {}};
    e.layer.reset(-pad / q, -pad / q, W, H);
    raster::Surface s{e.layer.px.data(), W, H};
    s.paint(inked, ink);
    s.paint_v(fill, top, bot, pad / q, pad / q + 7 * px);
    Mask gleam(0, 0, W, H);  // the fill minus itself moved down a little leaves a lit top edge
    const int sh = std::max(1, static_cast<int>(std::lround(px * 0.6)));
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const int v = fill.at(x, y) - fill.at(x, y - sh);
            gleam.a[static_cast<std::size_t>(y) * W + x] = static_cast<std::uint8_t>(std::max(0, v) * 7 / 10);
        }
    s.paint(gleam, rgba(255, 255, 235, 255));
    cache.push_back(std::move(e));
    return cache.back().layer;
}

inline void blit_layer(raster::Surface &dst, const Layer &l, int at_x, int at_y) {
    for (int y = 0; y < l.h; ++y) {
        const int gy = at_y + l.y + y;
        if (gy < 0 || gy >= dst.h) continue;
        for (int x = 0; x < l.w; ++x) {
            const int gx = at_x + l.x + x;
            if (gx < 0 || gx >= dst.w) continue;
            const std::uint32_t c = l.px[static_cast<std::size_t>(y) * l.w + x];
            if (c >> 24) raster::over(dst.px[static_cast<std::size_t>(gy) * dst.w + gx], c | 0xFF000000u, static_cast<int>(c >> 24));
        }
    }
}

// A Pen that paints into a fresh layer covering the board-px box (x0, y0)-(x1, y1).
inline Pen layer_pen(const Pen &pen, Layer &L, double x0, double y0, double x1, double y1) {
    L.reset(static_cast<int>(std::floor(pen.X(x0))), static_cast<int>(std::floor(pen.Y(y0))), static_cast<int>(std::ceil(pen.L(x1 - x0))) + 2,
            static_cast<int>(std::ceil(pen.L(y1 - y0))) + 2);
    return Pen{{L.px.data(), L.w, L.h}, pen.f, pen.ox - L.x, pen.oy - L.y};
}

// A flat layer turned `deg` about panel point (cx, cy), as a new layer (bounding box grown to hold the corners).
inline Layer turned_layer(const Layer &flat, double deg, double cx, double cy) {
    const int m = static_cast<int>(std::ceil(std::max(flat.w, flat.h) * std::fabs(std::sin(deg * 3.14159265358979 / 180)))) + 2;
    Layer r;
    r.reset(flat.x - m, flat.y - m, flat.w + 2 * m, flat.h + 2 * m);
    raster::Surface rs{r.px.data(), r.w, r.h};
    raster::over_rotated(rs, flat.px, flat.w, flat.h, m, m, deg, cx - r.x, cy - r.y);
    return r;
}

// Finished pieces that repeat frame after frame (tabs, value pills, stamps, the swoosh), each painted once at
// this scale and then only copied. Keys carry everything the piece depends on, its place included.
struct Pieces {
    struct Entry {
        std::string key;
        Layer layer;
    };
    std::vector<Entry> e;
    template <class Make> const Layer &get(const std::string &key, Make &&make) {
        for (const Entry &x : e)
            if (x.key == key) return x.layer;
        if (e.size() >= 160) e.clear();  // a bound, not a policy: every page of the menu needs well under this
        e.push_back({key, make()});
        return e.back().layer;
    }
};

// px: one font pixel in board px (the design uses 3 for heads)
inline void bubble(Pen &pen, double x, double y, const std::string &word, double px, std::uint32_t top, std::uint32_t bot, std::uint32_t ink = kInk) {
    const Layer &l = bubble_word(word, pen.L(px), top, bot, ink);
    blit_layer(pen.S, l, static_cast<int>(std::lround(pen.X(x))), static_cast<int>(std::lround(pen.Y(y))));
}

// The CTTR NX title: stroke letters, ink ring, cyan rim, a gold (or orange-to-red) blend and a gleam.
inline double title(Pen &pen, double x, double y, const char *word, double u, std::uint32_t top, std::uint32_t bot) {
    const double adv = 8.0, stroke = 1.55, bob = 0.18;
    const auto mask = [&](double width) {
        Mask m(static_cast<int>(pen.X(x - 4 * u)), static_cast<int>(pen.Y(y - 4 * u)), static_cast<int>(pen.L((std::strlen(word) * adv + 8) * u)),
               static_cast<int>(pen.L(15 * u)));
        for (int i = 0; word[i]; ++i) {
            const double oy = (i % 2 ? bob : -bob) * u, ox = x + i * adv * u + stroke * u / 2;
            for (const Stroke &st : title_glyph(word[i])) {
                std::vector<Pt> p;
                for (int k = 0; k < st.n; ++k) p.push_back(pen.at(ox + st.p[k].x * u, y + st.p[k].y * u + oy));
                raster::cover_polyline(m, p.data(), st.n, pen.L(width));
            }
        }
        return m;
    };
    pen.S.paint(mask((stroke + 3.6) * u), kCyan);
    pen.S.paint(mask((stroke + 1.8) * u), kInk);
    const Mask fill = mask(stroke * u);
    pen.S.paint_v(fill, top, bot, pen.Y(y), pen.Y(y + 7 * u));
    Mask gleam(fill.x, fill.y, fill.w, fill.h);
    const int sh = std::max(1, static_cast<int>(std::lround(pen.L(0.45 * u))));
    for (int yy = 0; yy < fill.h; ++yy)
        for (int xx = 0; xx < fill.w; ++xx) {
            const int v = fill.a[static_cast<std::size_t>(yy) * fill.w + xx] - fill.at(fill.x + xx, fill.y + yy - sh);
            gleam.a[static_cast<std::size_t>(yy) * fill.w + xx] = static_cast<std::uint8_t>(std::max(0, v) * 3 / 4);
        }
    pen.S.paint(gleam, rgba(255, 255, 235, 255));
    return std::strlen(word) * adv * u;
}

// A half wreath of pointed gold leaves on an arc.
inline void laurel(Pen &pen, double cx, double cy, bool flip) {
    const double sgn = flip ? -1 : 1;
    for (int i = 0; i < 7; ++i) {
        const double a = (115 + i * 22) * 3.14159265358979 / 180, r = 30;
        const double x = cx + sgn * std::cos(a) * r * 0.75, y = cy - std::sin(a) * r;
        const double ang = a + 3.14159265358979 / 2 * (flip ? -1 : 1);
        double dx = std::cos(ang) * sgn * 0.75, dy = -std::sin(ang);
        const double n = std::hypot(dx, dy);
        dx /= n; dy /= n;
        const double nx = -dy, ny = dx, Ln = 13, Wd = 5;
        for (int pass = 0; pass < 2; ++pass) {
            const double g = pass == 0 ? 2.5 : 0;
            pen.poly({{x - dx * (Ln + g), y - dy * (Ln + g)}, {x + nx * (Wd + g), y + ny * (Wd + g)}, {x + dx * (Ln + g), y + dy * (Ln + g)}, {x - nx * (Wd + g), y - ny * (Wd + g)}},
                     pass == 0 ? kInk : (i % 2 ? kGoldT : kGoldB));
        }
    }
}

// A capsule with an ink edge `w` thick and a top-to-bottom blend inside (value pills, footer tokens).
inline void pill(Pen &pen, double x0, double y0, double x1, double y1, std::uint32_t top, std::uint32_t bot, double w = 3) {
    pen.rrect(x0, y0, x1, y1, (y1 - y0) / 2, kInk);
    pen.rrect_v(x0 + w, y0 + w, x1 - w, y1 - w, (y1 - y0) / 2 - w, top, bot);
}

inline void tri(Pen &pen, double cx, double cy, double sz, bool left) {
    if (left) pen.poly({{cx + sz * 0.6, cy - sz}, {cx + sz * 0.6, cy + sz}, {cx - sz * 0.8, cy}}, kInk);
    else pen.poly({{cx - sz * 0.6, cy - sz}, {cx - sz * 0.6, cy + sz}, {cx + sz * 0.8, cy}}, kInk);
}

// Our own round red fruit, the cursor when the player's wumpa icon cannot be read.
inline void fruit(Pen &pen, double x, double y, double r) {
    pen.ellipse(x - r - 2, y - r - 2, x + r + 2, y + r + 2, kInk);
    pen.ellipse(x - r, y - r, x + r, y + r, kRed);
    pen.ellipse(x - r * 0.55, y - r * 0.6, x - r * 0.1, y - r * 0.2, rgba(255, 150, 120, 255));
    const std::vector<Pt> leaf{{x, y - r}, {x + r * 0.9, y - r * 1.6}, {x + r * 0.25, y - r * 0.75}};
    pen.lines(leaf, 1, kInk, true);
    pen.poly(leaf, kLeafG);
}

// The player's wumpa icon (21 x 21, loaded from their disc) scaled to the fruit's box with bilinear sampling.
inline void wumpa_icon_at(Pen &pen, double cx, double cy, double size, const std::uint32_t *icon) {
    const double d = pen.L(size), x0 = pen.X(cx) - d / 2, y0 = pen.Y(cy) - d / 2;
    for (int y = static_cast<int>(y0); y < static_cast<int>(y0 + d) + 1; ++y)
        for (int x = static_cast<int>(x0); x < static_cast<int>(x0 + d) + 1; ++x) {
            if (x < 0 || y < 0 || x >= pen.S.w || y >= pen.S.h) continue;
            const double sx = (x + 0.5 - x0) / d * kWumpaIconW - 0.5, sy = (y + 0.5 - y0) / d * kWumpaIconH - 0.5;
            const int ix = static_cast<int>(std::floor(sx)), iy = static_cast<int>(std::floor(sy));
            const double fx = sx - ix, fy = sy - iy;
            double a = 0, rr = 0, gg = 0, bb = 0;
            for (int k = 0; k < 4; ++k) {
                const int qx = ix + (k & 1), qy = iy + (k >> 1);
                if (qx < 0 || qy < 0 || qx >= kWumpaIconW || qy >= kWumpaIconH) continue;
                const std::uint32_t c = icon[qy * kWumpaIconW + qx];
                const double w = ((k & 1) ? fx : 1 - fx) * ((k >> 1) ? fy : 1 - fy) * ((c >> 24) & 0xFF);
                a += w; rr += (c & 0xFF) * w; gg += ((c >> 8) & 0xFF) * w; bb += ((c >> 16) & 0xFF) * w;
            }
            if (a < 0.5) continue;
            raster::over(pen.S.px[static_cast<std::size_t>(y) * pen.S.w + x],
                         raster::pack(static_cast<int>(rr / a), static_cast<int>(gg / a), static_cast<int>(bb / a), 255), static_cast<int>(a));
        }
}

// The selected row: a gold paint stroke with ragged ends and an ink edge.
inline void swoosh(Pen &pen, double x0, double y0, double x1, double y1) {
    raster::Rand rnd{0x5EED5u};  // the same rag every frame, so it does not shimmer
    const double my = (y0 + y1) / 2;
    std::vector<Pt> p{{x0 + 6, y0 + 3}};
    for (double x = x0 + 30; x < x1; x += 30) p.push_back({x, y0 + rnd.uniform(-1.5, 1.5)});
    p.push_back({x1, y0 + 4}); p.push_back({x1 + 8, my}); p.push_back({x1 - 2, y1 - 2});
    for (double x = x1 - 30; x > x0; x -= 30) p.push_back({x, y1 + rnd.uniform(-1.5, 1.5)});
    p.push_back({x0, y1 - 2}); p.push_back({x0 - 6, my});
    std::vector<Pt> sh(p), up(p);
    for (Pt &q : sh) { q.x += 3; q.y += 4; }
    for (Pt &q : up) q.y = std::min(q.y, my - 2);
    pen.poly(sh, rgba(30, 10, 5, 255));
    pen.poly(p, kGoldB);
    pen.poly(up, kGoldT);
    pen.lines(p, 3, kInk, true);
}

// A start-line strip of black and white squares inside an ink edge.
inline void checker(Pen &pen, double x0, double y0, double x1, int rows, double sq) {
    const double h = rows * sq;
    pen.rrect(x0 - 2, y0 - 2, x1 + 2, y0 + h + 2, 0, kInk);
    for (int r = 0; r < rows; ++r) {
        int i = 0;
        for (double x = x0; x < x1; x += sq, ++i)
            pen.rrect(x, y0 + r * sq, std::min(x1, x + sq), y0 + (r + 1) * sq, 0, (i + r) % 2 ? kWhite : kBlack);
    }
}

// A waving chequered flag on a short pole.
inline void flag(Pen &pen, double x, double y, double w, double h) {
    pen.line(x, y - 4, x, y + h + 26, 6, kInk);
    pen.line(x, y - 4, x, y + h + 26, 3, kRailLit);
    pen.ellipse(x - 5, y - 10, x + 5, y, kInk);
    pen.ellipse(x - 3, y - 8, x + 3, y - 2, kGoldT);
    const int cols = 6, rows = 4;
    const auto P = [&](int i, int j) {
        const double u = static_cast<double>(i) / cols;
        return Pt{x + 3 + u * w, y + j * h / rows + std::sin(u * 3.14159265358979 * 1.6) * 5};
    };
    std::vector<Pt> outline;
    for (int i = 0; i <= cols; ++i) outline.push_back(P(i, 0));
    outline.push_back(P(cols, rows));
    for (int i = cols; i >= 0; --i) outline.push_back(P(i, rows));
    pen.poly(outline, kInk);
    for (int i = 0; i < cols; ++i)
        for (int j = 0; j < rows; ++j) {
            std::vector<Pt> q{P(i, j), P(i + 1, j), P(i + 1, j + 1), P(i, j + 1)};
            for (Pt &k : q) k.y += (j == 0 ? 1.5 : 0) - (j == rows - 1 ? 1.5 : 0);
            pen.poly(q, (i + j) % 2 ? kWhite : kBlack);
        }
    pen.lines(outline, 3, kInk, true);
}

// A chunky tyre: tread blocks, dark sidewall, gold five-bolt hub, turned `angle` degrees, with a soft shadow.
inline void tire(Pen &pen, double cx, double cy, double r, double angle) {
    const double S = r * 2.6;
    Layer L;
    L.reset(static_cast<int>(pen.X(cx - S / 2)), static_cast<int>(pen.Y(cy - S / 2)), static_cast<int>(pen.L(S)) + 2, static_cast<int>(pen.L(S)) + 2);
    Pen lp{{L.px.data(), L.w, L.h}, pen.f, pen.ox - L.x, pen.oy - L.y};
    const double pi = 3.14159265358979;
    lp.ellipse(cx - r - 3, cy - r - 3, cx + r + 3, cy + r + 3, kInk);
    for (int i = 0; i < 22; ++i) {
        const double a = 2 * pi * i / 22, w = 0.09;
        const auto ring = [&](double o, double rr) { return Pt{cx + std::cos(a + o) * rr, cy + std::sin(a + o) * rr}; };
        lp.poly({ring(-w, r - 2), ring(-w, r + 6), ring(w, r + 6), ring(w, r - 2)}, kInk);
        lp.poly({ring(-w * 0.6, r), ring(-w * 0.6, r + 3.5), ring(w * 0.6, r + 3.5), ring(w * 0.6, r)}, rgba(58, 54, 52, 255));
    }
    lp.ellipse(cx - r, cy - r, cx + r, cy + r, rgba(46, 42, 40, 255));
    lp.ring(cx, cy, r * 0.78, r * 0.78, 3, rgba(78, 72, 68, 255));
    const double hr = r * 0.48;
    lp.ellipse(cx - hr - 3, cy - hr - 3, cx + hr + 3, cy + hr + 3, kInk);
    lp.ellipse(cx - hr, cy - hr, cx + hr, cy + hr, kGoldB);
    lp.ellipse(cx - hr, cy - hr, cx + hr * 0.7, cy + hr * 0.3, kGoldT);
    for (int i = 0; i < 5; ++i) {
        const double a = 2 * pi * i / 5 - pi / 2, bx = cx + std::cos(a) * hr * 0.55, by = cy + std::sin(a) * hr * 0.55;
        lp.ellipse(bx - 2.2, by - 2.2, bx + 2.2, by + 2.2, kGoldD);
    }
    lp.ellipse(cx - 4, cy - 4, cx + 4, cy + 4, kInk);
    lp.ellipse(cx - 2, cy - 2, cx + 2, cy + 2, kGoldT);
    std::vector<Pt> sheen;  // a short highlight arc on the sidewall
    for (int k = 0; k <= 10; ++k) {
        const double t = (200 + k * 5) * pi / 180;
        sheen.push_back({cx + std::cos(t) * (r * 0.9 - 1.5), cy + std::sin(t) * (r * 0.9 - 1.5)});
    }
    lp.lines(sheen, 3, rgba(120, 112, 106, 255));
    Layer T;  // the tyre turned
    T.reset(L.x, L.y, L.w, L.h);
    raster::Surface ts{T.px.data(), T.w, T.h};
    raster::over_rotated(ts, L.px, L.w, L.h, 0, 0, angle, L.w / 2.0, L.h / 2.0);
    Mask a(T.x, T.y, T.w, T.h);
    for (std::size_t i = 0; i < T.px.size(); ++i) a.a[i] = static_cast<std::uint8_t>(T.px[i] >> 24);
    drop_shadow(pen, a, 6, 8, 6, 150);
    blit_layer(pen.S, T, 0, 0);
}

// Faint tread trails burnt into the wood along a gentle curve.
inline void skids(Pen &pen, double x0, double y0, double length) {
    for (int lane = 0; lane < 2; ++lane)
        for (double t = 0; t < length; t += 9) {
            const double u = t / length, X = x0 + t, Y = y0 + lane * 14 + std::sin(u * 3.14159265358979) * -8;
            pen.rrect(X, Y, X + 5, Y + 8, 0, rgba(40, 12, 6, static_cast<int>(115 * std::sin(u * 3.14159265358979) + 15)));
        }
}

// The parts that never change while the menu is open at one scale: board, title, lights, flag, rail, recess,
// checker strip, tyre and footer tokens, and the bare parchment sheet (kept apart, since its help text is
// written on it every frame before it is turned). Built once per scale, then copied each frame.
struct Static {
    int s = -1, w = 0, h = 0;
    std::vector<std::uint32_t> board;
    double parch_cx = 0, parch_cy = 0;  // the parchment's turn centre, panel px (the help is written on the same turn)
    Pieces pieces;
};

inline void build_static(Static &st, int s) {
    st.s = s;
    st.w = kUnitsW * s;
    st.h = kUnitsH * s;
    st.board.assign(static_cast<std::size_t>(st.w) * st.h, 0);
    st.pieces.e.clear();
    Pen pen{{st.board.data(), st.w, st.h}, s / 2.0, (kMargin - kBX0) * s / 2.0, (kMargin - kBY0) * s / 2.0};
    raster::Rand rnd{11};
    // the board: wobbly ink outline round horizontal planks, with a drop shadow
    const std::vector<Pt> outline = wobble_poly(kBX0, kBY0, kBX1, kBY1, rnd, 2.5, 40);
    const Mask shape = pen.poly_mask(outline);
    drop_shadow(pen, shape, 8, 10, 10, 150);
    {
        std::vector<std::uint32_t> planks(st.board.size(), 0);
        Pen pp{{planks.data(), st.w, st.h}, pen.f, pen.ox, pen.oy};
        int n = 0;
        for (double y = kBY0; y < kBY1; y += 44, ++n) {
            const double h = std::min(44.0, kBY1 - y);
            pp.rrect(kBX0, y, kBX1, y + h, 0, kWood[n % 4]);
            for (int g = 0; g < 7; ++g) {
                const double gy = y + rnd.range(4, std::max(5, static_cast<int>(h) - 4)), gx = rnd.range(static_cast<int>(kBX0), static_cast<int>(kBX1) - 60);
                const double gl = rnd.range(60, 260);
                pp.line(gx, gy, std::min(kBX1, gx + gl), gy + rnd.range(-2, 2), 2, kGrain);
            }
            if (rnd.next() < 0.6) {  // a knot
                const double kx = rnd.range(static_cast<int>(kBX0) + 80, static_cast<int>(kBX1) - 80), ky = y + h / 2;
                pp.ring(kx, ky, 9, 5, 2, kSeam);
            }
            pp.line(kBX0, y + h - 1, kBX1, y + h - 1, 2, kSeam);
            pp.line(kBX0, y + 1, kBX1, y + 1, 1, rgba(196, 108, 58, 120));
            for (const double nx : {kBX0 + 14, kBX1 - 14}) {
                const double ny = y + h / 2;
                pp.ellipse(nx - 4, ny - 4, nx + 4, ny + 4, kInk2);
                pp.ellipse(nx - 3, ny - 4, nx + 2, ny + 1, kNail);
            }
        }
        for (int y = 0; y < shape.h; ++y)  // the planks, cut to the board's outline
            for (int x = 0; x < shape.w; ++x) {
                const int gx = shape.x + x, gy = shape.y + y, cov = shape.a[static_cast<std::size_t>(y) * shape.w + x];
                if (!cov || gx < 0 || gy < 0 || gx >= st.w || gy >= st.h) continue;
                const std::uint32_t c = planks[static_cast<std::size_t>(gy) * st.w + gx];
                if (c >> 24) raster::over(st.board[static_cast<std::size_t>(gy) * st.w + gx], c | 0xFF000000u, static_cast<int>((c >> 24) * cov / 255));
            }
    }
    pen.lines(outline, 5, kInk, true);
    skids(pen, kBX0 + 660, kBY0 + 22, 300);
    // title: CTTR NX centred between the laurels, subtitle beside
    const double tx = kBX0 + 34, ty = kBY0 + 16, u = 5.0, nx_end = tx + 284;
    laurel(pen, tx + 2, ty + 30, false);
    const double span = 6 * 8.0 * u + 16 - (8.0 - 5 - 1.55) * u;
    const double sx = (tx + 2 + nx_end + 16) / 2 - span / 2;
    const double cw = title(pen, sx, ty + 4, "CTTR", u, kGoldT, kGoldB);
    title(pen, sx + cw + 16, ty + 4, "NX", u, rgba(255, 120, 70, 255), kRed);
    laurel(pen, nx_end + 16, ty + 30, true);
    pen.text(nx_end + 60, ty + 22, "OFFICIAL ENTRY - SETTINGS", kCream, true);
    // start lights, top right, and the flag beside them
    const double lx1 = kBX1 - 30, lx0 = lx1 - 92, ly = ty + 14;
    pen.rrect(lx0, ly, lx1, ly + 30, 15, kInk);
    pen.rrect(lx0 + 3, ly + 3, lx1 - 3, ly + 27, 12, rgba(70, 40, 22, 255));
    const std::uint32_t lamps[3] = {kRed, kGoldB, kLeafG};
    for (int i = 0; i < 3; ++i) {
        const double cx = lx0 + 22 + i * 24, cy = ly + 15;
        pen.ellipse(cx - 9, cy - 9, cx + 9, cy + 9, kInk);
        pen.ellipse(cx - 7, cy - 7, cx + 7, cy + 7, lamps[i]);
        pen.ellipse(cx - 5, cy - 5, cx - 1, cy - 2, rgba(255, 250, 230, 255));
    }
    flag(pen, lx0 - 66, ly - 12, 44, 28);
    // the rail the tabs hang from
    pen.rrect(kBX0 + 18, kRailY - 6, kBX1 - 18, kRailY + 6, 6, kInk);
    pen.rrect(kBX0 + 20, kRailY - 4, kBX1 - 20, kRailY + 4, 4, kRail);
    pen.line(kBX0 + 26, kRailY - 1, kBX1 - 26, kRailY - 1, 2, kRailLit);
    // the rows recess: routed out, darker, inner shadow top-left, lit lower lip
    {
        const double x0 = kRX, y0 = kBY, x1 = kRX + kRW, y1 = kBY + kBH, r = 14;
        pen.rrect(x0, y0, x1, y1, r, kInk);
        pen.rrect(x0 + 3, y0 + 3, x1 - 3, y1 - 3, r - 3, kRecess);
        Mask ring = pen.rrect_mask(x0 + 3, y0 + 3, x1 + 3, y1 + 3, r);
        const Mask inner = pen.rrect_mask(x0 + 9, y0 + 9, x1 - 3, y1 - 3, r - 6);
        for (int y = 0; y < ring.h; ++y)
            for (int x = 0; x < ring.w; ++x) {
                std::uint8_t &v = ring.a[static_cast<std::size_t>(y) * ring.w + x];
                v = static_cast<std::uint8_t>(std::max(0, v - inner.at(ring.x + x, ring.y + y)));
            }
        const int br = std::max(1, static_cast<int>(std::lround(pen.L(3))));
        Mask g(ring.x - 3 * br, ring.y - 3 * br, ring.w + 6 * br, ring.h + 6 * br);
        for (int y = 0; y < ring.h; ++y)
            for (int x = 0; x < ring.w; ++x) g.a[static_cast<std::size_t>(y + 3 * br) * g.w + x + 3 * br] = ring.a[static_cast<std::size_t>(y) * ring.w + x];
        raster::blur(g, std::max(1, br - 1));
        pen.S.paint(clipped(g, pen.rrect_mask(x0, y0, x1, y1, r)), rgba(0, 0, 0, 120));
        Mask edge = pen.rrect_mask(x0, y0, x1, y1, r);
        const Mask hole = pen.rrect_mask(x0 + 3, y0 + 3, x1 - 3, y1 - 3, r - 3);
        for (int y = 0; y < edge.h; ++y)
            for (int x = 0; x < edge.w; ++x) {
                std::uint8_t &v = edge.a[static_cast<std::size_t>(y) * edge.w + x];
                v = static_cast<std::uint8_t>(std::max(0, v - hole.at(edge.x + x, edge.y + y)));
            }
        pen.S.paint(edge, kInk);
        pen.line(x0 + r, y1 + 1, x1 - r, y1 + 1, 2, rgba(190, 104, 56, 255));
    }
    // footer: button tokens, the start-line strip and the tyre in the corner
    {
        static const char *const kTokens[][2] = {{"A", "SELECT"}, {"B", "BACK"}, {"L R", "PAGES"}, {"+", "CLOSE"}, {"D-PAD", "MOVE"}, {"< >", "ADJUST"}};
        const double fy = kBY1 - 50;
        double fx = kBX0 + 28;
        for (const auto &t : kTokens) {
            const double bw = std::max(28.0, text_w(t[0], 2) + 16);
            pen.rrect(fx, fy, fx + bw, fy + 28, 14, kInk);
            pen.rrect(fx + 3, fy + 3, fx + bw - 3, fy + 25, 11, kGoldB);
            pen.rrect(fx + 3, fy + 3, fx + bw - 3, fy + 13, 8, kGoldT);
            pen.text(fx + std::floor((bw - text_w(t[0], 2)) / 2) + 1, fy + 7, t[0], kInk);
            pen.text(fx + bw + 8, fy + 7, t[1], kCream, true);
            fx += bw + text_w(t[1], 2) + 30;
        }
    }
    checker(pen, kBX0 + 24, kBY1 - 18, kBX1 - 120, 2, 7);
    tire(pen, kBX1 - 30, kBY1 - 14, 40, 12);
    // the bare parchment sheet (shadow included), painted level in its own layer and laid on turned a degree;
    // the help text is written each frame through a pen with the same turn
    {
        const double hx0 = kRX + kRW + 22, hx1 = kBX1 - 22, y0 = kBY - 4, y1 = kBY + kBH + 4, padb = 30;
        Layer L;
        L.reset(static_cast<int>(pen.X(hx0 - padb)), static_cast<int>(pen.Y(y0 - padb)), static_cast<int>(pen.L(hx1 - hx0 + 2 * padb)),
                static_cast<int>(pen.L(y1 - y0 + 2 * padb)));
        Pen lp{{L.px.data(), L.w, L.h}, pen.f, pen.ox - L.x, pen.oy - L.y};
        const std::vector<Pt> poly = wobble_poly(hx0, y0, hx1, y1, rnd, 3, 18);
        const Mask m = lp.poly_mask(poly);
        drop_shadow(lp, m, 6, 8, 6, 140);
        lp.S.paint(m, kParch);
        Mask burn = lp.line_mask(poly, 14, true);  // a soft burnt edge, inside the sheet only
        const int br = std::max(1, static_cast<int>(std::lround(lp.L(5))));
        Mask g(burn.x - 3 * br, burn.y - 3 * br, burn.w + 6 * br, burn.h + 6 * br);
        for (int y = 0; y < burn.h; ++y)
            for (int x = 0; x < burn.w; ++x) g.a[static_cast<std::size_t>(y + 3 * br) * g.w + x + 3 * br] = burn.a[static_cast<std::size_t>(y) * burn.w + x];
        raster::blur(g, std::max(1, br - 1));
        lp.S.paint(clipped(g, m), kParchD);
        lp.lines(poly, 3, kInk2, true);
        const double cx = (hx0 + hx1) / 2;
        lp.ellipse(cx - 7, y0 + 6, cx + 7, y0 + 20, kInk2);
        lp.ellipse(cx - 5, y0 + 7, cx + 3, y0 + 15, kNail);
        st.parch_cx = pen.X(cx);
        st.parch_cy = pen.Y(kBY);
        raster::over_rotated(pen.S, L.px, L.w, L.h, L.x, L.y, -1.0, st.parch_cx, st.parch_cy);
    }
}

}  // namespace sb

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
        if (now != selected_) {  // a pick of another row disarms, as moving does
            quit_armed_ = false;
            cheat_armed_ = Command::none;
        }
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
    if (values.menu_signboard) {  // the Signboard look (PS2_MENU_STYLE=cartoon) is its own painter and geometry
        draw_signboard(window_width, window_height, values, out);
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
    entry_y_ = out.y + body_y + centre * s;  // the origin of row_top_offset(): select_at() adds each row's own offset (it used to add row 0's twice)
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
            body = help_text(sel_cmd, values);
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
            const bool note = !values.notice.empty();
            const std::vector<std::string> ilines = wrap(note ? values.notice : std::string(page_intro(page)), help_iw / (6 * s));
            const int intro_h = 1 + 4 * s + 8 * s + 4 * s + 10 * s * static_cast<int>(ilines.size());
            int iy = body_y + body_h * s - 6 * s - intro_h;
            c.fill(help_ix, iy, help_iw, 1, kEdge);
            iy += 1 + 4 * s;
            c.text(help_ix, iy, s, page_tab(page), kAccent);
            iy += 8 * s + 4 * s;
            for (const std::string &line : ilines) {
                c.text(help_ix, iy, s, line, note ? kAmber : kDim);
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
        if (quit_armed_ || cheat_armed_ != Command::none) chip("A", "CONFIRM");  // contextual chip (#21a): while Quit or a progress cheat is armed, A confirms it
    }
    // Centred modal widget (#18): drawn last, over the menu, only while open. Content comes from open_modal();
    // the cheats worker opens it with the "BEFORE YOU CHEAT" text. Input stays trapped (see the guards in
    // move/page_step/choose/side/select_at) until modal_choose()/modal_cancel() closes it.
    if (modal_.open) draw_modal(out, s);
}

// The Signboard look (PS2_MENU_STYLE=cartoon, the value kept from the Cartoon look it replaces so existing
// config.txt files keep working). Its own geometry (a 608 x 345 font-px panel; s = 2 at 720p, 3 at 1080p) and
// its own row pitch: rows keep the menu's 14-font-px pitch so the 13-row CHEATS page fits the recess, and
// select_at() works unchanged from entry_x_/entry_y_/entry_w_/entry_h_. The static board is cached per scale;
// each frame copies it and paints only the tabs, the rows and the help.
void Menu::draw_signboard(int window_width, int window_height, const Values &values, Picture &out) {
    using namespace sb;
    const int page = page_index(), rows = page_row_count(page), sel_row = page_row_of_selectable(page, selected_);
    const int s = std::clamp(std::min(window_height * 17 / 20 / 305, window_width * 23 / 25 / 568), 1, 6);
    static Static st;
    if (st.s != s) build_static(st, s);
    out.width = st.w;
    out.height = st.h;
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(0, (window_height - out.height) / 2);
    out.rgba = st.board;
    Pen pen{{out.rgba.data(), out.width, out.height}, s / 2.0, (kMargin - kBX0) * s / 2.0, (kMargin - kBY0) * s / 2.0};
    // Tabs hang from the rail on two ropes; the open page's tab hangs lower, gold, with a shadow. Each tab is
    // painted level, turned and kept (two versions per tab: open and not).
    {
        double x = kBX0 + 28;
        for (int p = 0; p < kPageCount; ++p) {
            const std::string label = page_tab(p);
            const bool active = p == page;
            const double w = text_w(label, 2) + 46, h = 30, top = kRailY + (active ? 16 : 6);
            const Layer &tab = st.pieces.get("tab" + std::to_string(p) + (active ? "a" : "i"), [&] {
                Layer L;
                Pen lp = layer_pen(pen, L, x - 10, kRailY - 10, x + w + 16, kRailY + h + 30);
                for (const double rx : {x + 12, x + w - 12}) {
                    lp.line(rx, kRailY, rx, top + 4, 4, kInk);
                    lp.line(rx, kRailY, rx, top + 4, 2, kRope);
                }
                std::uint32_t tcol, nfill, ncol;
                if (active) {
                    lp.rrect(x + 3, top + 5, x + w + 3, top + h + 5, 7, rgba(20, 8, 4, 170));
                    lp.rrect(x, top, x + w, top + h, 7, kInk);
                    lp.rrect(x + 3, top + 3, x + w - 3, top + h - 3, 5, kGoldB);
                    lp.rrect(x + 3, top + 3, x + w - 3, top + h / 2, 5, kGoldT);
                    tcol = kInk; nfill = kInk; ncol = kGoldT;
                } else {
                    lp.rrect(x, top, x + w, top + h, 7, kInk);
                    lp.rrect(x + 3, top + 3, x + w - 3, top + h - 3, 5, rgba(126, 44, 28, 255));
                    lp.line(x + 8, top + 11, x + w - 8, top + 11, 2, rgba(160, 76, 40, 255));
                    tcol = kCream; nfill = kGoldB; ncol = kInk;
                }
                const double cx = x + 17, cy = top + h / 2;
                lp.ellipse(cx - 10, cy - 10, cx + 10, cy + 10, kInk);
                lp.ellipse(cx - 8, cy - 8, cx + 8, cy + 8, nfill);
                lp.text(cx - 5 + 1, cy - 7, std::to_string(p + 1), ncol);
                lp.text(x + 32, cy - 7, label, tcol, !active);
                return turned_layer(L, kTabTilt[p], pen.X(x + w / 2), pen.Y(kRailY));
            });
            blit_layer(pen.S, tab, 0, 0);
            x += w + 12;
        }
    }
    // Rows in the recess, from its top (a page with fewer rows leaves room below, as on the design).
    const double base = kBY + 4;
    const auto row_y = [&](int r) { return base + 2 * row_top_offset(page, r); };
    entry_x_ = out.x + static_cast<int>(std::lround(pen.X(kRX + 12)));
    entry_y_ = out.y + static_cast<int>(std::lround(pen.Y(base - 3)));  // row r's band is entry_y_ + row_top_offset(r) * s
    entry_w_ = static_cast<int>(std::lround(pen.L(kRW - 28)));
    entry_h_ = 14 * s;
    if (sel_row >= 0 && sel_row < rows) {
        const double y = row_y(sel_row);
        blit_layer(pen.S, st.pieces.get("swoosh" + std::to_string(static_cast<int>(y)), [&] {
            Layer L;
            Pen lp = layer_pen(pen, L, kRX, y - 8, kRX + kRW, y + 34);
            swoosh(lp, kRX + 12, y - 4, kRX + kRW - 16, y + 26);
            return L;
        }), 0, 0);
    }
    for (int r = 0; r < rows; ++r) {
        const double y = row_y(r);
        if (page_row_is_head(page, r)) {
            bubble(pen, kRX + 18, y - 2, page_row_head(page, r), 3, kGoldT, kGoldB);
            continue;
        }
        const Command cmd = page_row_command(page, r);
        const bool lit = r == sel_row;
        if (lit) {
            if (const std::uint32_t *icon = wumpa_icon()) wumpa_icon_at(pen, kRX + 32, y + 11, 22, icon);
            else fruit(pen, kRX + 32, y + 11, 9);
        }
        const std::string label = entry_label(cmd, values, quit_armed_), value = entry_value(cmd, values), key = page_row_key(page, r);
        pen.text(kRX + 58, y + 4, label, lit ? kInk : (cmd == Command::session ? kDimCream : kCream), !lit);
        double right = kRX + kRW - 30;
        if (!key.empty()) {  // a hotkey hint (DEVELOPER page): small, at the far right
            pen.text(right - text_w(key, 2), y + 4, key, lit ? kInk : kDimCream, !lit);
            right -= text_w(key, 2) + 10;
        }
        double stamp_right = right;
        if (!value.empty()) {
            // An adjustable value comes as "< text >": the pill's ink triangles stand in for the brackets. A value
            // without them (locked by an environment key, or a plain readout) gets the pill and no triangles.
            // A readout after the brackets (the GPU clock's "(now 384 MHz)") goes beside the pill, so the pill keeps
            // its triangles as on the design instead of falling back to bracket letters on a console that reports a clock.
            std::string shown = value, readout;
            if (shown.compare(0, 2, "< ") == 0) {
                const std::size_t close = shown.find(" > ");
                if (close != std::string::npos) {
                    readout = shown.substr(close + 3);
                    shown = shown.substr(0, close + 2);
                }
            }
            const bool arrows = shown.size() >= 4 && shown.compare(0, 2, "< ") == 0 && shown.compare(shown.size() - 2, 2, " >") == 0;
            if (arrows) shown = shown.substr(2, shown.size() - 4);
            const double vx1 = right, vx0 = vx1 - (text_w(shown, 2) + (arrows ? 52 : 28));
            if (!readout.empty()) pen.text(vx0 - 12 - text_w(readout, 2), y + 4, readout, lit ? kInk : kDimCream, !lit);
            const std::string key = "pill" + std::to_string(static_cast<int>(vx0 * 2)) + "|" + std::to_string(static_cast<int>(y)) + (lit ? "L" : "") +
                                    (arrows ? "A" : "") + shown;
            blit_layer(pen.S, st.pieces.get(key, [&] {
                Layer L;
                Pen lp = layer_pen(pen, L, vx0 - 2, y - 3, vx1 + 2, y + 25);
                pill(lp, vx0, y - 1, vx1, y + 23, lit ? rgba(255, 248, 220, 255) : kGoldT, lit ? rgba(250, 214, 140, 255) : kGoldB);
                if (arrows) {
                    tri(lp, vx0 + 15, y + 11, 5, true);
                    tri(lp, vx1 - 15, y + 11, 5, false);
                }
                lp.text(vx0 + (arrows ? 26 : 14), y + 4, shown, kInk);
                return L;
            }), 0, 0);
            stamp_right = vx0 - 12 - (readout.empty() ? 0 : text_w(readout, 2) + 12);
        }
        if (has_restart_badge(cmd, values)) {  // a red RESTART stamp, knocked on at a slight angle
            const double sw = text_w("RESTART", 2) + 18, sx1 = stamp_right, sx0 = sx1 - sw;
            blit_layer(pen.S, st.pieces.get("stamp" + std::to_string(static_cast<int>(sx0 * 2)) + "|" + std::to_string(static_cast<int>(y)), [&] {
                Layer L;
                Pen lp = layer_pen(pen, L, sx0 - 2, y - 3, sx1 + 2, y + 25);
                lp.rrect(sx0, y - 1, sx1, y + 23, 5, kInk);
                lp.rrect(sx0 + 3, y + 2, sx1 - 3, y + 20, 3, kRed);
                lp.text(sx0 + 9, y + 4, "RESTART", rgba(255, 236, 220, 255));
                return turned_layer(L, 3, pen.X((sx0 + sx1) / 2), pen.Y(y + 11));
            }), 0, 0);
        }
    }
    // Help on the pinned parchment (laid on turned with the board): written through a pen with the same turn.
    {
        Pen hp = pen;
        hp.turn(-1.0, st.parch_cx, st.parch_cy);
        const double hx0 = kRX + kRW + 22, hx1 = kBX1 - 22, tx = hx0 + 22;
        const int chars = static_cast<int>((hx1 - hx0 - 44) / 12);
        const Command sel_cmd = page_row_command(page, sel_row);
        std::string heading, body;
        if (sel_cmd == Command::session) {
            heading = tr("SESSION", "SESION");
            body = values.session;
        } else {
            heading = upper_label(entry_label(sel_cmd, values, quit_armed_));
            body = help_text(sel_cmd, values);
        }
        double y = kBY + 30;
        {
            const double head_px = std::min(3.0, (hx1 - hx0 - 44) / std::max(1, width_of(heading) * 6));  // a long heading shrinks to fit
            const Layer &word = bubble_word(heading, pen.L(head_px), rgba(230, 90, 40, 255), kRedD, rgba(70, 28, 12, 255));
            const int ox = static_cast<int>(std::lround(pen.X(tx))) + word.x, oy = static_cast<int>(std::lround(pen.Y(y))) + word.y;
            raster::over_rotated(pen.S, word.px, word.w, word.h, ox, oy, -1.0, st.parch_cx, st.parch_cy);
        }
        y += 40;
        const bool note = !values.notice.empty();  // a confirmation takes the page intro's place under the page name
        const std::vector<std::string> intro = wrap(note ? values.notice : std::string(page_intro(page)), chars);
        const double divider = kBY + kBH - 22 - (42 + 22 * static_cast<double>(intro.size()));
        for (const std::string &line : wrap(body, chars)) {
            if (y + 16 > divider - 8) break;  // never write over the page note
            hp.text(tx, y, line, kParchInk);
            y += 22;
        }
        if (has_restart_badge(sel_cmd, values)) {
            y += 10;
            for (const std::string &line : wrap(tr("Takes effect when the game restarts.", "Se aplica al reiniciar."), chars)) {
                if (y + 16 > divider - 8) break;
                hp.text(tx, y, line, rgba(196, 70, 20, 255));
                y += 22;
            }
        }
        blit_layer(pen.S, st.pieces.get("divider" + std::to_string(static_cast<int>(divider)), [&] {  // the dashes above the page note
            Layer L;
            Pen lp = layer_pen(pen, L, hx0, divider - 12, hx1, divider + 12);
            lp.turn(-1.0, st.parch_cx - L.x, st.parch_cy - L.y);
            raster::Rand rnd{7};
            for (double i = 0; i < hx1 - hx0 - 44; i += 14) lp.line(tx + i, divider, tx + 8 + i, divider + rnd.range(-1, 1), 2, kParchD);
            return L;
        }), 0, 0);
        y = divider + 18;
        hp.text(tx, y, page_tab(page), rgba(176, 64, 22, 255));
        y += 24;
        for (const std::string &line : intro) {
            hp.text(tx, y, line, note ? rgba(196, 70, 20, 255) : rgba(130, 90, 50, 255));  // a confirmation in the warn line's red
            y += 22;
        }
    }
    if (quit_armed_ || cheat_armed_ != Command::none) {  // the confirm token joins the footer while a quit or a progress cheat is armed
        double fx = kBX0 + 28;
        static const char *const kTokens[][2] = {{"A", "SELECT"}, {"B", "BACK"}, {"L R", "PAGES"}, {"+", "CLOSE"}, {"D-PAD", "MOVE"}, {"< >", "ADJUST"}};
        for (const auto &t : kTokens) fx += std::max(28.0, text_w(t[0], 2) + 16) + text_w(t[1], 2) + 30;
        const double fy = kBY1 - 50, bw = 28;
        pen.rrect(fx, fy, fx + bw, fy + 28, 14, kInk);
        pen.rrect(fx + 3, fy + 3, fx + bw - 3, fy + 25, 11, kRed);
        pen.text(fx + 9, fy + 7, "A", kCream);
        pen.text(fx + bw + 8, fy + 7, "CONFIRM", kCream, true);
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
