#include "quickmenu.hpp"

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

struct Entry {
    Command cmd;
    const char *head;     // a section head's text, or nullptr for an entry
    const char *head_es;  // the same, in Spanish
    const char *key;      // the desktop program's key for the same thing, shown as a small keycap (not on Switch)
    int where;            // 0 everywhere, 1 desktop only, 2 Switch only
};
constexpr Entry kGamePage[] = {{Command::none, "PLAY", "PARTIDA", "", 0},
                               {Command::resume, nullptr, nullptr, "F1", 0},
                               {Command::save, nullptr, nullptr, "F5", 0},
                               {Command::load, nullptr, nullptr, "F8", 0},
                               {Command::quit, nullptr, nullptr, "", 0},
                               {Command::none, "SOUND", "SONIDO", "", 0},
                               {Command::reverb, nullptr, nullptr, "", 0},
                               {Command::audio_stretch, nullptr, nullptr, "", 0},
                               {Command::none, "MENU", "MENÚ", "", 0},
                               {Command::menu_language, nullptr, nullptr, "", 0}};
constexpr Entry kDisplayPage[] = {{Command::none, "SCREEN", "PANTALLA", "", 0},
                                  {Command::widescreen, nullptr, nullptr, "", 0},
                                  {Command::fullscreen, nullptr, nullptr, "F11", 1},
                                  {Command::pace, nullptr, nullptr, "", 0},
                                  {Command::fps_overlay, nullptr, nullptr, "", 0},
                                  {Command::none, "PICTURE", "IMAGEN", "", 1},
                                  {Command::look, nullptr, nullptr, "F2", 1},
                                  {Command::deinterlace, nullptr, nullptr, "", 1}};
constexpr Entry kGraphicsPage[] = {{Command::none, "HARDWARE", "HARDWARE", "", 2},
                                   {Command::gpu_clock, nullptr, nullptr, "", 2},
                                   {Command::none, "RESOLUTION", "RESOLUCIÓN", "", 1},
                                   {Command::scale, nullptr, nullptr, "", 1},
                                   {Command::sharp_2d, nullptr, nullptr, "", 1},
                                   {Command::none, "TEXTURES", "TEXTURAS", "", 0},
                                   {Command::mipmaps, nullptr, nullptr, "", 0},
                                   {Command::decode, nullptr, nullptr, "", 0}};
// CONTROLLER rows are live: menu_command() updates g_keys and rewrites keys.ini at once, and the pad path reads g_keys every
// poll. Vibration is live too (config.txt keeps it); the button prompts are read from the disc as the game starts.
constexpr Entry kControllerPage[] = {{Command::none, "STICKS", "STICKS", "", 0},
                                     {Command::deadzone, nullptr, nullptr, "", 0},
                                     {Command::invert, nullptr, nullptr, "", 0},
                                     {Command::none, "BUTTONS", "BOTONES", "", 0},
                                     {Command::button_layout, nullptr, nullptr, "", 0},
                                     {Command::prompts, nullptr, nullptr, "", 2},
                                     {Command::rumble, nullptr, nullptr, "", 0},
                                     {Command::change_keys, nullptr, nullptr, "", 1}};
constexpr Entry kDeveloperPage[] = {{Command::none, "RENDERER", "RENDERIZADOR", "", 0},
                                    {Command::renderer, nullptr, nullptr, "", 0},
                                    {Command::none, "DIAGNOSTICS", "DIAGNÓSTICO", "", 0},
                                    {Command::gpu_stat, nullptr, nullptr, "", 0},
                                    {Command::raster_skip, nullptr, nullptr, "", 0},
                                    {Command::dec_stat, nullptr, nullptr, "", 0},
                                    {Command::none, "VU1", "VU1", "", 0},
                                    {Command::vu_interp, nullptr, nullptr, "", 0},
                                    {Command::vu_check, nullptr, nullptr, "", 0}};
