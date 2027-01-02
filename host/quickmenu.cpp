#include "quickmenu.hpp"
#include "signboard_raster.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <unordered_map>

#ifdef __SWITCH__
#include <switch.h>  // pl: the console's shared system font
#endif

// stb_truetype (public domain / MIT, Sean Barrett; LICENSES/stb-truetype.txt): turns the system font into anti-aliased letters.
// Compiled into this one file only, with every function static, so nothing of it is visible to the rest of the program.
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wcast-qual"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wcast-qual"
#endif
#include "third_party/stb_truetype.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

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

// UTF-8 to Unicode, one letter at a time (the menu's strings use one-, two- and three-byte letters)
std::vector<unsigned> letters(const std::string &s) {
    std::vector<unsigned> out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c >= 0xC0 && c < 0xE0 && i + 1 < s.size()) {
            out.push_back(((c & 0x1Fu) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu));
            ++i;
        } else if (c >= 0xE0 && c < 0xF0 && i + 2 < s.size()) {
            out.push_back(((c & 0x0Fu) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6) | (static_cast<unsigned char>(s[i + 2]) & 0x3Fu));
            i += 2;
        } else {
            out.push_back(c);
        }
    }
    return out;
}


constexpr std::uint32_t rgba(int r, int g, int b, int a) {
    return static_cast<std::uint32_t>(r) | static_cast<std::uint32_t>(g) << 8 | static_cast<std::uint32_t>(b) << 16 | static_cast<std::uint32_t>(a) << 24;
}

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
// The pixel indices are stored in the GS's PSMT8 swizzled order and the palette in its CSM1 order (entries 8-15 and
// 16-23 of every 32 swapped), as the game uploads them; both are undone here. (An earlier reading took the swizzle
// for a stipple overlay and tried to filter it out, which left a noisy orange block.) Alpha is 7-bit, 128 = opaque.
// Any failure (no disc, ISO walk fails, entry/texture not found, decode fails) falls back
// to the drawn marker in Canvas::wumpa(). The load is attempted once and cached (success
// or failure) — the disc is never re-read every frame. Only standard headers; the ISO walk
// is minimal and inline here (the extractor's iso9660 reader is not among the NRO's host
// sources, so reusing it would need a build-list change).
constexpr int kWumpaIconW = 32;
constexpr int kWumpaIconH = 32;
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
// Decode hud_wpn_icon_wumpa.png out of the driving-HUD .p3d held in one Cement entry.
// Chunk walk: top-level (u32 id, u32 size incl. header) pairs; a 0x19001 Image descriptor
// immediately followed by a 0x19002 Image Data chunk is a texture, and the descriptor
// carries the name (length byte at +12, name at +13, then 7 u32s: f1, w, h, bpp, a, b, c).
// Image Data: "P3DI" at +16, palette at +44 (1024 B for 8-bit), pixel indices after it.
bool wumpa_decode_p3d(const std::vector<unsigned char> &p3d, std::uint32_t *icon_out) {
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
        const unsigned char *pal = p3d.data() + cpos + 44;
        const unsigned char *pix = pal + 1024;
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 32; ++x) {
                // PSMT8 swizzle (a 32-wide buffer): where pixel (x, y) sits in the stored bytes
                const int block = (y & ~0xF) * 32 + (x & ~0xF) * 2;
                const int swap = (((y + 2) >> 2) & 1) * 4;
                const int row = (((y & ~3) >> 1) + (y & 1)) & 7;
                const int at = block + row * 32 * 2 + ((x + swap) & 7) * 4 + ((y >> 1) & 1) + ((x >> 2) & 2);
                const unsigned k = pix[at];
                const unsigned c = (k & 0xE7u) | ((k & 0x08u) << 1) | ((k & 0x10u) >> 1);  // CSM1 palette order
                const unsigned char *e = pal + static_cast<std::size_t>(c) * 4;
                const int a = std::min(255, e[3] * 255 / 128);
                icon_out[y * 32 + x] = rgba(e[0], e[1], e[2], a);
            }
        return true;
    }
    return false;
}
// Find the Cement entry by hash, read the .p3d, decode the texture. False on any failure.
bool wumpa_load_from_disc(std::FILE *f, std::uint32_t *icon_out) {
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
    return wumpa_decode_p3d(p3d, icon_out);
}
bool wumpa_try_load(std::uint32_t *icon_out) {
    const char *paths[3];
    int npaths = 0;
    if (const char *env = std::getenv("PS2_DISC")) paths[npaths++] = env;
    paths[npaths++] = "/switch/cttr-ps2/games/cttr_us/disc.iso";
    paths[npaths++] = "sdmc:/switch/cttr-ps2/games/cttr_us/disc.iso";
    for (int i = 0; i < npaths; ++i) {
        std::FILE *f = std::fopen(paths[i], "rb");
        if (!f) continue;
        const bool ok = wumpa_load_from_disc(f, icon_out);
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


// ---------------------------------------------------------------------------------------------------------------------------
// The look (the JSRF overlay's structure in CTTR's colours): a charcoal panel floating over the game; the title with its second
// word in racing orange; a stepped three-band stripe (orange, amber, red) under it; the pages as left-packed plates, the active
// one orange with dark ink and the Wumpa riding its left edge; the body as two layered panes, the rows on the left and the
// focused row's own words on the right; section heads in small orange capitals over a rule with a short orange lead; values in
// dark chips with amber text; on/off rows as a word and a switch; a footer of button chips. Everything is drawn here, nothing
// is bundled art: the Wumpa comes off the player's own disc (above) and the font is the console's.

constexpr std::uint32_t kPanelBase = rgba(16, 20, 25, 255), kRowsFace = rgba(9, 12, 16, 210), kHelpFace = rgba(27, 34, 42, 200),
                        kEdge = rgba(46, 58, 69, 255), kEdgeSoft = rgba(46, 58, 69, 150), kOrange = rgba(255, 122, 26, 255),
                        kOrangeDeep = rgba(150, 64, 8, 255), kAmber = rgba(255, 190, 80, 255), kRed = rgba(227, 62, 43, 255),
                        kGreen = rgba(112, 206, 74, 255), kText = rgba(236, 240, 243, 255), kTitle = rgba(247, 248, 249, 255),
                        kHelpBody = rgba(196, 206, 212, 255), kHelpName = rgba(255, 160, 96, 255), kMuted = rgba(148, 163, 173, 255),
                        kFoot = rgba(152, 164, 174, 255), kTabText = rgba(152, 165, 176, 255), kTabFace = rgba(27, 35, 43, 255),
                        kInk = rgba(22, 16, 10, 255), kSelBand = rgba(36, 50, 63, 255), kSelShadow = rgba(3, 5, 8, 190),
                        kRule = rgba(70, 40, 20, 255), kChipFace = rgba(7, 10, 13, 255), kChipEdge = rgba(72, 86, 96, 255),
                        kOffWord = rgba(122, 133, 143, 255), kTrackOff = rgba(44, 54, 64, 255), kKeyFace = rgba(33, 42, 50, 255),
                        kKeyText = rgba(226, 231, 235, 255), kBorderGlow = rgba(255, 122, 26, 80), kWhite = rgba(250, 252, 255, 255),
                        kDim = rgba(0, 0, 0, 150), kWumpaRed = rgba(227, 62, 43, 255), kWumpaLight = rgba(255, 138, 112, 255),
                        kWumpaDark = rgba(183, 42, 27, 255), kLeaf = rgba(88, 185, 71, 255);

double now_seconds() {
    using clock = std::chrono::steady_clock;
    static const clock::time_point start = clock::now();
    return std::chrono::duration<double>(clock::now() - start).count();
}

// --- the font: the console's shared system font on Switch, a desktop font elsewhere, else the pixel font above ---
struct Glyph {
    std::vector<unsigned char> alpha;
    int w = 0, h = 0, xoff = 0, yoff = 0;
    float advance = 0;
};

class Font {
public:
    static Font &get() {
        static Font font;
        return font;
    }
    bool ok() const { return ok_; }
    // the scale for a size given as the height of capitals plus descenders (the "point size" a design speaks of)
    float scale(float size) const { return stbtt_ScaleForPixelHeight(&info_, size); }
    float ascent(float size) const { return ascent_ * scale(size); }
    float cap(float size) const { return cap_ * scale(size); }
    float advance(unsigned cp, unsigned next, float size) const {
        const float s = scale(size);
        int adv = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(&info_, static_cast<int>(cp), &adv, &lsb);
        float a = adv * s;
        if (next) a += stbtt_GetCodepointKernAdvance(&info_, static_cast<int>(cp), static_cast<int>(next)) * s;
        return a;
    }
    const Glyph &glyph(unsigned cp, float size) {
        const unsigned q = static_cast<unsigned>(std::lround(size * 4.0f));
        const std::uint64_t key = (static_cast<std::uint64_t>(cp) << 16) | q;
        auto it = cache_.find(key);
        if (it != cache_.end()) return it->second;
        Glyph g;
        const float s = scale(size);
        int w = 0, h = 0, xo = 0, yo = 0;
        unsigned char *bm = stbtt_GetCodepointBitmap(&info_, s, s, static_cast<int>(cp), &w, &h, &xo, &yo);
        if (bm) {
            g.alpha.assign(bm, bm + static_cast<std::size_t>(w) * h);
            stbtt_FreeBitmap(bm, nullptr);
        }
        g.w = w, g.h = h, g.xoff = xo, g.yoff = yo;
        if (cache_.size() > 4000) cache_.clear();  // a bound, never reached by the menu's few sizes
        return cache_.emplace(key, std::move(g)).first->second;
    }
    bool has(unsigned cp) const { return ok_ && stbtt_FindGlyphIndex(&info_, static_cast<int>(cp)) != 0; }

private:
    Font() {
        const unsigned char *data = nullptr;
#ifdef __SWITCH__
        // the system's own font, kept in shared memory by the console (the same recipe as the JSRF and SwitchWaker overlays)
        if (R_SUCCEEDED(plInitialize(PlServiceType_User))) {
            PlFontData font;
            if (R_SUCCEEDED(plGetSharedFontByType(&font, PlSharedFontType_Standard))) data = static_cast<const unsigned char *>(font.address);
        }
#endif
        if (!data) {
            std::vector<std::string> paths;
            if (const char *env = std::getenv("PS2_MENU_FONT")) paths.emplace_back(env);
            for (const char *p : {"C:/Windows/Fonts/segoeui.ttf", "C:/Windows/Fonts/arial.ttf", "/System/Library/Fonts/Supplemental/Arial.ttf",
                                  "/Library/Fonts/Arial.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                                  "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf"})
                paths.emplace_back(p);
            for (const std::string &p : paths) {
                std::FILE *f = std::fopen(p.c_str(), "rb");
                if (!f) continue;
                std::fseek(f, 0, SEEK_END);
                const long n = std::ftell(f);
                std::fseek(f, 0, SEEK_SET);
                if (n > 0 && n < 64L * 1024 * 1024) {
                    owned_.resize(static_cast<std::size_t>(n));
                    if (std::fread(owned_.data(), 1, owned_.size(), f) == owned_.size()) data = owned_.data();
                }
                std::fclose(f);
                if (data) break;
            }
        }
        if (data && stbtt_InitFont(&info_, data, stbtt_GetFontOffsetForIndex(data, 0))) {
            int asc = 0, desc = 0, gap = 0;
            stbtt_GetFontVMetrics(&info_, &asc, &desc, &gap);
            ascent_ = static_cast<float>(asc);
            int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
            cap_ = stbtt_GetCodepointBox(&info_, 'H', &x0, &y0, &x1, &y1) ? static_cast<float>(y1) : ascent_ * 0.72f;
            ok_ = true;
        }
        std::fprintf(stderr, "[menu] font: %s\n", ok_ ? (owned_.empty() ? "the system's shared font" : "a desktop font") : "none loads; the built-in pixel font");
    }
    stbtt_fontinfo info_{};
    std::vector<unsigned char> owned_;
    bool ok_ = false;
    float ascent_ = 0, cap_ = 0;
    std::unordered_map<std::uint64_t, Glyph> cache_;
};

// --- the canvas: straight-alpha RGBA, everything composited "over" with anti-aliased edges, a clip and a global fade ---
struct Canvas {
    Picture &p;
    float u = 1.0f;       // the layout unit: 1 at 720 lines, 1.5 at 1080
    float fade = 1.0f;    // every colour's alpha is multiplied by this (the opening fade, a page's rows fading in)
    int cx0 = 0, cy0 = 0, cx1 = 0, cy1 = 0;  // the clip, in picture pixels

    Canvas(Picture &pic, float unit) : p(pic), u(unit) { reset_clip(); }
    void reset_clip() { cx0 = 0, cy0 = 0, cx1 = p.width, cy1 = p.height; }
    void clip(float x, float y, float w, float h) {
        cx0 = std::max(0, static_cast<int>(std::floor(x))), cy0 = std::max(0, static_cast<int>(std::floor(y)));
        cx1 = std::min(p.width, static_cast<int>(std::ceil(x + w))), cy1 = std::min(p.height, static_cast<int>(std::ceil(y + h)));
    }

    void blend(int x, int y, std::uint32_t c, float cov) {
        if (x < cx0 || y < cy0 || x >= cx1 || y >= cy1) return;
        const int a = static_cast<int>(static_cast<float>(c >> 24) * cov * fade + 0.5f);
        if (a <= 0) return;
        std::uint32_t &d = p.rgba[static_cast<std::size_t>(y) * p.width + x];
        if (a >= 255) {
            d = c | 0xFF000000u;
            return;
        }
        const int da = static_cast<int>(d >> 24), keep = da * (255 - a) / 255, oa = a + keep;
        if (oa <= 0) return;
        const auto ch = [&](int shift) {
            return ((static_cast<int>((c >> shift) & 0xFF) * a + static_cast<int>((d >> shift) & 0xFF) * keep) / oa) & 0xFF;
        };
        d = static_cast<std::uint32_t>(ch(0)) | static_cast<std::uint32_t>(ch(8)) << 8 | static_cast<std::uint32_t>(ch(16)) << 16 |
            static_cast<std::uint32_t>(oa) << 24;
    }
    static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
    // a rounded rectangle (r = 0: square), filled; edges and corners anti-aliased by their signed distance
    void rrect(float x, float y, float w, float h, float r, std::uint32_t c) {
        if (w <= 0 || h <= 0) return;
        r = std::min(r, std::min(w, h) * 0.5f);
        const int y0 = static_cast<int>(std::floor(y)), y1 = static_cast<int>(std::ceil(y + h));
        const int x0 = static_cast<int>(std::floor(x)), x1 = static_cast<int>(std::ceil(x + w));
        const float hx = w * 0.5f, hy = h * 0.5f, mx = x + hx, my = y + hy;
        for (int j = std::max(y0, cy0); j < std::min(y1, cy1); ++j) {
            const float py = j + 0.5f;
            const bool middle = py - 0.5f >= y + r && py + 0.5f <= y + h - r;
            const float vcov = clamp01(std::min(py + 0.5f - y, y + h - (py - 0.5f)));
            for (int i = std::max(x0, cx0); i < std::min(x1, cx1); ++i) {
                const float px = i + 0.5f;
                float cov;
                if (middle || r <= 0.0f) {
                    cov = clamp01(std::min(px + 0.5f - x, x + w - (px - 0.5f))) * (r <= 0.0f ? vcov : 1.0f);
                } else {
                    const float qx = std::fabs(px - mx) - (hx - r), qy = std::fabs(py - my) - (hy - r);
                    const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
                    const float d = std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
                    cov = clamp01(0.5f - d);
                }
                if (cov > 0) blend(i, j, c, cov);
            }
        }
    }
    // the outline of a rounded rectangle, t pixels thick, inside its bounds
    void rrect_line(float x, float y, float w, float h, float r, float t, std::uint32_t c) {
        if (w <= 0 || h <= 0) return;
        r = std::min(r, std::min(w, h) * 0.5f);
        const float hx = w * 0.5f, hy = h * 0.5f, mx = x + hx, my = y + hy;
        const auto sd = [&](float px, float py, float shrink) {
            const float rr = std::max(0.0f, r - shrink);
            const float qx = std::fabs(px - mx) - (hx - shrink - rr), qy = std::fabs(py - my) - (hy - shrink - rr);
            const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
            return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - rr;
        };
        const int y0 = static_cast<int>(std::floor(y)), y1 = static_cast<int>(std::ceil(y + h));
        const int x0 = static_cast<int>(std::floor(x)), x1 = static_cast<int>(std::ceil(x + w));
        const float band = std::max(r, t) + 1.0f;
        const int skip_to = static_cast<int>(std::ceil(x + w - band));
        for (int j = std::max(y0, cy0); j < std::min(y1, cy1); ++j) {
            const float py = j + 0.5f;
            const bool edge_row = py < y + band || py > y + h - band;
            for (int i = std::max(x0, cx0); i < std::min(x1, cx1); ++i) {
                const float px = i + 0.5f;
                if (!edge_row && px > x + band && i < skip_to) {
                    i = skip_to - 1;  // skip the inside of the row
                    continue;
                }
                const float cov = clamp01(0.5f - sd(px, py, 0.0f)) - clamp01(0.5f - sd(px, py, t));
                if (cov > 0) blend(i, j, c, cov);
            }
        }
    }
    void circle(float cx, float cy, float r, std::uint32_t c) {
        const int y0 = static_cast<int>(std::floor(cy - r - 1)), y1 = static_cast<int>(std::ceil(cy + r + 1));
        const int x0 = static_cast<int>(std::floor(cx - r - 1)), x1 = static_cast<int>(std::ceil(cx + r + 1));
        for (int j = y0; j < y1; ++j)
            for (int i = x0; i < x1; ++i) {
                const float dx = i + 0.5f - cx, dy = j + 0.5f - cy;
                const float cov = clamp01(r + 0.5f - std::sqrt(dx * dx + dy * dy));
                if (cov > 0) blend(i, j, c, cov);
            }
    }
    void ellipse(float cx, float cy, float rx, float ry, std::uint32_t c) {
        const int y0 = static_cast<int>(std::floor(cy - ry - 1)), y1 = static_cast<int>(std::ceil(cy + ry + 1));
        const int x0 = static_cast<int>(std::floor(cx - rx - 1)), x1 = static_cast<int>(std::ceil(cx + rx + 1));
        for (int j = y0; j < y1; ++j)
            for (int i = x0; i < x1; ++i) {
                const float dx = (i + 0.5f - cx) / rx, dy = (j + 0.5f - cy) / ry;
                const float cov = clamp01((1.0f - std::sqrt(dx * dx + dy * dy)) * std::min(rx, ry) + 0.5f);
                if (cov > 0) blend(i, j, c, cov);
            }
    }
    // a filled convex polygon, 4 x 4 samples a pixel
    void poly(const float (*pts)[2], int n, std::uint32_t c) {
        float minx = pts[0][0], maxx = minx, miny = pts[0][1], maxy = miny;
        for (int k = 1; k < n; ++k) {
            minx = std::min(minx, pts[k][0]), maxx = std::max(maxx, pts[k][0]);
            miny = std::min(miny, pts[k][1]), maxy = std::max(maxy, pts[k][1]);
        }
        // orientation, so "inside" is the same side of every edge
        float area = 0;
        for (int k = 0; k < n; ++k) {
            const int m = (k + 1) % n;
            area += pts[k][0] * pts[m][1] - pts[m][0] * pts[k][1];
        }
        const float sgn = area >= 0 ? 1.0f : -1.0f;
        const auto inside = [&](float x, float y) {
            for (int k = 0; k < n; ++k) {
                const int m = (k + 1) % n;
                if (sgn * ((pts[m][0] - pts[k][0]) * (y - pts[k][1]) - (pts[m][1] - pts[k][1]) * (x - pts[k][0])) < 0) return false;
            }
            return true;
        };
        for (int j = static_cast<int>(std::floor(miny)); j < static_cast<int>(std::ceil(maxy)); ++j)
            for (int i = static_cast<int>(std::floor(minx)); i < static_cast<int>(std::ceil(maxx)); ++i) {
                int hits = 0;
                for (int sy = 0; sy < 4; ++sy)
                    for (int sx = 0; sx < 4; ++sx) hits += inside(i + (sx + 0.5f) / 4.0f, j + (sy + 0.5f) / 4.0f);
                if (hits) blend(i, j, c, hits / 16.0f);
            }
    }
    void tri_right(float x, float y, float s, std::uint32_t c) {  // a small triangle pointing right, its box x..x+s, centred on y
        const float pts[3][2] = {{x, y - s}, {x + s, y}, {x, y + s}};
        poly(pts, 3, c);
    }
    void tri_left(float x, float y, float s, std::uint32_t c) {
        const float pts[3][2] = {{x + s, y - s}, {x, y}, {x + s, y + s}};
        poly(pts, 3, c);
    }
    // an RGBA picture (straight alpha) scaled to w x h with bilinear filtering
    void image(float x, float y, float w, float h, const std::uint32_t *src, int sw, int sh) {
        const int x0 = static_cast<int>(std::floor(x)), y0 = static_cast<int>(std::floor(y));
        const int x1 = static_cast<int>(std::ceil(x + w)), y1 = static_cast<int>(std::ceil(y + h));
        for (int j = y0; j < y1; ++j)
            for (int i = x0; i < x1; ++i) {
                const float fu = (i + 0.5f - x) / w * sw - 0.5f, fv = (j + 0.5f - y) / h * sh - 0.5f;
                if (fu < -0.5f || fv < -0.5f || fu > sw - 0.5f || fv > sh - 0.5f) continue;
                const int iu = static_cast<int>(std::floor(fu)), iv = static_cast<int>(std::floor(fv));
                const float au = fu - iu, av = fv - iv;
                float acc[4] = {0, 0, 0, 0};
                for (int k = 0; k < 4; ++k) {
                    const int su = std::clamp(iu + (k & 1), 0, sw - 1), sv = std::clamp(iv + (k >> 1), 0, sh - 1);
                    const float wgt = ((k & 1) ? au : 1 - au) * ((k >> 1) ? av : 1 - av);
                    const std::uint32_t s = src[static_cast<std::size_t>(sv) * sw + su];
                    const float sa = static_cast<float>(s >> 24) / 255.0f * wgt;
                    acc[0] += (s & 0xFF) * sa, acc[1] += ((s >> 8) & 0xFF) * sa, acc[2] += ((s >> 16) & 0xFF) * sa, acc[3] += sa;
                }
                if (acc[3] <= 0.004f) continue;
                const std::uint32_t c = rgba(static_cast<int>(acc[0] / acc[3]), static_cast<int>(acc[1] / acc[3]), static_cast<int>(acc[2] / acc[3]), 255);
                blend(i, j, c, std::min(1.0f, acc[3]));
            }
    }

    // --- text. Sizes are pixel sizes at u = 1 times u; x is the left edge, `cy` the line's vertical centre (capitals centred).
    float size_px(float size) const { return size * u; }
    float text_w(const std::string &s, float size, float spacing = 0) const {
        const std::vector<unsigned> cps = letters(s);
        if (cps.empty()) return 0;
        Font &f = Font::get();
        const float px = size_px(size), sp = spacing * u;
        if (!f.ok()) {
            const int k = bitmap_scale(px);
            return static_cast<float>(cps.size()) * (6 * k + sp) - sp - k;
        }
        float w = 0;
        for (std::size_t i = 0; i < cps.size(); ++i) w += f.advance(cps[i], i + 1 < cps.size() ? cps[i + 1] : 0, px) + (i + 1 < cps.size() ? sp : 0);
        return w;
    }
    static int bitmap_scale(float px) { return std::max(1, static_cast<int>(std::lround(px / 9.0f))); }
    float cap_h(float size) const {
        Font &f = Font::get();
        return f.ok() ? f.cap(size_px(size)) : 7.0f * bitmap_scale(size_px(size));
    }
    // draws one line; returns its width. bold: the letters drawn twice, a little apart (the system font has one weight)
    float text(float x, float cy, const std::string &s, float size, std::uint32_t c, float spacing = 0, bool bold = false) {
        const std::vector<unsigned> cps = letters(s);
        Font &f = Font::get();
        const float px = size_px(size), sp = spacing * u;
        if (!f.ok()) {
            const int k = bitmap_scale(px);
            const int top = static_cast<int>(std::lround(cy - 3.5f * k));
            float pen = x;
            for (unsigned cp : cps) {
                const char *g = glyph_of(cp);
                for (int row = 0; row < 8; ++row)
                    for (int col = 0; col < 5; ++col)
                        if (g[row * 6 + col] == '#')
                            for (int yy = 0; yy < k; ++yy)
                                for (int xx = 0; xx < k * (bold ? 2 : 1) - (bold ? k - 1 : 0); ++xx)
                                    blend(static_cast<int>(pen) + col * k + xx, top + row * k + yy, c, 1.0f);
                pen += 6 * k + sp;
            }
            return pen - x - sp - k;
        }
        const float base = std::round(cy + f.cap(px) * 0.5f);
        float pen = x;
        for (std::size_t i = 0; i < cps.size(); ++i) {
            const Glyph &g = f.glyph(cps[i], px);
            const int gx = static_cast<int>(std::lround(pen)) + g.xoff, gy = static_cast<int>(base) + g.yoff;
            for (int pass = 0; pass < (bold ? 2 : 1); ++pass) {
                const int ox = pass;  // the second pass one pixel to the right
                for (int yy = 0; yy < g.h; ++yy) {
                    const int py = gy + yy;
                    if (py < cy0 || py >= cy1) continue;
                    const unsigned char *row = g.alpha.data() + static_cast<std::size_t>(yy) * g.w;
                    for (int xx = 0; xx < g.w; ++xx)
                        if (row[xx]) blend(gx + xx + ox, py, c, (bold && pass ? 0.75f : 1.0f) * static_cast<float>(row[xx]) / 255.0f);
                }
            }
            pen += f.advance(cps[i], i + 1 < cps.size() ? cps[i + 1] : 0, px) + sp;
        }
        return pen - x - (cps.empty() ? 0 : sp) + (bold ? 1 : 0);
    }
    // the longest start of `s` (whole words) that fits `max_w`, for wrapping
    std::vector<std::string> wrap(const std::string &s, float size, float max_w) const {
        std::vector<std::string> lines;
        std::string cur;
        std::size_t i = 0;
        while (i <= s.size()) {
            const std::size_t sp = s.find(' ', i);
            const std::string word = s.substr(i, sp == std::string::npos ? std::string::npos : sp - i);
            const std::string trial = cur.empty() ? word : cur + " " + word;
            if (!cur.empty() && text_w(trial, size) > max_w) {
                lines.push_back(cur);
                cur = word;
            } else {
                cur = trial;
            }
            if (sp == std::string::npos) break;
            i = sp + 1;
        }
        if (!cur.empty()) lines.push_back(cur);
        return lines;
    }
    // a line cut to fit, with an ellipsis
    std::string fit(const std::string &s, float size, float max_w) const {
        if (text_w(s, size) <= max_w) return s;
        std::vector<unsigned> cps = letters(s);
        std::string out;
        while (!cps.empty()) {
            cps.pop_back();
            out.clear();
            for (unsigned cp : cps) {
                if (cp < 0x80) out += static_cast<char>(cp);
                else if (cp < 0x800) out += static_cast<char>(0xC0 | (cp >> 6)), out += static_cast<char>(0x80 | (cp & 0x3F));
                else out += static_cast<char>(0xE0 | (cp >> 12)), out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)), out += static_cast<char>(0x80 | (cp & 0x3F));
            }
            if (text_w(out + "...", size) <= max_w) return out + "...";
        }
        return "...";
    }

    // --- the pieces the menu is built from ---
    // a soft shadow under a rounded rectangle: a few widening layers of faint black
    void shadow(float x, float y, float w, float h, float r, float spread) {
        const int layers = 6;
        for (int k = layers; k >= 1; --k) {
            const float g = spread * k / layers;
            rrect(x - g, y - g + spread * 0.35f, w + 2 * g, h + 2 * g, r + g, rgba(0, 0, 0, 16));
        }
    }
    // the Wumpa marker: the game's own icon off the disc when it loads, else a drawn fruit
    void wumpa(float cx, float cy, float size) {
        if (const std::uint32_t *icon = wumpa_icon()) {
            image(cx - size * 0.5f, cy - size * 0.5f, size, size, icon, kWumpaIconW, kWumpaIconH);
            return;
        }
        const float r = size * 0.38f;
        circle(cx, cy + r * 0.1f, r, kWumpaRed);
        ellipse(cx + r * 0.35f, cy + r * 0.4f, r * 0.55f, r * 0.4f, kWumpaDark);
        ellipse(cx - r * 0.35f, cy - r * 0.3f, r * 0.35f, r * 0.22f, kWumpaLight);
        const float leaf[4][2] = {{cx + r * 0.3f, cy - r * 1.1f}, {cx + r * 1.1f, cy - r * 1.35f}, {cx + r * 0.95f, cy - r * 0.6f}, {cx + r * 0.15f, cy - r * 0.75f}};
        poly(leaf, 4, kLeaf);
    }
    // a Switch button: a round face with its letter (A B X Y +), or a shoulder pill (L R ZL ZR), or the d-pad cross
    float button(float x, float cy, const std::string &name) {
        const float d = 22.0f * u;
        if (name == "DPAD") {
            const float cx = x + d * 0.5f, a = 3.6f * u, l = 9.0f * u;
            circle(cx, cy, d * 0.5f, kKeyFace);
            rrect(cx - a, cy - l, 2 * a, 2 * l, 1.5f * u, kKeyText);
            rrect(cx - l, cy - a, 2 * l, 2 * a, 1.5f * u, kKeyText);
            circle(cx, cy, 1.6f * u, kKeyFace);
            return d;
        }
        if (name.size() == 1 && name != "L" && name != "R") {
            circle(x + d * 0.5f, cy, d * 0.5f, kKeyFace);
            if (name == "+" || name == "-") {
                const float a = 1.4f * u, l = 5.5f * u;
                rrect(x + d * 0.5f - l, cy - a, 2 * l, 2 * a, a, kKeyText);
                if (name == "+") rrect(x + d * 0.5f - a, cy - l, 2 * a, 2 * l, a, kKeyText);
            } else {
                const float tw = text_w(name, 13.5f);
                text(x + (d - tw) * 0.5f, cy, name, 13.5f, kKeyText, 0, true);
            }
            return d;
        }
        const float tw = text_w(name, 12.5f, 0.5f), w = std::max(d + 6.0f * u, tw + 14.0f * u), h = 20.0f * u;
        rrect(x, cy - h * 0.5f, w, h, 6.0f * u, kKeyFace);
        text(x + (w - tw) * 0.5f, cy, name, 12.5f, kKeyText, 0.5f, true);
        return w;
    }
};

// ---------------------------------------------------------------------------------------------------------------------------
// The pages and their rows. A row with a head text instead of a command is a section head: shown, never highlighted. On
// Switch the rows only the desktop renderer reads are left out (the deko3d painter bakes the 1x scale and the sharp 2D filter
// into its shaders and presents through the 2D engine, so Resolution, Text and menus, Picture look and Deinterlacing would
// change nothing there), and the keyboard keys are not shown.
#if defined(__SWITCH__) || defined(QM_PREVIEW_CONSOLE)  // (the second: a desktop preview of the Switch pages)
constexpr bool kConsole = true;
#else
constexpr bool kConsole = false;
#endif
#if defined(__ANDROID__) || defined(QM_PREVIEW_ANDROID)  // (the second: a desktop preview of the Android pages)
constexpr bool kAndroid = true;
#else
constexpr bool kAndroid = false;
#endif

struct Entry {
    Command cmd;
    const char *head;     // a section head's text, or nullptr for an entry
    const char *head_es;  // the same, in Spanish
    const char *key;      // the desktop program's key for the same thing, shown as a small keycap (not on Switch)
    int where;            // 0 everywhere, 1 not on Switch, 2 Switch only (Android has pages of its own, below)
};
[[maybe_unused]] constexpr Entry kGamePage[] = {{Command::none, "PLAY", "PARTIDA", "", 0},
                               {Command::resume, nullptr, nullptr, "F1", 0},
                               {Command::save, nullptr, nullptr, "F5", 0},
                               {Command::load, nullptr, nullptr, "F8", 0},
                               {Command::quit, nullptr, nullptr, "", 0},
                               {Command::none, "SOUND", "SONIDO", "", 0},
                               {Command::reverb, nullptr, nullptr, "", 0},
                               {Command::audio_stretch, nullptr, nullptr, "", 0},
                               {Command::none, "MENU", "MENÚ", "", 0},
                               {Command::menu_language, nullptr, nullptr, "", 0},
                               {Command::menu_style, nullptr, nullptr, "", 0}};
[[maybe_unused]] constexpr Entry kDisplayPage[] = {{Command::none, "SCREEN", "PANTALLA", "", 0},
                                  {Command::widescreen, nullptr, nullptr, "", 0},
                                  {Command::fullscreen, nullptr, nullptr, "F11", 1},
                                  {Command::pace, nullptr, nullptr, "", 0},
                                  {Command::fps_overlay, nullptr, nullptr, "", 0},
                                  {Command::none, "PICTURE", "IMAGEN", "", 1},
                                  {Command::look, nullptr, nullptr, "F2", 1},
                                  {Command::deinterlace, nullptr, nullptr, "", 1}};
[[maybe_unused]] constexpr Entry kGraphicsPage[] = {{Command::none, "HARDWARE", "HARDWARE", "", 2},
                                   {Command::gpu_clock, nullptr, nullptr, "", 2},
                                   {Command::none, "RESOLUTION", "RESOLUCIÓN", "", 1},
                                   {Command::scale, nullptr, nullptr, "", 1},
                                   {Command::sharp_2d, nullptr, nullptr, "", 1},
                                   {Command::none, "TEXTURES", "TEXTURAS", "", 0},
                                   {Command::mipmaps, nullptr, nullptr, "", 0},
                                   {Command::decode, nullptr, nullptr, "", 0}};
// CONTROLLER rows are live: menu_command() updates g_keys and rewrites keys.ini at once, and the pad path reads g_keys every
// poll. Vibration is live too (config.txt keeps it); the button prompts are read from the disc as the game starts.
[[maybe_unused]] constexpr Entry kControllerPage[] = {{Command::none, "STICKS", "STICKS", "", 0},
                                     {Command::deadzone, nullptr, nullptr, "", 0},
                                     {Command::invert, nullptr, nullptr, "", 0},
                                     {Command::none, "BUTTONS", "BOTONES", "", 0},
                                     {Command::button_layout, nullptr, nullptr, "", 1},
                                     {Command::prompts, nullptr, nullptr, "", 2},
                                     {Command::rumble, nullptr, nullptr, "", 0},
                                     {Command::change_keys, nullptr, nullptr, "", 1}};
[[maybe_unused]] constexpr Entry kDeveloperPage[] = {{Command::none, "RENDERER", "RENDERIZADOR", "", 0},
                                    {Command::renderer, nullptr, nullptr, "", 0},
                                    {Command::none, "DIAGNOSTICS", "DIAGNÓSTICO", "", 0},
                                    {Command::gpu_stat, nullptr, nullptr, "", 0},
                                    {Command::raster_skip, nullptr, nullptr, "", 0},
                                    {Command::dec_stat, nullptr, nullptr, "", 0},
                                    {Command::none, "VU1", "VU1", "", 0},
                                    {Command::vu_interp, nullptr, nullptr, "", 0},
                                    {Command::vu_check, nullptr, nullptr, "", 0}};
[[maybe_unused]] constexpr Entry kInfoPage[] = {{Command::none, "THIS BUILD", "ESTA VERSIÓN", "", 0},
                               {Command::session, nullptr, nullptr, "", 0},
                               {Command::none, "UPDATES", "ACTUALIZACIONES", "", 0},
                               {Command::update_check, nullptr, nullptr, "", 0},
                               {Command::update_later, nullptr, nullptr, "", 0}};
// CHEATS: WARNINGS is the page's only persisted row; SESSION CHEATS are the hold/set rows; COMPLETION (PROGRESS) are the
// one-shot progress writes, each with its own confirmation. #22 (PSP content unlock) is a cheat row, not an install-time patch.
constexpr Entry kCheatsPage[] = {{Command::none, "WARNINGS", "ADVERTENCIAS", "", 0},
                                 {Command::cheat_warnings, nullptr, nullptr, "", 0},
                                 {Command::none, "SESSION CHEATS", "TRUCOS DE SESIÓN", "", 0},
                                 {Command::cheat_coins_hold, nullptr, nullptr, "", 0},
                                 {Command::cheat_coins_max, nullptr, nullptr, "", 0},
                                 {Command::cheat_crystals, nullptr, nullptr, "", 0},
                                 {Command::cheat_movies, nullptr, nullptr, "", 0},
                                 {Command::none, "COMPLETION (PROGRESS)", "COMPLETADO (PROGRESO)", "", 0},
                                 {Command::cheat_tracks, nullptr, nullptr, "", 0},
                                 {Command::cheat_arenas, nullptr, nullptr, "", 0},
                                 {Command::cheat_dieoramas, nullptr, nullptr, "", 0},
                                 {Command::cheat_vehicles, nullptr, nullptr, "", 0},
                                 {Command::cheat_psp, nullptr, nullptr, "", 0}};
// Android's own pages: the same rows, sorted for a phone (the picture on one page, the screen's buttons on another, a controller on a
// third), and none of what a phone has no use for: no Menu look (the touch board is the only one), no Switch button prompts, no updater.
[[maybe_unused]] constexpr Entry kPhoneGame[] = {
    {Command::none, "PLAY", "PARTIDA", "", 0},
    {Command::resume, nullptr, nullptr, "", 0},
    {Command::save, nullptr, nullptr, "", 0},
    {Command::load, nullptr, nullptr, "", 0},
    {Command::restart, nullptr, nullptr, "", 0},
    {Command::quit, nullptr, nullptr, "", 0},
    {Command::none, "SOUND", "SONIDO", "", 0},
    {Command::audio_stretch, nullptr, nullptr, "", 0},
    {Command::reverb, nullptr, nullptr, "", 0},
    {Command::none, "MENU", "MENÚ", "", 0},
    {Command::menu_language, nullptr, nullptr, "", 0},
};
[[maybe_unused]] constexpr Entry kPhoneVideo[] = {
    {Command::none, "SPEED", "VELOCIDAD", "", 0},
    {Command::pace, nullptr, nullptr, "", 0},
    {Command::scale, nullptr, nullptr, "", 0},
    {Command::chip_draw, nullptr, nullptr, "", 0},
    {Command::fps_overlay, nullptr, nullptr, "", 0},
    {Command::none, "PICTURE", "IMAGEN", "", 0},
    {Command::widescreen, nullptr, nullptr, "", 0},
    {Command::picture_fill, nullptr, nullptr, "", 0},
    {Command::look, nullptr, nullptr, "", 0},
    {Command::strong_edges, nullptr, nullptr, "", 0},
    {Command::full_colours, nullptr, nullptr, "", 0},
    {Command::sharp_2d, nullptr, nullptr, "", 0},
    {Command::deinterlace, nullptr, nullptr, "", 0},
    {Command::mipmaps, nullptr, nullptr, "", 0},
};
[[maybe_unused]] constexpr Entry kPhoneTouch[] = {
    {Command::none, "BUTTONS", "BOTONES", "", 0},
    {Command::touch_on, nullptr, nullptr, "", 0},
    {Command::touch_look, nullptr, nullptr, "", 0},
    {Command::touch_names, nullptr, nullptr, "", 0},
    {Command::touch_size, nullptr, nullptr, "", 0},
    {Command::touch_opacity, nullptr, nullptr, "", 0},
    {Command::touch_edit, nullptr, nullptr, "", 0},
    {Command::touch_swap, nullptr, nullptr, "", 0},
    {Command::touch_press, nullptr, nullptr, "", 0},
    {Command::none, "RACING", "CARRERA", "", 0},
    {Command::touch_race, nullptr, nullptr, "", 0},
    {Command::touch_gas, nullptr, nullptr, "", 0},
    {Command::none, "STICK", "STICK", "", 0},
    {Command::touch_stick, nullptr, nullptr, "", 0},
    {Command::touch_stick_size, nullptr, nullptr, "", 0},
    {Command::touch_reach, nullptr, nullptr, "", 0},
    {Command::touch_dead, nullptr, nullptr, "", 0},
    {Command::touch_curve, nullptr, nullptr, "", 0},
    {Command::touch_follow, nullptr, nullptr, "", 0},
    {Command::touch_hide, nullptr, nullptr, "", 0},
    {Command::touch_area, nullptr, nullptr, "", 0},
    {Command::none, "MOVING THE PHONE", "MOVER EL TELÉFONO", "", 0},
    {Command::touch_tilt, nullptr, nullptr, "", 0},
    {Command::touch_shake, nullptr, nullptr, "", 0},
    {Command::none, "CAMERA", "CÁMARA", "", 0},
    {Command::touch_right, nullptr, nullptr, "", 0},
    {Command::touch_swipe_speed, nullptr, nullptr, "", 0},
    {Command::invert, nullptr, nullptr, "", 0},
    {Command::none, "START OVER", "EMPEZAR DE NUEVO", "", 0},
    {Command::touch_reset, nullptr, nullptr, "", 0},
};
[[maybe_unused]] constexpr Entry kPhonePad[] = {
    {Command::none, "CONTROLLER", "MANDO", "", 0},
    {Command::rumble, nullptr, nullptr, "", 0},
    {Command::deadzone, nullptr, nullptr, "", 0},
    {Command::invert, nullptr, nullptr, "", 0},
    {Command::none, "BUTTONS", "BOTONES", "", 0},
    {Command::pad_cross, nullptr, nullptr, "", 0},
    {Command::pad_circle, nullptr, nullptr, "", 0},
    {Command::pad_square, nullptr, nullptr, "", 0},
    {Command::pad_triangle, nullptr, nullptr, "", 0},
    {Command::pad_l1, nullptr, nullptr, "", 0},
    {Command::pad_r1, nullptr, nullptr, "", 0},
    {Command::pad_l2, nullptr, nullptr, "", 0},
    {Command::pad_r2, nullptr, nullptr, "", 0},
    {Command::pad_l3, nullptr, nullptr, "", 0},
    {Command::pad_r3, nullptr, nullptr, "", 0},
    {Command::pad_reset, nullptr, nullptr, "", 0},
};
// The last group is the runtime's own switches. They mean nothing to a player, so they are shown only while one of them is not as it
// came, and with PS2_MENU_TESTING=1 in config.txt (page_rows()).
[[maybe_unused]] constexpr Entry kPhoneInfo[] = {
    {Command::none, "THIS BUILD", "ESTA VERSIÓN", "", 0},
    {Command::session, nullptr, nullptr, "", 0},
    {Command::share_logs, nullptr, nullptr, "", 0},
    {Command::speed_log, nullptr, nullptr, "", 0},
    {Command::share_recordings, nullptr, nullptr, "", 0},
    {Command::none, "YOUR SAVE", "TU PARTIDA", "", 0},
    {Command::save_out, nullptr, nullptr, "", 0},
    {Command::save_in, nullptr, nullptr, "", 0},
    {Command::none, "FOR TESTING", "PARA PRUEBAS", "", 0},
    {Command::renderer, nullptr, nullptr, "", 0},
    {Command::decode, nullptr, nullptr, "", 0},
    {Command::gpu_stat, nullptr, nullptr, "", 0},
    {Command::raster_skip, nullptr, nullptr, "", 0},
    {Command::dec_stat, nullptr, nullptr, "", 0},
    {Command::vu_interp, nullptr, nullptr, "", 0},
    {Command::vu_check, nullptr, nullptr, "", 0},
};
struct PageTable {
    const char *tab, *tab_es;
    const Entry *rows;
    int count;
};
#define QM_PAGE(t, es, a) {t, es, a, static_cast<int>(sizeof(a) / sizeof(a[0]))}
#if defined(__ANDROID__) || defined(QM_PREVIEW_ANDROID)  // the order is Menu::Page's
constexpr PageTable kPages[] = {QM_PAGE("GAME", "JUEGO", kPhoneGame), QM_PAGE("VIDEO", "VÍDEO", kPhoneVideo), QM_PAGE("TOUCH", "TÁCTIL", kPhoneTouch),
                                QM_PAGE("PAD", "MANDO", kPhonePad),   QM_PAGE("CHEATS", "TRUCOS", kCheatsPage), QM_PAGE("INFO", "INFO", kPhoneInfo)};
#else
constexpr PageTable kPages[] = {QM_PAGE("GAME", "JUEGO", kGamePage),           QM_PAGE("DISPLAY", "PANTALLA", kDisplayPage),
                                QM_PAGE("GRAPHICS", "GRÁFICOS", kGraphicsPage), QM_PAGE("CONTROLLER", "MANDO", kControllerPage),
                                QM_PAGE("DEVELOPER", "DESARROLLO", kDeveloperPage), QM_PAGE("INFO", "INFO", kInfoPage),
                                QM_PAGE("CHEATS", "TRUCOS", kCheatsPage)};
#endif
#undef QM_PAGE
constexpr int kPageCount = static_cast<int>(sizeof(kPages) / sizeof(kPages[0]));

const char *page_tab(int page) { return spanish() ? kPages[page].tab_es : kPages[page].tab; }

bool for_testing(Command c) {
    switch (c) {
    case Command::renderer: case Command::decode: case Command::gpu_stat: case Command::raster_skip: case Command::dec_stat: case Command::vu_interp: case Command::vu_check: return true;
    default: return false;
    }
}
bool testing_as_it_came(const Values &v) {
    return v.renderer_gpu && v.decode_on && !v.gpu_stat_on && !v.raster_skip_on && !v.dec_stat_on && !v.vu_interp_on && !v.vu_check_on;
}

// The rows a page shows now: the platform's own, and the update rows only while the updater has something to say.
std::vector<Entry> page_rows(int page, const Values &v) {
    std::vector<Entry> out;
    const PageTable &t = kPages[page];
    for (int r = 0; r < t.count; ++r) {
        const Entry &e = t.rows[r];
        if (e.where == 1 && kConsole) continue;
        if (e.where == 2 && !kConsole) continue;
        // rows that do nothing the way the pad is set now stay out of the way
        if ((e.cmd == Command::touch_follow || e.cmd == Command::touch_hide || e.cmd == Command::touch_area) && v.touch_more[touch_settings::kStick] != 0) continue;
        if (e.cmd == Command::touch_swipe_speed && v.touch_right != 0) continue;
        if (e.cmd == Command::share_recordings && !v.speed_log_on) continue;
        if (e.cmd == Command::touch_gas && v.touch_more[touch_settings::kRace] == 0) continue;
        if (e.cmd == Command::restart && !v.restart_wanted) continue;
        if (kAndroid && for_testing(e.cmd) && !v.testing && testing_as_it_came(v)) continue;
        if (e.cmd == Command::update_check && v.update_label.empty()) continue;
        if (e.cmd == Command::update_later && (v.update_label.empty() || !v.update_later_on)) continue;
        out.push_back(e);
    }
    // a head with nothing under it before the next head (or the end) goes too
    std::vector<Entry> kept;
    for (std::size_t i = 0; i < out.size(); ++i) {
        if (out[i].head && (i + 1 == out.size() || out[i + 1].head)) continue;
        kept.push_back(out[i]);
    }
    return kept;
}
bool selectable(const Entry &e) { return !e.head && e.cmd != Command::session; }
std::vector<int> selectable_rows(const std::vector<Entry> &rows) {
    std::vector<int> out;
    for (int i = 0; i < static_cast<int>(rows.size()); ++i)
        if (selectable(rows[i])) out.push_back(i);
    return out;
}

constexpr int kVisibleRows = 11;  // lines of the keys page shown at once; the page scrolls

enum class Kind { toggle, choice, action, info };
Kind kind_of(Command c) {
    switch (c) {
    case Command::reverb: case Command::widescreen: case Command::deinterlace: case Command::mipmaps: case Command::decode:
    case Command::gpu_stat: case Command::raster_skip: case Command::dec_stat: case Command::vu_interp: case Command::vu_check:
    case Command::cheat_warnings: case Command::cheat_coins_hold: case Command::cheat_movies: case Command::fps_overlay:
    case Command::rumble: case Command::prompts: case Command::audio_stretch: case Command::fullscreen:
    case Command::touch_swap: case Command::touch_press: case Command::touch_follow: case Command::touch_hide:
    case Command::touch_names: case Command::touch_race: case Command::speed_log: case Command::chip_draw:
    case Command::strong_edges: case Command::full_colours:
        return Kind::toggle;
    case Command::look: case Command::scale: case Command::sharp_2d: case Command::deadzone: case Command::invert:
    case Command::button_layout: case Command::pace: case Command::renderer: case Command::gpu_clock: case Command::menu_language:
    case Command::menu_style: case Command::touch_on: case Command::touch_right: case Command::touch_opacity:
    case Command::touch_size: case Command::touch_stick: case Command::touch_stick_size: case Command::touch_swipe_speed: case Command::touch_tilt:
    case Command::touch_reach: case Command::touch_dead: case Command::touch_curve: case Command::touch_shake: case Command::touch_look: case Command::touch_gas:
    case Command::picture_fill: case Command::pad_cross: case Command::pad_circle: case Command::pad_square: case Command::pad_triangle:
    case Command::pad_l1: case Command::pad_r1: case Command::pad_l2: case Command::pad_r2: case Command::pad_l3: case Command::pad_r3:
        return Kind::choice;
    case Command::session: return Kind::info;
    default: return Kind::action;
    }
}
bool toggle_on(Command c, const Values &v) {
    switch (c) {
    case Command::reverb: return v.reverb_on;
    case Command::widescreen: return v.widescreen_on;
    case Command::deinterlace: return v.deinterlace_on;
    case Command::mipmaps: return v.mipmaps_on;
    case Command::strong_edges: return v.strong_edges_on;
    case Command::full_colours: return v.full_colours_on;
    case Command::decode: return v.decode_on;
    case Command::gpu_stat: return v.gpu_stat_on;
    case Command::raster_skip: return v.raster_skip_on;
    case Command::dec_stat: return v.dec_stat_on;
    case Command::vu_interp: return v.vu_interp_on;
    case Command::vu_check: return v.vu_check_on;
    case Command::cheat_warnings: return v.cheat_warnings_on;
    case Command::cheat_coins_hold: return v.cheat_coins_hold_on;
    case Command::cheat_movies: return v.cheat_movies_on;
    case Command::fps_overlay: return v.fps_on;
    case Command::rumble: return v.rumble_on;
    case Command::speed_log: return v.speed_log_on;
    case Command::chip_draw: return v.chip_draw_on;
    case Command::prompts: return v.prompts_on;
    case Command::audio_stretch: return v.audio_stretch_on;
    case Command::fullscreen: return v.fullscreen;
    case Command::touch_swap: case Command::touch_press: case Command::touch_follow: case Command::touch_hide: case Command::touch_names: case Command::touch_race: return v.touch_more[touch_more_id(c)] != 0;
    default: return false;
    }
}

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
    case Command::audio_stretch: return tr("Smooth sound in slowdowns", "Sonido suave al ralentizarse");
    case Command::menu_language: return tr("Menu language", "Idioma del menú");
    case Command::menu_style: return tr("Menu look", "Estilo del menú");
    case Command::widescreen: return tr("Widescreen", "Pantalla panorámica");
    case Command::pace: return tr("Frame rate", "Fotogramas");
    case Command::fps_overlay: return tr("Show frame rate", "Mostrar fotogramas");
    case Command::deinterlace: return tr("Deinterlacing", "Desentrelazado");
    case Command::renderer: return tr("Renderer", "Renderizador");
    case Command::mipmaps: return tr("Mipmaps", "Mipmaps");
    case Command::decode: return tr("Texture decode", "Decodificar texturas");
    case Command::gpu_clock: return tr("GPU clock", "Reloj de GPU");
    case Command::prompts: return kAndroid ? tr("Button prompts", "Iconos de botones") : tr("Switch button prompts", "Iconos de botones de Switch");
    case Command::touch_on: return tr("Touch controls", "Controles táctiles");
    case Command::touch_right: return tr("Touch camera", "Cámara táctil");
    case Command::touch_opacity: return tr("Pad opacity", "Opacidad del mando");
    case Command::touch_edit: return tr("Edit layout", "Editar disposición");
    case Command::touch_area: return tr("Stick area", "Zona del stick");
    case Command::share_logs: return tr("Share logs", "Compartir registros");
    case Command::share_recordings: return tr("Share recordings", "Compartir grabaciones");
    case Command::save_out: return tr("Copy save out", "Sacar copia de la partida");
    case Command::save_in: return tr("Bring a save in", "Traer una partida");
    case Command::touch_size: return tr("Button size", "Tamaño de botones");
    case Command::touch_swap: return tr("Swap sides", "Cambiar lados");
    case Command::touch_press: return tr("Vibrate on press", "Vibrar al pulsar");
    case Command::touch_stick: return tr("Left stick", "Stick izquierdo");
    case Command::touch_stick_size: return tr("Stick size", "Tamaño del stick");
    case Command::touch_follow: return tr("Stick follows thumb", "El stick sigue al pulgar");
    case Command::touch_hide: return tr("Hide stick until touched", "Ocultar stick sin tocar");
    case Command::touch_swipe_speed: return tr("Swipe speed", "Velocidad al deslizar");
    case Command::touch_tilt: return tr("Tilt to steer", "Inclinar para girar");
    case Command::rumble: return tr("Vibration", "Vibración");
    case Command::gpu_stat: return tr("Draw statistics log", "Registro de estadísticas de dibujo");
    case Command::raster_skip: return tr("Raster skip", "Saltar rasterizado");
    case Command::dec_stat: return tr("Decode cache stats", "Estadísticas de la caché");
    case Command::vu_interp: return tr("VU1 interpreter fallback", "VU1 por intérprete");
    case Command::vu_check: return tr("VU check", "Comprobación VU");
    case Command::cheat_warnings: return tr("Cheat warnings", "Avisos de trucos");
    case Command::cheat_coins_hold: return tr("Infinite coins", "Monedas infinitas");
    case Command::cheat_coins_max: return tr("Max coins", "Monedas al máximo");
    case Command::cheat_crystals: return tr("All Power Crystals", "Todos los cristales de poder");
    case Command::cheat_movies: return tr("Unlock all movies", "Todas las películas");
    case Command::cheat_tracks: return v.cheat_armed == c ? tr("Unlock all tracks?", "¿Completar los circuitos?") : tr("All tracks completed", "Circuitos completados");
    case Command::cheat_arenas: return v.cheat_armed == c ? tr("Unlock all arenas?", "¿Completar las arenas?") : tr("All arenas completed", "Arenas completadas");
    case Command::cheat_dieoramas: return v.cheat_armed == c ? tr("Collect all Die-O-Ramas?", "¿Recoger los Die-O-Ramas?") : tr("All Die-O-Ramas collected", "Die-O-Ramas recogidos");
    case Command::cheat_vehicles: return v.cheat_armed == c ? tr("Unlock all vehicles?", "¿Desbloquear los vehículos?") : tr("All vehicles unlocked", "Vehículos desbloqueados");
    case Command::cheat_psp: return v.cheat_armed == c ? tr("Unlock PSP content?", "¿Desbloquear el contenido de PSP?") : tr("PSP content unlock", "Contenido de PSP");
    case Command::session: return tr("Running now", "En marcha");
    case Command::update_check: return v.update_label;
    case Command::update_later: return tr("Later", "Más tarde");
    case Command::keys: return tr("Show keys", "Ver teclas");
    case Command::change_keys: return tr("Change keys", "Cambiar teclas");
    case Command::restart: return quit_armed ? tr("Restart now?", "¿Reiniciar ya?") : tr("Restart the game", "Reiniciar el juego");
    case Command::touch_reset: return quit_armed ? tr("Reset them all?", "¿Restablecer todo?") : tr("Reset touch controls", "Restablecer táctil");
    case Command::pad_reset: return quit_armed ? tr("Reset the buttons?", "¿Restablecer botones?") : tr("Reset buttons", "Restablecer botones");
    case Command::speed_log: return tr("Log the speed", "Registrar la velocidad");
    case Command::chip_draw: return tr("Fast drawing", "Dibujo rápido");
    case Command::picture_fill: return tr("Picture size", "Tamaño de imagen");
    case Command::strong_edges: return tr("Anti-aliasing", "Antialiasing");
    case Command::full_colours: return tr("Smoother colours", "Colores suaves");
    case Command::touch_reach: return tr("Push distance", "Recorrido del stick");
    case Command::touch_dead: return tr("Dead zone", "Zona muerta");
    case Command::touch_curve: return tr("Stick response", "Respuesta del stick");
    case Command::touch_shake: return tr("Shake to clash", "Agitar para chocar");
    case Command::touch_look: return tr("Button look", "Estilo de botones");
    case Command::touch_names: return tr("Name what they do", "Decir qué hacen");
    case Command::touch_race: return tr("Race buttons", "Botones de carrera");
    case Command::touch_gas: return tr("Gas", "Acelerador");
    case Command::pad_cross: return tr("Cross", "Cruz");
    case Command::pad_circle: return tr("Circle", "Círculo");
    case Command::pad_square: return tr("Square", "Cuadrado");
    case Command::pad_triangle: return tr("Triangle", "Triángulo");
    case Command::pad_l1: return "L1";
    case Command::pad_r1: return "R1";
    case Command::pad_l2: return "L2";
    case Command::pad_r2: return "R2";
    case Command::pad_l3: return "L3";
    case Command::pad_r3: return "R3";
    case Command::quit: return quit_armed ? tr("Quit the game?", "¿Salir del juego?") : tr("Quit the game", "Salir del juego");
    default: return "";
    }
}

std::vector<std::string> options_of(Command c, const Values &v);

std::string entry_value(Command c, const Values &v) {
    switch (c) {
    case Command::look: return v.look;
    case Command::scale:
        if (v.scale_locked) return std::to_string(v.scale_now) + "x (PS2_SCALE)";
        return std::to_string(v.scale_next) + "x";
    case Command::sharp_2d: {
        static const char *const kNames[] = {"Soft", "Sharp", "Sharpest"};
        static const char *const kNamesEs[] = {"Suave", "Nítido", "Muy nítido"};
        const auto name = [](int n) { return (spanish() ? kNamesEs : kNames)[n >= 0 && n <= 2 ? n : 1]; };
        if (v.sharp_locked) return std::string(name(v.sharp_now)) + " (PS2_SHARP_2D)";
        return name(v.sharp_next);
    }
    case Command::deadzone: return std::to_string(v.deadzone) + "%";
    case Command::invert: {
        static const char *const kEn[] = {"Off", "Left-right", "Up-down", "Both"};
        static const char *const kEs[] = {"No", "Horizontal", "Vertical", "Ambos"};
        const int n = v.invert >= 0 && v.invert <= 3 ? v.invert : 0;
        return spanish() ? kEs[n] : kEn[n];
    }
    case Command::button_layout:
        if (kAndroid) return v.button_layout == 1 ? tr("By position", "Por posición") : tr("By label", "Por letra");
        return v.button_layout == 1 ? tr("PlayStation positions", "Posiciones PlayStation") : tr("Switch labels", "Letras de Switch");
    case Command::pace:
        if (kAndroid) return v.pace == "60" ? "60" : "30";
        return v.pace == "60" ? tr("Double 60", "Dobles 60") : tr("Native 30", "Nativos 30");
    case Command::renderer: return v.renderer_gpu ? "GPU" : tr("CPU software", "CPU por programa");
    case Command::gpu_clock: return v.gpu_mhz.empty() ? std::string(tr("System", "Sistema")) : v.gpu_mhz + " MHz";
    case Command::menu_language: return spanish() ? "Español" : "English";
    case Command::menu_style: return v.menu_signboard ? tr("Signboard", "Letrero") : tr("Standard", "Estándar");
    case Command::touch_right: {
        static const char *const kEn[] = {"Swipe", "Stick", "Off"};
        static const char *const kEs[] = {"Deslizar", "Stick", "No"};
        const int n = v.touch_right >= 0 && v.touch_right <= 2 ? v.touch_right : 0;
        return spanish() ? kEs[n] : kEn[n];
    }
    case Command::touch_opacity: return std::to_string(v.touch_opacity) + "%";
    case Command::touch_on: return v.touch_on == 2 ? tr("Always", "Siempre") : v.touch_on ? tr("Auto", "Auto") : tr("Off", "No");
    case Command::picture_fill: return options_of(c, v)[static_cast<std::size_t>(std::clamp(v.picture_fill, 0, 2))];
    case Command::pad_cross: case Command::pad_circle: case Command::pad_square: case Command::pad_triangle: case Command::pad_l1:
    case Command::pad_r1: case Command::pad_l2: case Command::pad_r2: case Command::pad_l3: case Command::pad_r3:
        return options_of(c, v)[static_cast<std::size_t>(std::clamp(v.pad_map[pad_map_id(c)], 0, 9))];
    case Command::touch_size: case Command::touch_stick: case Command::touch_stick_size: case Command::touch_swipe_speed: case Command::touch_tilt:
    case Command::touch_reach: case Command::touch_dead: case Command::touch_curve: case Command::touch_shake: case Command::touch_look: case Command::touch_gas: {
        const int id = touch_more_id(c), n = touch_settings::clamped(id, v.touch_more[id]);
        return spanish() ? touch_settings::kTable[id].es[n] : touch_settings::kTable[id].en[n];
    }
    case Command::update_check: return v.update_text;
    case Command::session: return v.session + (v.version.empty() ? "" : std::string(tr(". Version ", ". Versión ")) + v.version);
    default: return "";
    }
}