constexpr Entry kInfoPage[] = {{Command::none, "THIS BUILD", "ESTA VERSIÓN", "", 0},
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
struct PageTable {
    const char *tab, *tab_es;
    const Entry *rows;
    int count;
};
#define QM_PAGE(t, es, a) {t, es, a, static_cast<int>(sizeof(a) / sizeof(a[0]))}
constexpr PageTable kPages[] = {QM_PAGE("GAME", "JUEGO", kGamePage),           QM_PAGE("DISPLAY", "PANTALLA", kDisplayPage),
                                QM_PAGE("GRAPHICS", "GRÁFICOS", kGraphicsPage), QM_PAGE("CONTROLLER", "MANDO", kControllerPage),
                                QM_PAGE("DEVELOPER", "DESARROLLO", kDeveloperPage), QM_PAGE("INFO", "INFO", kInfoPage),
                                QM_PAGE("CHEATS", "TRUCOS", kCheatsPage)};
#undef QM_PAGE
constexpr int kPageCount = static_cast<int>(sizeof(kPages) / sizeof(kPages[0]));

const char *page_tab(int page) { return spanish() ? kPages[page].tab_es : kPages[page].tab; }

// The rows a page shows now: the platform's own, and the update rows only while the updater has something to say.
std::vector<Entry> page_rows(int page, const Values &v) {
    std::vector<Entry> out;
    const PageTable &t = kPages[page];
    for (int r = 0; r < t.count; ++r) {
        const Entry &e = t.rows[r];
        if (e.where == 1 && kConsole) continue;
        if (e.where == 2 && !kConsole) continue;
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
        return Kind::toggle;
    case Command::look: case Command::scale: case Command::sharp_2d: case Command::deadzone: case Command::invert:
    case Command::button_layout: case Command::pace: case Command::renderer: case Command::gpu_clock: case Command::menu_language:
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
    case Command::prompts: return v.prompts_on;
    case Command::audio_stretch: return v.audio_stretch_on;
    case Command::fullscreen: return v.fullscreen;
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
    case Command::widescreen: return tr("Widescreen", "Pantalla panorámica");
    case Command::pace: return tr("Frame rate", "Fotogramas");
    case Command::fps_overlay: return tr("Show frame rate", "Mostrar fotogramas");
    case Command::deinterlace: return tr("Deinterlacing", "Desentrelazado");
    case Command::renderer: return tr("Renderer", "Renderizador");
    case Command::mipmaps: return tr("Mipmaps", "Mipmaps");
    case Command::decode: return tr("Texture decode", "Decodificar texturas");
    case Command::gpu_clock: return tr("GPU clock", "Reloj de GPU");
    case Command::prompts: return tr("Switch button prompts", "Iconos de botones de Switch");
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
    case Command::quit: return quit_armed ? tr("Quit the game?", "¿Salir del juego?") : tr("Quit the game", "Salir del juego");
    default: return "";
    }
}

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
    case Command::button_layout: return v.button_layout == 1 ? tr("PlayStation positions", "Posiciones PlayStation") : tr("Switch labels", "Letras de Switch");
    case Command::pace: return v.pace == "60" ? tr("Double 60", "Dobles 60") : tr("Native 30", "Nativos 30");
    case Command::renderer: return v.renderer_gpu ? "GPU" : tr("CPU software", "CPU por programa");
    case Command::gpu_clock: return v.gpu_mhz.empty() ? std::string(tr("Stock", "De serie")) : v.gpu_mhz + " MHz";
    case Command::menu_language: return spanish() ? "Español" : "English";
    case Command::update_check: return v.update_text;
    case Command::session: return v.session + (v.version.empty() ? "" : std::string(tr(". Version ", ". Versión ")) + v.version);
    default: return "";
    }
}