// The dropdown picker's lists (the Android touch shape): the rows whose value is one of a real
// list of named options, with the option strings entry_value shows, in cycle order. Rows whose
// value is a number (dead zone, pad opacity) are not lists and get none; two-option rows keep
// their tap-to-flip. The look names mirror keymap::look_name (the window fills Values::look from
// it); if those names ever change there, this table must change with them.
std::vector<std::string> options_of(Command c, const Values &v) {
    switch (c) {
    case Command::look:
        return {"Crisp", "Crisp + smooth edges", "Soft", "Soft + smooth edges", "Sharp", "Sharp + smooth edges"};
    case Command::scale:
        if (v.scale_locked) return {};
        {
            std::vector<std::string> all{"1x", "2x", "3x", "4x"};
            all.resize(static_cast<std::size_t>(std::clamp(v.scale_most, 1, 4)));  // (what this graphics chip can hold)
            return all;
        }
    case Command::sharp_2d: {
        if (v.sharp_locked) return {};
        static const char *const kNames[] = {"Soft", "Sharp", "Sharpest"};
        static const char *const kNamesEs[] = {"Suave", "Nítido", "Muy nítido"};
        const char *const *t = spanish() ? kNamesEs : kNames;
        return {t[0], t[1], t[2]};
    }
    case Command::invert: {
        static const char *const kEn[] = {"Off", "Left-right", "Up-down", "Both"};
        static const char *const kEs[] = {"No", "Horizontal", "Vertical", "Ambos"};
        const char *const *t = spanish() ? kEs : kEn;
        return {t[0], t[1], t[2], t[3]};
    }
    case Command::touch_right: {
        static const char *const kEn[] = {"Swipe", "Stick", "Off"};
        static const char *const kEs[] = {"Deslizar", "Stick", "No"};
        const char *const *t = spanish() ? kEs : kEn;
        return {t[0], t[1], t[2]};
    }
    case Command::touch_on: return {tr("Off", "No"), tr("Auto", "Auto"), tr("Always", "Siempre")};
    case Command::picture_fill: return {tr("Whole", "Entera"), tr("Stretch", "Estirar"), tr("Cut to fill", "Recortar")};
    case Command::pad_cross: case Command::pad_circle: case Command::pad_square: case Command::pad_triangle: case Command::pad_l1:
    case Command::pad_r1: case Command::pad_l2: case Command::pad_r2: case Command::pad_l3: case Command::pad_r3:
        return {"A", "B", "X", "Y", "LB", "RB", "LT", "RT", tr("Left stick", "Stick izq."), tr("Right stick", "Stick der.")};
    case Command::touch_size: case Command::touch_stick_size: case Command::touch_swipe_speed: case Command::touch_tilt:
    case Command::touch_reach: case Command::touch_dead: case Command::touch_curve: case Command::touch_shake: case Command::touch_look: case Command::touch_gas: {
        const touch_settings::Setting &s = touch_settings::kTable[touch_more_id(c)];
        const char *const *t = spanish() ? s.es : s.en;
        return std::vector<std::string>(t, t + s.steps);
    }
    default: return {};
    }
}

// Where the row's current value sits in options_of (the picker's starting highlight), or -1.
int option_index(Command c, const Values &v) {
    switch (c) {
    case Command::look: {
        const std::vector<std::string> all = options_of(c, v);
        for (int i = 0; i < static_cast<int>(all.size()); ++i)
            if (all[static_cast<std::size_t>(i)] == v.look) return i;
        return -1;
    }
    case Command::scale: return v.scale_locked ? -1 : std::clamp(v.scale_next - 1, 0, std::clamp(v.scale_most, 1, 4) - 1);
    case Command::sharp_2d: return v.sharp_locked ? -1 : std::clamp(v.sharp_next, 0, 2);
    case Command::invert: return std::clamp(v.invert, 0, 3);
    case Command::touch_right: return std::clamp(v.touch_right, 0, 2);
    case Command::touch_on: return std::clamp(v.touch_on, 0, 2);
    case Command::picture_fill: return std::clamp(v.picture_fill, 0, 2);
    case Command::pad_cross: case Command::pad_circle: case Command::pad_square: case Command::pad_triangle: case Command::pad_l1:
    case Command::pad_r1: case Command::pad_l2: case Command::pad_r2: case Command::pad_l3: case Command::pad_r3:
        return std::clamp(v.pad_map[pad_map_id(c)], 0, 9);
    case Command::touch_size: case Command::touch_stick_size: case Command::touch_swipe_speed: case Command::touch_tilt:
    case Command::touch_reach: case Command::touch_dead: case Command::touch_curve: case Command::touch_shake: case Command::touch_look: case Command::touch_gas:
        return touch_settings::clamped(touch_more_id(c), v.touch_more[touch_more_id(c)]);
    default: return -1;
    }
}

// True for the rows that take effect at the next start (and for scale / sharp_2d only while next differs from now).
// gpu_clock is kept for the next start but applies at once, so it has no tag. No cheat row has one.
bool has_restart_badge(Command c, const Values &v) {
    switch (c) {
    case Command::widescreen: case Command::renderer: case Command::decode: case Command::prompts:
    case Command::gpu_stat: case Command::vu_interp: case Command::vu_check: case Command::speed_log: case Command::chip_draw:
        return true;
    case Command::scale: return !v.scale_locked && v.scale_next != v.scale_now;
    case Command::sharp_2d: return !v.sharp_locked && v.sharp_next != v.sharp_now;
    default: return false;
    }
}

// The help pane's words for each row (EN definitive, ES draft). Plain language: what changes, what the value does, and any
// cost or restart.
std::string help_text(Command c) {
    switch (c) {
    case Command::resume: return tr("Back to the game. Nothing is changed.", "Vuelve al juego. No se cambia nada.");
    case Command::save: return tr("Saves a snapshot of this exact moment to the one quick save slot, replacing what was there.", "Guarda una instantánea de este momento en el único hueco de guardado rápido, sustituyendo lo que había.");
    case Command::load: return tr("Goes back to the quick save. Anything since then that the game has not saved is lost.", "Vuelve al guardado rápido. Se pierde lo que el juego no haya guardado desde entonces.");
    case Command::restart: return tr("Something you changed waits for the game to start again. This does it now: the memory card is written, and the game comes back at its title. Save in the game first.", "Algo que cambiaste espera a que el juego se inicie otra vez. Esto lo hace ahora: se escribe la tarjeta de memoria y el juego vuelve a su título. Guarda antes en el juego.");
    case Command::touch_reset: return tr("Puts every row of this page back to how it came, and every on-screen button back in its place. It asks once more before it does.", "Devuelve cada opción de esta página a como vino, y cada botón en pantalla a su sitio. Pregunta una vez antes de hacerlo.");
    case Command::pad_reset: return tr("Puts the ten buttons above back to how they came: each where a PlayStation pad has it.", "Devuelve los diez botones de arriba a como vinieron: cada uno donde lo tiene un mando de PlayStation.");
    case Command::speed_log: return tr("Writes down where each moment of the game's work goes, to find what holds it back. Turn it on, restart, play for a few minutes, then Share logs. It costs next to nothing.", "Anota en qué se va cada momento del trabajo del juego, para ver qué lo frena. Actívalo, reinicia, juega unos minutos y luego Compartir registros. Apenas cuesta nada.");
    case Command::chip_draw: return tr("The graphics chip draws the game's shapes with its own hardware, and a program paints only what that can't. It's much faster, above all at 2x. Switch it off if something looks wrong. It changes when the game starts again.", "El chip gráfico dibuja las formas del juego con su propio hardware, y un programa pinta solo lo que este no puede. Es mucho más rápido, sobre todo a 2x. Desactívalo si algo se ve mal. Cambia cuando el juego vuelve a empezar.");
    case Command::picture_fill: return tr("Whole shows all of it, with bars where your screen is wider. Stretch pulls it to the edges. Cut to fill keeps its shape and loses a little at the top and bottom. Applies at once.", "Entera la muestra toda, con barras donde tu pantalla es más ancha. Estirar la lleva a los bordes. Recortar mantiene su forma y pierde un poco arriba y abajo. Se aplica al momento.");
    case Command::touch_reach: return tr("How far your thumb travels for a full push. Short turns with a small move, Long is easier to steer finely with.", "Cuánto se mueve el pulgar para un empuje completo. Corto gira con poco, Largo permite girar más fino.");
    case Command::touch_dead: return tr("How far the thumb may rest from the middle before the stick moves. Raise it if the car pulls to one side.", "Cuánto puede descansar el pulgar fuera del centro antes de que el stick se mueva. Súbela si el coche se va a un lado.");
    case Command::touch_curve: return tr("Even: half a push steers half. Gentle: small pushes steer less, for staying in a lane. Quick: they steer more.", "Igual: medio empuje gira la mitad. Suave: los empujes pequeños giran menos, para mantener el carril. Rápida: giran más.");
    case Command::touch_shake: return tr("A shake of the phone presses Triangle: in a race, clash with the car beside you or let go of it. Firm needs the strongest shake.", "Una sacudida del teléfono pulsa Triángulo: en carrera, choca y se une al coche de al lado, o lo suelta. Fuerte pide la sacudida mayor.");
    case Command::touch_look: return tr("How the on-screen buttons are drawn. Applies at once.", "Cómo se dibujan los botones en pantalla. Se aplica al momento.");
    case Command::touch_names: return tr("A small word on each button for what it does in the game: Jump, Spin, Go, Brake, Clash.", "Una palabra pequeña en cada botón con lo que hace en el juego: saltar, girar, acelerar, frenar, chocar.");
    case Command::touch_race: return tr("A second set of buttons for driving: large pedals, and the rest around them. The small button beside Start turns from one set to the other. Edit layout moves each set on its own.", "Un segundo juego de botones para conducir: pedales grandes y el resto alrededor. El botón pequeño junto a Start cambia de un juego al otro. Editar disposición mueve cada juego por separado.");
    case Command::touch_gas: return tr("On the race buttons. Hold: Go is held down. Lock: two quick taps keep it down until you tap it again. Automatic: it stays down by itself, and a tap stops it. Braking always lets go.", "En los botones de carrera. Mantener: hay que tenerlo pulsado. Fijar: dos toques rápidos lo dejan pulsado hasta tocarlo otra vez. Automático: se queda pulsado solo, y un toque lo para. Frenar siempre lo suelta.");
    case Command::pad_cross: case Command::pad_circle: case Command::pad_square: case Command::pad_triangle: case Command::pad_l1:
    case Command::pad_r1: case Command::pad_l2: case Command::pad_r2: case Command::pad_l3: case Command::pad_r3:
        return tr("The button on your controller that works as this one. A is the bottom button, B the right, X the left, Y the top, whatever is printed on them. A button already in use trades places.", "El botón de tu mando que hace de este. A es el de abajo, B el de la derecha, X el de la izquierda, Y el de arriba, diga lo que diga el mando. Un botón ya en uso se intercambia.");
    case Command::quit:
        if (kAndroid) return tr("Writes the memory card and closes the game. It asks once more before it does.", "Escribe la tarjeta de memoria y cierra el juego. Pregunta una vez antes de hacerlo.");
        return tr("Writes the memory card and closes the game. Press A twice to confirm.", "Escribe la tarjeta de memoria y cierra el juego. Pulsa A dos veces para confirmar.");
    case Command::reverb: return tr("The echo the game adds to its sound. Off sounds drier, with no echo in big rooms.", "El eco que el juego añade al sonido. Sin él suena más seco, sin eco en las salas grandes.");
    case Command::audio_stretch: return tr("When the game runs below full speed, its sound is slowed to match at the same pitch. Off plays it as it comes, with short gaps instead.", "Cuando el juego va por debajo de su velocidad, el sonido se ralentiza al mismo tono. Sin esto suena tal cual, con pequeños cortes.");
    case Command::menu_language: return tr("The language of this menu. The game's own text does not change.", "El idioma de este menú. Los textos del juego no cambian.");
    case Command::menu_style: return tr("How this menu looks. Signboard is a wooden sign with hanging tabs and the help on a pinned note. Changes at once.",
                                        "Cómo se ve este menú. Letrero es un cartel de madera con pestañas colgantes y la ayuda en una nota clavada. Cambia al momento.");
    case Command::widescreen: return tr("The 16:9 picture. Off shows the game in 4:3 with bars at the sides.", "La imagen 16:9. Sin ella el juego se ve en 4:3, con barras a los lados.");
    case Command::fullscreen: return tr("Fills the screen with the window.", "La ventana ocupa toda la pantalla.");
    case Command::look: return tr("How the picture is smoothed. Applies at once.", "Cómo se suaviza la imagen. Se aplica al momento.");
    case Command::pace:
        if (kAndroid) return tr("30 is the game's own. 60 makes it draw twice as often, which is twice the work: turn on Show frame rate, and go back to 30 if the speed drops under 100%.", "30 es lo propio del juego. 60 lo hace dibujar el doble de veces, el doble de trabajo: activa Mostrar fotogramas y vuelve a 30 si la velocidad baja del 100%.");
        return tr("Native 30 is the game's own speed and the safe choice. Double 60 runs the game twice as often and needs twice the work.", "Nativos 30 es la velocidad del juego y la opción segura. Dobles 60 lo ejecuta el doble de veces y necesita el doble de trabajo.");
    case Command::fps_overlay:
        if (kAndroid) return tr("Shows two numbers while you play: the pictures the game draws in a second, and the game's speed. 100% is full speed, at 30 pictures or at 60.", "Muestra dos números mientras juegas: las imágenes que dibuja el juego en un segundo y su velocidad. 100% es la velocidad completa, con 30 imágenes o con 60.");
        return tr("Shows the frame rate in the top left corner while you play. Applies at once.", "Muestra los fotogramas en la esquina superior izquierda mientras juegas. Se aplica al momento.");
    case Command::deinterlace: return tr("Smooths interlaced pictures by blending their two fields.", "Suaviza las imágenes entrelazadas mezclando sus dos campos.");
    case Command::renderer:
        if (kAndroid) return tr("GPU draws with the phone's graphics chip. CPU software is the fallback for testing: complete, and far too slow to play.", "La GPU dibuja con el chip gráfico del teléfono. CPU por programa es para pruebas: completa, y demasiado lenta para jugar.");
        return tr("GPU draws with the deko3d painter. CPU software is the compatibility fallback: complete, and much slower.", "La GPU dibuja con el pintor deko3d. CPU por programa es la alternativa de compatibilidad: completa, y mucho más lenta.");
    case Command::scale:
        if (kAndroid) return tr("How finely the game is painted. 2x is four times the points of a PS2 picture, 3x nine times. Higher is sharper and asks more of the phone. It changes when the game starts again.", "Con cuánto detalle se pinta el juego. 2x son cuatro veces los puntos de una imagen de PS2, 3x nueve veces. Más es más nítido y pide más al teléfono. Cambia cuando el juego se inicia otra vez.");
        return tr("The inner resolution. 1x is the safe value; each step costs a lot of GPU time.", "La resolución interna. 1x es el valor seguro; cada paso cuesta mucho tiempo de GPU.");
    case Command::strong_edges: return tr("Smooths the stairs along slanted edges, more than Picture look does by itself. Small letters get a touch softer. Applies at once.", "Suaviza los escalones de los bordes inclinados, más que el estilo de imagen por sí solo. Las letras pequeñas quedan un poco más suaves. Se aplica al momento.");
    case Command::full_colours: return tr("Skies and glows show fewer steps between shades than on the PS2. It needs Fast drawing. Applies at once.", "Los cielos y los brillos muestran menos escalones entre tonos que en la PS2. Necesita el dibujo rápido. Se aplica al momento.");
    case Command::mipmaps: return tr("Smaller copies of textures for things far away, which keeps distant ground from shimmering.", "Copias pequeñas de las texturas para lo lejano, para que el suelo a lo lejos no parpadee.");
    case Command::sharp_2d: return tr("How sharp text and menus look when the picture is enlarged.", "Cómo de nítidos se ven los textos y menús al ampliar la imagen.");
    case Command::decode: return tr("Decodes textures ahead of time on the GPU. Off is for testing.", "Decodifica las texturas por adelantado en la GPU. Apagado es para pruebas.");
    case Command::gpu_clock: return tr("The GPU clock, applied at once and kept for the next start. System leaves it alone, so the console or an overclock tool decides. A number holds that clock while the game runs, over any overclock tool. Memory is never touched.", "El reloj de la GPU, se aplica al momento y se guarda para el próximo inicio. Sistema no lo toca, así decide la consola o una herramienta de overclock. Un número mantiene ese reloj mientras el juego corre, por encima de cualquier herramienta de overclock. La memoria nunca se toca.");
    case Command::invert: return tr("Turns the right stick round, left-right, up-down or both.", "Invierte el stick derecho: horizontal, vertical o ambos.");
    case Command::button_layout:
        if (kAndroid) return tr("For a controller. By position: B is Cross, A Circle, Y Square, X Triangle. By label: A is Cross. The game's button prompts follow at once.", "Para un mando. Por posición: B es Cruz, A Círculo, Y Cuadrado, X Triángulo. Por letra: A es Cruz. Los iconos del juego cambian al momento.");
        return tr("PlayStation positions: B is Cross, A Circle, Y Square, X Triangle, where a PlayStation pad has them. Switch labels: A is Cross. The game's button prompts follow at once.", "Posiciones PlayStation: B es Cruz, A Círculo, Y Cuadrado, X Triángulo, como en un mando de PlayStation. Letras de Switch: A es Cruz. Los iconos de botones del juego cambian al momento.");
    case Command::prompts: return tr("Shows Switch buttons in the game's own menus. Off brings back the PlayStation ones.", "Muestra botones de Switch en los menús del juego. Sin esto vuelven los de PlayStation.");
    case Command::rumble: return tr("Controller vibration when the game asks for it. Applies at once.", "La vibración del mando cuando el juego la pide. Se aplica al momento.");
    case Command::touch_on: return tr("The on-screen pad. Auto puts it away while a controller is connected, Always keeps it. The menu button stays even with Off.", "El mando en pantalla. Auto lo guarda mientras hay un mando conectado, Siempre lo deja. El botón de menú se queda incluso con No.");
    case Command::touch_right: return tr("How a finger turns the camera. Swipe: slide anywhere but on a button or where the stick starts. Stick: a right stick starts where your thumb lands on the right side. Off: not at all. Applies at once.", "Cómo gira la cámara un dedo. Deslizar: en cualquier sitio menos en un botón o donde empieza el stick. Stick: un stick derecho empieza donde cae tu pulgar en el lado derecho. No: nada. Se aplica al momento.");
    case Command::touch_opacity: return tr("How solid the on-screen pad is drawn. Lower lets more of the game show through it. Applies at once.", "Cuán sólido se dibuja el mando en pantalla. Más bajo deja ver más el juego a través de él. Se aplica al momento.");
    case Command::touch_edit: return tr("Move and size the on-screen buttons. The menu closes and the pad's own tools open over the game; Done there brings the game back.", "Mueve y ajusta los botones en pantalla. El menú se cierra y se abren las herramientas del mando sobre el juego; Hecho ahí devuelve el juego.");
    case Command::share_logs: return tr("Packs the logs of the last three runs and opens the phone's share sheet. They hold what the game did, nothing of the game itself.", "Reúne los registros de las tres últimas partidas y abre el menú de compartir del teléfono. Dicen qué hizo el juego, nada del juego en sí.");
    case Command::share_recordings: return tr("Packs the parts of the game this build still runs the slow way, so the next one can run them fast. They are pieces of your game: send them only to your own computer.", "Reúne las partes del juego que esta versión aún ejecuta de forma lenta, para que la próxima las ejecute rápido. Son trozos de tu juego: envíalas solo a tu propio ordenador.");
    case Command::save_out: return tr("Copies your memory card to a file where you choose. CTTR on Switch and PC reads the same file, and so does PCSX2.", "Copia tu tarjeta de memoria a un archivo donde elijas. CTTR en Switch y PC lee el mismo archivo, y PCSX2 también.");
    case Command::save_in: return tr("Picks a memory card file (.ps2) to play on with, from the next start. The card you have now is kept beside it.", "Elige un archivo de tarjeta de memoria (.ps2) para seguir con él desde el próximo inicio. La tarjeta actual se guarda al lado.");
    case Command::touch_area: return tr("Choose how much of the screen the left stick can start in. The menu closes; drag the sides of the box, then Done.", "Elige en qué parte de la pantalla puede empezar el stick izquierdo. El menú se cierra; arrastra los lados del cuadro y luego Hecho.");
    case Command::touch_size: return tr("How large every on-screen button is. Edit layout sizes them one by one on top of this.", "El tamaño de todos los botones en pantalla. Editar disposición los ajusta uno a uno además de esto.");
    case Command::touch_swap: return tr("Puts the stick on the right and the buttons on the left. Buttons you moved yourself stay where you put them.", "Pone el stick a la derecha y los botones a la izquierda. Los botones que moviste se quedan donde los pusiste.");
    case Command::touch_press: return tr("A short tick from the phone when a finger lands on a button.", "Un toque corto del teléfono cuando un dedo cae en un botón.");
    case Command::touch_stick: return tr("Floating: the stick starts wherever your thumb lands. Fixed: it stays in its place.", "Flotante: el stick empieza donde cae el pulgar. Fijo: se queda en su sitio.");
    case Command::touch_stick_size: return tr("How large the stick is, and so how far your thumb travels to push it fully.", "El tamaño del stick, y con él cuánto se mueve el pulgar para empujarlo del todo.");
    case Command::touch_follow: return tr("The stick trails a thumb that slides past its edge, so turning back is always a short push.", "El stick sigue al pulgar que pasa de su borde, así volver siempre es un empuje corto.");
    case Command::touch_hide: return tr("The stick is drawn only while your thumb is on it.", "El stick se dibuja solo mientras el pulgar está encima.");
    case Command::touch_swipe_speed: return tr("How far the camera turns for a swipe.", "Cuánto gira la cámara al deslizar.");
    case Command::touch_tilt: return tr("Turn the phone like a steering wheel to steer. Gentle needs a bigger turn, Quick a smaller one. The stick still works, and wins. On foot, hold the phone level.", "Gira el teléfono como un volante para dirigir. Suave pide un giro mayor, Rápido uno menor. El stick sigue funcionando y manda. A pie, mantén el teléfono recto.");
    case Command::deadzone: return tr("How far a controller's stick can drift from the middle before it counts as moved. Raise it if the car or the menu creeps on its own.", "Cuánto puede desviarse un stick antes de contar como movido. Súbelo si el coche o el menú se mueven solos.");
    case Command::change_keys: return tr("Choose the keys and buttons for each of the controller's buttons.", "Elige las teclas y botones para cada botón del mando.");
    case Command::gpu_stat: return tr("Writes a census of what the GPU draws to the log every few seconds. For testing; nothing is shown on screen.", "Escribe en el registro un recuento de lo que dibuja la GPU cada pocos segundos. Para pruebas; no se muestra nada en pantalla.");
    case Command::raster_skip: return tr("Diagnostic: skips drawing, so the game turns invisible on purpose.", "Diagnóstico: salta el dibujo, así el juego se vuelve invisible a propósito.");
    case Command::dec_stat: return tr("Writes how the texture decode cache is doing to the log.", "Escribe en el registro cómo va la caché de decodificación.");
    case Command::vu_interp: return tr("Runs VU1 on the interpreter. Slow, for testing.", "Ejecuta VU1 con el intérprete. Lento, para pruebas.");
    case Command::vu_check: return tr("Checks compiled VU1 programs against the interpreter, one in every 64. Slow, for testing.", "Comprueba los programas VU1 compilados contra el intérprete, uno de cada 64. Lento, para pruebas.");
    case Command::update_check: return tr("Looks for a newer version of CTTR-NX and installs it when you say so. Your saves stay where they are.", "Busca una versión más nueva de CTTR-NX y la instala cuando lo digas. Tus partidas se quedan donde están.");
    case Command::update_later: return tr("Keeps the downloaded update for later. It is offered again the next time the game starts.", "Guarda la actualización descargada para más tarde. Se ofrece otra vez al iniciar el juego.");
    case Command::cheat_warnings: return tr("Shows a warning when the Cheats page is opened: back up your save, or use a separate save for cheat runs. The confirmations on progress cheats stay either way.", "Muestra un aviso al abrir la página de trucos: haz una copia de tu partida o usa otra partida para jugar con trucos. Las confirmaciones de los trucos de progreso siguen igual.");
    case Command::cheat_coins_hold: return tr("Coins stay at 65,535 while this is on. This session only. Turning it off after Max coins leaves the max in place until it is spent.", "Las monedas se quedan en 65.535 mientras está activado. Solo esta sesión. Si lo apagas después de Monedas al máximo, el máximo se queda hasta gastarlo.");
    case Command::cheat_coins_max: return tr("Sets coins to 9,999,999, once. This session only; spending them afterwards is normal.", "Pone las monedas en 9.999.999, una vez. Solo esta sesión; gastarlas después es normal.");
    case Command::cheat_crystals: return tr("Sets Power Crystals to 142, once. This session only.", "Pone los cristales de poder en 142, una vez. Solo esta sesión.");
    case Command::cheat_movies: return tr("All cutscenes unlocked while this is on. This session only.", "Todas las escenas desbloqueadas mientras está activado. Solo esta sesión.");
    case Command::cheat_tracks: return tr("Marks all 15 tracks complete. This writes progress the game can save, and it cannot be undone.", "Marca los 15 circuitos como completados. Esto escribe progreso que el juego puede guardar y no se puede deshacer.");
    case Command::cheat_arenas: return tr("Marks all 4 arenas complete. This writes progress the game can save, and it cannot be undone.", "Marca las 4 arenas como completadas. Esto escribe progreso que el juego puede guardar y no se puede deshacer.");
    case Command::cheat_dieoramas: return tr("Collects all 34 Die-O-Ramas. This writes progress the game can save, and it cannot be undone.", "Recoge los 34 Die-O-Ramas. Esto escribe progreso que el juego puede guardar y no se puede deshacer.");
    case Command::cheat_vehicles: return tr("Unlocks all 8 vehicles. This writes progress the game can save, and it cannot be undone.", "Desbloquea los 8 vehículos. Esto escribe progreso que el juego puede guardar y no se puede deshacer.");
    case Command::cheat_psp: return tr("Unlocks the PSP cars, battle arenas and co-op. This writes progress the game can save, and it cannot be undone.", "Desbloquea los coches, arenas y modo cooperativo de PSP. Esto escribe progreso que el juego puede guardar y no se puede deshacer.");
    default: return "";
    }
}