// True for the rows that take effect at the next start (and for scale / sharp_2d only while next differs from now).
// gpu_clock is kept for the next start but applies at once, so it has no tag. No cheat row has one.
bool has_restart_badge(Command c, const Values &v) {
    switch (c) {
    case Command::widescreen: case Command::renderer: case Command::decode: case Command::prompts:
    case Command::gpu_stat: case Command::vu_interp: case Command::vu_check:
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
    case Command::quit: return tr("Writes the memory card and closes the game. Press A twice to confirm.", "Escribe la tarjeta de memoria y cierra el juego. Pulsa A dos veces para confirmar.");
    case Command::reverb: return tr("The echo the game adds to its sound. Off sounds drier, with no echo in big rooms.", "El eco que el juego añade al sonido. Sin él suena más seco, sin eco en las salas grandes.");
    case Command::audio_stretch: return tr("When the game runs below full speed, its sound is slowed to match at the same pitch. Off plays it as it comes, with short gaps instead.", "Cuando el juego va por debajo de su velocidad, el sonido se ralentiza al mismo tono. Sin esto suena tal cual, con pequeños cortes.");
    case Command::menu_language: return tr("The language of this menu. The game's own text does not change.", "El idioma de este menú. Los textos del juego no cambian.");
    case Command::widescreen: return tr("The 16:9 picture. Off shows the game in 4:3 with bars at the sides.", "La imagen 16:9. Sin ella el juego se ve en 4:3, con barras a los lados.");
    case Command::fullscreen: return tr("Fills the screen with the window.", "La ventana ocupa toda la pantalla.");
    case Command::look: return tr("How the picture is smoothed. Applies at once.", "Cómo se suaviza la imagen. Se aplica al momento.");
    case Command::pace: return tr("Native 30 is the game's own speed and the safe choice. Double 60 runs the game twice as often and needs twice the work.", "Nativos 30 es la velocidad del juego y la opción segura. Dobles 60 lo ejecuta el doble de veces y necesita el doble de trabajo.");
    case Command::fps_overlay: return tr("Shows the frame rate in the top left corner while you play. Applies at once.", "Muestra los fotogramas en la esquina superior izquierda mientras juegas. Se aplica al momento.");
    case Command::deinterlace: return tr("Smooths interlaced pictures by blending their two fields.", "Suaviza las imágenes entrelazadas mezclando sus dos campos.");
    case Command::renderer: return tr("GPU draws with the deko3d painter. CPU software is the compatibility fallback: complete, and much slower.", "La GPU dibuja con el pintor deko3d. CPU por programa es la alternativa de compatibilidad: completa, y mucho más lenta.");
    case Command::scale: return tr("The inner resolution. 1x is the safe value; each step costs a lot of GPU time.", "La resolución interna. 1x es el valor seguro; cada paso cuesta mucho tiempo de GPU.");
    case Command::mipmaps: return tr("Smaller copies of textures for things far away, which keeps distant ground from shimmering.", "Copias pequeñas de las texturas para lo lejano, para que el suelo a lo lejos no parpadee.");
    case Command::sharp_2d: return tr("How sharp text and menus look when the picture is enlarged.", "Cómo de nítidos se ven los textos y menús al ampliar la imagen.");
    case Command::decode: return tr("Decodes textures ahead of time on the GPU. Off is for testing.", "Decodifica las texturas por adelantado en la GPU. Apagado es para pruebas.");
    case Command::gpu_clock: return tr("The GPU clock, applied at once and kept for the next start. Stock leaves it to the console. 460 and 768 also raise memory to 1600 MHz.", "El reloj de la GPU, se aplica al momento y se guarda para el próximo inicio. De serie lo deja a la consola. 460 y 768 también suben la memoria a 1600 MHz.");
    case Command::invert: return tr("Turns the right stick round, left-right, up-down or both.", "Invierte el stick derecho: horizontal, vertical o ambos.");
    case Command::button_layout: return tr("Switch labels: A is Cross. PlayStation positions: B is Cross. The game's button prompts follow at once.", "Letras de Switch: A es Cruz. Posiciones PlayStation: B es Cruz. Los iconos de botones del juego cambian al momento.");
    case Command::prompts: return tr("Shows Switch buttons in the game's own menus. Off brings back the PlayStation ones.", "Muestra botones de Switch en los menús del juego. Sin esto vuelven los de PlayStation.");
    case Command::rumble: return tr("Controller vibration when the game asks for it. Applies at once.", "La vibración del mando cuando el juego la pide. Se aplica al momento.");
    case Command::deadzone: return tr("How far a stick can drift from the middle before it counts as moved. Raise it if the car or the menu creeps on its own.", "Cuánto puede desviarse un stick antes de contar como movido. Súbelo si el coche o el menú se mueven solos.");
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

}  // namespace

void set_language(const std::string &code) { g_spanish = code.size() >= 2 && (code[0] == 'e' || code[0] == 'E') && (code[1] == 's' || code[1] == 'S'); }
bool spanish() { return g_spanish; }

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
    page_ = Page::game;
    capturing_ = false;
    defaults_armed_ = false;
    top_ = 0;
    selected_ = 0;  // always starts on Resume, so a second press of the key that opened it gives the game back
    for (int &saved : selected_per_page_) saved = 0;  // a fresh open starts every page at its first row
    opened_at_ = page_at_ = now_seconds();
    band_y_ = -1.0;
    scroll_ = 0;
}