const char *page_intro(int page) {
    switch (page) {
    case 0: return tr("Play, save and sound.", "Partida, guardado y sonido.");
    case 1: return tr("How the game fills your screen.", "Cómo ocupa el juego tu pantalla.");
    case 2: return tr("How the game is drawn.", "Cómo se dibuja el juego.");
    case 3: return tr("Sticks, buttons and vibration.", "Sticks, botones y vibración.");
    case 4: return tr("Tools for testing. Everything here is off by default.", "Herramientas para pruebas. Todo está apagado por defecto.");
    case 5: return tr("What is running, and updates.", "Qué está en marcha, y actualizaciones.");
    default: return tr("Session-only changes to the game. Back up your save first.", "Cambios solo para esta sesión. Haz una copia de tu partida primero.");
    }
}

// The progress rows: one-shot writes the game can save. They keep their own confirmation even when CHEAT WARNINGS is off:
// choose() arms on the first press and fires on the second.
bool is_progress_cheat(Command c) {
    switch (c) {
    case Command::cheat_tracks: case Command::cheat_arenas: case Command::cheat_dieoramas: case Command::cheat_vehicles: case Command::cheat_psp:
        return true;
    default: return false;
    }
}

// Capitals for the Signboard's bubble lettering: its font has Á É Ñ in capitals but not Í Ó Ú Ü, so those fold to plain
// I O U instead of showing the '?' fallback (the standard look's own font has them all).
std::string sign_caps(const std::string &s) {
    std::string out;
    for (unsigned code : letters(s)) {
        unsigned up = code;
        if (code >= 'a' && code <= 'z') up = code - 'a' + 'A';
        else if (code == 0xE1) up = 0xC1;
        else if (code == 0xE9) up = 0xC9;
        else if (code == 0xED || code == 0xCD) up = 'I';
        else if (code == 0xF3 || code == 0xD3) up = 'O';
        else if (code == 0xFA || code == 0xDA || code == 0xFC || code == 0xDC) up = 'U';
        else if (code == 0xF1) up = 0xD1;
        if (up < 0x80) out += static_cast<char>(up);
        else { out += static_cast<char>(0xC0 | (up >> 6)); out += static_cast<char>(0x80 | (up & 0x3F)); }
    }
    return out;
}

// --- helpers the Signboard look shares with the older menu: letter counts and word wrap by letters ---
int width_of(const std::string &s) { return static_cast<int>(letters(s).size()); }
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
constexpr double kTabTilt[7] = {-0.88, -0.63, 1.36, -0.58, -0.97, 1.1, 0.8};  // GAME .. INFO, CHEATS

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
#ifndef __ANDROID__  // Android: CTTR plain, as in the standard look's header (the laurels and the subtitle keep their places)
    title(pen, sx + cw + 16, ty + 4, "NX", u, rgba(255, 120, 70, 255), kRed);
#endif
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


// Capitals for heads and plates. The system font has every capital; the pixel font lacks Í Ó Ú Ü, which fold to I O U there.
std::string upper(const std::string &s) {
    const bool full = Font::get().ok();
    std::string out;
    for (unsigned code : letters(s)) {
        unsigned up = code;
        if (code >= 'a' && code <= 'z') up = code - 'a' + 'A';
        else if (code == 0xE1) up = 0xC1;
        else if (code == 0xE9) up = 0xC9;
        else if (code == 0xED) up = full ? 0xCD : 'I';
        else if (code == 0xF3) up = full ? 0xD3 : 'O';
        else if (code == 0xFA) up = full ? 0xDA : 'U';
        else if (code == 0xFC) up = full ? 0xDC : 'U';
        else if (code == 0xF1) up = 0xD1;
        else if (!full && (code == 0xCD || code == 0xD3 || code == 0xDA || code == 0xDC)) up = code == 0xCD ? 'I' : code == 0xD3 ? 'O' : 'U';
        if (up < 0x80) out += static_cast<char>(up);
        else { out += static_cast<char>(0xC0 | (up >> 6)); out += static_cast<char>(0x80 | (up & 0x3F)); }
    }
    return out;
}

float ease_out(float t) {
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
}

#include "touchboard.inl"

}  // namespace

void set_language(const std::string &code) { g_spanish = code.size() >= 2 && (code[0] == 'e' || code[0] == 'E') && (code[1] == 's' || code[1] == 'S'); }
bool spanish() { return g_spanish; }

const int kTabs = kPageCount;
std::vector<Command> rows_of_page(int page, const Values &v) {
    std::vector<Command> out;
    const std::vector<Entry> rows = page_rows(page, v);
    for (const int i : selectable_rows(rows)) out.push_back(rows[static_cast<std::size_t>(i)].cmd);
    return out;
}

int Menu::count() const {
    if (page_ == Page::keys) return key_rows_ + 2;
    return static_cast<int>(selectable_rows(page_rows(page_index(), last_values_)).size());
}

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
    page_at_ = now_seconds();
    return true;
}

void Menu::open() {
    open_ = true;
    quit_armed_ = false;
    cheat_armed_ = Command::none;  // no progress row stays armed across a fresh open
    prev_page_ = Page::game;
    modal_.open = false;  // a fresh open has no modal up
    dropdown_.open = false;  // nor a dropdown picker
    page_ = Page::game;
    capturing_ = false;
    defaults_armed_ = false;
    top_ = 0;
    selected_ = 0;  // always starts on Resume, so a second press of the key that opened it gives the game back
    for (int &saved : selected_per_page_) saved = 0;  // a fresh open starts every page at its first row
    opened_at_ = page_at_ = now_seconds();
    band_y_ = -1.0;
    scroll_ = 0;
    finger_ = {};
    list_at_ = 0;
}

void Menu::move(int delta, bool repeat) {
    if (modal_.open) return;  // focus trap: the modal owns the pad while it is open
    if (dropdown_.open) return;  // and the dropdown picker owns it while it is open
    const int n = count();
    if (n <= 0) return;
    // a held direction stops at the ends; only a fresh press goes round
    if (repeat && ((delta > 0 && selected_ >= n - 1) || (delta < 0 && selected_ <= 0))) return;
    quit_armed_ = false;
    cheat_armed_ = Command::none;  // moving disarms a progress row, like it disarms Quit
    defaults_armed_ = false;
    selected_ = (selected_ + delta % n + n) % n;
    finger_.speed = 0;
    show_selected_ = true;
    if (page_ == Page::keys) fit();
}

void Menu::page_step(int delta) {
    if (page_ == Page::keys) return;
    if (modal_.open) return;  // focus trap: the modal owns the pad while it is open
    if (dropdown_.open) return;  // and the dropdown picker owns it while it is open
    quit_armed_ = false;
    cheat_armed_ = Command::none;
    defaults_armed_ = false;
    prev_page_ = page_;  // the page stepped from (the gate modal's GO BACK target)
    selected_per_page_[page_index()] = selected_;  // remember where this page was left
    page_ = static_cast<Page>((page_index() + delta % kPageCount + kPageCount) % kPageCount);
    selected_ = std::clamp(selected_per_page_[page_index()], 0, std::max(0, count() - 1));
    page_at_ = now_seconds();
    scroll_ = 0;
    finger_ = {};
    list_at_ = 0;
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
    selected_ = std::clamp(selected_per_page_[page_index()], 0, std::max(0, count() - 1));
    page_at_ = now_seconds();
    scroll_ = 0;
    finger_ = {};
    list_at_ = 0;
}

Command Menu::choose() {
    if (modal_.open) return Command::none;  // focus trap: the modal owns the pad while it is open
    if (dropdown_.open) return Command::none;  // and the dropdown picker owns it while it is open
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
    const std::vector<Entry> rows = page_rows(page_index(), last_values_);
    const std::vector<int> sel = selectable_rows(rows);
    if (sel.empty()) return Command::none;
    const Command c = rows[sel[std::clamp(selected_, 0, static_cast<int>(sel.size()) - 1)]].cmd;
    if (c == Command::change_keys) {
        main_selected_ = selected_;
        keys_parent_ = page_;
        page_ = Page::keys;
        selected_ = 0;
        top_ = 0;
        capturing_ = false;
        defaults_armed_ = false;
        page_at_ = now_seconds();
        return c;
    }
    if (is_progress_cheat(c)) {  // a progress row asks once: the first press arms, the second fires
        if (cheat_armed_ != c) {
            cheat_armed_ = c;
            return Command::none;
        }
        cheat_armed_ = Command::none;
        return c;
    }
    if (!asks_once(c)) return c;
    if (armed(c)) {
        if (c != Command::quit) quit_armed_ = false;
        return c;
    }
    quit_armed_ = true;  // asks once
    armed_ = c;
    return Command::none;
}

// --- centred modal widget ---
// The widget carries no content of its own: open_modal() takes the title, body and button labels. Focus starts on the
// confirm button; modal_move() toggles it; modal_choose() (A) activates the focused button and closes; modal_cancel() (B)
// closes with cancel. move/page_step/choose/side/select_at refuse while it is open: that and window.cpp's routing are the trap.
void Menu::open_modal(const std::string &title, const std::string &body, const std::string &confirm_label, const std::string &cancel_label) {
    modal_.open = true;
    modal_.title = title;
    modal_.body = body;
    modal_.confirm_label = confirm_label;
    modal_.cancel_label = cancel_label;
    modal_.focus = 0;
    modal_.rw = 0;  // rect invalid until drawn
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
    if (!modal_.open || modal_.rw <= 0) return false;
    x = modal_.rx, y = modal_.ry, w = modal_.rw, h = modal_.rh;
    return true;
}

Command Menu::side(int step) const {
    if (modal_.open) return Command::none;
    if (dropdown_.open) return Command::none;  // the dropdown picker owns the pad while it is open
    if (page_ == Page::keys) return Command::none;
    const std::vector<Entry> rows = page_rows(page_index(), last_values_);
    const std::vector<int> sel = selectable_rows(rows);
    if (sel.empty()) return Command::none;
    const Command c = rows[sel[std::clamp(selected_, 0, static_cast<int>(sel.size()) - 1)]].cmd;
    switch (kind_of(c)) {
    case Kind::choice: return c;
    case Kind::toggle: {
        const bool on = toggle_on(c, last_values_);
        if ((step < 0 && !on) || (step > 0 && on)) return Command::none;  // already there: left is off, right is on
        return c;
    }
    default: return Command::none;
    }
}

// --- the dropdown picker (the Android touch shape): a list panel over the board for the rows in
// options_of. The menu only tracks it; the window applies a pick by cycling the row's own command
// to the chosen option, so every row keeps its existing behaviour and persistence.
bool Menu::dropdown_begin() {
    if (!touch_ui_ || modal_.open || dropdown_.open) return false;
    if (page_ == Page::keys) return false;
    const std::vector<Entry> rows = page_rows(page_index(), last_values_);
    const std::vector<int> sel = selectable_rows(rows);
    if (sel.empty()) return false;
    const Command c = rows[static_cast<std::size_t>(sel[std::clamp(selected_, 0, static_cast<int>(sel.size()) - 1)])].cmd;
    if (kind_of(c) != Kind::choice) return false;
    std::vector<std::string> options = options_of(c, last_values_);
    const int index = option_index(c, last_values_);
    if (options.size() < 2 || index < 0) return false;
    dropdown_.cmd = c;
    dropdown_.options = std::move(options);
    dropdown_.index = index;
    dropdown_.open = true;
    return true;
}

void Menu::dropdown_move(int delta) {
    if (!dropdown_.open || dropdown_.options.empty()) return;
    const int n = static_cast<int>(dropdown_.options.size());
    dropdown_.index = (dropdown_.index + delta % n + n) % n;
}

int Menu::dropdown_pick() {
    if (!dropdown_.open) return -1;
    const int picked = dropdown_.index;
    dropdown_.open = false;
    return picked;
}

void Menu::dropdown_cancel() { dropdown_.open = false; }

bool Menu::select_at(int x, int y) {
    if (modal_.open) return false;
    if (dropdown_.open) return false;  // taps go to the picker while it is open (dropdown_tap)
    if (page_ == Page::keys && capturing_) return false;
    for (const Hit &h : hits_) {
        if (x < h.x || y < h.y || x >= h.x + h.w || y >= h.y + h.h) continue;
        if (h.index != selected_) quit_armed_ = false, defaults_armed_ = false;
        selected_ = h.index;
        return true;
    }
    return false;
}

bool Menu::animating() const {
    if (!open_) return false;
    if (touch_ui_) return finger_.speed != 0;  // the list still running after a flick
    const double t = now_seconds();
    if (t - opened_at_ < 0.2 || t - page_at_ < 0.18) return true;
    return band_y_ >= 0 && std::fabs(band_y_ - band_target_) > 0.5;
}

namespace {
// The panel's frame, shared by every page: where it sits in the picture and the motion of its opening.
struct Frame {
    float u, px, py, pw, ph, pad;
};
Frame begin_panel(int ww, int wh, Picture &out, double opened_at, float &fade) {
    const float u = std::clamp(static_cast<float>(wh) / 720.0f, 0.75f, 3.0f);
    const float pw = std::round(ww * 0.86f), ph = std::round(wh * 0.86f), m = std::round(16.0f * u);
    out.width = static_cast<int>(pw + 2 * m);
    out.height = static_cast<int>(ph + 2 * m);
    out.x = std::max(0, (ww - out.width) / 2);
    out.y = std::max(0, (wh - out.height) / 2);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, 0u);
    const float e = ease_out(static_cast<float>((now_seconds() - opened_at) / 0.18));
    fade = 0.25f + 0.75f * e;
    return Frame{u, m, m + (1.0f - e) * 10.0f * u, pw, ph, 26.0f * u};
}
void panel_body(Canvas &c, const Frame &f) {
    c.shadow(f.px, f.py, f.pw, f.ph, 16 * f.u, 14 * f.u);
    c.rrect(f.px, f.py, f.pw, f.ph, 16 * f.u, kPanelBase);
    c.rrect_line(f.px, f.py, f.pw, f.ph, 16 * f.u, std::max(1.0f, f.u), kBorderGlow);
}
// the title line and the stepped stripe; returns the y under the stripe
float header(Canvas &c, const Frame &f, const std::string &right) {
    const float u = f.u, cx = f.px + f.pad, cw = f.pw - 2 * f.pad, hy = f.py + 40 * u;
    const float w1 = c.text(cx, hy, "CTTR", 32, kTitle, 1.5f, true);
#ifdef __ANDROID__
    const float w2 = 0.0f;  // Android: the placement's name is CTTR, plain (NX is the Switch's codename; Brandon, Dec 28) — no second word, and the start lights move up beside the first
#else
    const float w2 = c.text(cx + w1 + 10 * u, hy, "NX", 32, kOrange, 1.5f, true);
#endif
    // the start lights after the title: a dark housing with three lamps (red, amber, green), each with a soft halo and a
    // small highlight, as on a starting gantry
    {
        const float hh = 22 * u, lr = 6.5f * u, gap = 18 * u, hw = 2 * gap + 2 * lr + 16 * u;
        const float hx = cx + w1 + 10 * u + w2 + 18 * u, hcy = hy;
        c.rrect(hx, hcy - hh * 0.5f, hw, hh, hh * 0.5f, kEdge);
        c.rrect(hx + u, hcy - hh * 0.5f + u, hw - 2 * u, hh - 2 * u, hh * 0.5f - u, rgba(6, 8, 11, 255));
        const std::uint32_t lamps[3] = {kRed, kAmber, kLeaf};
        for (int k = 0; k < 3; ++k) {
            const float lx = hx + 8 * u + lr + k * gap;
            const std::uint32_t col = lamps[k];
            c.circle(lx, hcy, lr + 3 * u, (col & 0x00FFFFFFu) | (50u << 24));
            c.circle(lx, hcy, lr, col);
            c.circle(lx - lr * 0.3f, hcy - lr * 0.35f, lr * 0.32f, rgba(255, 255, 255, 110));
        }
    }
    const float rw = c.text_w(right, 12.5f, 2.5f);
    c.text(cx + cw - rw, hy, right, 12.5f, kMuted, 2.5f);
    // three bands, each a little shorter, their right ends cut on the slant like a racing stripe
    const float sy = hy + 26 * u, bh = 4 * u;
    const std::uint32_t cols[3] = {kOrange, kAmber, kRed};
    for (int k = 0; k < 3; ++k) {
        const float w = cw * (1.0f - 0.07f * k), y = sy + k * bh;
        const float pts[4][2] = {{cx, y}, {cx + w, y}, {cx + w - bh * 1.5f, y + bh}, {cx, y + bh}};
        c.poly(pts, 4, cols[k]);
    }
    return sy + 3 * bh;
}
// the footer: a hairline, then a chip per button with its job; `status` right-aligned in amber
void footer(Canvas &c, const Frame &f, const std::vector<std::pair<std::string, std::string>> &chips, const std::string &status) {
    const float u = f.u, cx = f.px + f.pad, cw = f.pw - 2 * f.pad;
    const float fy = f.py + f.ph - 22 * u - 26 * u;
    c.rrect(cx, fy - 8 * u, cw, std::max(1.0f, u), 0, kEdgeSoft);
    const float cy = fy + 13 * u;
    float x = cx;
    for (const auto &chip : chips) {
        std::string keys = chip.first;
        std::size_t at = 0;
        while (at <= keys.size()) {  // "L R" is two buttons side by side
            const std::size_t sp = keys.find(' ', at);
            const std::string k = keys.substr(at, sp == std::string::npos ? std::string::npos : sp - at);
            x += c.button(x, cy, k) + 3 * u;
            if (sp == std::string::npos) break;
            at = sp + 1;
        }
        x += 4 * u;
        x += c.text(x, cy, chip.second, 14.5f, kFoot) + 20 * u;
    }
    if (!status.empty()) {
        const std::string s = c.fit(status, 14.5f, cx + cw - x - 10 * u);
        const float sw = c.text_w(s, 14.5f);
        c.text(cx + cw - sw, cy, s, 14.5f, kAmber);
    }
}
}  // namespace

void Menu::draw(int window_width, int window_height, const Values &values, Picture &out) {
    last_values_ = values;
    if (page_ == Page::keys) {
        draw_keys(window_width, window_height, values, out);
        return;
    }
    if (touch_ui_) {
        draw_touchboard(window_width, window_height, values, out);
        return;
    }
    if (values.menu_signboard) {  // the Signboard look is its own painter and geometry over the same pages and rows
        draw_signboard(window_width, window_height, values, out);
        return;
    }
    hits_.clear();
    float open_fade = 1;
    const Frame f = begin_panel(window_width, window_height, out, opened_at_, open_fade);
    Canvas c(out, f.u);
    c.fade = open_fade;
    const float u = f.u, cx = f.px + f.pad, cw = f.pw - 2 * f.pad;
    panel_body(c, f);
    const float stripe_bottom = header(c, f, tr("SETTINGS", "AJUSTES"));

    const int page = page_index();
    const std::vector<Entry> rows = page_rows(page, values);
    const std::vector<int> sel = selectable_rows(rows);
    if (!sel.empty()) selected_ = std::clamp(selected_, 0, static_cast<int>(sel.size()) - 1);
    const int focus_row = sel.empty() ? -1 : sel[selected_];

    // --- the tabs: L, the page plates left-packed, R. The active plate is orange with dark ink and the Wumpa on its edge.
    const float ty = stripe_bottom + 16 * u, tab_h = 32 * u, tcy = ty + tab_h * 0.5f;
    {
        float x = cx;
        x += c.button(x, tcy, "L") + 12 * u;
        for (int p = 0; p < kPageCount; ++p) {
            const bool on = p == page;
            const std::string name = upper(page_tab(p));
            const float tw = c.text_w(name, 14, 1.2f), w = tw + 32 * u + (on ? 12 * u : 0);
            c.rrect(x, ty, w, tab_h, 7 * u, on ? kOrange : kTabFace);
            c.text(x + 16 * u + (on ? 12 * u : 0), tcy, name, 14, on ? kInk : kTabText, 1.2f, on);
            if (on) c.wumpa(x + 4 * u, tcy, 30 * u);
            x += w + 8 * u;
        }
        x += 4 * u;
        c.button(x, tcy, "R");
    }

    // --- the body: two panes
    const float by = ty + tab_h + 16 * u;
    const float fy = f.py + f.ph - 22 * u - 26 * u;
    const float body_h = fy - 18 * u - by;
    const float rows_w = std::round(cw * 0.60f), gap = 14 * u, help_x = cx + rows_w + gap, help_w = cw - rows_w - gap;
    c.rrect(cx, by, rows_w, body_h, 11 * u, kRowsFace);
    c.rrect_line(cx, by, rows_w, body_h, 11 * u, std::max(1.0f, u), kEdgeSoft);
    c.rrect(help_x, by, help_w, body_h, 11 * u, kHelpFace);
    c.rrect_line(help_x, by, help_w, body_h, 11 * u, std::max(1.0f, u), kEdgeSoft);

    // --- the rows: lay out first (heights), then scroll so the focused row shows, then draw
    const float ix = 18 * u, iy = 14 * u, rx = cx + ix, rw = rows_w - 2 * ix, rh = 36 * u;
    const float inner_h = body_h - 2 * iy;
    std::vector<float> ys(rows.size()), hs(rows.size());
    std::vector<std::vector<std::string>> info_lines(rows.size());
    float y = 0;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].head) {
            if (i) y += 12 * u;
            ys[i] = y, hs[i] = 28 * u;
        } else if (kind_of(rows[i].cmd) == Kind::info) {
            info_lines[i] = c.wrap(entry_value(rows[i].cmd, values), 15, rw - 22 * u);
            ys[i] = y + 4 * u, hs[i] = 24 * u + 21 * u * static_cast<float>(info_lines[i].size()) + 6 * u;
            y += 4 * u;
        } else {
            ys[i] = y, hs[i] = rh;
        }
        y += hs[i];
    }
    const float content_h = y;
    if (content_h > inner_h && focus_row >= 0) {
        const float top = ys[focus_row], bottom = ys[focus_row] + hs[focus_row];
        // the head above the first row of a section scrolls in with it
        float want_top = top;
        if (focus_row > 0 && rows[focus_row - 1].head) want_top = ys[focus_row - 1];
        if (want_top < scroll_) scroll_ = static_cast<int>(want_top);
        if (bottom > scroll_ + inner_h) scroll_ = static_cast<int>(bottom - inner_h);
        scroll_ = std::clamp(scroll_, 0, static_cast<int>(content_h - inner_h));
    } else {
        scroll_ = 0;
    }
    // motion: the band glides to its row; a new page's rows fade in from a little to the right
    const double t = now_seconds();
    const double dt = std::clamp(t - drawn_at_, 0.0, 0.1);
    drawn_at_ = t;
    if (focus_row >= 0) {
        band_target_ = ys[focus_row];
        if (band_y_ < 0 || band_page_ != page) band_y_ = band_target_;
        else band_y_ += (band_target_ - band_y_) * (1.0 - std::exp(-dt / 0.035));
        if (std::fabs(band_y_ - band_target_) < 0.5) band_y_ = band_target_;
    }
    band_page_ = page;
    const float pe = ease_out(static_cast<float>((t - page_at_) / 0.16));
    const float row_dx = (1.0f - pe) * 14 * u;
    const float top_y = by + iy - static_cast<float>(scroll_);
    c.clip(cx + 1, by + 1, rows_w - 2, body_h - 2);
    c.fade = open_fade * (0.2f + 0.8f * pe);
    if (focus_row >= 0) {
        const float bandy = top_y + static_cast<float>(band_y_);
        c.rrect(cx + 10 * u + 2 * u, bandy + 2 * u, rows_w - 20 * u, rh, 8 * u, kSelShadow);
        c.rrect(cx + 10 * u, bandy, rows_w - 20 * u, rh, 8 * u, kSelBand);
    }
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const Entry &e = rows[i];
        const float ry = top_y + ys[i], rcy = ry + hs[i] * 0.5f;
        if (ry + hs[i] < by || ry > by + body_h) continue;
        if (e.head) {
            const std::string head = upper(spanish() ? e.head_es : e.head);
            c.text(rx + row_dx, ry + 10 * u, head, 12, kOrange, 2.0f, true);
            const float ly = ry + 22 * u;
            c.rrect(rx + row_dx, ly, rw, std::max(1.0f, 1.5f * u), 0, kRule);
            c.rrect(rx + row_dx, ly, 56 * u, std::max(1.0f, 1.5f * u), 0, kOrange);
            continue;
        }
        const Kind kind = kind_of(e.cmd);
        if (kind == Kind::info) {
            // a read-out, not a row: no highlight; a quiet caption over the value, set off by a hairline
            c.rrect(rx + 2 * u + row_dx, ry + 3 * u, 2 * u, hs[i] - 6 * u, u, kEdge);
            c.text(rx + 14 * u + row_dx, ry + 12 * u, upper(entry_label(e.cmd, values, armed(e.cmd))), 11.5f, kMuted, 1.5f);
            float ly = ry + 34 * u;
            for (const std::string &line : info_lines[i]) {
                c.text(rx + 14 * u + row_dx, ly, line, 15, kHelpBody);
                ly += 21 * u;
            }
            continue;
        }
        const bool focused = static_cast<int>(i) == focus_row;
        const int sel_index = static_cast<int>(std::find(sel.begin(), sel.end(), static_cast<int>(i)) - sel.begin());
        hits_.push_back(Hit{out.x + static_cast<int>(cx), out.y + static_cast<int>(ry), static_cast<int>(rows_w), static_cast<int>(rh), sel_index});
        const bool asked = this->armed(e.cmd) || (is_progress_cheat(e.cmd) && cheat_armed_ == e.cmd);
        const std::string label = entry_label(e.cmd, values, armed(e.cmd));
        const float lx = rx + 14 * u + (focused ? 8 * u : 0) + row_dx;
        // the right side first, so the label knows how much room it has
        float right = rx + rw - 4 * u + row_dx;
        if (kind == Kind::toggle) {
            const bool on = toggle_on(e.cmd, values);
            const float tw = 42 * u, th = 24 * u, tx = right - tw;
            c.rrect(tx, rcy - th * 0.5f, tw, th, th * 0.5f, on ? kGreen : kTrackOff);
            c.circle(on ? tx + tw - th * 0.5f : tx + th * 0.5f, rcy, th * 0.5f - 3 * u, on ? kWhite : kMuted);
            const std::string word = on ? tr("ON", "SÍ") : tr("OFF", "NO");
            const float ww = c.text_w(word, 13, 1.0f);
            c.text(tx - 10 * u - ww, rcy, word, 13, on ? kGreen : kOffWord, 1.0f, true);
            right = tx - 10 * u - ww - 12 * u;
        } else if (kind == Kind::choice || (e.cmd == Command::update_check && !values.update_text.empty())) {
            const std::string value = c.fit(entry_value(e.cmd, values), 15, rw * 0.5f);
            const float vw = c.text_w(value, 15), chw = vw + 26 * u, chh = 26 * u;
            const float chx = right - chw - (kind == Kind::choice ? 16 * u : 0);
            c.rrect(chx, rcy - chh * 0.5f, chw, chh, 7 * u, kChipFace);
            c.rrect_line(chx, rcy - chh * 0.5f, chw, chh, 7 * u, std::max(1.0f, u), focused ? kOrangeDeep : kChipEdge);
            c.text(chx + 13 * u, rcy, value, 15, kAmber);
            if (focused && kind == Kind::choice) {
                c.tri_left(chx - 14 * u, rcy, 5 * u, kOrange);
                c.tri_right(chx + chw + 8 * u, rcy, 5 * u, kOrange);
            }
            right = chx - (focused && kind == Kind::choice ? 18 * u : 10 * u);
        } else if (kind == Kind::action) {
            if (focused) right -= c.button(right - 22 * u, rcy, "A") + 8 * u;
            else c.tri_right(right - 8 * u, rcy, 4 * u, kEdge), right -= 18 * u;
        }
        if (!kConsole && !kAndroid && e.key && *e.key) {  // the desktop key, as a small keycap (not on Switch, not on Android)
            const float kw = c.text_w(e.key, 11.5f, 0.5f) + 12 * u, kh = 18 * u;
            c.rrect_line(right - kw, rcy - kh * 0.5f, kw, kh, 4 * u, std::max(1.0f, u), kEdge);
            c.text(right - kw + 6 * u, rcy, e.key, 11.5f, kMuted, 0.5f);
            right -= kw + 10 * u;
        }
        const bool badge = has_restart_badge(e.cmd, values);
        const std::string tag = tr("RESTART", "REINICIO");
        const float tagw = badge ? c.text_w(tag, 10.5f, 1.0f) + 14 * u : 0;
        const std::string shown = c.fit(label, 17, right - lx - (badge ? tagw + 10 * u : 0));
        const float lw = c.text(lx, rcy, shown, 17, asked ? kAmber : focused ? kTitle : kText);
        if (badge) {
            const float bx = lx + lw + 10 * u, bh = 18 * u;
            c.rrect_line(bx, rcy - bh * 0.5f, tagw, bh, bh * 0.5f, std::max(1.0f, u), rgba(255, 190, 80, 150));
            c.text(bx + 7 * u, rcy, tag, 10.5f, kAmber, 1.0f);
        }
    }
    // a page taller than its pane: a thin bar at the right edge says where you are
    if (content_h > inner_h) {
        const float track_h = body_h - 24 * u, bar_h = std::max(24 * u, track_h * inner_h / content_h);
        const float bar_y = by + 12 * u + (track_h - bar_h) * static_cast<float>(scroll_) / (content_h - inner_h);
        c.rrect(cx + rows_w - 7 * u, bar_y, 3 * u, bar_h, 1.5f * u, kEdge);
    }
    c.reset_clip();
    // the Wumpa rides the band's left end, over the pane's edge (outside the clip), while its row is in view
    if (focus_row >= 0) {
        const float my = top_y + static_cast<float>(band_y_) + rh * 0.5f;
        if (my > by + 8 * u && my < by + body_h - 8 * u) c.wumpa(cx + 3 * u, my, 30 * u);
    }
    c.fade = open_fade;

    // --- the help pane: HELP, the focused row's name, its words, its consequences; the page's intro at the foot
    {
        const float hx = help_x + 18 * u, hw = help_w - 36 * u;
        float hy = by + 18 * u;
        const std::string plate = upper(tr("Help", "Ayuda"));
        const float pw2 = c.text_w(plate, 11.5f, 2.0f) + 20 * u;
        c.rrect(hx, hy, pw2, 22 * u, 6 * u, kAmber);
        c.text(hx + 10 * u, hy + 11 * u, plate, 11.5f, kInk, 2.0f, true);
        hy += 22 * u + 22 * u;
        c.clip(help_x + 1, by + 1, help_w - 2, body_h - 2);
        if (focus_row >= 0) {
            const Command cmd = rows[focus_row].cmd;
            for (const std::string &line : c.wrap(entry_label(cmd, values, armed(cmd)), 19, hw)) {
                c.text(hx, hy, line, 19, kHelpName, 0, true);
                hy += 27 * u;
            }
            hy += 4 * u;
            const std::string help = cmd == Command::update_check && !values.update_help.empty() ? values.update_help : help_text(cmd);
            for (const std::string &line : c.wrap(help, 15, hw)) {
                c.text(hx, hy, line, 15, kHelpBody);
                hy += 22 * u;
            }
            const auto extra = [&](const std::string &s, std::uint32_t col) {
                hy += 8 * u;
                for (const std::string &line : c.wrap(s, 14.5f, hw)) {
                    c.text(hx, hy, line, 14.5f, col);
                    hy += 21 * u;
                }
            };
            const bool asked = this->armed(cmd) || (is_progress_cheat(cmd) && cheat_armed_ == cmd);
            if (asked) extra(tr("Press A again to confirm. Any other button cancels.", "Pulsa A otra vez para confirmar. Cualquier otro botón cancela."), kAmber);
            if (has_restart_badge(cmd, values)) extra(tr("Takes effect when the game restarts.", "Se aplica al reiniciar el juego."), kAmber);
            if (cmd == Command::gpu_clock && !values.gpu_mhz_now.empty())
                extra(std::string(tr("Running now: ", "Ahora: ")) + values.gpu_mhz_now + " MHz", kMuted);
        }
        // the page's intro, fixed to the pane's foot
        const std::vector<std::string> intro = c.wrap(page_intro(page), 14, hw);
        const float block = 14 * u + 20 * u * static_cast<float>(intro.size()) + 22 * u;
        float iy = by + body_h - 18 * u - block;
        if (iy > hy + 6 * u) {
            c.rrect(hx, iy, hw, std::max(1.0f, u), 0, kEdgeSoft);
            iy += 18 * u;
            c.text(hx, iy, upper(page_tab(page)), 11.5f, kOrange, 2.0f, true);
            iy += 22 * u;
            for (const std::string &line : intro) {
                c.text(hx, iy, line, 14, kMuted);
                iy += 20 * u;
            }
        }
        c.reset_clip();
    }

    // --- the footer
    {
        const bool confirm = quit_armed_ || cheat_armed_ != Command::none;
        footer(c, f,
               {{"A", confirm ? tr("Confirm", "Confirmar") : tr("Select", "Elegir")},
                {"B", tr("Back", "Volver")},
                {"L R", tr("Page", "Página")},
                {"DPAD", tr("Move and adjust", "Mover y ajustar")},
                {"+", tr("Close", "Cerrar")}},
               values.status);
    }
    if (modal_.open) draw_modal(out, u, f.px, f.py, f.pw, f.ph);
}