void Menu::move(int delta, bool repeat) {
    if (modal_.open) return;  // focus trap: the modal owns the pad while it is open
    const int n = count();
    if (n <= 0) return;
    // a held direction stops at the ends; only a fresh press goes round
    if (repeat && ((delta > 0 && selected_ >= n - 1) || (delta < 0 && selected_ <= 0))) return;
    quit_armed_ = false;
    cheat_armed_ = Command::none;  // moving disarms a progress row, like it disarms Quit
    defaults_armed_ = false;
    selected_ = (selected_ + delta % n + n) % n;
    if (page_ == Page::keys) fit();
}

void Menu::page_step(int delta) {
    if (page_ == Page::keys) return;
    if (modal_.open) return;  // focus trap: the modal owns the pad while it is open
    quit_armed_ = false;
    cheat_armed_ = Command::none;
    defaults_armed_ = false;
    prev_page_ = page_;  // the page stepped from (the gate modal's GO BACK target)
    selected_per_page_[page_index()] = selected_;  // remember where this page was left
    page_ = static_cast<Page>((page_index() + delta % kPageCount + kPageCount) % kPageCount);
    selected_ = std::clamp(selected_per_page_[page_index()], 0, std::max(0, count() - 1));
    page_at_ = now_seconds();
    scroll_ = 0;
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
    if (c != Command::quit) return c;
    if (quit_armed_) return c;
    quit_armed_ = true;  // asks once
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

bool Menu::select_at(int x, int y) {
    if (modal_.open) return false;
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
    const float w2 = c.text(cx + w1 + 10 * u, hy, "NX", 32, kOrange, 1.5f, true);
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
            c.text(rx + 14 * u + row_dx, ry + 12 * u, upper(entry_label(e.cmd, values, quit_armed_)), 11.5f, kMuted, 1.5f);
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
        const bool armed = (e.cmd == Command::quit && quit_armed_) || (is_progress_cheat(e.cmd) && cheat_armed_ == e.cmd);
        const std::string label = entry_label(e.cmd, values, quit_armed_);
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
        if (!kConsole && e.key && *e.key) {  // the desktop key, as a small keycap
            const float kw = c.text_w(e.key, 11.5f, 0.5f) + 12 * u, kh = 18 * u;
            c.rrect_line(right - kw, rcy - kh * 0.5f, kw, kh, 4 * u, std::max(1.0f, u), kEdge);
            c.text(right - kw + 6 * u, rcy, e.key, 11.5f, kMuted, 0.5f);
            right -= kw + 10 * u;
        }
        const bool badge = has_restart_badge(e.cmd, values);
        const std::string tag = tr("RESTART", "REINICIO");
        const float tagw = badge ? c.text_w(tag, 10.5f, 1.0f) + 14 * u : 0;
        const std::string shown = c.fit(label, 17, right - lx - (badge ? tagw + 10 * u : 0));
        const float lw = c.text(lx, rcy, shown, 17, armed ? kAmber : focused ? kTitle : kText);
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
            for (const std::string &line : c.wrap(entry_label(cmd, values, quit_armed_), 19, hw)) {
                c.text(hx, hy, line, 19, kHelpName, 0, true);
                hy += 27 * u;
            }
            hy += 4 * u;
            for (const std::string &line : c.wrap(help_text(cmd), 15, hw)) {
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
            const bool armed = (cmd == Command::quit && quit_armed_) || (is_progress_cheat(cmd) && cheat_armed_ == cmd);
            if (armed) extra(tr("Press A again to confirm. Any other button cancels.", "Pulsa A otra vez para confirmar. Cualquier otro botón cancela."), kAmber);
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