void Menu::draw_modal(Picture &out, float u, float px, float py, float pw, float ph) {
    Canvas c(out, u);
    c.rrect(px, py, pw, ph, 16 * u, kDim);  // the menu behind steps back
    const float mw = std::round(pw * 0.56f), pad = 26 * u;
    const std::vector<std::string> lines = c.wrap(modal_.body, 15, mw - 2 * pad);
    const float mh = 10 * u + 26 * u + 28 * u + 12 * u + 22 * u * static_cast<float>(lines.size()) + 24 * u + 36 * u + 24 * u;
    const float mx = px + (pw - mw) * 0.5f, my = py + (ph - mh) * 0.5f;
    modal_.rx = out.x + static_cast<int>(mx), modal_.ry = out.y + static_cast<int>(my);
    modal_.rw = static_cast<int>(mw), modal_.rh = static_cast<int>(mh);
    c.shadow(mx, my, mw, mh, 12 * u, 12 * u);
    c.rrect(mx, my, mw, mh, 12 * u, rgba(22, 28, 35, 252));
    c.rrect_line(mx, my, mw, mh, 12 * u, std::max(1.0f, u), rgba(255, 190, 80, 120));
    // the caution stripe across the top: amber and dark bars on the slant, clipped to the card's rounded top
    c.clip(mx + 6 * u, my + 6 * u, mw - 12 * u, 10 * u);
    for (float x = mx - 20 * u; x < mx + mw; x += 20 * u) {
        const float pts[4][2] = {{x, my + 16 * u}, {x + 10 * u, my + 6 * u}, {x + 20 * u, my + 6 * u}, {x + 10 * u, my + 16 * u}};
        c.poly(pts, 4, kAmber);
    }
    c.reset_clip();
    float y = my + 16 * u + 30 * u;
    const float tw = c.text_w(modal_.title, 21, 0.5f);
    c.text(mx + (mw - tw) * 0.5f, y, modal_.title, 21, kTitle, 0.5f, true);
    y += 30 * u;
    for (const std::string &line : lines) {
        c.text(mx + pad, y, line, 15, kHelpBody);
        y += 22 * u;
    }
    y += 16 * u;
    // two buttons, centred as a pair. A label that starts with "A " or "B " gets that button drawn instead of the letter.
    const auto parts = [](const std::string &label, std::string &glyph, std::string &text) {
        glyph.clear(), text = label;
        if (label.size() > 2 && (label[0] == 'A' || label[0] == 'B') && label[1] == ' ') glyph = label.substr(0, 1), text = label.substr(2);
    };
    std::string g0, t0, g1, t1;
    parts(modal_.confirm_label, g0, t0);
    parts(modal_.cancel_label, g1, t1);
    const float bh = 36 * u;
    const auto bw = [&](const std::string &g, const std::string &t) { return c.text_w(t, 14.5f, 1.0f) + 32 * u + (g.empty() ? 0 : 30 * u); };
    const float w0 = bw(g0, t0), w1 = bw(g1, t1), bgap = 14 * u;
    float bx = mx + (mw - w0 - bgap - w1) * 0.5f;
    const auto button = [&](float w, const std::string &g, const std::string &t, bool focused) {
        c.rrect(bx, y, w, bh, bh * 0.5f, focused ? kOrange : kTabFace);
        if (!focused) c.rrect_line(bx, y, w, bh, bh * 0.5f, std::max(1.0f, u), kEdge);
        float x = bx + 16 * u;
        if (!g.empty()) x += c.button(x, y + bh * 0.5f, g) + 8 * u;
        c.text(x, y + bh * 0.5f, t, 14.5f, focused ? kInk : kText, 1.0f, true);
        bx += w + bgap;
    };
    button(w0, g0, t0, modal_.focus == 0);
    button(w1, g1, t1, modal_.focus == 1);
}

// The Signboard look (PS2_MENU_STYLE=cartoon): the same pages and rows as the standard panel, painted as the wooden sign of
// the sb namespace. Brought over from the Signboard menu (Dec 15) onto this menu: the page tables, labels, values and help
// are this menu's own, so both looks always offer the same rows.
void Menu::draw_signboard(int window_width, int window_height, const Values &values, Picture &out) {
    using namespace sb;
    hits_.clear();
    const int page = page_index();
    const std::vector<Entry> rows = page_rows(page, values);
    const std::vector<int> sel = selectable_rows(rows);
    if (!sel.empty()) selected_ = std::clamp(selected_, 0, static_cast<int>(sel.size()) - 1);
    const int sel_row = sel.empty() ? -1 : sel[selected_];
    int s = std::clamp(std::min(window_height * 17 / 20 / 305, window_width * 23 / 25 / 568), 1, 6);
    static Static st;
    if (st.s != s) build_static(st, s);
    out.width = st.w;
    out.height = st.h;
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(0, (window_height - out.height) / 2);
    out.rgba = st.board;
    Pen pen{{out.rgba.data(), out.width, out.height}, s / 2.0, (kMargin - kBX0) * s / 2.0, (kMargin - kBY0) * s / 2.0};
    // Tabs hang from the rail on two ropes; the open page's tab hangs lower, gold, with a shadow. Each tab is painted level,
    // turned and kept (two versions per tab: open and not; the language is part of the key, since the names change with it).
    {
        double x = kBX0 + 28;
        for (int p = 0; p < kPageCount; ++p) {
            const std::string label = page_tab(p);
            const bool active = p == page;
            const double w = text_w(label, 2) + 46, h = 30, top = kRailY + (active ? 16 : 6);
            const Layer &tab = st.pieces.get("tab" + std::to_string(p) + (active ? "a" : "i") + (spanish() ? "es" : ""), [&] {
                Layer L;
                Pen lp = layer_pen(pen, L, x - 10, kRailY - 10, x + w + 16, kRailY + h + 30);
                for (const double rx : {x + 12, x + w - 12}) {
                    lp.line(rx, kRailY, rx, top + 4, 4, sb::kInk);
                    lp.line(rx, kRailY, rx, top + 4, 2, kRope);
                }
                std::uint32_t tcol, nfill, ncol;
                if (active) {
                    lp.rrect(x + 3, top + 5, x + w + 3, top + h + 5, 7, rgba(20, 8, 4, 170));
                    lp.rrect(x, top, x + w, top + h, 7, sb::kInk);
                    lp.rrect(x + 3, top + 3, x + w - 3, top + h - 3, 5, kGoldB);
                    lp.rrect(x + 3, top + 3, x + w - 3, top + h / 2, 5, kGoldT);
                    tcol = sb::kInk; nfill = sb::kInk; ncol = kGoldT;
                } else {
                    lp.rrect(x, top, x + w, top + h, 7, sb::kInk);
                    lp.rrect(x + 3, top + 3, x + w - 3, top + h - 3, 5, rgba(126, 44, 28, 255));
                    lp.line(x + 8, top + 11, x + w - 8, top + 11, 2, rgba(160, 76, 40, 255));
                    tcol = kCream; nfill = kGoldB; ncol = sb::kInk;
                }
                const double cx = x + 17, cy = top + h / 2;
                lp.ellipse(cx - 10, cy - 10, cx + 10, cy + 10, sb::kInk);
                lp.ellipse(cx - 8, cy - 8, cx + 8, cy + 8, nfill);
                lp.text(cx - 5 + 1, cy - 7, std::to_string(p + 1), ncol);
                lp.text(x + 32, cy - 7, label, tcol, !active);
                return turned_layer(L, kTabTilt[p], pen.X(x + w / 2), pen.Y(kRailY));
            });
            blit_layer(pen.S, tab, 0, 0);
            x += w + 12;
        }
    }
    // Rows in the recess, from its top: 14 font px a row and half a row of air before every head but the first (the
    // Signboard geometry, in board px twice that).
    const double base = kBY + 4;
    const auto row_at = [&](int r) {  // where row r is on a page that never ends
        int off = 6 + r * 14;
        for (int h = 1; h <= r; ++h)
            if (rows[static_cast<std::size_t>(h)].head) off += 7;
        return base + 2 * off;
    };
    // A page taller than the recess starts at a later row: the first one from which the highlighted row and the one after it both
    // fit. The rows outside the recess are not painted and cannot be tapped; an arrow says that there are more.
    const int row_count = static_cast<int>(rows.size());
    const double row_floor = kBY + kBH - 28;  // the lowest a row's top may be
    int first_row = 0;
    if (row_count > 0 && row_at(row_count - 1) > row_floor)
        while (first_row < sel_row && row_at(std::min(sel_row + 1, row_count - 1)) - (row_at(first_row) - row_at(0)) > row_floor) ++first_row;
    const double scrolled = row_at(first_row) - row_at(0);
    const auto row_y = [&](int r) { return row_at(r) - scrolled; };
    if (sel_row >= 0) {
        const double y = row_y(sel_row);
        blit_layer(pen.S, st.pieces.get("swoosh" + std::to_string(static_cast<int>(y)), [&] {
            Layer L;
            Pen lp = layer_pen(pen, L, kRX, y - 8, kRX + kRW, y + 34);
            swoosh(lp, kRX + 12, y - 4, kRX + kRW - 16, y + 26);
            return L;
        }), 0, 0);
    }
    for (int r = 0; r < static_cast<int>(rows.size()); ++r) {
        const Entry &e = rows[static_cast<std::size_t>(r)];
        const double y = row_y(r);
        if (r < first_row || y > row_floor) continue;
        if (e.head) {
            bubble(pen, kRX + 18, y - 2, sign_caps(spanish() && e.head_es ? e.head_es : e.head), 3, kGoldT, kGoldB);
            continue;
        }
        const Command cmd = e.cmd;
        const bool lit = r == sel_row;
        if (selectable(e)) {  // the mouse: one rectangle per highlightable line, in window pixels
            const auto it = std::find(sel.begin(), sel.end(), r);
            hits_.push_back({out.x + static_cast<int>(std::lround(pen.X(kRX + 12))), out.y + static_cast<int>(std::lround(pen.Y(y - 3))),
                             static_cast<int>(std::lround(pen.L(kRW - 28))), static_cast<int>(std::lround(pen.L(28))),
                             static_cast<int>(it - sel.begin())});
        }
        if (lit) {
            if (const std::uint32_t *icon = wumpa_icon()) wumpa_icon_at(pen, kRX + 32, y + 11, 22, icon);
            else fruit(pen, kRX + 32, y + 11, 9);
        }
        // the session line is read-only: its own text (renderer, scale, version) is the label, cut to the recess
        std::string label = cmd == Command::session ? entry_value(Command::session, values) : entry_label(cmd, values, armed(cmd));
        if (cmd == Command::session) {
            const std::vector<unsigned> ls = letters(label);
            if (ls.size() > 48) {
                std::string cut;
                for (std::size_t k = 0; k < 45; ++k) {
                    const unsigned c = ls[k];
                    if (c < 0x80) cut += static_cast<char>(c);
                    else if (c < 0x800) { cut += static_cast<char>(0xC0 | (c >> 6)); cut += static_cast<char>(0x80 | (c & 0x3F)); }
                    else { cut += static_cast<char>(0xE0 | (c >> 12)); cut += static_cast<char>(0x80 | ((c >> 6) & 0x3F)); cut += static_cast<char>(0x80 | (c & 0x3F)); }
                }
                label = cut + "...";
            }
        }
        pen.text(kRX + 58, y + 4, label, lit ? sb::kInk : (cmd == Command::session ? kDimCream : kCream), !lit);
        double right = kRX + kRW - 30;
        const std::string key = kConsole || kAndroid || !e.key ? "" : e.key;
        if (!key.empty()) {  // a hotkey hint (desktop only): small, at the far right
            pen.text(right - text_w(key, 2), y + 4, key, lit ? sb::kInk : kDimCream, !lit);
            right -= text_w(key, 2) + 10;
        }
        double stamp_right = right;
        // the value pill: a toggle shows on/off, a choice its value, both with the ink triangles that say left and right
        // change it; a plain readout (the update state) gets the pill without them. The session line is read on the note.
        const Kind kind = kind_of(cmd);
        std::string shown;
        if (kind == Kind::toggle) shown = toggle_on(cmd, values) ? tr("on", "sí") : tr("off", "no");
        else if (kind != Kind::info) shown = entry_value(cmd, values);
        const bool arrows = (kind == Kind::toggle || kind == Kind::choice) && !shown.empty();
        if (!shown.empty()) {
            const double vx1 = right, vx0 = vx1 - (text_w(shown, 2) + (arrows ? 52 : 28));
            const std::string pkey = "pill" + std::to_string(static_cast<int>(vx0 * 2)) + "|" + std::to_string(static_cast<int>(y)) + (lit ? "L" : "") +
                                     (arrows ? "A" : "") + shown;
            blit_layer(pen.S, st.pieces.get(pkey, [&] {
                Layer L;
                Pen lp = layer_pen(pen, L, vx0 - 2, y - 3, vx1 + 2, y + 25);
                pill(lp, vx0, y - 1, vx1, y + 23, lit ? rgba(255, 248, 220, 255) : kGoldT, lit ? rgba(250, 214, 140, 255) : kGoldB);
                if (arrows) {
                    tri(lp, vx0 + 15, y + 11, 5, true);
                    tri(lp, vx1 - 15, y + 11, 5, false);
                }
                lp.text(vx0 + (arrows ? 26 : 14), y + 4, shown, sb::kInk);
                return L;
            }), 0, 0);
            stamp_right = vx0 - 12;
        }
        if (has_restart_badge(cmd, values)) {  // a red RESTART stamp, knocked on at a slight angle
            const double sw = text_w("RESTART", 2) + 18, sx1 = stamp_right, sx0 = sx1 - sw;
            blit_layer(pen.S, st.pieces.get("stamp" + std::to_string(static_cast<int>(sx0 * 2)) + "|" + std::to_string(static_cast<int>(y)), [&] {
                Layer L;
                Pen lp = layer_pen(pen, L, sx0 - 2, y - 3, sx1 + 2, y + 25);
                lp.rrect(sx0, y - 1, sx1, y + 23, 5, sb::kInk);
                lp.rrect(sx0 + 3, y + 2, sx1 - 3, y + 20, 3, sb::kRed);
                lp.text(sx0 + 9, y + 4, "RESTART", rgba(255, 236, 220, 255));
                return turned_layer(L, 3, pen.X((sx0 + sx1) / 2), pen.Y(y + 11));
            }), 0, 0);
        }
    }
    const auto more = [&](double y, bool up) {  // three short bars, narrowing the way the hidden rows are
        for (int i = 0; i < 3; ++i) {
            const double w = 4 + 4 * (up ? i : 2 - i);
            pen.rrect(kRX + kRW / 2 - w, y + i * 4, kRX + kRW / 2 + w, y + i * 4 + 3, 1, kGoldT);
        }
    };
    if (first_row > 0) more(kBY + 1, true);
    if (row_count > 0 && row_y(row_count - 1) > row_floor) more(kBY + kBH - 14, false);
    // Help on the pinned parchment (laid on turned with the board): written through a pen with the same turn.
    {
        Pen hp = pen;
        hp.turn(-1.0, st.parch_cx, st.parch_cy);
        const double hx0 = kRX + kRW + 22, hx1 = kBX1 - 22, tx = hx0 + 22;
        const int chars = static_cast<int>((hx1 - hx0 - 44) / 12);
        const Command sel_cmd = sel_row >= 0 ? rows[static_cast<std::size_t>(sel_row)].cmd : Command::session;
        std::string heading, body;
        if (sel_cmd == Command::session) {
            heading = sign_caps(tr("THIS BUILD", "ESTA VERSIÓN"));
            body = entry_value(Command::session, values);
        } else {
            heading = sign_caps(entry_label(sel_cmd, values, armed(sel_cmd)));
            body = sel_cmd == Command::update_check && !values.update_help.empty() ? values.update_help : help_text(sel_cmd);
        }
        double y = kBY + 30;
        {
            const double head_px = std::min(3.0, (hx1 - hx0 - 44) / std::max(1, width_of(heading) * 6));  // a long heading shrinks to fit
            const Layer &word = bubble_word(heading, pen.L(head_px), rgba(230, 90, 40, 255), kRedD, rgba(70, 28, 12, 255));
            const int ox = static_cast<int>(std::lround(pen.X(tx))) + word.x, oy = static_cast<int>(std::lround(pen.Y(y))) + word.y;
            raster::over_rotated(pen.S, word.px, word.w, word.h, ox, oy, -1.0, st.parch_cx, st.parch_cy);
        }
        y += 40;
        // The answer to the last change ("Coins set to 9,999,999") takes the page intro's place under the page name for its few
        // seconds: the footer has room for about 20 letters after its buttons, and Switch has no window title to carry it.
        const bool note = !values.status.empty();
        const std::vector<std::string> intro = wrap(note ? values.status : std::string(page_intro(page)), chars);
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
            hp.text(tx, y, line, note ? rgba(196, 70, 20, 255) : rgba(130, 90, 50, 255));  // an answer in the warn line's red
            y += 22;
        }
    }
    double fx = kBX0 + 28;
    {
        static const char *const kTokens[][2] = {{"A", "SELECT"}, {"B", "BACK"}, {"L R", "PAGES"}, {"+", "CLOSE"}, {"D-PAD", "MOVE"}, {"< >", "ADJUST"}};
        for (const auto &t : kTokens) fx += std::max(28.0, text_w(t[0], 2) + 16) + text_w(t[1], 2) + 30;
    }
    const double fy = kBY1 - 50;
    if (quit_armed_ || cheat_armed_ != Command::none) {  // the confirm token joins the footer while a quit or a progress cheat is armed
        const double bw = 28;
        pen.rrect(fx, fy, fx + bw, fy + 28, 14, sb::kInk);
        pen.rrect(fx + 3, fy + 3, fx + bw - 3, fy + 25, 11, sb::kRed);
        pen.text(fx + 9, fy + 7, "A", kCream);
        pen.text(fx + bw + 8, fy + 7, "CONFIRM", kCream, true);
    }  // the answer to the last change shows in the parchment's page note (above), where it has room
    if (modal_.open) draw_modal(out, static_cast<float>(s) / 2.0f, 0.0f, 0.0f, static_cast<float>(out.width), static_cast<float>(out.height));
}

// --- the touch board (Android) ---

void Menu::draw_touchboard(int window_width, int window_height, const Values &values, Picture &out) {
    using touchboard::Row;
    const int page = page_index();
    const std::vector<Entry> rows = page_rows(page, values);
    const std::vector<int> sel = selectable_rows(rows);
    if (!sel.empty()) selected_ = std::clamp(selected_, 0, static_cast<int>(sel.size()) - 1);
    const int sel_row = sel.empty() ? -1 : sel[static_cast<std::size_t>(selected_)];
    touchboard::Model m;
    for (int p = 0; p < kPageCount; ++p) m.tabs.push_back(page_tab(p));
    m.tab = page;
    m.selected = sel_row;
    for (int r = 0, at = 0; r < static_cast<int>(rows.size()); ++r) {
        const Entry &e = rows[static_cast<std::size_t>(r)];
        Row row;
        if (e.head) {
            row.kind = Row::Head;
            row.label = spanish() && e.head_es ? e.head_es : e.head;
        } else {
            const Kind kind = kind_of(e.cmd);
            row.label = e.cmd == Command::session ? entry_value(e.cmd, values) : entry_label(e.cmd, values, armed(e.cmd));
            if (kind == Kind::info) row.kind = Row::Info;
            else if (kind == Kind::toggle) row.value = toggle_on(e.cmd, values) ? tr("On", "Sí") : tr("Off", "No");
            else if (kind == Kind::choice) row.value = entry_value(e.cmd, values);
            else row.kind = Row::Action;
            row.locked = (e.cmd == Command::scale && values.scale_locked) || (e.cmd == Command::sharp_2d && values.sharp_locked);
            if (selectable(e)) row.entry = at++;
        }
        m.rows.push_back(std::move(row));
    }
    if (finger_.on == Finger::On::row && !finger_.dragging && finger_.index < static_cast<int>(sel.size())) m.pressed = sel[static_cast<std::size_t>(finger_.index)];
    if (sel_row >= 0) {
        const Command c = rows[static_cast<std::size_t>(sel_row)].cmd;
        m.help_title = upper(entry_label(c, values, false));
        m.help = c == Command::update_check && !values.update_help.empty() ? values.update_help : help_text(c);
        if (armed(c) || (cheat_armed_ != Command::none && cheat_armed_ == c)) m.warn = tr("Tap it again to go ahead.", "Tócalo otra vez para seguir.");
        else if (has_restart_badge(c, values)) m.warn = tr("Takes effect when the game restarts.", "Se aplica al reiniciar.");
    }
    if (!values.status.empty()) {  // the answer to the last change, for its few seconds
        m.help = values.status;
        m.warn.clear();
    }
    if (dropdown_.open) {
        m.picker.options = dropdown_.options;
        m.picker.title = entry_label(dropdown_.cmd, values, false);
        m.picker.index = dropdown_.index;
        m.picker.current = option_index(dropdown_.cmd, values);
    }
    if (modal_.open) {
        const auto plain = [](const std::string &label) { return label.size() > 2 && label[1] == ' ' ? label.substr(2) : label; };  // "A I UNDERSTAND": no A here
        m.question = {true, modal_.title, modal_.body, plain(modal_.confirm_label), plain(modal_.cancel_label), modal_.focus};
    }
    // where the list stands: run on after a flick, held inside its ends, and with the highlighted row in sight after a controller's move
    const double now = now_seconds(), room = touchboard::view_height(window_width, window_height);
    const double end = std::max(0.0, touchboard::rows_height(m.rows) - room);
    if (finger_.speed != 0) {
        const double dt = std::min(0.05, now - finger_.ran_at);
        finger_.ran_at = now;
        list_at_ += finger_.speed * dt;
        finger_.speed *= std::exp(-3.2 * dt);
        if (std::fabs(finger_.speed) < 25 || list_at_ <= 0 || list_at_ >= end) finger_.speed = 0;
    }
    if (show_selected_ && sel_row >= 0) {
        const auto [top, bottom] = touchboard::row_span(m.rows, sel_row);
        if (top < list_at_) list_at_ = top;
        if (bottom > list_at_ + room) list_at_ = bottom - room;
    }
    show_selected_ = false;
    list_at_ = std::clamp(list_at_, 0.0, end);
    m.scroll = list_at_;

    const touchboard::Hits hits = touchboard::paint(out.rgba, window_width, window_height, m);
    out.x = touchboard::first_column(window_width, window_height);
    out.y = 0;
    out.width = window_width - out.x;
    out.height = window_height;
    unit_ = window_height / 720.0;
    areas_.clear();
    const auto add = [&](Finger::On on, const touchboard::Box &b, int index = 0) {
        if (b.x1 > b.x0 && b.y1 > b.y0) areas_.push_back({on, index, static_cast<float>(b.x0), static_cast<float>(b.y0), static_cast<float>(b.x1), static_cast<float>(b.y1)});
    };
    // the first one that holds the finger wins, so what lies on top comes first
    if (m.question.open) {
        add(Finger::On::yes, hits.yes);
        add(Finger::On::no, hits.no);
    } else if (!m.picker.options.empty()) {
        for (int i = 0; i < static_cast<int>(hits.options.size()); ++i) add(Finger::On::option, hits.options[static_cast<std::size_t>(i)], i);
        add(Finger::On::board, hits.panel);
    } else {
        add(Finger::On::close, hits.close);
        for (int i = 0; i < static_cast<int>(hits.tabs.size()); ++i) add(Finger::On::tab, hits.tabs[static_cast<std::size_t>(i)], i);
        for (const auto &r : hits.rows) {
            if (r.entry < 0) continue;
            add(Finger::On::less, r.less, r.entry);
            add(Finger::On::more, r.more, r.entry);
            add(Finger::On::row, r.row, r.entry);
        }
        add(Finger::On::list, hits.list);
        add(Finger::On::board, hits.board);
    }
}

Menu::TouchAct Menu::touch(TouchPhase phase, float x, float y, double seconds) {
    using On = Finger::On;
    TouchAct act;
    if (!open_ || areas_.empty()) return act;
    const auto under = [&](float px, float py) {
        for (const Area &a : areas_)
            if (px >= a.x0 && px < a.x1 && py >= a.y0 && py < a.y1) return std::pair<On, int>{a.on, a.index};
        return std::pair<On, int>{On::outside, 0};
    };
    const auto in_list = [](On on) { return on == On::row || on == On::less || on == On::more || on == On::list; };
    act.repaint = true;
    if (phase == TouchPhase::down) {
        const bool was_running = finger_.speed != 0;
        finger_ = {};
        const auto [on, index] = under(x, y);
        finger_.down = true;
        finger_.spent = was_running;  // a finger that stops a running list chooses nothing
        finger_.on = on;
        finger_.index = index;
        finger_.x0 = x, finger_.y0 = y;
        finger_.last_y = y, finger_.last_t = seconds;
        finger_.list0 = list_at_;
        // (a press on an arrow is drawn on its row)
        if (on == On::less || on == On::more) finger_.side = on == On::less ? -1 : 1, finger_.on = On::row;
        return act;
    }
    if (!finger_.down) return {};
    if (phase == TouchPhase::cancel) {
        finger_ = {};
        return act;
    }
    if (phase == TouchPhase::move) {
        const double slop = 12 * unit_;
        if (!finger_.dragging && std::hypot(x - finger_.x0, y - finger_.y0) > slop) {
            if (in_list(finger_.on)) {  // the list goes with the finger from where it is now, without a jump
                finger_.dragging = true;
                finger_.y0 = y;
            }
        }
        if (!finger_.dragging) return {};
        list_at_ = finger_.list0 - (y - finger_.y0) / unit_;  // (held inside its ends when it is drawn)
        const double dt = seconds - finger_.last_t;
        if (dt > 0.002) {
            const double v = -(y - finger_.last_y) / unit_ / dt;
            finger_.drag_speed = finger_.drag_speed * 0.4 + v * 0.6;
            finger_.last_y = y, finger_.last_t = seconds;
        }
        return act;
    }
    // up
    const Finger was = finger_;
    finger_ = {};
    if (was.dragging) {
        if (seconds - was.last_t < 0.08 && std::fabs(was.drag_speed) > 120) {  // still moving as it left: a flick
            finger_.speed = std::clamp(was.drag_speed, -4500.0, 4500.0);
            finger_.ran_at = now_seconds();
        }
        return act;
    }
    if (was.spent) return act;
    const auto [on, index] = under(x, y);
    const bool same_row = was.on == On::row && (on == On::row || on == On::less || on == On::more) && index == was.index;
    if (!same_row && (on != was.on || index != was.index)) return act;  // it slid off what it pressed
    switch (was.on) {
    case On::outside:
        if (dropdown_.open) dropdown_.open = false;
        else if (!modal_.open) act.close = true;
        return act;
    case On::close: act.close = true; return act;
    case On::tab:
        if (index != page_index()) {
            page_step(index - page_index());
            act.paged = true;
        }
        return act;
    case On::yes: modal_.focus = 0; act.answer = 1; return act;
    case On::no: modal_.focus = 1; act.answer = -1; return act;
    case On::option:
        act.command = dropdown_.cmd;
        act.pick = index;
        dropdown_.open = false;
        return act;
    case On::row: break;
    default: return act;
    }
    if (index != selected_) quit_armed_ = false, cheat_armed_ = Command::none;
    selected_ = index;
    const std::vector<Entry> rows = page_rows(page_index(), last_values_);
    const std::vector<int> sel = selectable_rows(rows);
    if (index >= static_cast<int>(sel.size())) return act;
    const Command c = rows[static_cast<std::size_t>(sel[static_cast<std::size_t>(index)])].cmd;
    if (kind_of(c) == Kind::choice) {
        if (was.side == 0 && dropdown_begin()) return act;
        act.command = c;
        act.step = was.side < 0 ? -1 : 1;
        return act;
    }
    act.command = choose();  // a switch goes over wherever it is tapped; Quit and the progress cheats ask once
    act.step = 1;
    return act;
}

void Menu::draw_keys(int window_width, int window_height, const Values &values, Picture &out) {
    hits_.clear();
    key_rows_ = static_cast<int>(values.key_rows.size());
    fit();
    const int n = key_rows_, shown = std::min(n, kVisibleRows);
    keys_shown_ = shown;
    float open_fade = 1;
    const Frame f = begin_panel(window_width, window_height, out, opened_at_, open_fade);
    Canvas c(out, f.u);
    c.fade = open_fade;
    const float u = f.u, cx = f.px + f.pad, cw = f.pw - 2 * f.pad;
    panel_body(c, f);
    const std::string where = n > shown ? std::to_string(top_ + 1) + "-" + std::to_string(top_ + shown) + tr(" of ", " de ") + std::to_string(n) : "";
    const float sb = header(c, f, upper(tr("Change keys", "Cambiar teclas")) + (where.empty() ? "" : "   " + where));
    const float by = sb + 18 * u, rh = 32 * u;
    const float fy = f.py + f.ph - 22 * u - 26 * u;
    c.rrect(cx, by, cw, fy - 18 * u - by, 11 * u, kRowsFace);
    float y = by + 10 * u;
    const auto line = [&](int index, const std::string &left, const std::string &right, std::uint32_t col) {
        const bool lit = index == selected_;
        if (lit) {
            c.rrect(cx + 10 * u, y, cw - 20 * u, rh, 8 * u, kSelBand);
            c.wumpa(cx + 3 * u, y + rh * 0.5f, 28 * u);
        }
        c.text(cx + 30 * u, y + rh * 0.5f, left, 16, lit ? kTitle : col);
        if (!right.empty()) c.text(cx + cw * 0.42f, y + rh * 0.5f, c.fit(right, 15, cw * 0.55f), 15, kAmber);
        hits_.push_back(Hit{out.x + static_cast<int>(cx), out.y + static_cast<int>(y), static_cast<int>(cw), static_cast<int>(rh), index});
        y += rh;
    };
    for (int r = 0; r < shown; ++r) {
        const int index = top_ + r;
        const Values::KeyRow &row = values.key_rows[index];
        if (index == selected_ && capturing_) line(index, tr("Press a key or mouse button... (Esc: cancel)", "Pulsa una tecla o botón del ratón... (Esc: cancelar)"), "", kAmber);
        else line(index, row.label, row.keys, kText);
    }
    y += 8 * u;
    line(n, defaults_armed_ ? tr("Put back the default keys? Enter again", "¿Volver a las teclas de fábrica? Enter otra vez") : tr("Put back the default keys", "Volver a las teclas de fábrica"), "",
         defaults_armed_ ? kAmber : kText);
    line(n + 1, tr("Back", "Volver"), "", kText);
    footer(c, f, {{"A", tr("Change", "Cambiar")}, {"B", tr("Back", "Volver")}}, values.key_note.empty() ? std::string(tr("Not usable: F1 F2 F5 F8 F9 F11", "No se pueden usar: F1 F2 F5 F8 F9 F11")) : values.key_note);
}

void Menu::draw_note(int window_width, int window_height, const std::string &text, Picture &out) {
    const float u = std::clamp(static_cast<float>(window_height) / 720.0f, 0.75f, 3.0f);
    Picture probe;
    probe.width = probe.height = 1;
    probe.rgba.assign(1, 0);
    Canvas measure(probe, u);
    const float tw = measure.text_w(text, 16), m = 12 * u;
    const float w = tw + 64 * u, h = 42 * u;
    out.width = static_cast<int>(w + 2 * m), out.height = static_cast<int>(h + 2 * m);
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(0, static_cast<int>(window_height * 0.05f));
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, 0u);
    Canvas c(out, u);
    c.shadow(m, m, w, h, h * 0.5f, 8 * u);
    c.rrect(m, m, w, h, h * 0.5f, kPanelBase);
    c.rrect_line(m, m, w, h, h * 0.5f, std::max(1.0f, u), kBorderGlow);
    c.wumpa(m + 24 * u, m + h * 0.5f, 24 * u);
    c.text(m + 44 * u, m + h * 0.5f, text, 16, kTitle);
}

void Menu::draw_speed(int window_width, int window_height, double pictures, int percent, Picture &out) {
    const float u = std::clamp(static_cast<float>(window_height) / 720.0f, 0.75f, 3.0f);
    (void)window_width;
    const float w = 182 * u, h = 34 * u, m = 4 * u;  // a fixed size, as below
    out.width = static_cast<int>(w + 2 * m), out.height = static_cast<int>(h + 2 * m);
    out.x = static_cast<int>(14 * u), out.y = static_cast<int>(14 * u);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, 0u);
    Canvas c(out, u);
    c.rrect(m, m, w, h, 9 * u, rgba(10, 13, 17, 190));
    // the dot is about the speed: a game at 30 pictures and full speed is as good as it was made
    c.circle(m + 13 * u, m + h * 0.5f, 4 * u, percent >= 97 ? kGreen : percent >= 85 ? kAmber : kRed);
    float x = m + 24 * u;
    const float cy = m + h * 0.5f;
    if (pictures > 0) {
        x += c.text(x, cy, std::to_string(static_cast<int>(std::lround(std::min(pictures, 999.0)))), 19, kTitle, 0, true) + 5 * u;
        x += c.text(x, cy + 1 * u, "FPS", 10.5f, kMuted, 1.0f) + 12 * u;
    }
    x += c.text(x, cy, std::to_string(std::clamp(percent, 0, 999)) + "%", 19, kTitle, 0, true) + 5 * u;
    c.text(x, cy + 1 * u, tr("SPEED", "VELOC."), 10.5f, kMuted, 1.0f);
}

void Menu::draw_fps(int window_width, int window_height, double fps, Picture &out) {
    const float u = std::clamp(static_cast<float>(window_height) / 720.0f, 0.75f, 3.0f);
    (void)window_width;
    // a fixed size, so the overlay's buffer is not made again every time the number changes
    const float w = 92 * u, h = 34 * u, m = 4 * u;
    out.width = static_cast<int>(w + 2 * m), out.height = static_cast<int>(h + 2 * m);
    out.x = static_cast<int>(14 * u), out.y = static_cast<int>(14 * u);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, 0u);
    Canvas c(out, u);
    c.rrect(m, m, w, h, 9 * u, rgba(10, 13, 17, 190));
    const std::uint32_t dot = fps >= 29.0 ? kGreen : fps >= 24.0 ? kAmber : kRed;
    c.circle(m + 13 * u, m + h * 0.5f, 4 * u, dot);
    char num[16];
    std::snprintf(num, sizeof num, "%.0f", fps < 0 ? 0.0 : fps > 999 ? 999.0 : fps);
    const float nw = c.text(m + 24 * u, m + h * 0.5f, num, 19, kTitle, 0, true);
    c.text(m + 24 * u + nw + 5 * u, m + h * 0.5f + 1 * u, "FPS", 10.5f, kMuted, 1.0f);
}

}  // namespace quickmenu
