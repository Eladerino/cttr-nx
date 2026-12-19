// hwdraw_deko.cpp: GENERATED from hwdraw.cpp by handoff-work/card-port/splice.py (the deko3d GPU layer of the card path).
// ============================================================================================================================================================
// EXPERIMENTAL: the hardware drawing path ("card path"). Off by default. Not faster than the painter yet.
//
// What it is. The normal drawing path (gpu.cpp + gs.wgsl, "the painter") paints every pixel of every triangle and sprite with one compute shader, exactly as the
// PS2's graphics chip does. This file draws the plain shapes with the graphics card's own fixed-function hardware instead (render pipelines: rasterizer, depth test,
// blender), which is what other PS2 emulators do. The painter is still the reference: whatever the card cannot reproduce exactly goes to the painter, and the card's
// pictures are written back to the emulated graphics memory when something needs them there.
//
// How to turn it on. Set the environment variable PS2_GPU_HW=1 before starting ps2run (nothing else; with it unset no code of this path runs, no shader of it is
// compiled and the device does not ask for its extra feature). The start-up log then shows a "[hw-live]" line, and the program ends with a summary of what the card
// drew and what stayed on the painter ("painter keeps: ..."). On Windows the path picks Vulkan (the card path was faster there than on Direct3D 12 in the one test made);
// PS2_GPU_BACKEND still wins. It needs the internal scale 1 (no PS2_SCALE); at another scale the painter draws everything. The browser build compiles this file as empty stubs.
//
// What works. Plain shapes: textured (palettes included) or not, alpha test, depth test and write, the common blend forms, textures that are pictures the game drew itself
// (sampled directly from the card's picture). Not on the card, drawn by the painter: lines and points, a blend factor taken from the destination alpha, colour
// wrap-around with blending, a destination alpha test, some frame formats, a partial frame mask (the end-of-run summary lists them as "painter keeps"). By default the card also
// takes only batches that need no per-pixel proof that the shapes of a run do not overlap (PS2_GPU_HW_INDEP_MAX) and that are big enough to be worth a switch
// (PS2_GPU_HW_SWITCH_MIN, 256 shapes), so with the defaults it draws only a few percent of the shapes of a busy scene (God of War II hall: about 12,000 of 620,000 in one test).
// "Wide routing" is PS2_GPU_HW=1 PS2_GPU_HW_INDEP_MAX=all PS2_GPU_HW_SWITCH_MIN=0: about 95 % of the plain shapes go to the card.
// The checks that exist: tests/hwalpha.cpp (build with "ninja ps2hwalpha"; random frames drawn by both paths, with a table of how often each feature is exact),
// scripts/hwdiff.py (compares two pictures of one frame), and PS2_GPU_HW_EAGER=1 (writes every picture back after every batch: slow, obviously right; the lazy
// bookkeeping must give the same memory). With the switch off nothing changes: the ordinary test suite gives 54 of 55 (the one difference, vu/lower/efu, is not drawing).
//
// Known problems (measured on one Windows laptop with Intel integrated graphics, 2026-11; numbers will differ on other cards).
//  1. It is slower than the painter. With the wide routing the frame rate with the speed limit off was lower than the painter's: God of War I ship fight 12.6 % lower,
//     God of War II cutscene 5 %, Silent Hill 2 17 %. Where the time goes: the window thread costs 2.5 to 3.7 ms more per frame than with the painter (the check that
//     overlapping shapes of a run are independent, setting up the card's work, copies between the card's pictures and the emulated graphics memory), and the
//     card's replay of just the plain shapes of the God of War II hall took 8.6 ms on Vulkan on that laptop. Both have to come down before it can win.
//  2. The God of War II hall fight crashes after 8 to 28 seconds with the wide routing: wgpu reports "Not enough memory left" in wgpuCommandEncoderFinish. Host memory
//     sits about 500 MB above the painter's, and the program writes 3.5 to 7.7 MB per frame into short-lived buffers (vertices, setups, parameters; a new
//     wgpuQueueWriteBuffer staging allocation each time). Nothing the counters can see grows without limit (PS2_GPU_HW_MEMLOG=300 prints one "[memlog]" line every 300 frames
//     with what this file holds and what wgpu holds). The first fix to try: one persistent buffer per kind that is written in place and grown when needed, instead of a
//     new staging allocation per write. PS2_GPU_HW_CAP_MB=<MB> caps the memory held by the card's pictures, which may help to see where the limit is.
//  3. Tested only on an NVIDIA card (Linux, Vulkan) and an Intel integrated card (Windows, Vulkan). Not tested on AMD or Apple graphics, on Direct3D 12 or on Metal.
//
// Debug switches (all only with PS2_GPU_HW=1): PS2_GPU_HW_LOG=1 (why pictures are written back, what the card draws), PS2_GPU_HW_EAGER=1 (see above), PS2_GPU_HW_TIME=1
// (processor time of each step), PS2_GPU_HW_MEMLOG=<n> (memory counters), PS2_GPU_HW_DEBUG_NO=<features> (bisecting: shapes with these features go to the painter),
// PS2_GPU_HW_ONLY=<classes> (only those classes of shape, with PS2_GPU_BENCH), PS2_GPU_HW_ROUND=0 (the card's own blend rounding), PS2_GPU_HW_DUAL=0 (no dual-source
// blending), PS2_GPU_HW_ASYNC=0 (build a pipeline on first use and wait for it, instead of in the background), PS2_GPU_HW_PAL=0 (no palette
// record), PS2_GPU_HW_LIVE=0 (no live drawing; only the replay benchmark), PS2_GPU_STAT=1 (hwstat.cpp: counts what the game draws, no drawing change). The replay benchmark is
// PS2_GPU_BENCH=<vblank>,<reps> together with PS2_GPU_HW=1 (replays one captured frame on the painter and on the card path and prints the times).
//
// Where things are: hwdraw.cpp (this file: classification of shapes, the card's pictures and their bookkeeping, pipelines, the live path, the replay), hwdraw.wgsl and
// hwdraw_sync.wgsl (shaders), hwcache.cpp (texture bookkeeping and the decoded-texture cache), hwstat.cpp (counting only), and the hooks in gpu.cpp (calls to hw:: and
// hwcache:: functions, each behind a test of the switch).
// ============================================================================================================================================================
#include "hwdraw.hpp"
#include "hwdraw_deko.hpp"

#include "ps2/os.hpp"
#include "../gs.hpp"
#include "hwcache.hpp"

#include <deko3d.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <set>
#include <vector>
#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>

namespace ps2::gs::gpu::hw {
bool blend2_on();  // PS2_GPU_HW_BLEND2 (C1b+C2 toggle): 0/unset = off (adopt11 behaviour); 1 = on; "ab" = blocks of 300 presents alternate off (even) / on (odd); defined by live_batch

// The deko build keeps no memory log (PS2_GPU_HW_MEMLOG is a wgpu instrument).
bool g_memlog = false;
namespace memlog {
struct State {
    std::uint64_t upload_bytes = 0, sub_upload = 0;
} S;
}  // namespace memlog

namespace {

constexpr std::uint32_t kPrimWords = 28, kSetupWords = 40;

// ---------------------------------------------------------------- what the capture keeps

struct Batch {
    std::uint32_t submit, command;
    std::vector<std::uint32_t> prims, setups;
    int minx = 1 << 30, miny = 1 << 30, maxx = -1, maxy = -1;
};
struct Pre {
    std::uint32_t submit, command;
    bool clut;
    std::uint64_t lo, hi;
};

bool g_enabled = false, g_capturing = false;
bool g_pal_refine = true;  // PS2_GPU_HW_PAL=0: no palette record, no refined looks
bool g_dual = false;  // the device has dual-source blending: shapes with a stored-alpha rule draw once (fs_dual), else the alpha channel gets a draw of its own
// Dual-source blending is used when the device has it (PS2_GPU_HW_DUAL=0: the fallback). On an Intel laptop (Vulkan, Windows) it is not repeatable: a draw call
// with dual-source blending whose shapes overlap gave pixels one step apart from run to run with identical input (a God of War II arena scene: one or two words of
// the 4 MB, about one run in two); with the fallback, or with one draw call per shape, every run gave the same memory. It stays on because the fallback costs
// the window thread about 9 ms a frame in a God of War ship fight on that laptop (31 against 22 ms); scripts/hwjudge.py turns it off, so its memory judges repeat.
bool want_dual() { return os::env("PS2_GPU_HW_DUAL") != "0"; }  // Maxwell has dual-source blending
bool g_cache = false;  // PS2_GPU_HW_CACHE=1: decoded textures stay between replays while the memory they came from holds the same bytes
std::vector<hwcache::Request> g_dec_req;  // per entry of the plan's params that is a decode: what to ask the cache
bool g_direct = false;  // PS2_GPU_HW_DIRECT=1: the fragment shader reads the textures from graphics memory, no decode step
bool g_linear = true;   // targets stay linear on the card, are sampled directly and written back lazily (PS2_GPU_HW_LINEAR=0: the trial's page-level write-back)
bool g_overshoot = true;  // PS2_GPU_HW_OVERSHOOT (on unless =0): ignore the one-texel overshoot of the bilinear taps past a target's valid area (the tap reads the edge texel, not the memory beyond)
bool g_self = true;     // PS2_GPU_HW_SELF (on unless =0): a draw that reads the target it draws on reads a copy of the box made just before the draw (the trial wrote the box back and read memory instead)
bool g_log = false;     // PS2_GPU_HW_LOG=1: why write-backs happen
bool g_check = false;   // pipelines are made inside an error scope and a failure is reported (nullptr)
bool g_eager = false;   // PS2_GPU_HW_EAGER=1: write back and reload every target after every batch (the slow, obviously right bookkeeping every lazy result is checked against)
bool g_z32 = os::env("PS2_GPU_HW_Z32") == "1";  // 32-bit depth buffers on the card (float depth: the low 8 bits of large depths are rounded)
double g_zmax = 16777215.0, g_zscale = 1.0 / 16777216.0;
bool g_dec_card = os::env("PS2_GPU_HW_DEC") != "0";  // card batches read the painter decoded textures where there is one
float g_round = 0.496f;  // PS2_GPU_HW_ROUND=<levels> (default just under half a level, 0 = off): the offset used to make the card's rounding to nearest come out as the chip's cut
unsigned g_probe = 0;   // PS2_GPU_HW_PROBE=<n>: measuring aid for the direct fetch (see PROBE in hw.wgsl)
std::vector<Batch> g_batches;
std::vector<Pre> g_pres;

float f(std::uint32_t u) {
    float v;
    std::memcpy(&v, &u, 4);
    return v;
}

// ---------------------------------------------------------------- the survey of the frame
// Counts of shapes and of the pixels they cover (a triangle's area, a sprite's rectangle) per feature, to see which ones a fixed-function
// rasterizer can take. The pixel count is the area before the depth test, so it is the work the compute path does too.

struct Tally {
    std::uint64_t shapes = 0;
    double pixels = 0;
};
std::map<std::string, Tally> g_tally;
double g_total_pixels = 0;
std::uint64_t g_total_shapes = 0;

void tally(const std::string &key, double pixels) {
    Tally &t = g_tally[key];
    ++t.shapes;
    t.pixels += pixels;
}

std::string hex(std::uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "0x%02X", v);
    return b;
}

void pages_of(std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, int x0, int y0, int x1, int y1, std::bitset<512> &out) {
    std::uint32_t pw = 64, ph = 32;
    switch (psm) {
    case 0x02: case 0x0A: case 0x32: case 0x3A: pw = 64, ph = 64; break;
    case 0x13: pw = 128, ph = 64; break;
    case 0x14: pw = 128, ph = 128; break;
    default: break;
    }
    const std::uint64_t per_row = std::max<std::uint32_t>(1, bw * 64 / pw);
    for (int py = std::max(y0, 0) / static_cast<int>(ph); py <= std::max(y1, 0) / static_cast<int>(ph); ++py)
        for (int px = std::max(x0, 0) / static_cast<int>(pw); px <= std::max(x1, 0) / static_cast<int>(pw); ++px)
            out.set(((static_cast<std::uint64_t>(bp) * 256 + (static_cast<std::uint64_t>(px) + static_cast<std::uint64_t>(py) * per_row) * 8192) >> 13) & 511u);
}

std::bitset<512> g_drawn;  // pages of memory drawn into since the capture began
std::map<std::string, Tally> g_targets;

void survey_batch(const Batch &b) {
    const std::uint32_t prims = static_cast<std::uint32_t>(b.prims.size() / kPrimWords);
    const std::uint32_t *s0 = b.setups.data();
    {
        char key[160];
        std::snprintf(key, sizeof key, "target fbp %u fbw %u fpsm %s zbp %u zpsm %s", s0[1], s0[2], hex(s0[3]).c_str(), s0[5], hex(s0[6]).c_str());
        double px = 0;
        for (std::uint32_t i = 0; i < prims; ++i) {
            const std::uint32_t *r = b.prims.data() + i * kPrimWords;
            const double w = (r[3] & 0xFFFFu) - (r[2] & 0xFFFFu) + 1.0, h = (r[3] >> 16) - (r[2] >> 16) + 1.0;
            px += (r[1] & 0xFFu) == 0 ? std::fabs(0.5 / f(r[10])) : w * h;
        }
        Tally &t = g_targets[key];
        ++t.shapes;  // batches
        t.pixels += px;
    }
    std::bitset<512> fbpages;
    pages_of(s0[1], s0[2], s0[3], b.minx, b.miny, b.maxx, b.maxy, fbpages);
    std::bitset<512> reads;
    for (std::uint32_t i = 0; i < prims; ++i) {
        const std::uint32_t *r = b.prims.data() + i * kPrimWords;
        const std::uint32_t *s = b.setups.data() + r[0] * kSetupWords;
        const std::uint32_t kind = r[1] & 3u, flags = s[0], modes = s[7];
        const double w = (r[3] & 0xFFFFu) - (r[2] & 0xFFFFu) + 1.0, h = (r[3] >> 16) - (r[2] >> 16) + 1.0;
        const double px = kind == 0 ? std::fabs(0.5 / f(r[10])) : w * h;
        g_total_pixels += px;
        ++g_total_shapes;
        static const char *const kinds[] = {"triangle", "sprite", "line", "point"};
        tally(std::string("shape: ") + kinds[kind], px);
        const bool tme = flags & 2u, abe = flags & 8u, ate = flags & 64u, zte = flags & 512u;
        // colour / texture
        if (!tme) tally("texture: none (colour only)", px);
        else {
            const std::uint32_t tw = s[15] & 0xFFu, th = s[15] >> 8;
            char key[200];
            std::snprintf(key, sizeof key, "texture: psm %s %ux%u%s cpsm %s tfx %u tcc %u %s wms %u wmt %u %s", hex(s[14]).c_str(), 1u << tw, 1u << th, "", (s[14] == 0x13 || s[14] == 0x14 || s[14] == 0x1B || s[14] == 0x24 || s[14] == 0x2C) ? hex(s[16]).c_str() : "-",
                          (modes >> 20) & 3u, (flags >> 13) & 1u, (flags & 16384u) ? "bilinear" : "nearest", (modes >> 24) & 3u, (modes >> 26) & 3u, (flags & 16u) ? "uv" : "stq");
            tally(key, px);
            // is the texture a picture drawn earlier in this frame?
            std::bitset<512> tp;
            pages_of(s[12], s[13], s[14], 0, 0, (1 << tw) - 1, (1 << th) - 1, tp);
            if ((tp & g_drawn).any()) {
                const bool own = (tp & fbpages).any();
                tally(own ? "texture: reads the picture this batch draws into (feedback)" : "texture: reads a picture drawn earlier in the frame (render to texture)", px);
            }
            if ((tp & fbpages).any() && (tp & g_drawn).none()) tally("texture: overlaps this batch's frame buffer but nothing was drawn there yet", px);
        }
        // blending
        if (abe) {
            const std::uint32_t a = (modes >> 12) & 3u, bb = (modes >> 14) & 3u, c = (modes >> 16) & 3u, d = (modes >> 18) & 3u;
            static const char *const cs[] = {"Cs", "Cd", "0", "?"}, *const cc[] = {"As", "Ad", "FIX", "?"};
            char key[160];
            std::snprintf(key, sizeof key, "blend: (%s-%s)*%s+%s%s%s", cs[a], cs[bb], cc[c], cs[d], c == 2 ? (s[9] == 128 ? " fix=128" : " fix!=128") : "", (flags & 1024u) ? " PABE" : "");
            tally(key, px);
        } else tally("blend: off", px);
        // alpha test
        if (ate) {
            static const char *const atst[] = {"NEVER", "ALWAYS", "LESS", "LEQUAL", "EQUAL", "GEQUAL", "GREATER", "NOTEQUAL"};
            static const char *const afail[] = {"KEEP", "FB_ONLY", "ZB_ONLY", "RGB_ONLY"};
            char key[100];
            std::snprintf(key, sizeof key, "alpha test: %s aref %u fail %s", atst[modes & 7u], s[8], afail[(modes >> 4) & 3u]);
            tally(key, px);
        } else tally("alpha test: off", px);
        if (flags & 128u) tally(std::string("dest alpha test (DATE) datm ") + ((flags & 256u) ? "1" : "0"), px);
        // depth
        if (zte) {
            static const char *const ztst[] = {"NEVER", "ALWAYS", "GEQUAL", "GREATER"};
            char key[100];
            std::snprintf(key, sizeof key, "depth: %s zpsm %s write %s", ztst[(modes >> 8) & 3u], hex(s[6]).c_str(), (flags & 32u) ? "no" : "yes");
            tally(key, px);
        } else tally("depth: test off", px);
        // frame
        char key[100];
        std::snprintf(key, sizeof key, "frame: fpsm %s fbmask %s%s%s%s", hex(s[3]).c_str(), s[4] ? "set 0x" : "none", "", "", "");
        std::string k2 = key;
        if (s[4]) {
            char m[16];
            std::snprintf(m, sizeof m, "%08X", s[4]);
            k2 += m;
        }
        tally(k2, px);
        if (flags & 4u) tally("fog: on", px);
        if (flags & 4096u) tally("frame alpha bit forced (FBA)", px);
        if (!(flags & 2048u)) tally("colour clamp: off (wraps)", px);
        if (flags & 1u) tally("shading: gouraud", px);
        else tally("shading: flat", px);
        if (((modes >> 28) & 3u) != 0) tally("scan mask: on", px);
        // scissor smaller than the box? skip
    }
    pages_of(s0[1], s0[2], s0[3], b.minx, b.miny, b.maxx, b.maxy, g_drawn);
}

}  // namespace

// The one switch of the experimental hardware drawing path: PS2_GPU_HW=1 turns it on, anything else (or nothing) leaves it off (see the top of this file).
bool enabled() {
    static const bool on = [] { return os::env("PS2_GPU_HW") == "1"; }();
    return on;
}

void capture_begin() {
    hwcache::replay_snapshot();
    g_capturing = true;
    g_batches.clear();
    g_pres.clear();
    g_tally.clear();
    g_targets.clear();
    g_drawn.reset();
    g_total_pixels = 0;
    g_total_shapes = 0;
}

bool capturing() { return g_capturing; }

void capture_batch(std::uint32_t submit, std::uint32_t command, const std::uint32_t *prims, std::uint32_t prim_count, const std::uint32_t *setups, std::uint32_t setup_count) {
    Batch &b = g_batches.emplace_back();
    b.submit = submit;
    b.command = command;
    b.prims.assign(prims, prims + static_cast<std::size_t>(prim_count) * kPrimWords);
    b.setups.assign(setups, setups + static_cast<std::size_t>(setup_count) * kSetupWords);
    for (std::uint32_t i = 0; i < prim_count; ++i) {
        const std::uint32_t *r = prims + i * kPrimWords;
        b.minx = std::min(b.minx, static_cast<int>(r[2] & 0xFFFFu));
        b.miny = std::min(b.miny, static_cast<int>(r[2] >> 16));
        b.maxx = std::max(b.maxx, static_cast<int>(r[3] & 0xFFFFu));
        b.maxy = std::max(b.maxy, static_cast<int>(r[3] >> 16));
    }
    survey_batch(b);
}

void capture_pre(std::uint32_t submit, std::uint32_t command, bool clut, std::uint64_t lo, std::uint64_t hi) { g_pres.push_back({submit, command, clut, lo, hi}); }

void survey_print() {
    std::fprintf(stderr, "[hw-survey] %zu batches, %llu shapes, %.0f pixels covered (before the depth test)\n", g_batches.size(), static_cast<unsigned long long>(g_total_shapes), g_total_pixels);
    for (const auto &[key, t] : g_targets) std::fprintf(stderr, "[hw-survey] %-70s batches %4llu pixels %10.0f (%4.1f%%)\n", key.c_str(), static_cast<unsigned long long>(t.shapes), t.pixels, 100.0 * t.pixels / std::max(1.0, g_total_pixels));
    for (const auto &[key, t] : g_tally)
        std::fprintf(stderr, "[hw-survey] %-110s shapes %6llu (%5.1f%%) pixels %10.0f (%5.1f%%)\n", key.c_str(), static_cast<unsigned long long>(t.shapes), 100.0 * static_cast<double>(t.shapes) / static_cast<double>(std::max<std::uint64_t>(1, g_total_shapes)), t.pixels,
                     100.0 * t.pixels / std::max(1.0, g_total_pixels));
}

// ---------------------------------------------------------------- the trial: plan, then replay

namespace {

constexpr std::uint32_t kHwSetup = 48;  // a setup (40 words) plus 8 of the trial's: [40] bit 0 = the output alpha is the blend factor
constexpr std::uint32_t kDecodedWords = 4u << 20;
constexpr std::uint32_t kCacheWords = 16u << 20;  // PS2_GPU_HW_CACHE: 64 MB, a fixed place for every texture of the frame


struct Vtx {
    float x, y, z, r, g, b, a, s, t, q, fog;
    std::uint32_t si;
};
static_assert(sizeof(Vtx) == 48);

// How one setup (one state of the chip's registers) is drawn by the card.
enum Factor { kZero, kOne, kSrcA, kInvSrcA, kConst, kInvConst };
struct Look {
    bool ok = false, skip = false, two_pass = false, alpha_out = false, zwrite = false, alpha_two = false;
    bool merge = false;  // a 16-bit picture with a partial frame mask: the shader merges with the copy of the picture (batch(): self-read batches only)
    bool wrap = false;   // an add with the clamp off (abcd 0221 style): summed in the sum picture, added to the colours modulo 256 by a resolve pass
    const char *why = "";
    std::uint32_t src = kOne, dst = kZero, op = 0;  // blend: factors and operation (0 add, 1 subtract, 2 reverse subtract)
    bool blend = false;
    std::uint32_t premul = 0;  // 1 the shader outputs floor(Cs * C) itself and the card only adds it, 2 the same with the next integer up (the subtract form)
    bool fix = false;          // the chip's factor C is FIX (setup word 9) and not the shape's alpha
    std::uint32_t ztest = 0;  // 0 always, 1 greater or equal, 2 greater
    std::uint32_t mask = 15;  // colour write mask: 1 red, 2 green, 4 blue, 8 alpha
    float constant = 0;
    bool operator==(const Look &o) const {
        return ok == o.ok && skip == o.skip && two_pass == o.two_pass && alpha_out == o.alpha_out && alpha_two == o.alpha_two && zwrite == o.zwrite && src == o.src && dst == o.dst && op == o.op && blend == o.blend && premul == o.premul && fix == o.fix && ztest == o.ztest && mask == o.mask && constant == o.constant && merge == o.merge && wrap == o.wrap;
    }
};

// The chip's blend equation is ((A - B) * C >> 7) + D with A, B, D one of Cs (shape colour), Cd (colour already there), 0 and C one of As, Ad, FIX
// (0x80 counts as 1.0). The card's is src * srcFactor (op) dst * dstFactor. These are the cases that reduce to it directly (worked out on paper
// from the two equations): with C = c, (A,B,D) =
//   (Cs,0,Cd) = Cs*c + Cd              -> src c, dst 1, add
//   (Cs,Cd,Cd) = Cs*c + Cd*(1-c)       -> src c, dst 1-c, add
//   (Cd,Cs,Cs) = Cd*c + Cs*(1-c)       -> src 1-c, dst c, add
//   (0,Cs,Cd) = Cd - Cs*c              -> src c, dst 1, reverse subtract
//   (Cs,Cd,0) = Cs*c - Cd*c            -> src c, dst c, subtract
//   (Cs,0,0) = Cs*c                    -> src c, dst 0, add
// and the ones that do not change anything (A = B). Everything else, and C = Ad (the card's alpha factor would be a/255, the chip's a/128), is left out.
bool blend_of(const std::uint32_t *s, Look &l) {
    const std::uint32_t modes = s[7], a = (modes >> 12) & 3u, b = (modes >> 14) & 3u, c = (modes >> 16) & 3u, d = (modes >> 18) & 3u;
    if (c == 1) {
        l.why = "blend factor is destination alpha";
        return false;
    }
    if (c == 3 || a == 3 || b == 3 || d == 3) {
        l.why = "blend reserved value";
        return false;
    }
    std::uint32_t cf = kSrcA, ci = kInvSrcA;
    if (c == 2) {
        if (s[9] == 128) cf = kOne, ci = kZero;
        else cf = kConst, ci = kInvConst, l.constant = std::min(1.0f, static_cast<float>(s[9]) / 128.0f);
    }
    l.alpha_out = c == 0;
    l.fix = c == 2;
    l.blend = true;
    if (a == b) {  // (A - A) * c + D = D
        if (d == 0) l.blend = false;  // Cs: plain write
        else if (d == 1) l.src = kZero, l.dst = kOne;  // Cd: nothing changes
        else l.src = kZero, l.dst = kZero;
        return true;
    }
    // Rounding: the card's source and factor are 8-bit, its result is rounded to nearest, the chip's is cut down. The three forms in which the
    // source is multiplied alone (nothing of the target is multiplied) are done exactly: the shader computes the whole product as an integer and the card adds it.
    const bool exact = g_round > 0.0f;  // PS2_GPU_HW_ROUND=0 is the card's own rounding, as before this lane
    if (a == 0 && b == 2 && d == 1) exact ? (void)(l.src = kOne, l.dst = kOne, l.premul = 1) : (void)(l.src = cf, l.dst = kOne);
    else if (a == 0 && b == 1 && d == 1) l.src = cf, l.dst = ci;
    else if (a == 1 && b == 0 && d == 0) l.src = ci, l.dst = cf;
    else if (a == 2 && b == 0 && d == 1) exact ? (void)(l.src = kOne, l.dst = kOne, l.op = 2, l.premul = 2) : (void)(l.src = cf, l.dst = kOne, l.op = 2);
    else if (a == 0 && b == 1 && d == 2) l.src = cf, l.dst = cf, l.op = 1;
    else if (a == 0 && b == 2 && d == 2) exact ? (void)(l.src = kOne, l.dst = kZero, l.premul = 1) : (void)(l.src = cf, l.dst = kZero);
    else if (a == 1 && b == 2 && d == 0 && c == 2 && s[9] == 128) l.src = kOne, l.dst = kOne;  // (Cd - 0) * FIX + Cs with FIX = 1.0: Cs + Cd, exact
    else if (blend2_on() && a == 1 && b == 0 && d == 2 && c == 2 && s[9] <= 128) l.src = cf, l.dst = cf, l.op = 2;  // C2: (Cd - Cs) * FIX/128 + 0 (reverse subtract); FIX <= 128, exact at 128, <=1 level elsewhere
    else if (blend2_on() && a == 2 && b == 1 && d == 1) l.src = kZero, l.dst = ci;  // C2: (0 - Cd) * c + Cd = Cd * (1 - c); the chip cuts down, the card rounds (at most one level apart)
    else {
        { static char why[64]; std::snprintf(why, sizeof why, "blend equation abcd %u%u%u%u", a, b, c, d); l.why = why; }
        return false;
    }
    if (l.src == kOne && l.dst == kZero && l.op == 0) l.blend = false;
    return true;
}

bool g_wrapadd = false;  // PS2_GPU_HW_WRAPADD (default on, 0 off): wrap-around adds on the card (needs card_fs_wrap and wrap_resolve_fs)
Look classify(const std::uint32_t *s, bool decodable) {
    Look l;
    const std::uint32_t flags = s[0], modes = s[7], fpsm = s[3];
    if (flags & 128u) { l.why = "destination alpha test"; return l; }
    if (flags & 1024u) { l.why = "per-pixel alpha blend"; return l; }
    if ((modes >> 28) & 3u) { l.why = "scan mask"; return l; }
    if (fpsm != 0 && fpsm != 1 && fpsm != 2 && fpsm != 0x0A) { l.why = "frame format"; return l; }
    const bool zte = flags & 512u;
    if (zte && s[6] != 0x31 && s[6] != 0x32 && s[6] != 0x3A && !(s[6] == 0x30 && g_z32)) { l.why = s[6] == 0x30 ? "depth format Z32 (PS2_GPU_HW_Z32=1 takes it)" : "depth format other"; return l; }
    if ((flags & 2u) && !decodable) { l.why = "texture window or size"; return l; }
    l.mask = 0;
    if (fpsm <= 1) {
        for (int i = 0; i < 4; ++i) {
            const std::uint32_t m = (s[4] >> (8 * i)) & 0xFFu;
            if (m == 0) l.mask |= 1u << i;
            else if (m != 0xFF) { static char why[64]; std::snprintf(why, sizeof why, "partial frame mask %08X psm %02X", s[4], fpsm); l.why = why; return l; }
        }
        if (fpsm == 1) l.mask &= 7u;
    } else {
        static const bool merge_ok = os::env("PS2_GPU_HW_MERGEMASK") != "0";
        if ((s[4] & 0xFFFFu) && !(merge_ok && !(flags & 8u) && !(flags & 64u))) { static char why[64]; std::snprintf(why, sizeof why, "partial frame mask %08X psm %02X", s[4], fpsm); l.why = why; return l; }
        l.merge = (s[4] & 0xFFFFu) != 0;
        l.mask = 15;
    }
    bool zwrite = zte && !(flags & 32u);
    bool keep_alpha = false;  // a failed alpha test leaves the old alpha in place (failure mode 3: colour written, alpha and depth not)
    if (flags & 64u) {  // alpha test
        const std::uint32_t atst = modes & 7u, afail = (modes >> 4) & 3u;
        if (atst == 0) {  // always fails
            if (afail == 0) { l.ok = l.skip = true; return l; }
            if (afail == 1 || afail == 3) zwrite = false;
            if (afail == 3) l.mask &= 7u;
            if (afail == 2) l.mask = 0;
        } else if (atst != 1) {  // decided per pixel
            if (afail == 2) { l.why = "alpha test, depth only on failure"; return l; }
            if ((afail == 1 || afail == 3) && zwrite) l.two_pass = true;  // colour always, depth only where it passed: two draws
            keep_alpha = afail == 3;
        }
    }
    if (zte) {
        const std::uint32_t ztst = (modes >> 8) & 3u;
        if (ztst == 0) { l.ok = l.skip = true; return l; }
        l.ztest = ztst == 1 ? 0 : ztst == 2 ? 1 : 2;
    }
    l.zwrite = zwrite;
    if (flags & 8u) {
        if (!blend_of(s, l)) return l;
        // the card's blend saturates; with the clamp off the chip wraps around (the game adds to one channel that way). A blend that mixes the shape
        // and the target with a factor of at most 1 (the card clamps the factor to 1: hwdraw.wgsl factor) never leaves 0..255, so the wrap cannot
        // happen there. PS2_GPU_HW_WRAP: 0 refuse every blend with the clamp off; 1 (default) take only those; 2 take the rest too and
        // saturate (an additive blend that overflowed would have shown wrapped colours on the console, so games keep it in range)
        if (!(flags & 2048u) && l.mask != 0) {
            static const int wrap_mode = [] { const std::string v = os::env("PS2_GPU_HW_WRAP"); return v.empty() ? 1 : std::atoi(v.c_str()); }();
            const std::uint32_t a = (modes >> 12) & 3u, b = (modes >> 14) & 3u, d = (modes >> 18) & 3u;
            const bool convex = (a == 0 && b == 1 && d == 1) || (a == 1 && b == 0 && d == 0) || (a == b && d != 2);
            if (g_wrapadd && blend2_on() && !convex && a == 0 && b == 2 && d == 1 && ((modes >> 16) & 3u) != 1u && !(flags & 2u) && !(flags & 64u) && !(flags & 4096u) && !zwrite && !l.merge && (l.mask == 15 || l.mask == 7)) {
                // Cs * C >> 7 + Cd with the clamp off: a sum modulo 256 does not depend on the order of the shapes, so the card adds the shapes' terms in a float picture
                // and one pass adds that to the colours modulo 256 (32 per step for a 16-bit picture); the alpha is each shape's own, per texel in the sum picture (C1b: last shape wins, the chip's rule)
                l.wrap = true, l.blend = false, l.premul = 0, l.src = kOne, l.dst = kZero, l.op = 0, l.fix = false, l.alpha_out = false, l.alpha_two = false, l.two_pass = false;
                l.ok = true;
                return l;
            }
            if (wrap_mode == 0 || (wrap_mode == 1 && !convex)) {
                static char why[96];
                std::snprintf(why, sizeof why, "colour wrap-around (clamp off) with blending abcd %u%u%u%u", a, b, (modes >> 16) & 3u, d);
                l.why = why;
                return l;
            }
        }
        if (!l.blend) l.alpha_out = false;  // a plain write (A = B = Cs...) uses no factor: the stored alpha is the raw one
    }
    if (((l.alpha_out && l.blend) || keep_alpha) && (l.mask & 8u)) {  // the blend uses the shape alpha as its factor (a/128 here, the stored alpha is a/255), or a failed test keeps the old alpha: dual-source blending or a draw of its own writes the alpha channel
        l.alpha_two = true;
        l.mask &= 7u;
    }
    l.ok = true;
    return l;
}

// PS2_GPU_HW_ONLY=<class numbers>: only these classes of hardware shapes are drawn (see left_out); empty = all.
bool only_class(int c) {
    static const std::string only = os::env("PS2_GPU_HW_ONLY");
    return only.empty() || ("," + only + ",").find("," + std::to_string(c) + ",") != std::string::npos;
}

struct Rect {
    int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
    bool empty() const { return x1 < x0 || y1 < y0; }
    void add(int ax0, int ay0, int ax1, int ay1) {
        x0 = std::min(x0, ax0), y0 = std::min(y0, ay0), x1 = std::max(x1, ax1), y1 = std::max(y1, ay1);
    }
};

std::bitset<512> pages_bytes(std::uint64_t lo, std::uint64_t hi) {
    std::bitset<512> p;
    for (std::uint64_t a = lo & ~8191ull; a < hi; a += 8192) p.set((a >> 13) & 511u);
    return p;
}


struct CheckJob;
struct Run {  // consecutive shapes drawn with the same state
    std::uint32_t first_vertex = 0, vertices = 0, target = 0, shapes = 0;
    Look look;
    std::uint32_t scissor[4] = {};  // x, y, width, height
    std::uint32_t raw_scissor[2] = {};  // the setup's scissor words 10 and 11 (what makes two shapes one run, the same for batch() and for the checks started in draw())
    std::vector<std::uint8_t> counts;  // vertices of each shape (3 or 6)
    bool pal = false;  // every setup of its batch fits card_fs_pal
    std::uint8_t filt = 0;  // pal batch: 1 every textured setup bilinear, 2 every textured setup point, 0 mixed/none
    std::vector<std::uint32_t> setups_of;  // the setup (within its batch) of each shape, so a run can be split by the texture source
    // the two-pass alpha test draws every shape's colour first and every shape's depth after, which is the chip's order only when no shape's
    // depth result depends on an earlier shape of the run. serial = id of the run's pixel stamps; flat = all shapes at one depth so far; overlap = two shapes touched one pixel.
    std::uint32_t serial = 0;
    bool flat = true, overlap = false, exact_order = false;
    std::vector<std::uint32_t> cuts;  // shapes (index in the run) that overlap an earlier shape of their segment: a new segment starts there
    float flat_z = 0;
    std::uint32_t src = ~0u;  // the target whose texture the shapes of this run sample directly, or none
    std::shared_ptr<CheckJob> job;  // the open chunk of this run's independence check (the shapes stream into it)
    std::vector<std::shared_ptr<CheckJob>> done_jobs;  // the closed chunks, possibly still running on helper threads; `cuts` is filled when they are collected
    std::vector<std::uint32_t> job_first;  // the run's shape index of the first shape of each chunk (done_jobs, then job)
};

enum OpKind { kCompute, kLoad, kStore, kStoreZ, kDecode, kDraw, kCopy };
struct Op {
    OpKind kind;
    std::uint32_t sub = 0, cmd = 0, target = 0, param = 0, run_first = 0, run_count = 0, decodes = 0;
    bool clear_depth = false;
    std::uint32_t x = 0, y = 0;  // dispatch size for load, store
};


thread_local std::vector<std::uint32_t> g_stampw;  // pixel (y * 2048 + x) -> 2 * serial of the last run segment that touched it + 1 when its highest depth came from a sloped triangle (packed, so a vector holds eight pixels)
thread_local std::uint32_t g_run_serial = 0;
bool g_indep = true, g_indep_exact = false;  // PS2_GPU_HW_INDEP=0 turns the check off (the trial's order for every run)

// stamp the pixels of one shape of a run that draws a shape's pixels in several passes (the same pixel rule as the painter's draw(): bounding box, then the edge
// functions with the inclusive bits of rec[27]). Returns false when a pixel already carries the run's stamp AND the later shape would be decided differently from the
// chip's order there. The colour passes of a segment all see the depth from before the segment, the chip's later shape sees what the earlier shapes wrote; the two agree at a
// pixel when the later shape is not behind the earlier ones (GEQUAL: not lower than the highest depth stamped there; GREATER: higher; ALWAYS: no depth test, never a
// conflict), whether or not the earlier shape passed its alpha test (that is not known here, so it is assumed to pass). `exact_z` = PS2_GPU_HW_INDEP=3 stamps overlap without
// looking at depth (the cut of the first version of this lane).
thread_local std::vector<float> g_stampz;           // the highest depth stamped at the pixel in the segment
bool g_indep_depth = true;
bool g_stamp_scalar = false;  // PS2_GPU_HW_STAMP=scalar: the live path's check walks pixel by pixel (the reference of the vector version)
thread_local std::uint64_t g_ov_pixels = 0, g_tie_pixels = 0, g_behind_pixels = 0;  // pixels a shape of a segment covers that an earlier shape of the segment covered, of those with the same depth, and with a lower depth than the earlier one

// what the independence check reads of a shape (the painter's record, 28 words, cut down to 16), so that a helper thread can own it.
struct Stamp {
    int minx, miny, maxx, maxy;
    float x0, y0, x1, y1, x2, y2, inv, z0, dz1, dz2;
    std::uint32_t incl, kind;
};
Stamp stamp_of(const std::uint32_t *r) {
    Stamp t;
    t.minx = static_cast<int>(r[2] & 0xFFFFu), t.miny = static_cast<int>(r[2] >> 16), t.maxx = static_cast<int>(r[3] & 0xFFFFu), t.maxy = static_cast<int>(r[3] >> 16);
    t.kind = r[1] & 3u;
    t.x0 = f(r[4]), t.y0 = f(r[5]), t.x1 = f(r[6]), t.y1 = f(r[7]), t.x2 = f(r[8]), t.y2 = f(r[9]), t.inv = f(r[10]);
    t.incl = r[27];
    t.z0 = static_cast<float>(r[24]);
    t.dz1 = t.kind == 0 ? f(r[25]) : 0.0f, t.dz2 = t.kind == 0 ? f(r[26]) : 0.0f;
    return t;
}

bool stamp_scalar(const Stamp &t, std::uint32_t zt, std::uint32_t serial) {
    if (t.minx > t.maxx || t.miny > t.maxy || t.maxx >= 2048 || t.maxy >= 2048) return true;
    const float x0 = t.x0, y0 = t.y0, x1 = t.x1, y1 = t.y1, x2 = t.x2, y2 = t.y2, inv = t.inv, z0 = t.z0, dz1 = t.dz1, dz2 = t.dz2;
    const std::uint32_t incl = t.incl;
    const int kind = static_cast<int>(t.kind);
    const bool sloped = kind == 0 && (dz1 != 0.0f || dz2 != 0.0f);
    for (int y = t.miny; y <= t.maxy; ++y)
        for (int x = t.minx; x <= t.maxx; ++x) {
            float zp = z0;
            if (kind == 0) {
                const float px = static_cast<float>(x), py = static_cast<float>(y);
                const float w0 = ((x1 - px) * (y2 - py) - (x2 - px) * (y1 - py)) * inv;
                const float w1 = ((x2 - px) * (y0 - py) - (x0 - px) * (y2 - py)) * inv;
                const float w2 = ((x0 - px) * (y1 - py) - (x1 - px) * (y0 - py)) * inv;
                if (!((w0 > 0.0f || (w0 == 0.0f && (incl & 1u))) && (w1 > 0.0f || (w1 == 0.0f && (incl & 2u))) && (w2 > 0.0f || (w2 == 0.0f && (incl & 4u))))) continue;
                zp = z0 + w1 * dz1 + w2 * dz2;
            }
            const std::size_t at = static_cast<std::size_t>(y) * 2048u + static_cast<std::size_t>(x);
            std::uint32_t &st = g_stampw[at];
            if ((st >> 1) == serial) {
                if (!g_indep_depth) return false;
                ++g_ov_pixels;
                if (zp == g_stampz[at]) ++g_tie_pixels;
                else if (zp < g_stampz[at]) ++g_behind_pixels;
                const float margin = (sloped || (st & 1u)) ? 1.0f : 0.0f;
                if (zt != 0 && (zt == 1 ? zp + margin < g_stampz[at] : zp - margin <= g_stampz[at])) return false;
                if (zp >= g_stampz[at]) g_stampz[at] = zp, st = serial * 2u + (sloped ? 1u : 0u);
                else st |= sloped ? 1u : 0u;
            } else {
                st = serial * 2u + (sloped ? 1u : 0u);
                g_stampz[at] = zp;
            }
        }
    return true;
}

bool stamp_shape(const Run &run, const std::uint32_t *r, int) { return stamp_scalar(stamp_of(r), run.look.ztest, run.serial); }

#if defined(__AVX2__)
// stamp_shape with eight pixels of a row at a time (AVX2). The same float operations in the same order per pixel (the build has no fused multiply-add), the same
// decisions; it returns false when any pixel of the shape conflicts (the scalar walk leaves at the first such pixel, and the stamps it already wrote belong to the dead segment
// either way, because the caller starts a new one). The counters of the trial (g_ov_pixels...) are not kept here.
bool stamp_avx2(const Stamp &t, std::uint32_t zt, std::uint32_t serial) {
    const int minx = t.minx, miny = t.miny, maxx = t.maxx, maxy = t.maxy;
    if (minx > maxx || miny > maxy || maxx >= 2048 || maxy >= 2048) return true;
    const float x0 = t.x0, y0 = t.y0, x1 = t.x1, y1 = t.y1, x2 = t.x2, y2 = t.y2, inv = t.inv, z0 = t.z0, dz1 = t.dz1, dz2 = t.dz2;
    const std::uint32_t incl = t.incl;
    const int kind = static_cast<int>(t.kind);
    const bool sloped = kind == 0 && (dz1 != 0.0f || dz2 != 0.0f);
    const __m256 iota = _mm256_setr_ps(0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f);
    const __m256i iota_i = _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7);
    const __m256 vx0 = _mm256_set1_ps(x0), vx1 = _mm256_set1_ps(x1), vx2 = _mm256_set1_ps(x2), vinv = _mm256_set1_ps(inv), vz0 = _mm256_set1_ps(z0), vdz1 = _mm256_set1_ps(dz1), vdz2 = _mm256_set1_ps(dz2);
    const __m256 zero = _mm256_setzero_ps(), one = _mm256_set1_ps(1.0f);
    const __m256 m0 = _mm256_castsi256_ps(_mm256_set1_epi32((incl & 1u) ? -1 : 0)), m1 = _mm256_castsi256_ps(_mm256_set1_epi32((incl & 2u) ? -1 : 0)), m2 = _mm256_castsi256_ps(_mm256_set1_epi32((incl & 4u) ? -1 : 0));
    const __m256i vserial = _mm256_set1_epi32(static_cast<int>(serial)), vserial2 = _mm256_set1_epi32(static_cast<int>(serial * 2u)), ones_i = _mm256_set1_epi32(1);
    const __m256 vsloped = _mm256_castsi256_ps(_mm256_set1_epi32(sloped ? -1 : 0));
    for (int y = miny; y <= maxy; ++y) {
        const float py = static_cast<float>(y);
        const __m256 ay0 = _mm256_set1_ps(y0 - py), ay1 = _mm256_set1_ps(y1 - py), ay2 = _mm256_set1_ps(y2 - py);
        std::uint32_t *const wrow = g_stampw.data() + static_cast<std::size_t>(y) * 2048u;
        float *const zrow = g_stampz.data() + static_cast<std::size_t>(y) * 2048u;
        for (int x = minx; x <= maxx; x += 8) {
            const __m256i inside = _mm256_cmpgt_epi32(_mm256_set1_epi32(maxx - x + 1), iota_i);
            __m256 cover = _mm256_castsi256_ps(inside), zp = vz0;
            if (kind == 0) {
                const __m256 px = _mm256_add_ps(_mm256_set1_ps(static_cast<float>(x)), iota);
                const __m256 dx0 = _mm256_sub_ps(vx0, px), dx1 = _mm256_sub_ps(vx1, px), dx2 = _mm256_sub_ps(vx2, px);
                const __m256 w0 = _mm256_mul_ps(_mm256_sub_ps(_mm256_mul_ps(dx1, ay2), _mm256_mul_ps(dx2, ay1)), vinv);
                const __m256 w1 = _mm256_mul_ps(_mm256_sub_ps(_mm256_mul_ps(dx2, ay0), _mm256_mul_ps(dx0, ay2)), vinv);
                const __m256 w2 = _mm256_mul_ps(_mm256_sub_ps(_mm256_mul_ps(dx0, ay1), _mm256_mul_ps(dx1, ay0)), vinv);
                const __m256 c0 = _mm256_or_ps(_mm256_cmp_ps(w0, zero, _CMP_GT_OQ), _mm256_and_ps(_mm256_cmp_ps(w0, zero, _CMP_EQ_OQ), m0));
                const __m256 c1 = _mm256_or_ps(_mm256_cmp_ps(w1, zero, _CMP_GT_OQ), _mm256_and_ps(_mm256_cmp_ps(w1, zero, _CMP_EQ_OQ), m1));
                const __m256 c2 = _mm256_or_ps(_mm256_cmp_ps(w2, zero, _CMP_GT_OQ), _mm256_and_ps(_mm256_cmp_ps(w2, zero, _CMP_EQ_OQ), m2));
                cover = _mm256_and_ps(cover, _mm256_and_ps(c0, _mm256_and_ps(c1, c2)));
                if (_mm256_movemask_ps(cover) == 0) continue;
                zp = _mm256_add_ps(_mm256_add_ps(vz0, _mm256_mul_ps(w1, vdz1)), _mm256_mul_ps(w2, vdz2));
            }
            const __m256i word = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(wrow + x));
            const __m256 sz = _mm256_loadu_ps(zrow + x);
            const __m256i hit_i = _mm256_and_si256(_mm256_cmpeq_epi32(_mm256_srli_epi32(word, 1), vserial), _mm256_castps_si256(cover));
            const __m256 hit = _mm256_castsi256_ps(hit_i);
            __m256 newz = zp;
            __m256i newg = _mm256_castps_si256(_mm256_and_ps(vsloped, _mm256_castsi256_ps(ones_i)));  // 1 where the new depth is sloped
            if (_mm256_movemask_ps(hit) != 0) {
                const __m256 gold = _mm256_castsi256_ps(_mm256_cmpeq_epi32(_mm256_and_si256(word, ones_i), ones_i));
                if (zt != 0) {
                    const __m256 margin = _mm256_and_ps(_mm256_or_ps(vsloped, gold), one);
                    const __m256 conflict = zt == 1 ? _mm256_cmp_ps(_mm256_add_ps(zp, margin), sz, _CMP_LT_OQ) : _mm256_cmp_ps(_mm256_sub_ps(zp, margin), sz, _CMP_LE_OQ);
                    if (_mm256_movemask_ps(_mm256_and_ps(conflict, hit)) != 0) return false;
                }
                const __m256 ge = _mm256_cmp_ps(zp, sz, _CMP_GE_OQ);
                const __m256 keep_old = _mm256_andnot_ps(ge, hit);  // the earlier depth stays the highest
                newz = _mm256_blendv_ps(zp, sz, keep_old);
                const __m256 g_old = _mm256_and_ps(keep_old, _mm256_and_ps(gold, _mm256_castsi256_ps(ones_i)));
                newg = _mm256_castps_si256(_mm256_or_ps(_mm256_castsi256_ps(newg), g_old));
            }
            const __m256i newword = _mm256_add_epi32(vserial2, newg);
            _mm256_storeu_ps(zrow + x, _mm256_blendv_ps(sz, newz, cover));
            _mm256_storeu_si256(reinterpret_cast<__m256i *>(wrow + x), _mm256_blendv_epi8(word, newword, _mm256_castps_si256(cover)));
        }
    }
    return true;
}
#endif

void note_shape(Run &run, const std::uint32_t *r, int kind) {
    if (g_stampw.empty()) g_stampw.assign(2048u * 2048u + 16u, 0), g_stampz.assign(2048u * 2048u + 16u, 0.0f);
    const float z = static_cast<float>(r[24]);
    if (run.shapes == 1) run.flat_z = z;  // the shape is already counted
    if (z != run.flat_z || (kind == 0 && (f(r[25]) != 0.0f || f(r[26]) != 0.0f))) run.flat = false;
    if (!stamp_shape(run, r, kind)) {  // conflicts with an earlier shape of the segment: cut before this shape, stamp it as the first of the next segment
        run.overlap = true;
        run.cuts.push_back(run.shapes - 1);
        run.serial = ++g_run_serial;
        stamp_shape(run, r, kind);
    }
}

// Where the processor time of the live path goes (PS2_GPU_HW_TIME=1; nanoseconds, the nested ones are inside the batch)
bool g_time = false;
constexpr int kTimes = 14;
std::uint64_t g_tns[kTimes] = {};
std::uint64_t g_cut_why[8] = {};  // runs ended inside a batch: all, scissor, ztest, zwrite, alpha-test split, blend, mask
std::uint64_t g_wgpu_submits[2] = {};  // submits without and with card work (PS2_GPU_HW_TIME=1)
const char *const g_tname[kTimes] = {"batch (all)", "independence check", "reader", "writer", "painter batch", "prepare", "encode", "submitted", "display", "batch write-backs and loads",
                                     "wgpu finish, card submits", "wgpu submit, card submits", "wgpu finish, other submits", "wgpu submit, other submits"};
struct Tm {
    int k;
    std::chrono::steady_clock::time_point t0;
    explicit Tm(int kk) : k(kk) {
        if (g_time) t0 = std::chrono::steady_clock::now();
    }
    void stop() {
        if (g_time && k >= 0) g_tns[k] += static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
        k = -1;
    }
    ~Tm() { stop(); }
};

// The exact check above costs about 0.5 microseconds per shape (ship: 27 ms of the processor per frame, the painter's whole frame is 18 ms), and
// a grid of cells instead of pixels cuts 92 % of the shapes (tried): neighbours of one mesh share cells and their depths overlap there. So the live path pays for the exact check only
// where it is cheap, and a run that would need it and is longer than g_indep_max shapes goes, with its whole batch, to the painter, which is exact by itself ("when the test fails, the draw
// goes to the painter"). Runs that need no check (the test "always", flat depth with "greater or equal", no alpha-test split) are not affected. PS2_GPU_HW_INDEP_MAX=<shapes> (default below; "all" = the
// part 1 behaviour, check every run).
std::uint32_t g_indep_max = 0;
std::uint64_t g_indep_pix = 0;  // PS2_GPU_HW_INDEP_PIXELS: a run that needs the check and has at most this many pixels in the boxes of its shapes stays on the card
// Switching from the painter to the card costs a load of the picture (and later a write-back of it): a small batch that would switch is not worth it and goes to the painter. A batch that follows
// another card batch stays on the card. PS2_GPU_HW_SWITCH_MIN=<shapes>: smaller batches never start a card stretch (0: every batch may).
std::uint32_t g_switch_min = 256;
bool g_last_card = false;
std::uint64_t g_small_switch = 0, g_small_dirty = 0;
std::uint64_t g_cut_hash = 1469598103934665603ull;
std::uint64_t g_heavy_batches = 0, g_heavy_shapes = 0, g_checked_runs = 0, g_checked_shapes = 0, g_checked_cuts = 0;

// the independence check of one run is a job: the shapes of the run (cut down to what the check reads), the depth test, and the answer, the shapes that start a new segment.
// It runs when the run closes, on the window thread, or on a helper (PS2_HW_CHECK_THREADS, default 2 with a window or PS2_THREADS=1, 0 with PS2_ONE_THREAD=1); the draw is encoded at the end of
// the frame, which waits for it (collect). The answer is the same wherever it runs.
struct CheckJob {
    std::unique_ptr<Stamp[]> shapes;  // filled by the window thread while the worker reads the first `count` of them (the run streams in as its batch is walked)
    std::uint32_t capacity = 0, ztest = 0;
    std::atomic<std::uint32_t> count{0};
    std::atomic<bool> closed{false};  // no more shapes will come
    std::atomic<bool> done{false};
    std::vector<std::uint32_t> cuts;  // written by the worker, read after `done`
};

void check_run(CheckJob &j) {
    if (g_stampw.empty()) g_stampw.assign(2048u * 2048u + 16u, 0), g_stampz.assign(2048u * 2048u + 16u, 0.0f);
    if (g_run_serial > (1u << 29)) std::fill(g_stampw.begin(), g_stampw.end(), 0u), g_run_serial = 0;  // the packed serial has 31 bits
    std::uint32_t serial = ++g_run_serial;
#if defined(__AVX2__)
    const bool wide = g_indep_depth && !g_stamp_scalar;
#else
    const bool wide = false;
#endif
    std::uint32_t k = 0, idle = 0;
    for (;;) {
        const std::uint32_t avail = j.count.load(std::memory_order_acquire);
        if (k == avail) {
            if (j.closed.load(std::memory_order_acquire)) {
                if (k == j.count.load(std::memory_order_acquire)) break;
                continue;
            }
            if (++idle < 64) std::this_thread::yield();
            else std::this_thread::sleep_for(std::chrono::microseconds(30));
            continue;
        }
        idle = 0;
        for (; k < avail; ++k) {
            const Stamp &t = j.shapes[k];
            const auto stamp = [&](std::uint32_t sr) {
#if defined(__AVX2__)
                if (wide) return stamp_avx2(t, j.ztest, sr);
#endif
                return stamp_scalar(t, j.ztest, sr);
            };
            if (!stamp(serial)) {  // conflicts with an earlier shape of the segment: cut before this shape, stamp it as the first of the next segment
                j.cuts.push_back(k);
                serial = ++g_run_serial;
                stamp(serial);
            }
        }
    }
    j.done.store(true, std::memory_order_release);
}

struct CheckPool {
    std::mutex m;
    std::condition_variable cv;
    std::deque<std::shared_ptr<CheckJob>> q;
    std::vector<std::thread> workers;
    void start(unsigned n) {
        for (unsigned i = 0; i < n; ++i)
            workers.emplace_back([this] {
                for (;;) {
                    std::shared_ptr<CheckJob> j;
                    {
                        std::unique_lock<std::mutex> lk(m);
                        cv.wait(lk, [&] { return !q.empty(); });
                        j = std::move(q.front());
                        q.pop_front();
                    }
                    check_run(*j);
                }
            }), workers.back().detach();
    }
    void push(std::shared_ptr<CheckJob> j) {
        {
            std::lock_guard<std::mutex> lk(m);
            q.push_back(std::move(j));
        }
        cv.notify_one();
    }
};
CheckPool *g_pool = nullptr;  // never destroyed: the process ends with _Exit

// The check of a run is cut into chunks of g_check_chunk shapes (0: the whole run is one chunk, the cuts of the first step). Every chunk starts a new segment, so chunks need nothing from each other and
// run on different helpers at once: an extra cut can only make segments shorter, and a shorter segment is as exact as a longer one (a cut is never wrong, only a missing one is). A chunk starts at the first
// shape of the run that cannot be proven independent with the shapes seen so far, and goes to a helper when it is full or the run ends (the helper never waits for the window thread).
std::uint32_t g_check_chunk = 1024;
bool g_merge_passes = true;  // PS2_GPU_HW_MERGE=0: one render pass per card batch

// The check of the open run starts (at its first shape that cannot be proven independent) with the shapes seen so far; the others are added with add_check as they come.
void start_chunk(Run &run, std::vector<Stamp> &buffered, std::uint32_t room, std::uint32_t first) {
    auto j = std::make_shared<CheckJob>();
    const std::uint32_t chunk_room = g_check_chunk ? std::min(room, g_check_chunk) : room;
    j->capacity = static_cast<std::uint32_t>(buffered.size()) + chunk_room;
    j->shapes.reset(new Stamp[j->capacity]);
    std::memcpy(j->shapes.get(), buffered.data(), buffered.size() * sizeof(Stamp));
    j->count.store(static_cast<std::uint32_t>(buffered.size()), std::memory_order_release);
    j->ztest = run.look.ztest;
    buffered.clear();
    run.job = j;
    run.job_first.push_back(first);
}
void close_chunk(Run &run) {
    if (!run.job) return;
    run.job->closed.store(true, std::memory_order_release);
    if (g_pool) g_pool->push(run.job);
    else check_run(*run.job);  // no helper: the walk happens here
    run.done_jobs.push_back(std::move(run.job));
    run.job.reset();
}
void start_check(Run &run, std::vector<Stamp> &buffered, std::uint32_t room) { start_chunk(run, buffered, room, run.shapes - static_cast<std::uint32_t>(buffered.size())); }
// `room`: the shapes the batch still has after this one (the next chunk is not larger)
void add_check(Run &run, const Stamp &t, std::uint32_t room) {
    if (run.job->count.load(std::memory_order_relaxed) == run.job->capacity) {  // the chunk is full: it goes to a helper and this shape starts the next one
        close_chunk(run);
        std::vector<Stamp> one(1, t);
        start_chunk(run, one, room, run.shapes - 1);
        return;
    }
    CheckJob &j = *run.job;
    const std::uint32_t k = j.count.load(std::memory_order_relaxed);
    j.shapes[k] = t;
    j.count.store(k + 1, std::memory_order_release);
}
void end_check(Run &run) { close_chunk(run); }

// The answer of the run's check (waits for it): run.cuts, and the numbers of the check.
void collect(Run &run) {
    for (std::size_t c = 0; c < run.done_jobs.size(); ++c) {
        CheckJob &j = *run.done_jobs[c];
        while (!j.done.load(std::memory_order_acquire)) std::this_thread::yield();
        const std::uint32_t first = run.job_first[c], n = j.count.load();
        if (first) run.cuts.push_back(first);  // the chunk's first shape starts a segment
        for (const std::uint32_t k : j.cuts) run.cuts.push_back(first + k);
        ++g_checked_runs;
        g_checked_shapes += n;
        g_checked_cuts += j.cuts.size();
        g_cut_hash = (g_cut_hash ^ n) * 1099511628211ull;  // the cut points of every chunk, in order: the scalar and the wide walk must give the same value
        for (const std::uint32_t k : j.cuts) g_cut_hash = (g_cut_hash ^ k) * 1099511628211ull;
    }
    run.done_jobs.clear();
    run.job_first.clear();
}

// ---- the independence checks of a batch start while its shapes are collected. gpu.cpp's draw() tells every shape it adds to a card batch (live_shape), the runs are cut by
// the rule batch() uses (same look, same scissor words; shapes the chip draws nothing for are ignored), and full chunks go to the helpers at once. batch() takes the finished runs over
// (adopts them) when every shape of the batch was told here and the rule gave the same runs; otherwise it checks in the old way, shape by shape.
bool split_draws(const Look &l);
std::vector<Look> g_pre_looks;  // the looks of the routed setups, one entry for each different look (the id travels in gpu.cpp's setup cache)
int g_pre_last = -1;
struct PreRun {
    std::uint32_t first = 0, count = 0, sc[2] = {};  // first = ordinal of its first drawn shape in the batch
    int look = -1;
    Run run;
};
struct PreStream {
    bool on = false;
    std::vector<PreRun> done;
    PreRun cur;
    bool open = false;
    std::uint32_t told = 0, ordinal = 0;  // shapes told for the batch, and of those the ones the chip draws
    std::vector<Stamp> buf;
} PRE;

void pre_close() {
    if (!PRE.open) return;
    end_check(PRE.cur.run);
    PRE.done.push_back(std::move(PRE.cur));
    PRE.cur = PreRun();
    PRE.open = false;
}

int pre_look_id(const Look &l) {
    for (std::size_t i = 0; i < g_pre_looks.size(); ++i)
        if (g_pre_looks[i] == l) return static_cast<int>(i);
    g_pre_looks.push_back(l);
    return static_cast<int>(g_pre_looks.size() - 1);
}

// The check's part of one shape of a run, the same for the shapes of draw() and the shapes batch() walks itself. `room` = the size the next chunk may have.
inline void feed_check(Run &run, std::vector<Stamp> &buffered, const std::uint32_t *r, std::uint32_t room) {
    const Look &l = run.look;
    if (!(split_draws(l) && g_indep)) return;
    const float z = static_cast<float>(r[24]);  // the exact check is made when the run closes, and not at all for a flat run
    if (run.shapes == 1) run.flat_z = z;
    if (z != run.flat_z || ((r[1] & 3u) == 0 && (f(r[25]) != 0.0f || f(r[26]) != 0.0f))) run.flat = false;
    if (l.ztest != 0) {  // the test "always" never depends on an earlier shape
        if (run.job) add_check(run, stamp_of(r), room);
        else {
            buffered.push_back(stamp_of(r));
            if (!(run.flat && l.ztest <= 1)) start_check(run, buffered, room);  // not flat any more: the check starts and runs beside the walk
        }
    }
}

// Draws that split one shape over several passes (the alpha test's depth pass, or, without dual-source blending, the alpha channel's own draw) are in the chip's order
// only when no shape of a segment depends on an earlier one.
bool split_draws(const Look &l) { return l.two_pass || (l.alpha_two && !g_dual); }

double shape_pixels(const std::uint32_t *r) {
    const double w = (r[3] & 0xFFFFu) - (r[2] & 0xFFFFu) + 1.0, h = (r[3] >> 16) - (r[2] >> 16) + 1.0;
    return (r[1] & 3u) == 0 ? std::fabs(0.5 / f(r[10])) : w * h;
}

void corner(std::vector<Vtx> &out, float x, float y, double z, std::uint32_t colour, float s, float t, float q, float fog, std::uint32_t si) {
    Vtx v;
    v.x = x, v.y = y;
    v.z = static_cast<float>(std::clamp(z, 0.0, g_zmax) * g_zscale);
    v.r = static_cast<float>(colour & 0xFFu), v.g = static_cast<float>((colour >> 8) & 0xFFu), v.b = static_cast<float>((colour >> 16) & 0xFFu), v.a = static_cast<float>(colour >> 24);
    v.s = s, v.t = t, v.q = q, v.fog = fog;
    v.si = si;
    out.push_back(v);
}
[[gnu::always_inline]] inline void corner_in(std::vector<Vtx> &out, float x, float y, double z, std::uint32_t colour, float s, float t, float q, float fog, std::uint32_t si) {
    Vtx v;
    v.x = x, v.y = y;
    v.z = static_cast<float>(std::clamp(z, 0.0, g_zmax) * g_zscale);
    v.r = static_cast<float>(colour & 0xFFu), v.g = static_cast<float>((colour >> 8) & 0xFFu), v.b = static_cast<float>((colour >> 16) & 0xFFu), v.a = static_cast<float>(colour >> 24);
    v.s = s, v.t = t, v.q = q, v.fog = fog;
    v.si = si;
    out.push_back(v);
}
int g_corner_mode = -1;  // 0 old, 1 new, 2 ab, 3 abv
std::uint64_t g_corner_checked = 0, g_corner_bad = 0, g_corner_told = 0;
bool g_corner_new_now = true;

// the smallest and largest alpha of a shape's texture, from the cache's reduction pass over the decoded copy
// (hwcache::alpha_ranges), by global setup index. Used by a second plan of the same frame (PS2_GPU_HW_ALPHA_RANGE=1 with PS2_GPU_HW_CACHE=1).
struct AlphaRange {
    bool known = false;
    std::uint8_t lo = 0, hi = 255;
};
std::vector<AlphaRange> g_range;
bool g_range_on = false;
std::uint64_t g_narrow_pass = 0, g_narrow_fail = 0, g_narrow_tried = 0;

// Does the shape's alpha test pass for every pixel (1), fail for every pixel (-1) or depend on the pixel (0)? The pixel alpha follows the texture function from the vertex alpha
// (smallest and largest of the shape's corners, the interpolation stays between) and the texture's alpha range; every step is monotone, so the ends of the range decide.
int alpha_outcome(const std::uint32_t *s, const std::uint32_t *r, int kind, const AlphaRange &tr) {
    const std::uint32_t flags = s[0], modes = s[7], aref = s[8], atst = modes & 7u;
    int vlo = 255, vhi = 0;
    for (int k = 0; k < (kind == 0 ? 3 : 1); ++k) {
        const int a = static_cast<int>((kind == 0 ? r[12 + k] : r[13]) >> 24);
        vlo = std::min(vlo, a), vhi = std::max(vhi, a);
    }
    int lo = vlo, hi = vhi;
    if ((flags & 2u) && (flags & 8192u)) {  // the texture's alpha takes part
        if (!tr.known) return 0;
        const int tlo = tr.lo, thi = tr.hi;
        switch ((modes >> 20) & 3u) {
        case 0: lo = std::clamp((tlo * vlo) >> 7, 0, 255), hi = std::clamp((thi * vhi) >> 7, 0, 255); break;
        case 2: lo = std::clamp(tlo + vlo, 0, 255), hi = std::clamp(thi + vhi, 0, 255); break;
        default: lo = tlo, hi = thi; break;
        }
    }
    const int ref = static_cast<int>(aref);
    const auto test = [&](int a) {
        switch (atst) {
        case 2: return a < ref;
        case 3: return a <= ref;
        case 4: return a == ref;
        case 5: return a >= ref;
        case 6: return a > ref;
        default: return a != ref;
        }
    };
    if (atst == 4 || atst == 7) {
        const bool inside = ref >= lo && ref <= hi;
        const bool single = lo == hi;
        if (atst == 4) return !inside ? -1 : single ? 1 : 0;
        return !inside ? 1 : single ? -1 : 0;
    }
    const bool a = test(lo), b = test(hi);
    return a && b ? 1 : (!a && !b ? -1 : 0);
}

// ---- the processor-side record of palette alpha. The palettes live in graphics memory on the card and the processor holds no copy; what it can see is the stream
// of writers (gpu.cpp's hooks pal_upload, pal_write, pal_clut, pal_state, all in the order the game wrote them). It keeps, for every word of memory, the alpha byte of the last small PSMCT32 upload that
// wrote it, plus a sequence number; a draw or copy over a page, a bigger upload or any other format bumps the page's own sequence, and a word whose number is not newer than its page's is unknown.
// A palette load reads its 256 (or 16) entries from this record and keeps (smallest, largest alpha) for each 16 entries of the palette slot it makes. A setup whose texture alpha is one of
// these ranges can be proved to pass its alpha test (alpha_outcome): the shape then needs no split draw and no independence check. Unknown stays what it was: the split draws and the check.
namespace pal {
constexpr std::uint32_t kWords = 1u << 20, kSlots = 2048;
bool on = true;  // PS2_GPU_HW_PAL=0 turns the record off (every range unknown)
struct Grp {
    std::uint8_t lo = 0, hi = 255, known = 0;
};
struct Rec {
    Grp g[32];
    std::uint32_t uid = 0;  // changes with every load into the slot: a cached range is valid for one uid
};
std::vector<std::uint32_t> wseq;
std::vector<std::uint8_t> walpha;
std::vector<Rec> rec;
std::uint32_t pgseq[512] = {};
std::uint32_t ev = 1, uid_next = 1;
std::uint64_t n_loads = 0, n_loads_known = 0, n_shapes_tried = 0, n_shapes_pass = 0, n_setups = 0, n_setups_known = 0;
void ensure() {
    if (!wseq.empty()) return;
    wseq.assign(kWords, 0);
    walpha.assign(kWords, 0);
    rec.assign(kSlots, Rec());
}
inline bool word_known(std::uint32_t w) { return wseq[w] > pgseq[(w >> 11) & 511u]; }
}  // namespace pal

// The alpha range of the palette a setup's texture reads (known = false when the setup has no 8-bit or 4-bit palette in 32-bit colours, or any of its entries is not known).
AlphaRange pal_range(const std::uint32_t *s, std::uint32_t &uid) {
    AlphaRange r;
    uid = 0;
    if (!pal::on || pal::wseq.empty() || s[16] != 0u || s[22] >= pal::kSlots) return r;
    const pal::Rec &c = pal::rec[s[22]];
    uid = c.uid;
    const std::uint32_t psm = s[14];
    std::uint32_t first = 0, count = 0;
    if (psm == 0x13 || psm == 0x1B) first = 0, count = 16;
    else if (psm == 0x14 || psm == 0x24 || psm == 0x2C) first = s[17] & 15u, count = 1;
    else return r;
    std::uint8_t lo = 255, hi = 0;
    for (std::uint32_t k = first; k < first + count; ++k) {
        if (!c.g[k].known) return r;
        lo = std::min(lo, c.g[k].lo), hi = std::max(hi, c.g[k].hi);
    }
    static const int margin = std::atoi(os::env("PS2_GPU_HW_PAL_MARGIN").c_str());  // debugging aid: widen the range by this much
    r.known = true, r.lo = static_cast<std::uint8_t>(std::max(0, static_cast<int>(lo) - margin)), r.hi = static_cast<std::uint8_t>(std::min(255, static_cast<int>(hi) + margin));
    return r;
}
// The shape's alpha test passes for every pixel (the palette range and the shape's vertex alphas decide it, see alpha_outcome).
inline bool shape_passes(const std::uint32_t *s, const std::uint32_t *r, const AlphaRange &rng) { return alpha_outcome(s, r, static_cast<int>(r[1] & 3u), rng) == 1; }
// What a draw's look is the id of (live_route answers it to draw()): the look as classify() gave it, and the look of the same setup without its alpha test (-1: none) for the shapes that pass it.
struct PreSet {
    int orig = -1, alt = -1;
    AlphaRange rng;
};
std::vector<PreSet> g_pre_sets;
int pre_set_id(int orig, int alt, const AlphaRange &rng) {
    for (std::size_t i = 0; i < g_pre_sets.size(); ++i) {
        const PreSet &p = g_pre_sets[i];
        if (p.orig == orig && p.alt == alt && p.rng.known == rng.known && p.rng.lo == rng.lo && p.rng.hi == rng.hi) return static_cast<int>(i);
    }
    g_pre_sets.push_back({orig, alt, rng});
    return static_cast<int>(g_pre_sets.size() - 1);
}
inline std::uint32_t pal_uid(const std::uint32_t *s) { return (pal::on && !pal::rec.empty() && s[22] < pal::kSlots) ? pal::rec[s[22]].uid : 0u; }

}  // namespace

namespace {

// ---------------------------------------------------------------- the deko3d objects of the card path
DekoCtx g_ctx{};
constexpr std::uint32_t kDescs = 1024;  // image descriptor slots (three per picture: colour, depth, shadow copy)
constexpr std::uint32_t kRing = 16;     // the card's per-submit data blocks, one per painter command slot
constexpr std::uint32_t kViewBytes = 256;

struct DekoImg {
    DkMemBlock mem = nullptr;
    DkImage img{};
    DkImageView view{};
    std::uint32_t desc = ~0u;
    explicit operator bool() const { return mem != nullptr; }
};

struct Block {
    DkMemBlock mem = nullptr;
    std::uint8_t *cpu = nullptr;
    DkGpuAddr addr = 0;
    std::uint64_t cap = 0;
};

struct Gpu {
    bool ok = false;
    DkMemBlock code = nullptr;
    DkShader fs_wrap{}, wrap_resolve{};
    DkShader fs_pal{};
    bool fs_pal_ok = false;
    DkShader fs_dual_pal{};
    bool fs_dual_pal_ok = false;
    DkShader fs_pal_bl{}, fs_pal_pt{};
    bool fs_pal_bl_ok = false, fs_pal_pt_ok = false;
    DkShader vs{}, fs{}, fs_dual{}, full_vs{}, load_z_fs{}, load_c_fs{}, store{}, store_z{}, display{};
    DkMemBlock desc_mem = nullptr;  // kDescs image descriptors, then one sampler descriptor
    DkImageDescriptor *img_desc = nullptr;
    DkSamplerDescriptor *smp_desc = nullptr;
    DkGpuAddr img_desc_addr = 0, smp_desc_addr = 0;
    std::vector<std::uint32_t> free_desc;
    DkMemBlock view_mem = nullptr;  // the draw shaders' View block, written in-stream by push constants
    DkGpuAddr view_addr = 0;
    DkMemBlock idx_mem = nullptr;   // compute dispatch-index slots (slot k holds k, 256 B each): the painter's pattern for the Dispatch uniform
    DkGpuAddr idx_addr = 0;
    std::uint32_t idx_records = 0;
    Block ring[kRing];
    DkGpuAddr vaddr = 0, saddr = 0, paddr = 0;  // this submit's vertices, setups, parameters
    std::uint32_t vsize = 0, ssize = 0, psize = 0;
    DekoImg dummy;
} g_gpu;

DkMemBlock make_mem(std::uint64_t size, std::uint32_t flags) {
    DkMemBlockMaker m;
    dkMemBlockMakerDefaults(&m, g_ctx.device, static_cast<std::uint32_t>((size + DK_MEMBLOCK_ALIGNMENT - 1) & ~static_cast<std::uint64_t>(DK_MEMBLOCK_ALIGNMENT - 1)));
    m.flags = flags;
    return dkMemBlockCreate(&m);
}

std::uint32_t g_img_extra = 0;  // extra memory block flags for the next make_img
bool make_img(DekoImg &d, int w, int h, DkImageFormat fmt, std::uint32_t flags) {
    if (g_gpu.free_desc.empty()) return false;
    DkImageLayoutMaker lm;
    dkImageLayoutMakerDefaults(&lm, g_ctx.device);
    lm.flags = flags;
    lm.format = fmt;
    lm.dimensions[0] = static_cast<std::uint32_t>(w);
    lm.dimensions[1] = static_cast<std::uint32_t>(h);
    DkImageLayout layout;
    dkImageLayoutInitialize(&layout, &lm);
    const std::uint64_t align = dkImageLayoutGetAlignment(&layout);
    const std::uint64_t size = (dkImageLayoutGetSize(&layout) + align - 1) & ~(align - 1);
    d.mem = make_mem(size, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image | g_img_extra);
    if (!d.mem) return false;
    dkImageInitialize(&d.img, &layout, d.mem, 0);
    dkImageViewDefaults(&d.view, &d.img);
    d.desc = g_gpu.free_desc.back();
    g_gpu.free_desc.pop_back();
    dkImageDescriptorInitialize(&g_gpu.img_desc[d.desc], &d.view, false, false);
    return true;
}

void free_img(DekoImg &d) {
    if (d.mem) dkMemBlockDestroy(d.mem);
    if (d.desc != ~0u) g_gpu.free_desc.push_back(d.desc);
    d = DekoImg();
}

// the key of a draw state (blend, depth, mask, the shader's modes); the card's state is set again only when it changes
std::uint32_t pipe_key(const Look &l, bool depth_only, bool alpha_only) {
    const bool dual = g_dual && l.alpha_two && !depth_only && !alpha_only;
    return (l.blend ? 1u : 0u) | (l.src << 1) | (l.dst << 4) | (l.op << 7) | (l.ztest << 9) | ((l.zwrite ? 1u : 0u) << 11) | (l.mask << 12) | ((l.two_pass ? 1u : 0u) << 16) | ((depth_only ? 1u : 0u) << 17) | ((alpha_only ? 1u : 0u) << 18) | ((dual ? 1u : 0u) << 19) | (l.premul << 20) | ((l.fix ? 1u : 0u) << 22) | ((l.wrap ? 1u : 0u) << 23);
}
std::set<std::uint32_t> g_pending;  // always empty here (no background pipelines)
std::uint64_t g_async_ready = 0, g_async_done = 0, g_async_failed = 0;
void drain_pipelines() {}

bool load_shaders(const char *dir) {
    constexpr std::uint32_t kCode = 256 * 1024;
    g_gpu.code = make_mem(kCode, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code);
    if (!g_gpu.code) return false;
    auto *code = static_cast<std::uint8_t *>(dkMemBlockGetCpuAddr(g_gpu.code));
    std::uint32_t offset = 0;
    const auto load = [&](const char *name, DkShader *out) {
        const std::string path = std::string(dir) + "/" + name + ".dksh";
        std::FILE *f = std::fopen(path.c_str(), "rb");
        if (!f) {
            std::fprintf(stderr, "[hw-live] cannot open %s\n", path.c_str());
            return false;
        }
        std::fseek(f, 0, SEEK_END);
        const long size = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        offset = (offset + DK_SHADER_CODE_ALIGNMENT - 1) & ~(DK_SHADER_CODE_ALIGNMENT - 1);
        const bool ok = size > 0 && offset + static_cast<std::uint32_t>(size) + DK_SHADER_CODE_UNUSABLE_SIZE <= kCode && std::fread(code + offset, 1, static_cast<std::size_t>(size), f) == static_cast<std::size_t>(size);
        std::fclose(f);
        if (!ok) {
            std::fprintf(stderr, "[hw-live] cannot load %s\n", path.c_str());
            return false;
        }
        DkShaderMaker maker;
        dkShaderMakerDefaults(&maker, g_gpu.code, offset);
        dkShaderInitialize(out, &maker);
        offset += static_cast<std::uint32_t>(size);
        return true;
    };
    {
        const std::string pp = std::string(dir) + "/card_fs_pal.dksh";
        if (std::FILE *pf = std::fopen(pp.c_str(), "rb")) { std::fclose(pf); g_gpu.fs_pal_ok = load("card_fs_pal", &g_gpu.fs_pal); }
        const std::string dp = std::string(dir) + "/card_fs_dual_pal.dksh";
        if (std::FILE *pf = std::fopen(dp.c_str(), "rb")) { std::fclose(pf); g_gpu.fs_dual_pal_ok = load("card_fs_dual_pal", &g_gpu.fs_dual_pal); }
        std::fprintf(stderr, "[hw-live] card_fs_dual_pal %s\n", g_gpu.fs_dual_pal_ok ? "loaded" : "absent");
        { const std::string bp = std::string(dir) + "/card_fs_pal_bl.dksh"; if (std::FILE *pf = std::fopen(bp.c_str(), "rb")) { std::fclose(pf); g_gpu.fs_pal_bl_ok = load("card_fs_pal_bl", &g_gpu.fs_pal_bl); } }
        { const std::string tp = std::string(dir) + "/card_fs_pal_pt.dksh"; if (std::FILE *pf = std::fopen(tp.c_str(), "rb")) { std::fclose(pf); g_gpu.fs_pal_pt_ok = load("card_fs_pal_pt", &g_gpu.fs_pal_pt); } }
        std::fprintf(stderr, "[hw-live] card_fs_pal_bl %d pt %d\n", g_gpu.fs_pal_bl_ok ? 1 : 0, g_gpu.fs_pal_pt_ok ? 1 : 0);
        std::fprintf(stderr, "[hw-live] card_fs_pal %s\n", g_gpu.fs_pal_ok ? "loaded" : "absent");
    }
    return load("card_vs", &g_gpu.vs) && load("card_fs", &g_gpu.fs) && load("card_fs_dual", &g_gpu.fs_dual) && load("full_vs", &g_gpu.full_vs) && load("load_z_fs", &g_gpu.load_z_fs) &&
           load("load_c_fs", &g_gpu.load_c_fs) && load("card_store", &g_gpu.store) && load("card_store_z", &g_gpu.store_z) && load("card_display", &g_gpu.display) && ((g_wrapadd = os::env("PS2_GPU_HW_WRAPADD") != "0" && load("card_fs_wrap", &g_gpu.fs_wrap) && load("wrap_resolve_fs", &g_gpu.wrap_resolve)), true);
}

bool ensure_idx(std::uint32_t want) {
    if (want <= g_gpu.idx_records && g_gpu.idx_mem) return true;
    std::uint32_t cap = g_gpu.idx_records ? g_gpu.idx_records : 1024;
    while (cap < want) cap *= 2;
    if (g_gpu.idx_mem) dkQueueWaitIdle(g_ctx.queue);  // a queued list may still bind the old block
    DkMemBlock fresh = make_mem(static_cast<std::uint64_t>(cap) * 256, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    if (!fresh) return false;
    auto *slots = static_cast<std::uint32_t *>(dkMemBlockGetCpuAddr(fresh));
    std::memset(slots, 0, static_cast<std::uint64_t>(cap) * 256);
    for (std::uint32_t k = 0; k < cap; ++k) slots[k * 64] = k;
    if (g_gpu.idx_mem) dkMemBlockDestroy(g_gpu.idx_mem);
    g_gpu.idx_mem = fresh;
    g_gpu.idx_addr = dkMemBlockGetGpuAddr(fresh);
    g_gpu.idx_records = cap;
    return true;
}

bool build_gpu(const DekoCtx &c) {
    g_ctx = c;
    if (!load_shaders(c.shader_dir ? c.shader_dir : "/switch/cttr-ps2/shaders")) return false;
    const std::uint64_t desc_bytes = static_cast<std::uint64_t>(kDescs) * sizeof(DkImageDescriptor) + sizeof(DkSamplerDescriptor) + 256;
    g_gpu.desc_mem = make_mem(desc_bytes, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    if (!g_gpu.desc_mem) return false;
    auto *base = static_cast<std::uint8_t *>(dkMemBlockGetCpuAddr(g_gpu.desc_mem));
    std::memset(base, 0, desc_bytes);
    g_gpu.img_desc = reinterpret_cast<DkImageDescriptor *>(base);
    g_gpu.img_desc_addr = dkMemBlockGetGpuAddr(g_gpu.desc_mem);
    const std::uint64_t smp_off = (static_cast<std::uint64_t>(kDescs) * sizeof(DkImageDescriptor) + 255) & ~std::uint64_t(255);
    g_gpu.smp_desc = reinterpret_cast<DkSamplerDescriptor *>(base + smp_off);
    g_gpu.smp_desc_addr = g_gpu.img_desc_addr + smp_off;
    DkSampler s;
    dkSamplerDefaults(&s);
    s.wrapMode[0] = s.wrapMode[1] = s.wrapMode[2] = DkWrapMode_ClampToEdge;
    dkSamplerDescriptorInitialize(g_gpu.smp_desc, &s);
    for (std::uint32_t i = kDescs; i-- > 0;) g_gpu.free_desc.push_back(i);
    g_gpu.view_mem = make_mem(4096, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    if (!g_gpu.view_mem) return false;
    std::memset(dkMemBlockGetCpuAddr(g_gpu.view_mem), 0, 4096);
    g_gpu.view_addr = dkMemBlockGetGpuAddr(g_gpu.view_mem);
    if (!ensure_idx(1024)) return false;
    if (!make_img(g_gpu.dummy, 8, 8, DkImageFormat_RGBA8_Unorm, 0)) return false;
    g_gpu.ok = true;
    return true;
}

}  // namespace


bool match() { return false; }
bool left_out(const std::uint32_t *, const std::uint32_t *) { return false; }
bool class_enabled() { return false; }
int class_count() { return 0; }
const char *class_name(int) { return ""; }
bool class_is_hardware(int) { return false; }
int shape_class(const std::uint32_t *, const std::uint32_t *) { return 0; }
bool diff_enabled() { return false; }
DiffResult &diff_result() {
    static DiffResult r;
    return r;
}
void run(Context &, std::vector<Sub> &, unsigned, void (*)(), void (*)(const char *)) {}
namespace live {

using Pg = std::bitset<512>;

bool inter(const Rect &a, const Rect &b) { return !a.empty() && !b.empty() && a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1; }
bool covers(const Rect &a, const Rect &b) { return !a.empty() && !b.empty() && a.x0 <= b.x0 && a.y0 <= b.y0 && a.x1 >= b.x1 && a.y1 >= b.y1; }
Rect unite(Rect a, const Rect &b) {
    if (!b.empty()) a.add(b.x0, b.y0, b.x1, b.y1);
    return a;
}

// The GPU objects of one size of one target. Work that is already in the list keeps pointing at the Gen it was made for when the target grows.
struct Gen {
    int w = 0, h = 0;
    std::uint64_t id = 0;
    DekoImg color, depth;
    DekoImg accum;   // RGBA32F sums of a wrap-around add batch (zero between batches; made on first use)
    DekoImg shadow;  // a copy of a box of the colour picture, for batches that sample the picture they draw on (made on first use)
    ~Gen() {
        free_img(accum);
        free_img(shadow);
        free_img(depth);
        free_img(color);
    }
};

struct Tgt {
    std::uint32_t fbp = 0, fbw = 0, fpsm = 0;
    bool paired = false;                // the depth picture belongs to the depth buffer (zbp, zpsm)
    std::uint32_t zbp = 0, zpsm = 0;
    std::uint32_t fmt[kSetupWords] = {};  // a setup of this target's batches: the format words the load and store shaders read
    std::unique_ptr<Gen> g;
    Rect valid, stale, drawn, zvalid, zstale, zdrawn;
    Pg pages, dpages, zpages, zdpages;  // pages of memory the rectangles above cover (valid, drawn; the depth's valid, drawn)
    std::uint64_t used = 0;
    std::uint32_t seq = 0, zseq = 0;    // the order of the last colour and depth draw, so write-backs keep the chip's order
    std::uint64_t sync_serial = ~0ull;  // the submit for which sync_rec is a copy of `fmt` in the setups buffer
    std::uint32_t sync_rec = 0;
};

struct LOp {
    enum Kind { Load, Store, StoreZ, LoadZ, Draw, Display, Copy, WrapResolve } kind = Load;
    bool wrap = false;        // Draw: the shapes go to the sum picture (WrapResolve adds it to the colours after)
    std::uint32_t after = 0;  // number of compute commands of the submit that run before it
    Gen *g = nullptr;
    Gen *src = nullptr;       // Draw: the picture the shapes marked in setup word 41 sample (g itself: its shadow copy), or none
    std::uint32_t param = 0, x = 0, y = 0, run_first = 0, run_count = 0;
    std::uint32_t rect[4] = {};  // LoadZ, Copy: x, y, width, height
};

struct Stats {
    std::uint64_t card_batches = 0, card_shapes = 0, painter_batches = 0, painter_shapes = 0, runs = 0, draws = 0;
    std::uint64_t loads = 0, load_px = 0, stores = 0, store_px = 0, store_zs = 0, load_zs = 0, growths = 0, evictions = 0, display_card = 0, display_memory = 0, state_drops = 0;
    std::uint64_t by_reader = 0, by_writer = 0, by_overlap = 0, by_read = 0, by_load = 0, by_grow = 0, by_painter = 0, by_eager = 0, by_other = 0;
    std::uint64_t fallbacks = 0;
    std::uint64_t fed_other = 0, fed_self = 0, copy_px = 0, fed_refused = 0, top_byte_kept = 0;  // batches that sampled another picture, or a copy of their own, instead of a write-back; refused: a picture was there but a rule said no
    std::map<std::string, std::uint64_t> refused;
    std::map<std::string, std::pair<std::uint64_t, std::uint64_t>> kinds;  // PS2_GPU_HW_LOG=1: what the card draws (target, depth use, texture, blend), batches and shapes
};

struct Live {
    bool on = false;
    std::vector<std::unique_ptr<Tgt>> targets;
    std::vector<std::unique_ptr<Gen>> retired;
    std::deque<std::pair<std::uint64_t, std::unique_ptr<Gen>>> graveyard;  // retired pictures the card may still be using: freed kRing + 2 submits later
    std::vector<Vtx> vertices;
    std::vector<std::uint32_t> setups;                   // kHwSetup words per record: the batches' setups, then the copies the sync shaders read
    std::vector<std::array<std::uint32_t, 64>> params;   // 256 bytes each
    std::vector<Run> runs;
    std::vector<LOp> ops;
    std::size_t cursor = 0;
    std::uint32_t at = 0;                                // compute commands queued so far in this submit (set by gpu.cpp before every call)
    std::uint64_t serial = 1, use = 0, render_gen = 1;
    std::uint32_t seq = 0;
    std::uint64_t bytes = 0, cap_bytes = 192ull << 20;
    std::map<std::uint64_t, std::pair<int, std::uint64_t>> heights;  // (fbp, fbw, fpsm) -> the tallest picture seen and when ("height memory")
    Stats st;
} LV;

std::uint32_t add_p(std::initializer_list<std::uint32_t> values) {
    std::array<std::uint32_t, 64> r{};
    std::size_t i = 0;
    for (std::uint32_t v : values) r[i++] = v;
    LV.params.push_back(r);
    return static_cast<std::uint32_t>(LV.params.size() - 1);
}

std::uint64_t g_before_draw[11] = {};  // PS2_GPU_HW_LOG=1: the op before each draw (kinds 0-5; 6-9: a draw, same/other picture, same/later point; 10: a copy)
LOp &push_op(LOp::Kind kind, Gen *g) {
    LV.ops.emplace_back();
    LOp &o = LV.ops.back();
    o.kind = kind;
    o.after = LV.at;
    o.g = g;
    return o;
}

// A copy of the target's format words in the setups buffer (the sync shaders read them from there); one per target and submit.
std::uint32_t sync_rec(Tgt &t) {
    if (t.sync_serial == LV.serial) return t.sync_rec;
    t.sync_rec = static_cast<std::uint32_t>(LV.setups.size() / kHwSetup);
    LV.setups.resize(LV.setups.size() + kHwSetup, 0);
    std::memcpy(LV.setups.data() + static_cast<std::size_t>(t.sync_rec) * kHwSetup, t.fmt, sizeof t.fmt);
    t.sync_serial = LV.serial;
    return t.sync_rec;
}

Rect clipped(const Gen &g, const Rect &r) {
    Rect d;
    if (!r.empty()) d.add(std::max(r.x0, 0), std::max(r.y0, 0), std::min(r.x1, g.w - 1), std::min(r.y1, g.h - 1));
    return d;
}

void sync_op(LOp::Kind kind, Tgt &t, const Rect &d) {
    LOp &o = push_op(kind, t.g.get());
    o.param = add_p({sync_rec(t) * kHwSetup, static_cast<std::uint32_t>(d.x0), static_cast<std::uint32_t>(d.y0), static_cast<std::uint32_t>(d.x1 - d.x0 + 1), static_cast<std::uint32_t>(d.y1 - d.y0 + 1)});
    o.x = static_cast<std::uint32_t>((d.x1 - d.x0 + 8) / 8);
    o.y = static_cast<std::uint32_t>((d.y1 - d.y0 + 8) / 8);
    if (kind == LOp::LoadZ) o.rect[0] = static_cast<std::uint32_t>(d.x0), o.rect[1] = static_cast<std::uint32_t>(d.y0), o.rect[2] = static_cast<std::uint32_t>(d.x1 - d.x0 + 1), o.rect[3] = static_cast<std::uint32_t>(d.y1 - d.y0 + 1);
}

// ---- write-backs: the card's picture goes to memory
void store_color(Tgt &t, std::uint64_t &why) {
    const Rect d = t.g ? clipped(*t.g, t.drawn) : Rect();
    if (!d.empty()) {
        sync_op(LOp::Store, t, d);
        ++LV.st.stores, ++why;
        LV.st.store_px += static_cast<std::uint64_t>(d.x1 - d.x0 + 1) * (d.y1 - d.y0 + 1);
        if (g_log) std::fprintf(stderr, "[hw-live] store colour fbp %u fbw %u psm %02X %d,%d-%d,%d\n", t.fbp, t.fbw, t.fpsm, d.x0, d.y0, d.x1, d.y1);
    }
    t.drawn = Rect();
    t.dpages.reset();
}

void store_depth(Tgt &t, std::uint64_t &why) {
    const Rect d = t.g ? clipped(*t.g, t.zdrawn) : Rect();
    if (!d.empty()) {
        sync_op(LOp::StoreZ, t, d);
        ++LV.st.store_zs, ++why;
        if (g_log) std::fprintf(stderr, "[hw-live] store depth zbp %u psm %02X %d,%d-%d,%d\n", t.zbp, t.zpsm, d.x0, d.y0, d.x1, d.y1);
    }
    t.zdrawn = Rect();
    t.zdpages.reset();
}

// Everything the card holds newer in these pages of memory goes back, in the order the chip drew it, except the pictures `skip(target, kind)` (kind 0 colour, 1 depth) leaves on the card.
template <class Skip>
void write_back_if(const Pg &p, std::uint64_t &why, Skip skip) {
    struct E {
        std::uint32_t seq;
        int kind;
        Tgt *t;
    };
    std::vector<E> v;
    for (auto &t : LV.targets) {
        if (!t->drawn.empty() && (t->dpages & p).any() && !skip(*t, 0)) v.push_back({t->seq, 0, t.get()});
        if (!t->zdrawn.empty() && (t->zdpages & p).any() && !skip(*t, 1)) v.push_back({t->zseq, 1, t.get()});
    }
    std::sort(v.begin(), v.end(), [](const E &a, const E &b) { return a.seq != b.seq ? a.seq < b.seq : a.kind < b.kind; });
    for (const E &e : v) e.kind == 0 ? store_color(*e.t, why) : store_depth(*e.t, why);
}

// `keep`: the colour picture of that target stays on the card.
void write_back(const Pg &p, std::uint64_t &why, const Tgt *keep = nullptr) {
    write_back_if(p, why, [keep](const Tgt &t, int kind) { return kind == 0 && &t == keep; });
}

void store_all(Tgt &t, std::uint64_t &why) {
    if (t.seq <= t.zseq) {
        store_color(t, why);
        store_depth(t, why);
    } else {
        store_depth(t, why);
        store_color(t, why);
    }
}

void forget_color(Tgt &t) {
    t.valid = t.stale = t.drawn = Rect();
    t.pages.reset();
    t.dpages.reset();
}
void forget_depth(Tgt &t) {
    t.zvalid = t.zstale = t.zdrawn = Rect();
    t.zpages.reset();
    t.zdpages.reset();
}

// ---- the GPU objects of a target
std::unique_ptr<Gen> make_gen(int w, int h) {
    auto g = std::make_unique<Gen>();
    static std::uint64_t ids = 0;
    g->w = w, g->h = h, g->id = ++ids;
    if (!make_img(g->color, w, h, DkImageFormat_RGBA8_Unorm, DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine) || !make_img(g->depth, w, h, DkImageFormat_ZF32, DkImageFlags_UsageRender))
        std::fprintf(stderr, "[hw-live] could not make a %dx%d picture (descriptors left %zu)\n", w, h, g_gpu.free_desc.size());
    LV.bytes += static_cast<std::uint64_t>(w) * h * 8;
    return g;
}

void make_shadow(Gen &g) {
    if (g.shadow.mem) return;
    if (!make_img(g.shadow, g.w, g.h, DkImageFormat_RGBA8_Unorm, DkImageFlags_Usage2DEngine))
        std::fprintf(stderr, "[hw-live] could not make a %dx%d shadow picture\n", g.w, g.h);
    LV.bytes += static_cast<std::uint64_t>(g.w) * g.h * 4;
}

void make_accum(Gen &g, bool half) {  // half: RGBA16F (a 16-bit picture: terms below 32, exact for 66 full terms)
    if (g.accum.mem) return;
    g_img_extra = DkMemBlockFlags_ZeroFillInit;
    if (!make_img(g.accum, g.w, g.h, half ? DkImageFormat_RGBA16_Float : DkImageFormat_RGBA32_Float, DkImageFlags_UsageRender))
        std::fprintf(stderr, "[hw-live] could not make a %dx%d sum picture\n", g.w, g.h);
    g_img_extra = 0;
    LV.bytes += static_cast<std::uint64_t>(g.w) * g.h * 16;  // counted as 16 bytes either way (retire takes the same)
}

void purge_src(std::uint64_t) {}  // no cached bind groups on deko3d

void retire(Tgt &t) {
    if (!t.g) return;
    if (t.g->shadow) LV.bytes -= static_cast<std::uint64_t>(t.g->w) * t.g->h * 4;
    if (t.g->accum) LV.bytes -= static_cast<std::uint64_t>(t.g->w) * t.g->h * 16;
    LV.bytes -= static_cast<std::uint64_t>(t.g->w) * t.g->h * 8;
    LV.retired.push_back(std::move(t.g));
}

// The rows the picture of a target needs: this batch's, rounded up to a page, or the tallest seen for this address in the last 600 frames.
std::uint32_t page_rows(std::uint32_t psm) { return (psm == 2 || psm == 0x0A) ? 64 : 32; }

void ensure_gen(Tgt &t, int need_h, std::uint64_t frame) {
    const int w = static_cast<int>(t.fbw * 64);
    const std::uint64_t key = (static_cast<std::uint64_t>(t.fbp) << 16) | (static_cast<std::uint64_t>(t.fbw) << 8) | t.fpsm;
    const int rows = static_cast<int>(page_rows(t.fpsm));
    int h = std::min(2048, (need_h + rows - 1) / rows * rows);
    if (const auto it = LV.heights.find(key); it != LV.heights.end() && frame < it->second.second + 600) h = std::max(h, it->second.first);
    if (t.g && t.g->h >= need_h && t.g->w == w) return;
    if (t.g) {  // growth: what the old picture holds newer goes to memory, the new picture is loaded from there
        ++LV.st.growths;
        store_all(t, LV.st.by_grow);
        retire(t);
        forget_color(t);
        forget_depth(t);
    }
    auto &slot = LV.heights[key];
    slot = {std::max(h, slot.first), frame};
    t.g = make_gen(w, std::max(h, t.g ? t.g->h : 0));
}

Tgt *find_target(std::uint32_t fbp, std::uint32_t fbw, std::uint32_t fpsm) {
    for (auto &t : LV.targets)
        if (t->fbp == fbp && t->fbw == fbw && t->fpsm == fpsm) return t.get();
    return nullptr;
}

void evict_for(Tgt *keep) {
    while (LV.bytes > LV.cap_bytes) {
        Tgt *old = nullptr;
        for (auto &t : LV.targets)
            if (t.get() != keep && t->g && (!old || t->used < old->used)) old = t.get();
        if (!old) return;
        ++LV.st.evictions;
        store_all(*old, LV.st.by_other);
        retire(*old);
        LV.targets.erase(std::remove_if(LV.targets.begin(), LV.targets.end(), [&](const std::unique_ptr<Tgt> &p) { return p.get() == old; }), LV.targets.end());
    }
}

Tgt &target_of(std::uint32_t fbp, std::uint32_t fbw, std::uint32_t fpsm, const std::uint32_t *setup) {
    if (Tgt *t = find_target(fbp, fbw, fpsm)) return *t;
    auto t = std::make_unique<Tgt>();
    t->fbp = fbp, t->fbw = fbw, t->fpsm = fpsm;
    std::memcpy(t->fmt, setup, sizeof t->fmt);
    LV.targets.push_back(std::move(t));
    return *LV.targets.back();
}

// Does the card take shapes drawn with this setup? Counted by the reason it does not.
std::uint64_t g_waited_routes = 0;  // setups the painter drew only because their pipelines were still being made
bool g_async_pipes = false;  // PS2_GPU_HW_ASYNC=0 builds a pipeline on first use and waits for it
bool g_route_waits = false;  // the last pipelines_ok answered false only because a pipeline is still being made
// 1 ready, 0 failed, -1 still being made
// deko3d state is dynamic: every look can be drawn at once, nothing is built ahead or in the background.
int pipe_state(const Look &, bool, bool) { return 1; }
bool pipelines_ok(const Look &) {
    g_route_waits = false;
    return true;
}
void load_pipeline_keys() {}

}  // namespace live

namespace live {

bool decodable_of(const std::uint32_t *s) {
    if (g_direct) return true;  // the draw shader reads textures from memory with the chip's own wrap rules: no decode limits
    if (!(s[0] & 2u)) return true;
    const std::uint32_t tw = s[15] & 0xFFu, th = s[15] >> 8, mu = (s[7] >> 24) & 3u, mv = (s[7] >> 26) & 3u;
    const auto inside = [](std::uint32_t mode, std::uint32_t region, std::uint32_t size) { return mode < 2 || ((region & 0x3FFu) < (1u << size) && (region >> 16) < (1u << size)); };
    return inside(mu, s[18], tw) && inside(mv, s[19], th);
}

Rect meet(const Rect &a, const Rect &b) {
    Rect r;
    if (inter(a, b)) r.add(std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::min(a.x1, b.x1), std::min(a.y1, b.y1));
    return r;
}

std::uint64_t area(const Rect &r) { return r.empty() ? 0 : static_cast<std::uint64_t>(r.x1 - r.x0 + 1) * static_cast<std::uint64_t>(r.y1 - r.y0 + 1); }

// One box of a colour picture loaded from memory, after whatever the card holds newer in those pages has gone back (`keep`: that picture's colour need not, see below).
void load_box(Tgt &t, const Rect &r, const Tgt *keep) {
    if (r.empty()) return;
    Pg pn;
    pages_of(t.fbp, t.fbw, t.fpsm, r.x0, r.y0, r.x1, r.y1, pn);
    write_back(pn, LV.st.by_load, keep);
    sync_op(LOp::Load, t, r);
    ++LV.st.loads;
    LV.st.load_px += area(r);
    t.pages |= pn;
}

// The colour picture of a target is made current in `need`. A stale part (memory is newer) is loaded again, after whatever the card holds newer in those pages has been
// written back, this picture's own included. A part that was never loaded makes the valid rectangle grow: only the new strips around the old valid rectangle are loaded
// (at most four boxes), and this picture's own drawn part needs no write-back for them, because it lies inside the old valid rectangle (a draw makes its box valid first)
// and a load reads only the pixels of its boxes. (Loading the whole grown rectangle would also write the picture back and, for 16-bit colour, cut what it holds to 5 bits.)
void make_current(Tgt &t, const Rect &need) {
    const bool grow = !covers(t.valid, need);
    if (!grow && !inter(t.stale, need)) return;
    if (!t.stale.empty()) load_box(t, meet(t.stale, t.valid), nullptr);
    t.stale = Rect();
    if (!grow) return;
    const Rect u = unite(t.valid, need), v = t.valid;
    if (v.empty()) {
        load_box(t, u, &t);
    } else {
        Rect top, bottom, left, right;
        if (u.y0 < v.y0) top.add(u.x0, u.y0, u.x1, v.y0 - 1);
        if (u.y1 > v.y1) bottom.add(u.x0, v.y1 + 1, u.x1, u.y1);
        if (u.x0 < v.x0) left.add(u.x0, v.y0, v.x0 - 1, v.y1);
        if (u.x1 > v.x1) right.add(v.x1 + 1, v.y0, u.x1, v.y1);
        load_box(t, top, &t);
        load_box(t, bottom, &t);
        load_box(t, left, &t);
        load_box(t, right, &t);
    }
    t.valid = u;
}

void make_current_z(Tgt &t, const Rect &need) {
    Rect from;
    bool grow = false;
    if (!covers(t.zvalid, need)) from = unite(t.zvalid, need), grow = true;
    else if (inter(t.zstale, need)) from = meet(t.zstale, t.zvalid);
    else return;
    if (!from.empty()) {
        Pg pn;
        pages_of(t.zbp, t.fbw, t.zpsm, from.x0, from.y0, from.x1, from.y1, pn);
        write_back(pn, LV.st.by_load);
        sync_op(LOp::LoadZ, t, from);
        ++LV.st.load_zs;
        t.zpages |= pn;
    }
    if (grow) t.zvalid = from;
    t.zstale = Rect();
}

// Does the batch hold a run (consecutive shapes of one look and one scissor, as batch() builds them) that needs the independence check and has more than g_indep_max shapes?
bool too_heavy(const LiveBatch &b, const std::vector<Look> &looks, std::uint32_t nset) {
    Look cl;
    bool open = false, flat = true;
    std::uint32_t sc0 = 0, sc1 = 0, shapes = 0, last_r0 = ~0u;
    std::uint64_t pix = 0;  // the pixels of the boxes of the run's shapes, what the check costs (about a nanosecond for each)
    float flat_z = 0;
    const auto heavy = [&] { return open && shapes > g_indep_max && pix > g_indep_pix && split_draws(cl) && cl.ztest != 0 && !(flat && cl.ztest <= 1); };
    for (std::uint32_t i = 0; i < b.prim_count; ++i) {
        const std::uint32_t *r = b.prims + static_cast<std::size_t>(i) * kPrimWords;
        if (r[0] >= nset) return false;  // the main loop refuses the batch
        const Look &l = looks[r[0]];
        if (l.skip) continue;
        if (!g_corner_new_now || !open || r[0] != last_r0) {
        last_r0 = r[0];
        const std::uint32_t *s = b.setups + static_cast<std::size_t>(r[0]) * kSetupWords;
        if (!open || !(cl == l) || s[10] != sc0 || s[11] != sc1) {
            if (heavy()) return true;
            cl = l, sc0 = s[10], sc1 = s[11], open = true, flat = true, shapes = 0, pix = 0;
        }
        }
        const float z = static_cast<float>(r[24]);
        if (++shapes == 1) flat_z = z;
        pix += static_cast<std::uint64_t>((r[3] & 0xFFFFu) - (r[2] & 0xFFFFu) + 1u) * ((r[3] >> 16) - (r[2] >> 16) + 1u);
        if (z != flat_z || ((r[1] & 3u) == 0 && (f(r[25]) != 0.0f || f(r[26]) != 0.0f))) flat = false;
        if (shapes > g_indep_max && pix > g_indep_pix && (!flat || cl.ztest > 1) && split_draws(cl) && cl.ztest != 0) return true;  // decided: a run that is not flat stays so
    }
    return heavy();
}

// classify() is a function of the setup words alone: remembered by content (a batch has one to three setups and the same few hundred recur every frame)
// a setup whose alpha test is decided per pixel and whose draw therefore splits (colour, then depth) may have shapes that pass it everywhere; those are drawn as the same setup
// without the test (one pass, no cut). `refinable` says the setup is worth looking at, `alt_look_of` gives the look without the test.
bool refinable(const std::uint32_t *s, const Look &l) {
    if (!l.ok || l.skip || !split_draws(l)) return false;
    const std::uint32_t atst = s[7] & 7u;
    static const std::string only_tbp = os::env("PS2_GPU_HW_PAL_TBP");  // debugging aid: only textures at these bases (comma separated) are refined
    if (!only_tbp.empty() && ("," + only_tbp + ",").find("," + std::to_string(s[12]) + ",") == std::string::npos) return false;
    static const std::string only_tfx = os::env("PS2_GPU_HW_PAL_TFX");  // debugging aid: only this texture function (0 modulate, 1 decal, 2 highlight, 3 highlight2) is refined
    if (!only_tfx.empty() && static_cast<std::uint32_t>(std::atoi(only_tfx.c_str())) != ((s[7] >> 20) & 3u)) return false;
    // Only the texture functions in which the texture's alpha alone is the pixel's alpha (decal, highlight 2) are refined. With modulate and highlight the vertex alpha takes part, and refining
    // those left 15 words of the ship's memory different from the strict reference (the strict-order run of the same build) that the range of the vertex alphas does not explain: not refined.
    static const bool vertex_too = os::env("PS2_GPU_HW_PAL_VERTEX") == "1";
    const std::uint32_t tfx = (s[7] >> 20) & 3u;
    if (!vertex_too && !((s[0] & 2u) && (s[0] & 8192u) && (tfx == 1 || tfx == 3))) return false;
    return (s[0] & 64u) && atst != 0 && atst != 1 && g_pal_refine;
}
bool alt_look_of(const std::uint32_t *s, Look &alt) {
    std::uint32_t c[kSetupWords];
    std::memcpy(c, s, sizeof c);
    c[0] &= ~64u;
    alt = classify(c, decodable_of(c));
    return alt.ok && !alt.skip && !split_draws(alt);
}
struct LookEntry {
    std::uint32_t words[kSetupWords];
    Look look;
    bool used = false;
    bool b2 = false;  // the BLEND2 block parity this entry was classified under (entry_of: a parity change is a cache miss)
    bool refine = false, has_alt = false;  // the setup can be refined; the refined look is usable (palette range known, pipelines ready)
    Look alt;
    AlphaRange rng;
    std::uint32_t uid = 0;  // the palette record the range was taken from
};
LookEntry g_look_cache[512];
void fill_alt(LookEntry &e, const std::uint32_t *s) {
    e.has_alt = false;
    e.rng = pal_range(s, e.uid);
    if (!((s[0] & 2u) && (s[0] & 8192u)) || e.rng.known) {  // the texture's alpha takes part: its range must be known
        Look alt;
        if (alt_look_of(s, alt)) {
            const bool w = g_route_waits;
            e.has_alt = pipelines_ok(alt);
            g_route_waits = w;
            if (e.has_alt) e.alt = alt;
        }
    }
}
const LookEntry &entry_of(const std::uint32_t *s) {
    // The look is a function of the setup words AND the BLEND2 block parity: the same setup classifies differently with the package on/off, so a parity change is a cache miss (else an OFF-block look would serve ON blocks and vice versa, and the in-boot A/B would measure nothing).
    const bool b2 = blend2_on();
    std::uint64_t h = 1469598103934665603ull;
    for (std::uint32_t i = 0; i < kSetupWords; ++i) h = (h ^ s[i]) * 1099511628211ull;
    LookEntry &e = g_look_cache[(h ^ (h >> 29)) & 511u];
    if (!e.used || e.b2 != b2 || std::memcmp(e.words, s, sizeof e.words) != 0) {
        std::memcpy(e.words, s, sizeof e.words);
        e.b2 = b2;
        e.look = classify(s, decodable_of(s));
        e.used = true;
        e.refine = refinable(s, e.look);
        if (e.refine) fill_alt(e, s);
        else e.has_alt = false;
    } else if (e.refine && e.uid != pal_uid(s)) {
        fill_alt(e, s);
    }
    return e;
}
const Look &look_of(const std::uint32_t *s) { return entry_of(s).look; }

// One batch of shapes, all of which the card takes: the work goes into the list. Returns false, having done nothing, when it cannot.
// ---- textures that are pictures the card holds
// A batch whose texture is a picture the card drew used to write that picture back to memory first and read memory. Instead the shapes sample the picture
// itself (another target) or a copy of the box they read, taken just before the draw (the target the batch draws on: a render pass cannot sample its own
// attachment). Both are exact: where the picture is current (inside `valid`, not `stale`) it holds what the write-back would have put in memory (the shader
// rebuilds the texel as memory holds it: 16-bit colour cut to 5/5/5/1), and the card reads its textures as they were before the batch either way (gpu.cpp
// cuts a batch where a shape would read what an earlier shape of it drew). The write-back is only put off: the picture stays newer than memory and goes back
// when something else reads that memory.
int g_feedback = 3;  // PS2_GPU_HW_FEEDBACK: bit 0 sample another target, bit 1 sample a copy of the own target (0 = off, write back as before; "other", "self")

// Same rule as the shader's target_raw: 32-bit textures from a 32-bit picture, 24-bit from 32- or 24-bit, 16-bit from the same 16-bit format, and the indices kept in the
// top byte of 32-bit words (8-bit, 4-bit low and high nibble: the same page layout as 32-bit colour) from a 32-bit picture's alpha. A 32-bit texture over a 24-bit picture
// would need the top byte, which the picture does not hold.
bool feed_format_ok(std::uint32_t fpsm, std::uint32_t tpsm) {
    if (fpsm == 0) return tpsm == 0 || tpsm == 1 || tpsm == 0x1B || tpsm == 0x24 || tpsm == 0x2C;
    if (fpsm == 1) return tpsm == 1;
    return (fpsm == 2 || fpsm == 0x0A) && tpsm == fpsm;
}

// The texels a setup's shapes can read (one more on each side for the bilinear taps), as the shader addresses them; false when it cannot be told (q <= 0, region repeat).
struct UsedTex {
    double u0 = 1e30, u1 = -1e30, v0 = 1e30, v1 = -1e30;
    bool bad = false, any = false;
};

bool used_rect(const std::uint32_t *s, const UsedTex &u, Rect &out) {
    if (u.bad || !u.any || u.u0 > u.u1) return false;
    const auto axis = [](double lo, double hi, std::uint32_t lg, std::uint32_t mode, std::uint32_t region, int &a, int &b) {
        if (mode == 3) return false;
        const int size = 1 << lg;
        a = static_cast<int>(std::floor(lo)) - 1;
        b = static_cast<int>(std::floor(hi)) + 1;
        if (mode == 0) {
            if (a < 0 || b >= size) a = 0, b = size - 1;  // wraps: the whole texture
        } else {
            const int mn = mode == 2 ? static_cast<int>(region & 0xFFFFu) : 0, mx = mode == 2 ? static_cast<int>(region >> 16) : size - 1;
            a = std::clamp(a, mn, mx), b = std::clamp(b, mn, mx);  // clamping is monotone
        }
        return true;
    };
    int ax, bx, ay, by;
    if (!axis(u.u0, u.u1, s[15] & 0xFFu, (s[7] >> 24) & 3u, s[18], ax, bx) || !axis(u.v0, u.v1, s[15] >> 8, (s[7] >> 26) & 3u, s[19], ay, by)) return false;
    out = Rect();
    out.add(ax, ay, bx, by);
    return true;
}

// Which picture (if any) the batch samples instead of a write-back; `fed` marks the setups that sample it, `copy_box` is the box to copy when it is the target T.
Tgt *pick_source(const LiveBatch &b, Tgt &T, std::vector<std::uint8_t> &fed, Rect &copy_box, Rect &need, Pg &out_pages) {
    const std::uint32_t nset = b.setup_count;
    Pg rp;
    for (std::uint32_t i = 0; i < b.read_count; ++i) rp |= pages_bytes(b.reads[2 * i], b.reads[2 * i + 1]);
    Tgt *S = nullptr;
    for (std::uint32_t i = 0; i < nset && !S; ++i) {
        const std::uint32_t *s = b.setups + static_cast<std::size_t>(i) * kSetupWords;
        if (!(s[0] & 2u)) continue;
        for (auto &t : LV.targets)
            if (t->g && !t->drawn.empty() && (t->dpages & rp).any() && t->fbp == s[12] && t->fbw == s[13] && feed_format_ok(t->fpsm, s[14])) {
                S = t.get();
                break;
            }
    }
    if (!S) {
        if (g_log) {  // PS2_GPU_HW_LOG=1: a picture the textures overlap that none of them is (another address, width or format)
            for (auto &t : LV.targets) {
                if (!t->g || t->drawn.empty() || !(t->dpages & rp).any()) continue;
                for (std::uint32_t i = 0; i < nset; ++i) {
                    const std::uint32_t *s = b.setups + static_cast<std::size_t>(i) * kSetupWords;
                    if (!(s[0] & 2u)) continue;
                    char key[200];
                    std::snprintf(key, sizeof key, "feedback not possible: texture %u/%u/%02X %ux%u over picture %u/%u/%02X%s", s[12], s[13], s[14], 1u << (s[15] & 0xFFu), 1u << (s[15] >> 8), t->fbp, t->fbw, t->fpsm, t.get() == &T ? " (self)" : "");
                    ++LV.st.kinds[key].first;
                }
            }
        }
        return nullptr;
    }
    const bool self = S == &T;
    if (!(g_feedback & (self ? 2 : 1))) return nullptr;
    static std::vector<UsedTex> used;
    used.assign(nset, UsedTex());
    for (std::uint32_t i = 0; i < b.prim_count; ++i) {  // the texture coordinates of every shape (the interpolated s/q lies between the corners' when q > 0)
        const std::uint32_t *r = b.prims + static_cast<std::size_t>(i) * kPrimWords;
        const std::uint32_t *s = b.setups + static_cast<std::size_t>(r[0]) * kSetupWords;
        if (!(s[0] & 2u)) continue;
        UsedTex &u = used[r[0]];
        u.any = true;
        const bool fst = (s[0] & 16u) != 0;
        const double sw = static_cast<double>(1u << (s[15] & 0xFFu)), sh = static_cast<double>(1u << (s[15] >> 8));
        const auto acc = [&](float sv, float tv, float qv) {
            double uu, vv;
            if (fst) uu = sv / 16.0, vv = tv / 16.0;
            else if (qv > 0.0f) uu = sv / qv * sw, vv = tv / qv * sh;
            else { u.bad = true; return; }
            if (!(uu > -1e9 && uu < 1e9 && vv > -1e9 && vv < 1e9)) { u.bad = true; return; }
            u.u0 = std::min(u.u0, uu), u.u1 = std::max(u.u1, uu), u.v0 = std::min(u.v0, vv), u.v1 = std::max(u.v1, vv);
        };
        if ((r[1] & 3u) == 0) {
            for (int k = 0; k < 3; ++k) acc(f(r[15 + 3 * k]), f(r[16 + 3 * k]), f(r[17 + 3 * k]));
        } else {
            acc(f(r[15]), f(r[16]), f(r[20]));
            acc(f(r[18]), f(r[19]), f(r[20]));
        }
    }
    const Gen &SG = *S->g;
    Pg used_pages;
    bool any = false;
    const auto refuse = [&](const char *why) -> Tgt * {
        ++LV.st.fed_refused;
        if (g_log) ++LV.st.kinds[std::string("feedback refused: ") + why].first;
        fed.assign(nset, 0);
        copy_box = need = Rect();
        out_pages.reset();
        return nullptr;
    };
    for (std::uint32_t i = 0; i < nset; ++i) {
        const std::uint32_t *s = b.setups + static_cast<std::size_t>(i) * kSetupWords;
        if (!(s[0] & 2u) || !used[i].any) continue;
        if (s[12] == S->fbp && s[13] == S->fbw && feed_format_ok(S->fpsm, s[14])) {
            Rect u;
            if (!used_rect(s, used[i], u)) return refuse("texel range unknown");
            // Texels inside the picture's texture are read from it (made current first: a part never loaded, or stale, is loaded from memory). Texels past its edge (the
            // one-texel margin of a strip at the bottom edge, a texture that reaches into the next buffer) are read from memory by the shader (setup word 41 bit 1); they
            // are none of this picture's pixels as long as their pages hold none of its drawn part (a texel right of the buffer's width lies in the next row of pages).
            Rect in;
            in.add(std::max(u.x0, 0), std::max(u.y0, 0), std::min(u.x1, SG.w - 1), std::min(u.y1, SG.h - 1));
            if (in.empty() || !covers(in, u)) {
                Rect parts[4];
                if (u.y1 >= SG.h) parts[0].add(u.x0, SG.h, u.x1, u.y1);
                if (u.x1 >= SG.w) parts[1].add(SG.w, u.y0, u.x1, std::min(u.y1, SG.h - 1));
                if (u.y0 < 0 || u.x0 < 0) return refuse("texels before the picture's origin");
                for (const Rect &p : parts)
                    if (!p.empty()) pages_of(s[12], s[13], s[14], p.x0, p.y0, p.x1, p.y1, out_pages);
                if ((out_pages & S->dpages).any()) return refuse("texels past the picture's edge lie in its drawn pages");
            }
            if (!in.empty()) {
                need = unite(need, in);
                pages_of(s[12], s[13], s[14], in.x0, in.y0, in.x1, in.y1, used_pages);
                if (self) copy_box = unite(copy_box, in);
            }
            fed[i] = 1;
            any = true;
        } else {  // another texture, read from memory: it must not need the picture in memory
            Pg fp;
            pages_of(s[12], s[13], s[14], 0, 0, static_cast<int>(1u << (s[15] & 0xFFu)) - 1, static_cast<int>(1u << (s[15] >> 8)) - 1, fp);
            if ((fp & S->dpages).any()) return refuse("another texture of the batch reads the picture's memory");
        }
    }
    if (!any) return refuse("no shape reads it");
    for (auto &t : LV.targets) {  // nothing else holds newer data in the pages read (the stale rule already says so; checked because it is cheap)
        if (!t->zdrawn.empty() && (t->zdpages & used_pages).any()) return refuse("a depth picture holds newer data there");
        if (t.get() != S && !t->drawn.empty() && (t->dpages & used_pages).any()) return refuse("another picture holds newer data there");
    }
    return S;
}

bool batch(const LiveBatch &b) {
    if (g_corner_mode < 0) { const std::string v = os::env("PS2_GPU_HW_CORNER"); g_corner_mode = v == "0" ? 0 : v == "ab" ? 2 : v == "abv" ? 3 : 1; }
    const std::uint64_t corner_presents = g_ctx.presents ? g_ctx.presents() : 0;
    g_corner_new_now = g_corner_mode == 1 || (g_corner_mode >= 2 && ((corner_presents / 300) & 1));
    const std::uint32_t nset = b.setup_count;
    g_zmax = b.zpsm == 0x30 ? 4294967295.0 : (b.zpsm == 0x32 || b.zpsm == 0x3A) ? 65535.0 : 16777215.0;  // the depth buffer's range (the painter clamps to it)
    g_zscale = b.zpsm == 0x30 ? 1.0 / 4294967296.0 : 1.0 / 16777216.0;
    static std::vector<Look> looks, alts;
    static std::vector<AlphaRange> rngs;
    static std::vector<std::uint8_t> has_alt;
    looks.resize(nset), alts.resize(nset), rngs.resize(nset), has_alt.resize(nset);
    for (std::uint32_t i = 0; i < nset; ++i) {
        const LookEntry &e = entry_of(b.setups + static_cast<std::size_t>(i) * kSetupWords);
        looks[i] = e.look, has_alt[i] = e.has_alt ? 1 : 0;
        if (e.has_alt) alts[i] = e.alt, rngs[i] = e.rng;
    }
    const auto look_for = [&](const std::uint32_t *r) -> const Look & {  // the look of this shape: its setup's, or the setup's without the alpha test when the test is proved to pass
        if (has_alt[r[0]]) {
            ++pal::n_shapes_tried;
            if (shape_passes(b.setups + static_cast<std::size_t>(r[0]) * kSetupWords, r, rngs[r[0]])) {
                ++pal::n_shapes_pass;
                if (g_log) {
                    const std::uint32_t *sw = b.setups + static_cast<std::size_t>(r[0]) * kSetupWords;
                    char key[160];
                    std::snprintf(key, sizeof key, "refined: tbp %u psm %02X tme %u tcc %u atst %u afail %u aref %u tfx %u kind %u range %d..%d", sw[12], sw[14], sw[0] & 2u, (sw[0] >> 13) & 1u, sw[7] & 7u, (sw[7] >> 4) & 3u, sw[8], (sw[7] >> 20) & 3u, r[1] & 3u, rngs[r[0]].known ? rngs[r[0]].lo : -1, rngs[r[0]].known ? rngs[r[0]].hi : -1);
                    ++LV.st.kinds[key].second;
                }
                return alts[r[0]];
            }
        }
        return looks[r[0]];
    };
    if (g_indep && g_indep_max != ~0u && too_heavy(b, looks, nset)) {  // a run that needs the exact check and is too long for it: the painter takes the batch (looked for first: it stops at the first shape that decides)
        ++g_heavy_batches;
        g_heavy_shapes += b.prim_count;
        return false;
    }
    bool need_z = false, zw = false, any_draw = false;
    for (std::uint32_t i = 0; i < b.prim_count; ++i) {
        const std::uint32_t *r = b.prims + static_cast<std::size_t>(i) * kPrimWords;
        if ((r[1] & 3u) > 1 || r[0] >= nset) return false;
        const Look &l = looks[r[0]];
        if (!l.ok) return false;
        if (l.skip) continue;
        any_draw = true;
        if (l.zwrite) zw = true;
        if (l.zwrite || l.ztest != 0) need_z = true;
    }
    bool any_wrap = false, all_wrap = true;
    std::uint32_t wrap_set = 0;
    for (std::uint32_t i = 0; i < b.prim_count; ++i) {  // C1b: a wrap-around add batch, per-shape alpha -- the resolve reads each texel's alpha from the sum picture (last shape wins, the chip's rule)
        const std::uint32_t *r = b.prims + static_cast<std::size_t>(i) * kPrimWords;
        const Look &l = looks[r[0]];
        if (l.skip) continue;
        if (!l.wrap) { all_wrap = false; continue; }
        if (!any_wrap) wrap_set = r[0];
        any_wrap = true;
    }
    if (any_wrap && !all_wrap) { ++LV.st.refused["wrap add: mixed with other draws"]; return false; }
    if (any_draw && !g_last_card && b.prim_count < g_switch_min) {  // would start a card stretch with a few shapes
        ++g_small_switch;
        return false;
    }
    if (any_draw && b.prim_count < g_switch_min) {  // a small batch whose textures lie over newer card data would make the card write the picture back first: the painter does that and the stretch ends
        bool dirty = false;
        for (std::uint32_t i = 0; i < b.read_count && !dirty; ++i) {
            const Pg rp = pages_bytes(b.reads[2 * i], b.reads[2 * i + 1]);
            for (auto &t : LV.targets) dirty = dirty || (!t->drawn.empty() && (t->dpages & rp).any()) || (!t->zdrawn.empty() && (t->zdpages & rp).any());
        }
        if (dirty) {
            ++g_small_dirty;
            return false;
        }
    }
    g_last_card = true;
    ++LV.st.card_batches;
    LV.st.card_shapes += b.prim_count;
    if (g_log) {
        const std::uint32_t *s0 = b.setups + static_cast<std::size_t>(b.prims[0]) * kSetupWords;
        char sig[420];
        std::snprintf(sig, sizeof sig, "target fbp %u fbw %u psm %02X, z %s%s, %s tex %u/%u/%02X %ux%u, blend %d alphatest %d fog %d, box %dx%d", b.fbp, b.fbw, b.fpsm, need_z ? (zw ? "write" : "test") : "off", b.zte ? "" : " (no zte)",
                      (s0[0] & 2u) ? "textured" : "flat", s0[12], s0[13], s0[14], 1u << (s0[15] & 0xFFu), 1u << (s0[15] >> 8), (s0[0] & 8u) ? 1 : 0, (s0[0] & 64u) ? 1 : 0, (s0[0] & 4u) ? 1 : 0, b.maxx - b.minx + 1, b.maxy - b.miny + 1);
        const std::size_t n = std::strlen(sig);
        const Look &l0 = looks[b.prims[0]];
        std::snprintf(sig + n, sizeof sig - n, " | ztst %u zw %d zmsk %d; atst %u afail %u aref %u; abcd %u%u%u%u fix %u; look: ztest %u zwrite %d two %d alpha_two %d src %u dst %u op %u premul %u mask %x",
                      (s0[7] >> 8) & 3u, (s0[0] & 512u) ? 1 : 0, (s0[0] & 32u) ? 1 : 0, s0[7] & 7u, (s0[7] >> 4) & 3u, s0[8], (s0[7] >> 12) & 3u, (s0[7] >> 14) & 3u, (s0[7] >> 16) & 3u, (s0[7] >> 18) & 3u, s0[9], l0.ztest, l0.zwrite ? 1 : 0,
                      l0.two_pass ? 1 : 0, l0.alpha_two ? 1 : 0, l0.src, l0.dst, l0.op, l0.premul, l0.mask);
        auto &k = LV.st.kinds[sig];
        ++k.first;
        k.second += b.prim_count;
    }
    if (!any_draw) return true;
    const std::uint32_t W = b.fbw * 64;
    if (!W || W > 4096) return false;
    Rect B;
    B.add(std::max(b.minx, 0), std::max(b.miny, 0), std::min(b.maxx, static_cast<int>(W) - 1), std::min(b.maxy, 2047));
    if (B.empty()) return true;
    Tgt &T = target_of(b.fbp, b.fbw, b.fpsm, b.setups);
    T.used = ++LV.use;
    ensure_gen(T, B.y1 + 1, b.frame);
    evict_for(&T);
    Gen &G = *T.g;
    // 1. the textures the batch reads come from memory: whatever the card holds newer there goes back first, except a picture the shapes sample directly (above)
    Tm tm_wb(9);
    static std::vector<std::uint8_t> fed;
    fed.assign(nset, 0);
    Rect copy_box;
    Rect need;
    Pg out_pages;
    Tgt *const S = g_feedback && !g_eager ? pick_source(b, T, fed, copy_box, need, out_pages) : nullptr;
    bool merge_self = false;
    {  // the partial-mask merge reads the picture's own copy at the pixel drawn: only for a batch that samples itself, every such setup fed from it,
       // and shapes that do not overlap (the copy is the picture before the batch)
        bool any_merge = false, ok_merge = true;
        for (std::uint32_t i = 0; i < nset; ++i)
            if (looks[i].merge) any_merge = true, ok_merge = ok_merge && fed[i];
        if (any_merge) {
            if (b.prim_count > 64) { ++LV.st.refused["mask merge: more than 64 shapes"]; return false; }
            if (S == &T) {
                if (!ok_merge) { ++LV.st.refused["mask merge: a merge setup is not fed from the picture"]; return false; }
            } else if (S) {
                ++LV.st.refused["mask merge: texture is another picture"]; return false;
            } else {
                merge_self = true;  // the card holds nothing newer of the textures: they are read from memory; the copy is only for the merge
            }
            for (std::uint32_t i = 0; i < b.prim_count; ++i)
                for (std::uint32_t j = i + 1; j < b.prim_count; ++j) {
                    const std::uint32_t *ri = b.prims + static_cast<std::size_t>(i) * kPrimWords, *rj = b.prims + static_cast<std::size_t>(j) * kPrimWords;
                    const bool apart = (ri[3] & 0xFFFFu) < (rj[2] & 0xFFFFu) || (rj[3] & 0xFFFFu) < (ri[2] & 0xFFFFu) || (ri[3] >> 16) < (rj[2] >> 16) || (rj[3] >> 16) < (ri[2] >> 16);
                    if (!apart) { ++LV.st.refused["mask merge: shapes overlap"]; return false; }
                }
            copy_box = unite(copy_box, B);
        }
    }
    if (!g_feedback || g_eager) {
        for (std::uint32_t i = 0; i < b.read_count; ++i) write_back(pages_bytes(b.reads[2 * i], b.reads[2 * i + 1]), LV.st.by_read);
    } else {
        // Exactly what the card's shader reads from memory goes back first: the base level of each texture that is not sampled from a picture, the 2^tw x 2^th texels it wraps
        // into (no mipmaps, palettes come from the palette buffer). A texture that holds only the top byte of 32-bit words (8-bit or 4-bit "high" indices) does not need a
        // 24-bit colour or depth picture written back: that write-back keeps the top byte of every word as memory has it (24-bit drawing never touches it).
        Pg plain, upper;
        for (std::uint32_t i = 0; i < nset; ++i) {
            const std::uint32_t *s = b.setups + static_cast<std::size_t>(i) * kSetupWords;
            if (!(s[0] & 2u) || fed[i]) continue;
            const bool top = s[14] == 0x1B || s[14] == 0x24 || s[14] == 0x2C;
            pages_of(s[12], s[13], s[14], 0, 0, static_cast<int>(1u << (s[15] & 0xFFu)) - 1, static_cast<int>(1u << (s[15] >> 8)) - 1, top ? upper : plain);
        }
        write_back_if(plain | upper, LV.st.by_read, [&](const Tgt &U, int kind) {
            if (kind == 0 && &U == S) return true;  // sampled directly
            const Pg &dp = kind == 0 ? U.dpages : U.zdpages;
            if ((dp & plain).any()) return false;
            if (kind == 0 ? U.fpsm != 1 : U.zpsm != 0x31) return false;
            ++LV.st.top_byte_kept;
            return true;
        });
    }
    if (S) {
        write_back(out_pages, LV.st.by_read, S);  // texels past the picture's edge come from memory
        if (!need.empty()) make_current(*S, need);  // the texels read inside the picture: loaded where never loaded or stale
    }
    // 2. the pages the batch writes: other pictures over the same memory are written back, then they are stale
    Pg Pc, Pz;
    pages_of(b.fbp, b.fbw, b.fpsm, B.x0, B.y0, B.x1, B.y1, Pc);
    if (need_z) pages_of(b.zbp, b.fbw, b.zpsm, B.x0, B.y0, B.x1, B.y1, Pz);
    for (auto &up : LV.targets) {
        Tgt &U = *up;
        if (&U == &T) continue;
        if ((U.dpages & Pc).any()) store_color(U, LV.st.by_overlap);
        if ((U.zdpages & Pc).any()) store_depth(U, LV.st.by_overlap);
        if (need_z) {
            if ((U.dpages & Pz).any()) store_color(U, LV.st.by_overlap);
            if ((U.zdpages & Pz).any()) store_depth(U, LV.st.by_overlap);
        }
        if ((U.pages & Pc).any() || (zw && (U.pages & Pz).any())) U.stale = U.valid;
        if ((U.zpages & Pc).any() || (zw && (U.zpages & Pz).any())) U.zstale = U.zvalid;
    }
    // 3. the colour picture is current where the batch draws
    make_current(T, B);
    // 4. so is the depth picture, for the depth buffer this batch uses
    if (need_z) {
        if (!T.paired || T.zbp != b.zbp || T.zpsm != b.zpsm) {
            store_depth(T, LV.st.by_other);
            forget_depth(T);
            T.paired = true, T.zbp = b.zbp, T.zpsm = b.zpsm;
            std::memcpy(T.fmt, b.setups, sizeof T.fmt);
            T.sync_serial = ~0ull;
        }
        make_current_z(T, B);
    }
    // 5. setups, vertices and runs (the rules for the draws that split a shape in two)
    tm_wb.stop();
    const std::uint32_t base = static_cast<std::uint32_t>(LV.setups.size() / kHwSetup);
    LV.setups.resize(LV.setups.size() + static_cast<std::size_t>(nset) * kHwSetup, 0);
    for (std::uint32_t i = 0; i < nset; ++i) {
        std::uint32_t *w = LV.setups.data() + static_cast<std::size_t>(base + i) * kHwSetup;
        std::memcpy(w, b.setups + static_cast<std::size_t>(i) * kSetupWords, kSetupWords * 4);
        if (fed[i] || !g_dec_card) w[24] = 0xFFFFFFFFu;  // a decoded copy (gpu.cpp planned it for a texture the card held nothing newer of) is read as it is; else memory
        w[40] = looks[i].alpha_out ? 1u : 0u;
        w[41] = fed[i] ? 3u : 0u;
        w[43] = 0u;  // C1b: retired -- the resolve reads the per-texel alpha from the sum picture now, not a single batch alpha  // the shader reads this setup's texels from the picture bound as src_tex, and those past its edge from memory
        if (looks[i].merge) {  // bit 2: merge with the copy under the 16-bit mask in word 42 (pack16 of FBMSK, as the painter's write_frame)
            const std::uint32_t v = w[4];
            w[42] = ((v >> 3) & 0x1Fu) | (((v >> 11) & 0x1Fu) << 5) | (((v >> 19) & 0x1Fu) << 10) | ((v & 0x80000000u) ? 0x8000u : 0u);
            w[41] |= 4u;
        }
    }
    bool pal_batch = true;
    for (std::uint32_t i = 0; i < nset && pal_batch; ++i) {
        const std::uint32_t *w = LV.setups.data() + static_cast<std::size_t>(base + i) * kHwSetup;
        const std::uint32_t tp = w[14];
        const bool paletted = tp == 0x13u || tp == 0x1Bu || tp == 0x14u || tp == 0x24u || tp == 0x2Cu;
        pal_batch = w[41] == 0u && (!(w[0] & 2u) || (paletted && w[24] == 0xFFFFFFFFu));
    }
    std::uint8_t filt_batch = 0;
    if (pal_batch) {
        bool any = false, allb = true, allp = true;
        for (std::uint32_t i = 0; i < nset; ++i) {
            const std::uint32_t w0 = LV.setups[static_cast<std::size_t>(base + i) * kHwSetup];
            if (!(w0 & 2u)) continue;
            any = true;
            if (w0 & 16384u) allp = false; else allb = false;
        }
        filt_batch = !any ? 0 : allb ? 1 : allp ? 2 : 0;
    }
    const std::uint32_t run_first = static_cast<std::uint32_t>(LV.runs.size());
    Run cur;
    bool open = false;
    std::vector<Stamp> cur_stamps;  // the shapes of the open run that need the independence check, in order
    PreRun *taken = nullptr;  // the pre-run (started by draw()) the open run took its check from
    std::uint32_t drawn = 0, run_first_i = 0, run_last_i = 0;  // shapes the chip draws so far, and the batch indexes of the first and last shape of the open run
    const auto close = [&] {
        if (open) {
            if (taken && cur.shapes != taken->count) {  // not expected: the runs of draw() and of this walk differ. The check is made again here from the records
                cur.done_jobs.clear(), cur.job_first.clear();
                const std::uint32_t total = cur.shapes;
                cur.shapes = 0, cur.flat = true;
                for (std::uint32_t k = run_first_i; k <= run_last_i; ++k) {
                    const std::uint32_t *rk = b.prims + static_cast<std::size_t>(k) * kPrimWords;
                    if (looks[rk[0]].skip) continue;
                    ++cur.shapes;
                    feed_check(cur, cur_stamps, rk, run_last_i - k + 1);
                }
                cur.shapes = total;
            }
            taken = nullptr;
            {
                Tm tm(1);
                end_check(cur);  // the run has a check when it was not proven independent as it came (flat depth with GEQUAL or ALWAYS, or the test "always", need none)
            }
            cur_stamps.clear();
            LV.runs.push_back(std::move(cur));  // the independent segments are drawn one after the other at the encode (the cut shape starts the next piece)
        }
        open = false;
        cur = Run();
    };
    {  // room for the batch's vertices (six for a sprite) without growing in the loop
        const std::size_t need = LV.vertices.size() + static_cast<std::size_t>(b.prim_count) * 6;
        if (need > LV.vertices.capacity()) LV.vertices.reserve(std::max(need, LV.vertices.capacity() * 2));
    }
    struct Box {  // the scissor of a setup, cut to the picture
        std::uint32_t v[4];
        bool ok;
    };
    static std::vector<Box> boxes;
    boxes.resize(nset);
    for (std::uint32_t i = 0; i < nset; ++i) {
        const std::uint32_t *s = b.setups + static_cast<std::size_t>(i) * kSetupWords;
        const int cx0 = std::max(static_cast<int>(s[10] & 0xFFFFu), 0), cy0 = std::max(static_cast<int>(s[11] & 0xFFFFu), 0), cx1 = std::min(static_cast<int>(s[10] >> 16), G.w - 1), cy1 = std::min(static_cast<int>(s[11] >> 16), G.h - 1);
        boxes[i].ok = cx1 >= cx0 && cy1 >= cy0;
        boxes[i].v[0] = static_cast<std::uint32_t>(cx0), boxes[i].v[1] = static_cast<std::uint32_t>(cy0), boxes[i].v[2] = static_cast<std::uint32_t>(cx1 - cx0 + 1), boxes[i].v[3] = static_cast<std::uint32_t>(cy1 - cy0 + 1);
    }
    // the checks started by draw() are taken over when every shape of the batch was told to it and no setup's scissor is empty on this picture (batch() would skip those shapes)
    bool adopt = PRE.on && PRE.told == b.prim_count;
    for (std::uint32_t i = 0; i < nset && adopt; ++i) adopt = boxes[i].ok;
    if (adopt) pre_close();
    const bool corner_new = g_corner_new_now;
    const bool corner_check = corner_new && g_corner_mode == 3 && corner_presents < 3000;
    if (g_corner_mode == 3 && g_corner_checked >= g_corner_told + 100000) { g_corner_told = g_corner_checked; std::fprintf(stderr, "[corner] checked %llu shapes, %llu differ\n", (unsigned long long)g_corner_checked, (unsigned long long)g_corner_bad); }
    std::size_t pre_at = 0;
    std::uint32_t last_set = ~0u;  // the setup of the shape before, while its run is open: the same setup is the same look and the same scissor
    for (std::uint32_t i = 0; i < b.prim_count; ++i) {
        const std::uint32_t *r = b.prims + static_cast<std::size_t>(i) * kPrimWords;
        const Look &l = look_for(r);
        if (l.skip) continue;  // the chip draws nothing for it either
        const std::uint32_t kind = r[1] & 3u;
        const Box &bx = boxes[r[0]];
        if (!bx.ok) continue;
        if (!open || r[0] != last_set) {
          last_set = r[0];
          const std::uint32_t *rs = b.setups + static_cast<std::size_t>(r[0]) * kSetupWords + 10;
          if (!open || !(cur.look == l) || cur.raw_scissor[0] != rs[0] || cur.raw_scissor[1] != rs[1]) {
            if (g_time && open) {  // why the run ends (PS2_GPU_HW_TIME=1)
                const Look &a = cur.look;
                ++g_cut_why[0];
                if (std::memcmp(cur.scissor, bx.v, sizeof cur.scissor) != 0) ++g_cut_why[1];
                if (a.ztest != l.ztest) ++g_cut_why[2];
                if (a.zwrite != l.zwrite) ++g_cut_why[3];
                if (a.two_pass != l.two_pass || a.alpha_two != l.alpha_two) ++g_cut_why[4];
                if (a.blend != l.blend || a.src != l.src || a.dst != l.dst || a.op != l.op || a.premul != l.premul || a.fix != l.fix || a.constant != l.constant) ++g_cut_why[5];
                if (a.mask != l.mask || a.alpha_out != l.alpha_out) ++g_cut_why[6];
            }
            close();
            cur.look = l;
            cur.pal = pal_batch;
            cur.filt = filt_batch;
            cur.first_vertex = static_cast<std::uint32_t>(LV.vertices.size());
            std::memcpy(cur.scissor, bx.v, sizeof cur.scissor);
            cur.raw_scissor[0] = rs[0], cur.raw_scissor[1] = rs[1];
            open = true;
            run_first_i = i;
            taken = nullptr;
            if (adopt && pre_at < PRE.done.size()) {
                PreRun &p = PRE.done[pre_at];
                if (p.first == drawn && p.run.look == l && p.sc[0] == rs[0] && p.sc[1] == rs[1]) {
                    taken = &p;
                    ++pre_at;
                    cur.done_jobs = std::move(p.run.done_jobs);
                    cur.job_first = std::move(p.run.job_first);
                } else {
                    adopt = false;  // the rule did not give the same runs (not expected): the rest is checked here
                }
            } else {
                adopt = false;
            }
          }
        }
        const std::uint32_t si = base + r[0];
        const std::size_t before = LV.vertices.size();
        if (corner_new) {
        if (kind == 0) {
            for (int k = 0; k < 3; ++k) {
                const double dz = k == 0 ? 0.0 : f(r[24 + k]);
                corner_in(LV.vertices, f(r[4 + 2 * k]), f(r[5 + 2 * k]), static_cast<double>(r[24]) + dz, r[12 + k], f(r[15 + 3 * k]), f(r[16 + 3 * k]), f(r[17 + 3 * k]), static_cast<float>((r[11] >> (8 * k)) & 0xFFu), si);
            }
        } else {
            const float x0 = f(r[4]), y0 = f(r[5]), x1 = x0 + f(r[6]), y1 = y0 + f(r[7]);
            const float s0 = f(r[15]), t0 = f(r[16]), s1 = f(r[18]), t1 = f(r[19]), q = f(r[20]), fog = static_cast<float>((r[11] >> 8) & 0xFFu);
            const double z = r[24];
            corner_in(LV.vertices, x0, y0, z, r[13], s0, t0, q, fog, si);
            corner_in(LV.vertices, x1, y0, z, r[13], s1, t0, q, fog, si);
            corner_in(LV.vertices, x0, y1, z, r[13], s0, t1, q, fog, si);
            corner_in(LV.vertices, x1, y0, z, r[13], s1, t0, q, fog, si);
            corner_in(LV.vertices, x1, y1, z, r[13], s1, t1, q, fog, si);
            corner_in(LV.vertices, x0, y1, z, r[13], s0, t1, q, fog, si);
        }
            if (corner_check) {
                static std::vector<Vtx> chk;
                chk.clear();
                {
                    if (kind == 0) {
                        for (int k = 0; k < 3; ++k) {
                            const double dz = k == 0 ? 0.0 : f(r[24 + k]);
                            corner(chk, f(r[4 + 2 * k]), f(r[5 + 2 * k]), static_cast<double>(r[24]) + dz, r[12 + k], f(r[15 + 3 * k]), f(r[16 + 3 * k]), f(r[17 + 3 * k]), static_cast<float>((r[11] >> (8 * k)) & 0xFFu), si);
                        }
                    } else {
                        const float x0 = f(r[4]), y0 = f(r[5]), x1 = x0 + f(r[6]), y1 = y0 + f(r[7]);
                        const float s0 = f(r[15]), t0 = f(r[16]), s1 = f(r[18]), t1 = f(r[19]), q = f(r[20]), fog = static_cast<float>((r[11] >> 8) & 0xFFu);
                        const double z = r[24];
                        corner(chk, x0, y0, z, r[13], s0, t0, q, fog, si);
                        corner(chk, x1, y0, z, r[13], s1, t0, q, fog, si);
                        corner(chk, x0, y1, z, r[13], s0, t1, q, fog, si);
                        corner(chk, x1, y0, z, r[13], s1, t0, q, fog, si);
                        corner(chk, x1, y1, z, r[13], s1, t1, q, fog, si);
                        corner(chk, x0, y1, z, r[13], s0, t1, q, fog, si);
                    }
                }
                ++g_corner_checked;
                if (chk.size() != LV.vertices.size() - before || std::memcmp(chk.data(), LV.vertices.data() + before, chk.size() * sizeof(Vtx)) != 0) ++g_corner_bad;
            }
        } else {
        if (kind == 0) {
            for (int k = 0; k < 3; ++k) {
                const double dz = k == 0 ? 0.0 : f(r[24 + k]);
                corner(LV.vertices, f(r[4 + 2 * k]), f(r[5 + 2 * k]), static_cast<double>(r[24]) + dz, r[12 + k], f(r[15 + 3 * k]), f(r[16 + 3 * k]), f(r[17 + 3 * k]), static_cast<float>((r[11] >> (8 * k)) & 0xFFu), si);
            }
        } else {
            const float x0 = f(r[4]), y0 = f(r[5]), x1 = x0 + f(r[6]), y1 = y0 + f(r[7]);
            const float s0 = f(r[15]), t0 = f(r[16]), s1 = f(r[18]), t1 = f(r[19]), q = f(r[20]), fog = static_cast<float>((r[11] >> 8) & 0xFFu);
            const double z = r[24];
            corner(LV.vertices, x0, y0, z, r[13], s0, t0, q, fog, si);
            corner(LV.vertices, x1, y0, z, r[13], s1, t0, q, fog, si);
            corner(LV.vertices, x0, y1, z, r[13], s0, t1, q, fog, si);
            corner(LV.vertices, x1, y0, z, r[13], s1, t0, q, fog, si);
            corner(LV.vertices, x1, y1, z, r[13], s1, t1, q, fog, si);
            corner(LV.vertices, x0, y1, z, r[13], s0, t1, q, fog, si);
        }
        }
        const std::uint32_t n = static_cast<std::uint32_t>(LV.vertices.size() - before);
        cur.vertices += n;
        ++cur.shapes;
        cur.counts.push_back(static_cast<std::uint8_t>(n));
        ++drawn;
        run_last_i = i;
        if (!taken) feed_check(cur, cur_stamps, r, b.prim_count - i);
    }
    close();
    const std::uint32_t run_count = static_cast<std::uint32_t>(LV.runs.size()) - run_first;
    if (run_count) {
        if (S == &T || merge_self) {  // the box the shapes read, copied after the loads above and just before the draw
            const Rect c = clipped(G, copy_box);
            make_shadow(G);
            if (!c.empty()) {
                LOp &cp = push_op(LOp::Copy, &G);
                cp.rect[0] = static_cast<std::uint32_t>(c.x0), cp.rect[1] = static_cast<std::uint32_t>(c.y0), cp.rect[2] = static_cast<std::uint32_t>(c.x1 - c.x0 + 1), cp.rect[3] = static_cast<std::uint32_t>(c.y1 - c.y0 + 1);
            }
            ++LV.st.fed_self;
            LV.st.copy_px += area(c);
        } else if (S) {
            ++LV.st.fed_other;
        }
        if (any_wrap) {  // C1: no Copy snapshot -- the resolve reads the picture itself (the wrap draw went to the sum picture, so the picture still holds the pre-batch colours); the Copy blit + its barrier are the removed overhead
            make_accum(G, T.fpsm == 2 || T.fpsm == 0x0A);
        }
        LOp &o = push_op(LOp::Draw, &G);
        o.src = S ? S->g.get() : merge_self ? &G : nullptr;
        o.wrap = any_wrap;
        o.run_first = run_first;
        o.run_count = run_count;
        LV.st.runs += run_count;
        if (any_wrap) {
            const Rect c = clipped(G, B);
            if (!c.empty()) {
                LOp &rv = push_op(LOp::WrapResolve, &G);
                rv.param = base + wrap_set;
                rv.rect[0] = static_cast<std::uint32_t>(c.x0), rv.rect[1] = static_cast<std::uint32_t>(c.y0), rv.rect[2] = static_cast<std::uint32_t>(c.x1 - c.x0 + 1), rv.rect[3] = static_cast<std::uint32_t>(c.y1 - c.y0 + 1);
            }
            ++LV.st.refused["(card) wrap add batches"];
        }
    }
    // 6. the picture is newer than memory where the batch drew
    T.drawn = unite(T.drawn, B);
    T.dpages |= Pc;
    T.seq = ++LV.seq;
    if (zw) {
        T.zdrawn = unite(T.zdrawn, B);
        T.zdpages |= Pz;
        T.zseq = LV.seq;
    }
    if (g_eager) {  // PS2_GPU_HW_EAGER=1: write back and reload after every batch (a 16-bit picture is not reloaded: the reload would cut it to 5 bits per channel, which the texture does not do)
        store_color(T, LV.st.by_eager);
        if (zw) store_depth(T, LV.st.by_eager);
        if (T.fpsm != 2 && T.fpsm != 0x0A) forget_color(T);
    }
    return true;
}

}  // namespace live

bool live_on() { return live::LV.on; }
void live_position(std::uint32_t commands) { live::LV.at = commands; }

int live_route(const std::uint32_t *s) {
    using namespace live;
    if (!LV.on) return 0;
    if (!s[2] || s[2] * 64 > 4096) return 0;
    if (!g_pending.empty()) drain_pipelines();  // pipelines the worker finished
    const Look l = classify(s, decodable_of(s));
    g_pre_last = -1;
    g_route_waits = false;
    if (!l.ok) {
        ++LV.st.refused[l.why];
        {  // PS2_GPU_HW_WHY=1: the setup words of the first 24 distinct refused setups (what the painter keeps, to see what the effect is)
            static const bool why_dump = os::env("PS2_GPU_HW_WHY") == "1";
            static std::set<std::uint64_t> seen;
            if (why_dump && seen.size() < 24) {
                std::uint64_t h = 1469598103934665603ull;
                for (int i = 0; i < 40; ++i) h = (h ^ s[i]) * 1099511628211ull;
                if (seen.insert(h).second) {
                    std::fprintf(stderr, "[hw-why] %s |", l.why);
                    for (int i = 0; i < 40; ++i) std::fprintf(stderr, " %08X", s[i]);
                    std::fprintf(stderr, "\n");
                }
            }
        }
        return 0;
    }
    g_pre_last = PRE.on ? pre_set_id(pre_look_id(l), -1, AlphaRange()) : -1;
    if (l.skip) return 2;
    if (!only_class(l.two_pass ? 1 : l.alpha_two ? 2 : 0)) return 0;
    static const std::string only_fbp = os::env("PS2_GPU_HW_ONLY_FBP");  // bisecting a wrong picture: only the pictures at these frame-buffer bases (blocks, comma separated) are drawn by the card
    if (!only_fbp.empty() && ("," + only_fbp + ",").find("," + std::to_string(s[1]) + ",") == std::string::npos) return 0;
    static const std::string no = os::env("PS2_GPU_HW_DEBUG_NO");  // bisecting: shapes with these features go to the painter (tex, blend, atest, z, self = the texture is the picture drawn on, tex4 = 4-bit texture)
    if (!no.empty()) {
        const auto has = [&](const char *k) { return ("," + no + ",").find(std::string(",") + k + ",") != std::string::npos; };
        if ((has("tex") && (s[0] & 2u)) || (has("blend") && (s[0] & 8u)) || (has("atest") && (s[0] & 64u)) || (has("z") && (s[0] & 512u)) || (has("self") && (s[0] & 2u) && s[12] == s[1]) || (has("tex4") && (s[0] & 2u) && (s[14] == 0x14 || s[14] == 0x13)) || (has("afail1") && (s[0] & 64u) && ((s[7] >> 4) & 3u) == 1) || (has("afail2") && (s[0] & 64u) && ((s[7] >> 4) & 3u) == 2)) return 0;
    }
    if (!pipelines_ok(l)) {
        if (g_route_waits) ++g_waited_routes;
        else ++LV.st.refused["pipeline did not build"];
        return 0;
    }
    if (PRE.on && refinable(s, l)) {  // the shapes of this setup that pass the alpha test everywhere are drawn without it (see entry_of)
        LookEntry e;
        e.refine = true;
        fill_alt(e, s);
        if (e.has_alt) g_pre_last = pre_set_id(g_pre_sets[static_cast<std::size_t>(g_pre_last)].orig, pre_look_id(e.alt), e.rng);
    }
    return 1;
}
bool live_waits() { return live::g_route_waits; }
bool live_ready_changed(std::uint64_t &seen) {
    if (seen == g_async_ready) return false;
    seen = g_async_ready;
    return true;
}

int live_look() { return g_pre_last; }

void live_shape(int look, const std::uint32_t *setup, const std::uint32_t *rec, bool fresh) {
    using namespace live;
    if (!PRE.on) return;
    if (fresh) {
        PRE.done.clear();
        PRE.cur = PreRun();
        PRE.open = false;
        PRE.buf.clear();
        PRE.told = PRE.ordinal = 0;
    }
    ++PRE.told;
    if (look < 0) return;
    const PreSet &ps = g_pre_sets[static_cast<std::size_t>(look)];
    const int lid = (ps.alt >= 0 && shape_passes(setup, rec, ps.rng)) ? ps.alt : ps.orig;  // the same rule as batch()'s look_for
    const Look &l = g_pre_looks[static_cast<std::size_t>(lid)];
    if (l.skip) return;  // the chip draws nothing for it: batch() skips it too
    const std::uint32_t sc0 = setup[10], sc1 = setup[11];
    if (!PRE.open || PRE.cur.look != lid || PRE.cur.sc[0] != sc0 || PRE.cur.sc[1] != sc1) {
        pre_close();
        PRE.cur = PreRun();
        PRE.cur.first = PRE.ordinal, PRE.cur.look = lid, PRE.cur.sc[0] = sc0, PRE.cur.sc[1] = sc1;
        PRE.cur.run.look = l;
        PRE.open = true;
        PRE.buf.clear();
    }
    ++PRE.ordinal;
    ++PRE.cur.count;
    ++PRE.cur.run.shapes;
    feed_check(PRE.cur.run, PRE.buf, rec, g_check_chunk);
}

// PS2_GPU_HW_BLEND2 (C1b+C2 toggle): 0/unset = off (adopt11 behaviour); 1 = the C1b-wrap + C2-blend package on; "ab" = blocks of 300 presents alternate off (even) / on (odd).
bool blend2_on() {
    static const int mode = [] { const std::string v = os::env("PS2_GPU_HW_BLEND2"); return v == "ab" ? 2 : v == "1" ? 1 : 0; }();
    return mode == 1 || (mode == 2 && g_ctx.presents && ((g_ctx.presents() / 300) & 1));
}
bool live_batch(const LiveBatch &b) {
    if (!live::LV.on) return false;
    {  // PS2_GPU_HW_AB=1: blocks of 300 pictures alternate painter (even) / card (odd); the painter takes every batch in an even block
        static const bool ab = os::env("PS2_GPU_HW_AB") == "1";
        if (ab && g_ctx.presents && !((g_ctx.presents() / 300) & 1)) return false;
    }
    Tm tm(0);
    if (live::batch(b)) return true;
    ++live::LV.st.fallbacks;
    return false;
}

void live_reader(std::uint64_t lo, std::uint64_t hi) {
    using namespace live;
    if (!LV.on || hi <= lo) return;
    Tm tm(2);
    write_back(pages_bytes(lo, hi), LV.st.by_reader);
}

void live_writer(std::uint64_t lo, std::uint64_t hi) {
    using namespace live;
    if (!LV.on || hi <= lo) return;
    Tm tm(3);
    const Pg p = pages_bytes(lo, hi);
    write_back(p, LV.st.by_writer);
    for (auto &t : LV.targets) {
        if ((t->pages & p).any()) t->stale = t->valid;
        if ((t->zpages & p).any()) t->zstale = t->zvalid;
    }
}

// The painter draws a batch: it reads the textures, the colour it blends into and the depth it tests, and it writes colour and depth.
void live_painter(const LiveBatch &b) {
    using namespace live;
    if (!LV.on) return;
    Tm tm(4);
    g_last_card = false;
    ++LV.st.painter_batches;
    LV.st.painter_shapes += b.prim_count;
    for (std::uint32_t i = 0; i < b.read_count; ++i) write_back(pages_bytes(b.reads[2 * i], b.reads[2 * i + 1]), LV.st.by_painter);
    Rect B;
    B.add(std::max(b.minx, 0), std::max(b.miny, 0), std::min(b.maxx, 2047), std::min(b.maxy, 2047));
    if (B.empty()) return;
    Pg Pc, Pz;
    pages_of(b.fbp, b.fbw, b.fpsm, B.x0, B.y0, B.x1, B.y1, Pc);
    pages_of(b.zbp, b.fbw, b.zpsm, B.x0, B.y0, B.x1, B.y1, Pz);
    write_back(Pc, LV.st.by_painter);
    if (b.zte) write_back(Pz, LV.st.by_painter);
    for (auto &up : LV.targets) {
        Tgt &t = *up;
        if ((t.pages & Pc).any()) {
            if (t.fbp == b.fbp && t.fbw == b.fbw && t.fpsm == b.fpsm) t.stale = unite(t.stale, B);
            else t.stale = t.valid;
        }
        if ((t.zpages & Pc).any()) t.zstale = t.zvalid;
        if (b.zwrite) {
            if ((t.pages & Pz).any()) t.stale = t.valid;
            if ((t.zpages & Pz).any()) {
                if (t.paired && t.zbp == b.zbp && t.zpsm == b.zpsm && t.fbw == b.fbw) t.zstale = unite(t.zstale, B);
                else t.zstale = t.zvalid;
            }
        }
    }
}

bool live_display(const LiveDisplay &d, const std::uint32_t *params, std::uint32_t count) {
    using namespace live;
    const bool d16 = d.psm == 2 || d.psm == 0x0A;  // 16-bit pictures: the display shader cuts the card's 8-bit channels to the 5 bits memory holds
    if (!LV.on || d.overlay || (d.psm != 0 && d.psm != 1 && !d16) || !d.width || !d.height) {
        static unsigned told = 0;
        if (LV.on && told < 4) ++told, std::fprintf(stderr, "[hw-live] display from memory: psm %02X overlay %d size %ux%u\n", d.psm, d.overlay ? 1 : 0, d.width, d.height);
        return false;
    }
    Tm tm(8);
    const int rows = d.halved ? static_cast<int>((d.height + 1) / 2) : static_cast<int>(d.height);
    Rect R;
    R.add(static_cast<int>(d.dbx), static_cast<int>(d.dby), static_cast<int>(d.dbx + d.width) - 1, static_cast<int>(d.dby) + rows - 1);
    Tgt *best = nullptr;
    for (auto &up : LV.targets) {
        Tgt &t = *up;
        if (!t.g || t.fbp != d.fbp || t.fbw != d.fbw || (d16 ? t.fpsm != d.psm : (t.fpsm != 0 && t.fpsm != 1)) || t.valid.empty() || R.x1 >= t.g->w || R.y1 >= t.g->h) continue;  // the part of the picture the card never held is loaded from memory (make_current)
        if (!best || t.seq > best->seq) best = &t;
    }
    if (!best) {
        ++LV.st.display_memory;
        if (g_log) {
            std::fprintf(stderr, "[hw-live] display from memory: fbp %u fbw %u psm %02X, %u x %u at %u,%u%s; targets:", d.fbp, d.fbw, d.psm, d.width, d.height, d.dbx, d.dby, d.halved ? " (field)" : "");
            for (auto &up : LV.targets) std::fprintf(stderr, " [fbp %u fbw %u psm %02X valid %d,%d-%d,%d stale %d,%d-%d,%d]", up->fbp, up->fbw, up->fpsm, up->valid.x0, up->valid.y0, up->valid.x1, up->valid.y1, up->stale.x0, up->stale.y0, up->stale.x1, up->stale.y1);
            std::fprintf(stderr, "\n");
        }
        return false;
    }
    ++LV.st.display_card;
    make_current(*best, R);  // a stale strip (the painter drew there) is loaded again first
    LOp &o = push_op(LOp::Display, best->g.get());
    std::array<std::uint32_t, 64> r{};
    for (std::uint32_t i = 0; i < count && i < 64; ++i) r[i] = params[i];
    LV.params.push_back(r);
    o.param = static_cast<std::uint32_t>(LV.params.size() - 1);
    o.x = (d.width + 7) / 8;
    o.y = (d.height + 7) / 8;
    best->used = ++LV.use;
    return true;
}

void live_state_loaded() {
    using namespace live;
    if (!LV.on) return;
    ++LV.st.state_drops;
    for (auto &t : LV.targets) retire(*t);
    LV.targets.clear();
    LV.heights.clear();
    LV.ops.clear();
    LV.cursor = 0;
    LV.vertices.clear();
    LV.setups.clear();
    LV.params.clear();
    LV.runs.clear();
}

// ---- the hooks of the palette record (see `namespace pal` above). gpu.cpp calls them in the order of the game's writes.
// An upload chunk. A small PSMCT32 one (a palette is 16 x 16 or 8 x 2 pixels) gives its words' alpha; any other upload overwrites its pages for the record.
void pal_upload(std::uint32_t dbp, std::uint32_t dbw, std::uint32_t dpsm, std::uint32_t dsax, std::uint32_t dsay, std::uint32_t rrw, std::uint32_t done, std::uint32_t pixels, std::uint32_t lead_bits,
                std::uint32_t bpp, const void *bytes, std::size_t size, std::uint64_t lo, std::uint64_t hi) {
    using namespace pal;
    if (!on) return;
    ensure();
    if (dpsm == 0 && bpp == 32 && lead_bits == 0 && rrw && pixels <= 4096 && size >= static_cast<std::size_t>(pixels) * 4) {
        const std::uint8_t *b = static_cast<const std::uint8_t *>(bytes);
        const std::uint32_t e = ++ev;
        // PS2_GPU_HW_PAL_FAST: 1 walks the chunk row by row with address32_row (no divide or modulo per pixel, the page part once
        // per 64 pixels); 2 does the same and also works every address out the old way, counting any difference (the proof that
        // the record is written to exactly the same words). Off: the loop below, unchanged.
        static const int fast = [] { const char *v = std::getenv("PS2_GPU_HW_PAL_FAST"); return v ? std::atoi(v) : 0; }();
        if (fast) {
            static std::uint32_t addr[4096];  // pixels <= 4096 here; only the window thread uploads
            static std::uint64_t checked = 0, mismatched = 0;
            std::uint32_t i = 0;
            while (i < pixels) {
                const std::uint32_t p = done + i;
                const std::uint32_t x = p % rrw, run = std::min(rrw - x, pixels - i);
                ps2::gs::address32_row(dbp, dbw, dsax + x, dsay + p / rrw, run, addr + i);
                i += run;
            }
            for (i = 0; i < pixels; ++i) {
                const std::uint32_t w = (addr[i] >> 2) & (kWords - 1);
                if (fast == 2) {
                    const std::uint32_t p = done + i;
                    ++checked;
                    if (w != ((ps2::gs::address32(dbp, dbw, dsax + p % rrw, dsay + p / rrw) >> 2) & (kWords - 1)) && ++mismatched <= 5)
                        std::fprintf(stderr, "[pal-fast] MISMATCH dbp %u dbw %u x %u y %u\n", dbp, dbw, dsax + p % rrw, dsay + p / rrw);
                }
                wseq[w] = e, walpha[w] = b[4 * i + 3];
            }
            if (fast == 2 && (checked & ~0xFFFFull) != ((checked - pixels) & ~0xFFFFull))
                std::fprintf(stderr, "[pal-fast] checked %llu pixels, %llu mismatches\n", static_cast<unsigned long long>(checked), static_cast<unsigned long long>(mismatched));
            return;
        }
        for (std::uint32_t i = 0; i < pixels; ++i) {
            const std::uint32_t p = done + i;
            const std::uint32_t w = (ps2::gs::address32(dbp, dbw, dsax + p % rrw, dsay + p / rrw) >> 2) & (kWords - 1);
            wseq[w] = e, walpha[w] = b[4 * i + 3];
        }
        return;
    }
    const std::uint32_t e = ++ev;
    if (hi > lo)  // the hull of the upload is not page aligned: every page from the one holding its first byte to the one holding its last
        for (std::uint64_t pg = lo >> 13; pg <= ((hi - 1) >> 13); ++pg) pgseq[pg & 511u] = e;
}
// A draw or a local copy overwrites this rectangle of memory.
void pal_write(std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, int x0, int y0, int x1, int y1) {
    using namespace pal;
    if (!on) return;
    ensure();
    std::bitset<512> pg;
    pages_of(bp, bw, psm, x0, y0, x1, y1, pg);
    const std::uint32_t e = ++ev;
    for (std::uint32_t p = 0; p < 512; ++p)
        if (pg[p]) pgseq[p] = e;
}
// A palette load into slot `to` (the entries come from the record of memory as it is now; the other entries of the slot stay what the slot `from` held).
void pal_clut(std::uint32_t from, std::uint32_t to, std::uint32_t cbp, std::uint32_t cpsm, std::uint32_t csm, std::uint32_t csa, bool eight) {
    using namespace pal;
    if (!on) return;
    ensure();
    if (from >= kSlots || to >= kSlots) return;
    Rec &d = rec[to];
    d = rec[from];
    d.uid = uid_next++;
    ++n_loads;
    const std::uint32_t entries = eight ? 256u : 16u;
    if (csm != 0 || cpsm != 0) {  // the other layout and the 16-bit palettes are not read: the groups they overwrite are unknown
        const std::uint32_t first = csm ? (csa & 31u) : (eight ? 0u : (csa & 15u));
        for (std::uint32_t g = 0; g < entries / 16; ++g) d.g[(first + g) & 31u] = Grp();
        return;
    }
    bool all = true;
    for (std::uint32_t g = 0; g < entries / 16; ++g) {
        std::uint8_t lo = 255, hi = 0;
        bool known = true;
        for (std::uint32_t k = g * 16; k < g * 16 + 16; ++k) {
            std::uint32_t x, y;
            if (eight) {
                const std::uint32_t j = (k & ~0x18u) | ((k & 0x08u) << 1) | ((k & 0x10u) >> 1);
                x = j & 15u, y = j >> 4;
            } else {
                x = k & 7u, y = k >> 3;
            }
            const std::uint32_t w = (ps2::gs::address32(cbp, 1, x, y) >> 2) & (kWords - 1);
            if (!word_known(w)) {
                known = false;
                break;
            }
            lo = std::min(lo, walpha[w]), hi = std::max(hi, walpha[w]);
        }
        Grp &t = d.g[eight ? g : (csa & 15u)];
        t.known = known ? 1 : 0, t.lo = known ? lo : 0, t.hi = known ? hi : 255;
        all = all && known;
    }
    if (all) ++n_loads_known;
}
// A saved state replaced all of memory (words = the 4 MB as 32-bit words, or null when they are not in this layout) and the palettes.
void pal_state(const std::uint32_t *words, std::size_t count) {
    using namespace pal;
    if (!on) return;
    ensure();
    ev = 1;
    std::fill(std::begin(pgseq), std::end(pgseq), 0u);
    rec.assign(kSlots, Rec());
    if (words && count == kWords) {
        for (std::uint32_t w = 0; w < kWords; ++w) walpha[w] = static_cast<std::uint8_t>(words[w] >> 24), wseq[w] = 1;
    } else {
        std::fill(wseq.begin(), wseq.end(), 0u);
    }
}

bool live_pending() { return live::LV.on && live::LV.cursor < live::LV.ops.size(); }
// Does a picture the card holds have data newer than memory in [lo, hi)? (gpu.cpp: such a texture is not decoded for a card batch: its write-back
// comes after the decode)
bool live_dirty(std::uint64_t lo, std::uint64_t hi) {
    using namespace live;
    if (!LV.on || hi <= lo) return false;
    const Pg p = pages_bytes(lo, hi);
    for (auto &t : LV.targets)
        if ((!t->drawn.empty() && (t->dpages & p).any()) || (!t->zdrawn.empty() && (t->zdpages & p).any())) return true;
    return false;
}
bool live_before(std::uint32_t command) { return live::LV.cursor < live::LV.ops.size() && live::LV.ops[live::LV.cursor].after <= command; }

// ---------------------------------------------------------------- the card's work on deko3d
// The frame's vertices, setups and parameters go into the data block of the painter's command slot (the slot's previous list has
// finished: submit() waited its fence before this). The card's draws and its load / write-back work are recorded into the painter's
// own command list, in order with the compute commands.
void live_prepare() {}

void live_prepare_deko(std::uint32_t slot) {
    using namespace live;
    Tm tm(5);
    const auto up = [](std::uint64_t n) { return (n + 255) & ~std::uint64_t(255); };
    const std::uint64_t vb = LV.vertices.size() * sizeof(Vtx), sb = LV.setups.size() * 4, pb = LV.params.size() * 256;
    const std::uint64_t soff = up(std::max<std::uint64_t>(vb, 256)), poff = soff + up(std::max<std::uint64_t>(sb, 256)), need = poff + up(std::max<std::uint64_t>(pb, 256));
    Block &b = g_gpu.ring[slot % kRing];
    if (b.cap < need) {
        if (b.mem) dkMemBlockDestroy(b.mem);  // its last list (this slot's previous submit) has finished
        b.cap = std::max<std::uint64_t>(need * 3 / 2, 1u << 20);
        b.mem = make_mem(b.cap, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
        if (!b.mem) {
            std::fprintf(stderr, "[hw-live] the card's data block could not be made (%llu bytes)\n", static_cast<unsigned long long>(b.cap));
            b.cap = 0;
            return;
        }
        b.cpu = static_cast<std::uint8_t *>(dkMemBlockGetCpuAddr(b.mem));
        b.addr = dkMemBlockGetGpuAddr(b.mem);
    }
    if (vb) std::memcpy(b.cpu, LV.vertices.data(), vb);
    if (sb) std::memcpy(b.cpu + soff, LV.setups.data(), sb);
    if (pb) std::memcpy(b.cpu + poff, LV.params.data(), pb);
    g_gpu.vaddr = b.addr, g_gpu.saddr = b.addr + soff, g_gpu.paddr = b.addr + poff;
    g_gpu.vsize = static_cast<std::uint32_t>(std::max<std::uint64_t>(vb, 256));
    g_gpu.ssize = static_cast<std::uint32_t>(poff - soff);
    g_gpu.psize = static_cast<std::uint32_t>(need - poff);
    ensure_idx(static_cast<std::uint32_t>(LV.params.size()) + 1);
}

std::uint32_t live_units() {
    using namespace live;
    std::uint64_t n = LV.ops.size();  // what the in-flight window counts is submissions to the queue; a draw run is command words inside its chunk (bounded by room())
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(n, 1u << 20));
}

WGPUComputePassEncoder live_encode(WGPUCommandEncoder, std::uint32_t, WGPUComputePassEncoder pass) { return pass; }

namespace live {

DkBlendFactor factor_of(std::uint32_t f, bool dual, bool alpha) {
    switch (f) {
    case kZero: return DkBlendFactor_Zero;
    case kOne: return DkBlendFactor_One;
    case kSrcA: return dual ? (alpha ? DkBlendFactor_Src1Alpha : DkBlendFactor_Src1Color) : DkBlendFactor_SrcAlpha;
    case kInvSrcA: return dual ? (alpha ? DkBlendFactor_InvSrc1Alpha : DkBlendFactor_InvSrc1Color) : DkBlendFactor_InvSrcAlpha;
    case kConst: return DkBlendFactor_ConstColor;
    default: return DkBlendFactor_InvConstColor;
    }
}

struct ViewBlock {
    float view[4];
    std::uint32_t mode[4];
};

struct Enc {
    DkCmdBuf cb = nullptr;
    bool (*room)(void *, std::uint32_t) = nullptr;
    void *user = nullptr;
    bool gfx = false;           // the card's graphics state is recorded in the current list
    Gen *rt = nullptr;          // the bound render target
    const DekoImg *tex = nullptr;  // the bound draw texture
    std::uint32_t key = ~0u;    // the bound draw state (pipe_key), ~0 none
    int shaders = -1;           // 0 draw, 1 dual draw, 2 colour load, 3 depth load
    ViewBlock vb{};
    bool vb_valid = false;
    std::uint32_t sc[4] = {~0u, ~0u, ~0u, ~0u};
    double bc = -1.0;
    std::uint32_t draws = 0;
};

void barrier(Enc &e) { dkCmdBufBarrier(e.cb, DkBarrier_Full, DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader | DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors | DkInvalidateFlags_Zcull); }

void forget(Enc &e) {
    e.gfx = false;
    e.rt = nullptr;
    e.tex = nullptr;
    e.key = ~0u;
    e.shaders = -1;
    e.vb_valid = false;
    for (std::uint32_t &v : e.sc) v = ~0u;
    e.bc = -1.0;
}

// room for `units` of work in the current list; a new list forgets every state recorded so far
void need(Enc &e, std::uint32_t units) {
    if (e.room && e.room(e.user, units)) forget(e);
}

void common(Enc &e) {  // descriptor sets (every list: control state does not carry over)
    dkCmdBufBindImageDescriptorSet(e.cb, g_gpu.img_desc_addr, kDescs);
    dkCmdBufBindSamplerDescriptorSet(e.cb, g_gpu.smp_desc_addr, 1);
}

void gfx_setup(Enc &e) {
    if (e.gfx) return;
    common(e);
    DkRasterizerState rs;
    dkRasterizerStateDefaults(&rs);
    rs.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(e.cb, &rs);
    static const DkVtxAttribState attribs[6] = {
        {0, 0, 0, DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0},
        {0, 0, 8, DkVtxAttribSize_1x32, DkVtxAttribType_Float, 0},
        {0, 0, 12, DkVtxAttribSize_4x32, DkVtxAttribType_Float, 0},
        {0, 0, 28, DkVtxAttribSize_3x32, DkVtxAttribType_Float, 0},
        {0, 0, 40, DkVtxAttribSize_1x32, DkVtxAttribType_Float, 0},
        {0, 0, 44, DkVtxAttribSize_1x32, DkVtxAttribType_Uint, 0},
    };
    static const DkVtxBufferState vbs[1] = {{sizeof(Vtx), 0}};
    dkCmdBufBindVtxAttribState(e.cb, attribs, 6);
    dkCmdBufBindVtxBufferState(e.cb, vbs, 1);
    dkCmdBufBindVtxBuffer(e.cb, 0, g_gpu.vaddr, g_gpu.vsize);
    DkBufExtents p[8];
    g_ctx.painter_ssbo(p);
    const DkBufExtents frag[5] = {{g_gpu.saddr, g_gpu.ssize}, p[0], p[1], p[4], p[7]};  // setups, vram, tables, clut, decoded
    dkCmdBufBindStorageBuffers(e.cb, DkStage_Fragment, 0, frag, 5);
    dkCmdBufBindUniformBuffer(e.cb, DkStage_Vertex, 0, g_gpu.view_addr, kViewBytes);
    dkCmdBufBindUniformBuffer(e.cb, DkStage_Fragment, 0, g_gpu.view_addr, kViewBytes);
    e.gfx = true;
}

void push_view(Enc &e, const ViewBlock &v) {
    if (e.vb_valid && std::memcmp(&e.vb, &v, sizeof v) == 0) return;
    dkCmdBufPushConstants(e.cb, g_gpu.view_addr, kViewBytes, 0, sizeof v, &v);
    e.vb = v;
    e.vb_valid = true;
}

void bind_rt(Enc &e, Gen &g) {
    if (e.rt == &g) return;
    DkImageView const *cols[1] = {&g.color.view};
    dkCmdBufBindRenderTargets(e.cb, cols, 1, &g.depth.view);
    const DkViewport vp = {0.0f, 0.0f, static_cast<float>(g.w), static_cast<float>(g.h), 0.0f, 1.0f};
    dkCmdBufSetViewports(e.cb, 0, &vp, 1);
    e.rt = &g;
    for (std::uint32_t &v : e.sc) v = ~0u;
}

// the sum picture of g as the render target, with g's depth (a wrap-around add batch)
void bind_rt_acc(Enc &e, Gen &g) {
    DkImageView const *cols[1] = {&g.accum.view};
    dkCmdBufBindRenderTargets(e.cb, cols, 1, &g.depth.view);
    const DkViewport vp = {0.0f, 0.0f, static_cast<float>(g.w), static_cast<float>(g.h), 0.0f, 1.0f};
    dkCmdBufSetViewports(e.cb, 0, &vp, 1);
    e.rt = nullptr;
    for (std::uint32_t &v : e.sc) v = ~0u;
}

void set_scissor(Enc &e, const std::uint32_t r[4]) {
    if (std::memcmp(e.sc, r, sizeof e.sc) == 0) return;
    const DkScissor s = {r[0], r[1], r[2], r[3]};
    dkCmdBufSetScissors(e.cb, 0, &s, 1);
    std::memcpy(e.sc, r, sizeof e.sc);
}

void bind_tex(Enc &e, const DekoImg *t) {
    if (!t || t->desc == ~0u) t = &g_gpu.dummy;
    if (e.tex == t) return;
    dkCmdBufBindTexture(e.cb, DkStage_Fragment, 0, dkMakeTextureHandle(t->desc, 0));
    e.tex = t;
}

void bind_gfx_shaders(Enc &e, int which) {
    if (e.shaders == which) return;
    const DkShader *s[2];
    s[0] = (which == 2 || which == 3 || which == 5) ? &g_gpu.full_vs : &g_gpu.vs;
    s[1] = which == 0 ? &g_gpu.fs : which == 1 ? &g_gpu.fs_dual : which == 2 ? &g_gpu.load_c_fs : which == 3 ? &g_gpu.load_z_fs : which == 4 ? &g_gpu.fs_wrap : which == 6 ? &g_gpu.fs_pal : which == 7 ? &g_gpu.fs_dual_pal : which == 8 ? &g_gpu.fs_pal_bl : which == 9 ? &g_gpu.fs_pal_pt : &g_gpu.wrap_resolve;
    dkCmdBufBindShaders(e.cb, DkStageFlag_GraphicsMask, s, 2);
    e.shaders = which;
}

// the draw state of one look (what hwdraw.cpp's build_pipeline makes a wgpu pipeline of)
void apply(Enc &e, Gen &g, const Look &l, bool depth_only, bool alpha_only) {
    const std::uint32_t key = pipe_key(l, depth_only, alpha_only);
    if (e.key == key) return;
    const bool dual = g_dual && l.alpha_two && !depth_only && !alpha_only;
    if (l.wrap) {  // the shapes' terms summed in the sum picture (float, no saturation), depth tested, never written; C1b: the sum picture's alpha carries each shape's alpha (last shape wins)
        bind_gfx_shaders(e, 4);
        DkBlendState bs;
        dkBlendStateDefaults(&bs);
        bs.colorBlendOp = DkBlendOp_Add, bs.srcColorBlendFactor = DkBlendFactor_One, bs.dstColorBlendFactor = DkBlendFactor_One;
        bs.alphaBlendOp = DkBlendOp_Add, bs.srcAlphaBlendFactor = DkBlendFactor_One, bs.dstAlphaBlendFactor = DkBlendFactor_Zero;  // C1b: the sum picture's alpha replaces (last shape wins); the colour still adds
        DkColorState cs;
        dkColorStateDefaults(&cs);
        cs.blendEnableMask = 1u;
        dkCmdBufBindColorState(e.cb, &cs);
        dkCmdBufBindBlendState(e.cb, 0, &bs);
        DkColorWriteState cw;
        dkColorWriteStateDefaults(&cw);
        dkColorWriteStateSetMask(&cw, 0, l.mask);  // C1b: a mask-7 shape writes RGB only -- it must not overwrite the accum alpha
        dkCmdBufBindColorWriteState(e.cb, &cw);
        DkDepthStencilState ds;
        dkDepthStencilStateDefaults(&ds);
        ds.depthTestEnable = 1;
        ds.depthWriteEnable = 0;
        ds.depthCompareOp = l.ztest == 0 ? DkCompareOp_Always : l.ztest == 1 ? DkCompareOp_Gequal : DkCompareOp_Greater;
        dkCmdBufBindDepthStencilState(e.cb, &ds);
        ViewBlock v{};
        v.view[0] = static_cast<float>(g.w), v.view[1] = static_cast<float>(g.h), v.view[2] = 0.0f, v.view[3] = g_round;
        push_view(e, v);
        e.key = key;
        return;
    }
    bind_gfx_shaders(e, dual ? 1 : 0);
    DkBlendState bs;
    dkBlendStateDefaults(&bs);
    bs.colorBlendOp = l.op == 0 ? DkBlendOp_Add : l.op == 1 ? DkBlendOp_Sub : DkBlendOp_RevSub;
    bs.srcColorBlendFactor = factor_of(l.src, dual, false);
    bs.dstColorBlendFactor = factor_of(l.dst, dual, false);
    bs.alphaBlendOp = DkBlendOp_Add;
    bs.srcAlphaBlendFactor = DkBlendFactor_One;
    bs.dstAlphaBlendFactor = DkBlendFactor_Zero;
    if (dual) {
        if (!l.blend) bs.colorBlendOp = DkBlendOp_Add, bs.srcColorBlendFactor = DkBlendFactor_One, bs.dstColorBlendFactor = DkBlendFactor_Zero;
        bs.srcAlphaBlendFactor = DkBlendFactor_Src1Alpha;
        bs.dstAlphaBlendFactor = DkBlendFactor_InvSrc1Alpha;
    }
    DkColorState cs;
    dkColorStateDefaults(&cs);
    cs.blendEnableMask = ((l.blend || dual) && !depth_only && !alpha_only) ? 1u : 0u;
    dkCmdBufBindColorState(e.cb, &cs);
    dkCmdBufBindBlendState(e.cb, 0, &bs);
    DkColorWriteState cw;
    dkColorWriteStateDefaults(&cw);
    dkColorWriteStateSetMask(&cw, 0, depth_only ? 0u : alpha_only ? 8u : dual ? (l.mask | 8u) : l.mask);
    dkCmdBufBindColorWriteState(e.cb, &cw);
    DkDepthStencilState ds;
    dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = 1;
    ds.depthWriteEnable = (depth_only ? true : alpha_only ? false : (l.zwrite && !l.two_pass)) ? 1 : 0;
    ds.depthCompareOp = l.ztest == 0 ? DkCompareOp_Always : l.ztest == 1 ? DkCompareOp_Gequal : DkCompareOp_Greater;
    dkCmdBufBindDepthStencilState(e.cb, &ds);
    const bool colour_draw = !depth_only && !alpha_only && g_round > 0.0f;
    const bool shifted = colour_draw && l.blend && !l.premul && l.src >= kSrcA;
    const std::uint32_t bmode = (!colour_draw || (!l.blend && !l.premul)) ? 0u : l.premul == 1 ? 2u : l.premul == 2 ? 3u : shifted ? 1u : 0u;
    ViewBlock v{};
    v.view[0] = static_cast<float>(g.w), v.view[1] = static_cast<float>(g.h), v.view[2] = 0.0f, v.view[3] = g_round;
    v.mode[0] = (alpha_only ? 1u : 0u) | (depth_only ? 2u : 0u) | (bmode << 2) | ((l.fix ? 1u : 0u) << 4) | (((l.src == kInvSrcA || l.src == kInvConst) ? 1u : 0u) << 5);
    push_view(e, v);
    e.key = key;
}

// a full-screen triangle cut to a rectangle: the colour (z = false) or the depth (z = true) the chip's memory holds
void load_draw(Enc &e, Gen &g, bool z, std::uint32_t rec, const std::uint32_t r[4]) {
    need(e, 6);
    barrier(e);
    gfx_setup(e);
    bind_rt(e, g);
    set_scissor(e, r);
    bind_gfx_shaders(e, z ? 3 : 2);
    DkColorState cs;
    dkColorStateDefaults(&cs);
    dkCmdBufBindColorState(e.cb, &cs);
    DkColorWriteState cw;
    dkColorWriteStateDefaults(&cw);
    dkColorWriteStateSetMask(&cw, 0, z ? 0u : 15u);
    dkCmdBufBindColorWriteState(e.cb, &cw);
    DkDepthStencilState ds;
    dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = z ? 1 : 0;
    ds.depthWriteEnable = z ? 1 : 0;
    ds.depthCompareOp = DkCompareOp_Always;
    dkCmdBufBindDepthStencilState(e.cb, &ds);
    ViewBlock v{};
    v.view[0] = static_cast<float>(g.w), v.view[1] = static_cast<float>(g.h), v.view[2] = static_cast<float>(rec), v.view[3] = g_round;
    push_view(e, v);
    dkCmdBufDraw(e.cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    e.key = ~0u;
}

// a compute op of the card (write-backs, the display): the painter's buffers with the card's parameters and setups in its params / data slots
void compute(Enc &e, const DkShader &sh, std::uint32_t param, std::uint32_t x, std::uint32_t y, const DekoImg *tex) {
    need(e, 3);
    barrier(e);
    common(e);
    DkBufExtents p[8];
    g_ctx.painter_ssbo(p);
    p[2] = {g_gpu.paddr, g_gpu.psize};
    p[3] = {g_gpu.saddr, g_gpu.ssize};
    dkCmdBufBindStorageBuffers(e.cb, DkStage_Compute, 0, p, 8);
    const DkShader *one[1] = {&sh};
    dkCmdBufBindShaders(e.cb, DkStageFlag_Compute, one, 1);
    dkCmdBufBindUniformBuffer(e.cb, DkStage_Compute, 0, g_gpu.idx_addr + static_cast<DkGpuAddr>(param) * 256, 256);
    if (tex) dkCmdBufBindTexture(e.cb, DkStage_Compute, 0, dkMakeTextureHandle(tex->desc, 0));
    if (x && y) dkCmdBufDispatchCompute(e.cb, x, y, 1);
}

}  // namespace live

void (*g_card_ts)(void *, int) = nullptr;
void *g_card_ts_user = nullptr;

void live_encode_deko(DkCmdBuf cb, std::uint32_t upto, bool (*room)(void *, std::uint32_t), void *user) {
    using namespace live;
    Tm tm(6);
    if (!g_gpu.ok || !g_gpu.vaddr) {  // no data block: the ops are dropped (the picture is wrong, but nothing reads a stale block)
        while (LV.cursor < LV.ops.size() && LV.ops[LV.cursor].after <= upto) ++LV.cursor;
        return;
    }
    Enc e;
    e.cb = cb, e.room = room, e.user = user;
    while (LV.cursor < LV.ops.size() && LV.ops[LV.cursor].after <= upto) {
        const LOp &op = LV.ops[LV.cursor++];
        struct TsOp {
            explicit TsOp(int s) { if (g_card_ts) g_card_ts(g_card_ts_user, s); }
            ~TsOp() { if (g_card_ts) g_card_ts(g_card_ts_user, -1); }
        } ts_op(op.kind == LOp::Store ? 0 : op.kind == LOp::StoreZ ? 1 : op.kind == LOp::Display ? 2 : op.kind == LOp::Load ? 3 : op.kind == LOp::LoadZ ? 4 : op.kind == LOp::Copy || op.kind == LOp::WrapResolve ? 5 : op.src ? 7 : 6);
        switch (op.kind) {
        case LOp::Store:
            compute(e, g_gpu.store, op.param, op.x, op.y, &op.g->color);
            e.gfx = false;
            break;
        case LOp::StoreZ:
            compute(e, g_gpu.store_z, op.param, op.x, op.y, &op.g->depth);
            e.gfx = false;
            break;
        case LOp::Display:
            compute(e, g_gpu.display, op.param, op.x, op.y, &op.g->color);
            e.gfx = false;
            break;
        case LOp::Load: {
            const auto &p = LV.params[op.param];
            const std::uint32_t r[4] = {p[1], p[2], p[3], p[4]};
            load_draw(e, *op.g, false, p[0] / kHwSetup, r);
            break;
        }
        case LOp::LoadZ:
            load_draw(e, *op.g, true, LV.params[op.param][0] / kHwSetup, op.rect);
            break;
        case LOp::Copy: {
            need(e, 4);
            barrier(e);
            if (op.g->shadow.mem) {
                const DkImageRect r = {op.rect[0], op.rect[1], 0, op.rect[2], op.rect[3], 1};
                dkCmdBufCopyImage(cb, &op.g->color.view, &r, &op.g->shadow.view, &r, 0);
            }
            break;
        }
        case LOp::WrapResolve: {  // colours + sums modulo 256 (32 per step for a 16-bit picture) where a shape drew; the sums back to zero (C1: src_tex is the picture itself, not a shadow copy)
            Gen &g = *op.g;
            need(e, 6);
            barrier(e);
            gfx_setup(e);
            DkImageView const *cols[2] = {&g.color.view, &g.accum.view};
            dkCmdBufBindRenderTargets(cb, cols, 2, nullptr);
            const DkViewport vps[2] = {{0.0f, 0.0f, static_cast<float>(g.w), static_cast<float>(g.h), 0.0f, 1.0f}, {0.0f, 0.0f, static_cast<float>(g.w), static_cast<float>(g.h), 0.0f, 1.0f}};
            dkCmdBufSetViewports(cb, 0, vps, 2);
            e.rt = nullptr;
            for (std::uint32_t &v : e.sc) v = ~0u;
            set_scissor(e, op.rect);
            bind_gfx_shaders(e, 5);
            DkColorState cs;
            dkColorStateDefaults(&cs);
            dkCmdBufBindColorState(cb, &cs);
            DkColorWriteState cw;
            dkColorWriteStateDefaults(&cw);
            dkColorWriteStateSetMask(&cw, 0, 15u);
            dkColorWriteStateSetMask(&cw, 1, 15u);
            dkCmdBufBindColorWriteState(cb, &cw);
            DkDepthStencilState ds;
            dkDepthStencilStateDefaults(&ds);
            ds.depthTestEnable = 0;
            ds.depthWriteEnable = 0;
            dkCmdBufBindDepthStencilState(cb, &ds);
            const DkResHandle h[2] = {dkMakeTextureHandle(g.color.desc, 0), dkMakeTextureHandle(g.accum.desc, 0)};  // C1: the resolve reads the picture itself, not a shadow copy (no Copy snapshot)
            dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h, 2);
            e.tex = nullptr;
            ViewBlock v{};
            v.view[0] = static_cast<float>(g.w), v.view[1] = static_cast<float>(g.h), v.view[2] = static_cast<float>(op.param), v.view[3] = g_round;
            push_view(e, v);
            dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
            e.key = ~0u;
            break;
        }
        case LOp::Draw: {
            Gen &g = *op.g;
            const DekoImg *src = op.src ? (op.src == op.g ? &g.shadow : &op.src->color) : nullptr;
            const auto start = [&] {
                barrier(e);
                gfx_setup(e);
                if (op.wrap) bind_rt_acc(e, g);
                else bind_rt(e, g);
                bind_tex(e, src);
            };
            need(e, 6);
            start();
            const LOp *cur_op = &op;
            for (;;) {
                for (std::uint32_t ri = cur_op->run_first; ri < cur_op->run_first + cur_op->run_count; ++ri) {
                    Run &r = LV.runs[ri];
                    {
                        Tm tm_wait(1);
                        collect(r);
                    }
                    LV.st.runs += r.cuts.size();
                    const auto state = [&] {  // scissor and blend constant of the run (again after a new list)
                        set_scissor(e, r.scissor);
                        if (r.look.blend && (r.look.src == kConst || r.look.src == kInvConst || r.look.dst == kConst || r.look.dst == kInvConst) && e.bc != r.look.constant) {
                            const float c = static_cast<float>(r.look.constant);
                            dkCmdBufSetBlendConst(cb, c, c, c, c);
                            e.bc = r.look.constant;
                        }
                    };
                    state();
                    const auto draw = [&](bool depth_only, bool alpha_only, std::uint32_t first, std::uint32_t vertices) {
                        if (!vertices) return;
                        // chunk budget in the painter's units (128 bytes of command memory): a draw is a few words, a change of state a few hundred bytes
                        const std::uint32_t units = (pipe_key(r.look, depth_only, alpha_only) != e.key ? 3u : 0u) + ((++e.draws % 4u) == 0u ? 1u : 0u);
                        if (units && e.room && e.room(e.user, units)) {
                            forget(e);
                            start();
                            state();
                        }
                        apply(e, g, r.look, depth_only, alpha_only);
                        if (g_gpu.fs_pal_ok) {
                            static const int fpm = [] { const std::string v = os::env("PS2_GPU_HW_FSPAL"); return v.empty() ? 1 : std::atoi(v.c_str()); }();
                            const bool on = fpm == 1 || (fpm == 2 && g_ctx.presents && ((g_ctx.presents() / 300) & 1));
                            const bool dual_now = g_dual && r.look.alpha_two && !depth_only && !alpha_only;
                            static const int fdm = [] { const std::string v = os::env("PS2_GPU_HW_FSPAL_DUAL"); return v.empty() ? 1 : std::atoi(v.c_str()); }();
                            const bool don = g_gpu.fs_dual_pal_ok && (fdm == 1 || (fdm == 2 && g_ctx.presents && ((g_ctx.presents() / 300) & 1)));
                            static const int ffm = [] { const std::string v = os::env("PS2_GPU_HW_FSFILT"); return v.empty() ? 1 : std::atoi(v.c_str()); }();
                            const bool fon = ffm == 1 || (ffm == 2 && g_ctx.presents && ((g_ctx.presents() / 300) & 1));
                            if (on && r.pal && !r.look.wrap && !dual_now) bind_gfx_shaders(e, (fon && r.filt == 1 && g_gpu.fs_pal_bl_ok) ? 8 : (fon && r.filt == 2 && g_gpu.fs_pal_pt_ok) ? 9 : 6);
                            else if (on && r.pal && !r.look.wrap && dual_now && don) bind_gfx_shaders(e, 7);
                            else if (e.shaders == 6 || e.shaders == 7 || e.shaders == 8 || e.shaders == 9) bind_gfx_shaders(e, dual_now ? 1 : 0);
                        }
                        dkCmdBufDraw(cb, DkPrimitive_Triangles, vertices, 1, first, 0);
                        {
                            static std::uint64_t fsc[10] = {}, fsv[10] = {}, last_blk = 0;
                            const std::uint64_t blk = g_ctx.presents ? g_ctx.presents() / 300 : 0;
                            if (blk != last_blk) {
                                std::fprintf(stderr, "[fs-census] block %llu draws/verts: fs %llu/%llu dual %llu/%llu pal %llu/%llu dualpal %llu/%llu bl %llu/%llu pt %llu/%llu\n", (unsigned long long)last_blk,
                                    (unsigned long long)fsc[0], (unsigned long long)fsv[0], (unsigned long long)fsc[1], (unsigned long long)fsv[1], (unsigned long long)fsc[6], (unsigned long long)fsv[6],
                                    (unsigned long long)fsc[7], (unsigned long long)fsv[7], (unsigned long long)fsc[8], (unsigned long long)fsv[8], (unsigned long long)fsc[9], (unsigned long long)fsv[9]);
                                for (auto &x : fsc) x = 0;
                                for (auto &x : fsv) x = 0;
                                last_blk = blk;
                            }
                            const int wsh = e.shaders >= 0 && e.shaders < 10 ? e.shaders : 0;
                            ++fsc[wsh]; fsv[wsh] += vertices;
                        }
                        ++LV.st.draws;
                    };
                    const auto piece = [&](std::uint32_t first, std::uint32_t vertices) {
                        if (r.look.alpha_two && !g_dual) draw(false, true, first, vertices);
                        draw(false, false, first, vertices);
                        if (r.look.two_pass) draw(true, false, first, vertices);
                    };
                    static const bool one_by_one = os::env("PS2_GPU_HW_ONE_DRAW") == "1";
                    if (one_by_one) {
                        std::uint32_t at = r.first_vertex;
                        for (std::uint32_t sh = 0; sh < r.shapes; ++sh) piece(at, r.counts[sh]), at += r.counts[sh];
                    } else if (r.cuts.empty()) {
                        piece(r.first_vertex, r.vertices);
                    } else {
                        std::uint32_t at = r.first_vertex, first = at, ci = 0;
                        for (std::uint32_t sh = 0; sh < r.shapes; ++sh) {
                            if (ci < r.cuts.size() && r.cuts[ci] == sh) {
                                ++ci;
                                piece(first, at - first);
                                first = at;
                            }
                            at += r.counts[sh];
                        }
                        piece(first, at - first);
                    }
                }
                if (g_merge_passes && LV.cursor < LV.ops.size() && LV.ops[LV.cursor].kind == LOp::Draw && LV.ops[LV.cursor].g == op.g && LV.ops[LV.cursor].src == op.src && LV.ops[LV.cursor].wrap == op.wrap && LV.ops[LV.cursor].after == cur_op->after) {
                    cur_op = &LV.ops[LV.cursor++];
                    continue;
                }
                break;
            }
            break;
        }
        }
    }
}

void watch_word() {}

void live_submitted() {
    using namespace live;
    if (!LV.on) return;
    Tm tm(7);
    if (g_log) {
        for (std::size_t i = 1; i < LV.ops.size(); ++i) {
            const LOp &a = LV.ops[i - 1], &b = LV.ops[i];
            if (b.kind != LOp::Draw) continue;
            const int k = a.kind == LOp::Copy ? 10 : a.kind != LOp::Draw ? a.kind : 6 + (a.g == b.g ? 0 : 2) + (a.after == b.after ? 0 : 1);
            ++g_before_draw[k];
        }
    }
    LV.ops.clear();
    LV.cursor = 0;
    LV.vertices.clear();
    LV.setups.clear();
    LV.params.clear();
    LV.runs.clear();
    for (auto &g : LV.retired) LV.graveyard.emplace_back(LV.serial, std::move(g));
    LV.retired.clear();
    while (!LV.graveyard.empty() && LV.graveyard.front().first + kRing + 2 <= LV.serial) LV.graveyard.pop_front();  // the slot fences have passed for those submits
    ++LV.serial;
    // a short report every 600 submits with card work (PS2_GPU_HW_REPORT=0: none); the full one is live_stats at exit
    static const bool report = os::env("PS2_GPU_HW_REPORT") != "0";
    static std::uint64_t n = 0;
    if (report && ++n % 600 == 0) {
        const Stats &s = LV.st;
        std::fprintf(stderr, "[hw-live] submits %llu: card %llu batches %llu shapes %llu draws; painter %llu batches %llu shapes; fallbacks %llu; loads %llu (%llu px) z %llu; stores %llu (%llu px) z %llu; targets %zu %.1f MB; display card %llu mem %llu\n",
                     static_cast<unsigned long long>(n), static_cast<unsigned long long>(s.card_batches), static_cast<unsigned long long>(s.card_shapes), static_cast<unsigned long long>(s.draws),
                     static_cast<unsigned long long>(s.painter_batches), static_cast<unsigned long long>(s.painter_shapes), static_cast<unsigned long long>(s.fallbacks), static_cast<unsigned long long>(s.loads),
                     static_cast<unsigned long long>(s.load_px), static_cast<unsigned long long>(s.load_zs), static_cast<unsigned long long>(s.stores), static_cast<unsigned long long>(s.store_px),
                     static_cast<unsigned long long>(s.store_zs), LV.targets.size(), static_cast<double>(LV.bytes) / 1048576.0, static_cast<unsigned long long>(s.display_card), static_cast<unsigned long long>(s.display_memory));
        if (n % 3000 == 0) {
            for (const auto &kv : s.refused) std::fprintf(stderr, "[hw-live] painter keeps: %s (%llu setups)\n", kv.first.c_str(), static_cast<unsigned long long>(kv.second));
            std::fprintf(stderr, "[hw-live] small batches to the painter: %llu would start a stretch, %llu dirty; heavy runs %llu batches (%llu shapes)\n", static_cast<unsigned long long>(g_small_switch),
                         static_cast<unsigned long long>(g_small_dirty), static_cast<unsigned long long>(g_heavy_batches), static_cast<unsigned long long>(g_heavy_shapes));
            std::fprintf(stderr, "[hw-live] write-backs by cause: reader %llu writer %llu overlap %llu texture %llu load %llu growth %llu painter %llu other %llu; fed other %llu self %llu refused %llu\n",
                         static_cast<unsigned long long>(s.by_reader), static_cast<unsigned long long>(s.by_writer), static_cast<unsigned long long>(s.by_overlap), static_cast<unsigned long long>(s.by_read),
                         static_cast<unsigned long long>(s.by_load), static_cast<unsigned long long>(s.by_grow), static_cast<unsigned long long>(s.by_painter), static_cast<unsigned long long>(s.by_other),
                         static_cast<unsigned long long>(s.fed_other), static_cast<unsigned long long>(s.fed_self), static_cast<unsigned long long>(s.fed_refused));
            if (g_log) {  // PS2_GPU_HW_LOG=1: the 25 commonest write-back / feedback reasons over the last 3000 submits
                std::vector<std::pair<std::string, std::pair<std::uint64_t, std::uint64_t>>> v(LV.st.kinds.begin(), LV.st.kinds.end());
                std::sort(v.begin(), v.end(), [](const auto &a, const auto &c) { return a.second.first + a.second.second > c.second.first + c.second.second; });
                for (std::size_t i = 0; i < v.size() && i < 25; ++i)
                    std::fprintf(stderr, "[hw-kinds] %llu %llu: %s\n", static_cast<unsigned long long>(v[i].second.first), static_cast<unsigned long long>(v[i].second.second), v[i].first.c_str());
                LV.st.kinds.clear();
            }
            if (g_time) {  // PS2_GPU_HW_TIME=1: processor time per step over the last 3000 submits, ms per submit
                std::fprintf(stderr, "[hw-time]");
                for (int i = 0; i < kTimes; ++i) std::fprintf(stderr, " %s %.2f |", g_tname[i], static_cast<double>(g_tns[i]) / 1e6 / 3000.0), g_tns[i] = 0;
                std::fprintf(stderr, "\n");
            }
        }
    }
}

void live_stats() {
    using namespace live;
    if (!LV.on) return;
    if (g_log) {
        std::fprintf(stderr, "[hw-live] before a draw:");
        for (std::uint64_t n : g_before_draw) std::fprintf(stderr, " %llu", static_cast<unsigned long long>(n));
        std::fprintf(stderr, " (load, store, depth store, depth load, -, display, draw same picture, same picture later, other picture, other picture later, copy)\n");
    }
    const Stats &s = LV.st;
    std::fprintf(stderr, "[hw-live] batches: card %llu (%llu shapes, %llu runs, %llu draws), painter %llu (%llu shapes), fallbacks %llu\n", static_cast<unsigned long long>(s.card_batches),
                 static_cast<unsigned long long>(s.card_shapes), static_cast<unsigned long long>(s.runs), static_cast<unsigned long long>(s.draws), static_cast<unsigned long long>(s.painter_batches),
                 static_cast<unsigned long long>(s.painter_shapes), static_cast<unsigned long long>(s.fallbacks));
    std::fprintf(stderr, "[hw-live] textures that are pictures on the card (PS2_GPU_HW_FEEDBACK=%d): %llu batches sampled another picture, %llu a copy of their own (%llu px copied), %llu refused (written back); %llu 24-bit pictures left on the card for textures of the top byte\n", g_feedback,
                 static_cast<unsigned long long>(s.fed_other), static_cast<unsigned long long>(s.fed_self), static_cast<unsigned long long>(s.copy_px), static_cast<unsigned long long>(s.fed_refused),
                 static_cast<unsigned long long>(s.top_byte_kept));
    std::fprintf(stderr, "[hw-live] pipelines: %llu made in the background, %llu failed, %llu setups waited for one\n[hw-live] loads %llu colour (%llu px) %llu depth; write-backs %llu colour (%llu px) %llu depth; growths %llu evictions %llu state drops %llu\n", static_cast<unsigned long long>(g_async_done), static_cast<unsigned long long>(g_async_failed), static_cast<unsigned long long>(g_waited_routes), static_cast<unsigned long long>(s.loads),
                 static_cast<unsigned long long>(s.load_px), static_cast<unsigned long long>(s.load_zs), static_cast<unsigned long long>(s.stores), static_cast<unsigned long long>(s.store_px),
                 static_cast<unsigned long long>(s.store_zs), static_cast<unsigned long long>(s.growths), static_cast<unsigned long long>(s.evictions), static_cast<unsigned long long>(s.state_drops));
    std::fprintf(stderr, "[hw-live] write-backs by cause: reader %llu writer %llu overlap %llu texture %llu load %llu growth %llu painter %llu eager %llu other %llu; display from a target %llu, from memory %llu\n",
                 static_cast<unsigned long long>(s.by_reader), static_cast<unsigned long long>(s.by_writer), static_cast<unsigned long long>(s.by_overlap), static_cast<unsigned long long>(s.by_read),
                 static_cast<unsigned long long>(s.by_load), static_cast<unsigned long long>(s.by_grow), static_cast<unsigned long long>(s.by_painter), static_cast<unsigned long long>(s.by_eager),
                 static_cast<unsigned long long>(s.by_other), static_cast<unsigned long long>(s.display_card), static_cast<unsigned long long>(s.display_memory));
    if (g_time) {
        for (int i = 0; i < kTimes; ++i) std::fprintf(stderr, "[hw-live] time %-28s %8.1f ms\n", g_tname[i], static_cast<double>(g_tns[i]) / 1e6);
        std::fprintf(stderr, "[hw-live] submits: %llu with card work, %llu without\n", static_cast<unsigned long long>(g_wgpu_submits[1]), static_cast<unsigned long long>(g_wgpu_submits[0]));
    }
    std::fprintf(stderr, "[hw-live] batches with fewer than %u shapes that went to the painter: %llu would have started a card stretch, %llu would have made the card write a picture back first\n", g_switch_min, static_cast<unsigned long long>(g_small_switch),
                 static_cast<unsigned long long>(g_small_dirty));
    if (g_time) std::fprintf(stderr, "[hw-live] runs ended inside a batch by a change of: any %llu, scissor %llu, ztest %llu, zwrite %llu, alpha-test split %llu, blend %llu, mask/alpha %llu\n", static_cast<unsigned long long>(g_cut_why[0]), static_cast<unsigned long long>(g_cut_why[1]), static_cast<unsigned long long>(g_cut_why[2]), static_cast<unsigned long long>(g_cut_why[3]), static_cast<unsigned long long>(g_cut_why[4]), static_cast<unsigned long long>(g_cut_why[5]), static_cast<unsigned long long>(g_cut_why[6]));
    std::fprintf(stderr, "[hw-live] independence: %llu runs (%llu shapes) checked pixel by pixel, %llu cuts (hash %016llx); %llu batches (%llu shapes) with a run over %u shapes that needed the check went to the painter\n", static_cast<unsigned long long>(g_checked_runs),
                 static_cast<unsigned long long>(g_checked_shapes), static_cast<unsigned long long>(g_checked_cuts), static_cast<unsigned long long>(g_cut_hash), static_cast<unsigned long long>(g_heavy_batches), static_cast<unsigned long long>(g_heavy_shapes), g_indep_max);
    if (const std::string path = os::env("PS2_GPU_HW_PAL_DUMP"); !path.empty() && !pal::wseq.empty()) {  // debugging aid: the record as 4 MB of bytes (alpha where known, 0xFF + 256 words...) for a comparison with PS2_DUMP_VRAM_RAW
        std::vector<std::uint16_t> out(pal::kWords);
        for (std::uint32_t w = 0; w < pal::kWords; ++w) out[w] = pal::word_known(w) ? pal::walpha[w] : 0xFFFFu;
        if (std::FILE *f = std::fopen(path.c_str(), "wb")) {
            std::fwrite(out.data(), 2, out.size(), f);
            std::fclose(f);
        }
    }
    std::fprintf(stderr, "[hw-live] palette record: %llu palette loads, %llu with every entry known; %llu shapes of refinable setups looked at, %llu proved to pass the alpha test (one pass, no check)\n", static_cast<unsigned long long>(pal::n_loads),
                 static_cast<unsigned long long>(pal::n_loads_known), static_cast<unsigned long long>(pal::n_shapes_tried), static_cast<unsigned long long>(pal::n_shapes_pass));
    for (const auto &kv : s.kinds) std::fprintf(stderr, "[hw-live] card draws %llu batches (%llu shapes): %s\n", static_cast<unsigned long long>(kv.second.first), static_cast<unsigned long long>(kv.second.second), kv.first.c_str());
    for (const auto &kv : s.refused) std::fprintf(stderr, "[hw-live] painter keeps: %s (%llu setups)\n", kv.first.c_str(), static_cast<unsigned long long>(kv.second));
}

std::uint64_t live_clock() {
    if (!g_time) return 0;
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

void live_wgpu_time(bool card, std::uint64_t before_finish, std::uint64_t before_submit, std::uint64_t after) {
    if (!g_time || !before_finish) return;
    g_tns[card ? 10 : 12] += before_submit - before_finish;
    g_tns[card ? 11 : 13] += after - before_submit;
    ++g_wgpu_submits[card ? 1 : 0];
}

void memlog_report(void *, void *, std::uint64_t) {}

bool live_init(Context &) { return false; }  // the wgpu entry: the deko build starts with live_init_deko

bool live_init_deko(const DekoCtx &ctx) {
    using namespace live;
    if (ctx.scale != 1) {
        std::fprintf(stderr, "[hw-live] needs the internal scale 1: the painter draws everything\n");
        return false;
    }
    g_dual = want_dual();
    pal::on = g_pal_refine = os::env("PS2_GPU_HW_PAL") != "0";
    g_direct = true;
    g_linear = true;
    g_check = false;
    g_eager = os::env("PS2_GPU_HW_EAGER") == "1";
    if (const std::string fb = os::env("PS2_GPU_HW_FEEDBACK"); !fb.empty()) g_feedback = fb == "other" ? 1 : fb == "self" ? 2 : fb == "0" ? 0 : 3;
    g_indep = os::env("PS2_GPU_HW_INDEP") != "0";
    g_indep_depth = os::env("PS2_GPU_HW_INDEP") != "3";
    g_indep_exact = false;
    g_indep_max = 0;
    g_indep_pix = 0;
    g_stamp_scalar = os::env("PS2_GPU_HW_STAMP") == "scalar";
    if (!g_pool) {  // helper threads for the independence check (default none on the console: its cores run the game)
        unsigned n = 0;
        if (const std::string t = os::env("PS2_HW_CHECK_THREADS"); !t.empty()) n = static_cast<unsigned>(std::atoi(t.c_str()));
        if (n) g_pool = new CheckPool(), g_pool->start(n);
    }
    g_merge_passes = os::env("PS2_GPU_HW_MERGE") != "0";
    g_check_chunk = g_pool ? 1024u : 0u;
    if (const std::string t = os::env("PS2_HW_CHECK_CHUNK"); !t.empty()) g_check_chunk = static_cast<std::uint32_t>(std::atoi(t.c_str()));
    g_switch_min = 256;
    if (const std::string m = os::env("PS2_GPU_HW_SWITCH_MIN"); !m.empty()) g_switch_min = static_cast<std::uint32_t>(std::atoll(m.c_str()));
    if (const std::string m = os::env("PS2_GPU_HW_INDEP_PIXELS"); !m.empty()) g_indep_pix = static_cast<std::uint64_t>(std::atoll(m.c_str()));
    if (const std::string m = os::env("PS2_GPU_HW_INDEP_MAX"); !m.empty()) g_indep_max = m == "all" ? ~0u : static_cast<std::uint32_t>(std::atoll(m.c_str()));
    PRE.on = g_pool && g_indep && g_check_chunk > 0 && g_indep_max == ~0u && os::env("PS2_GPU_HW_PRE") != "0";
    g_time = os::env("PS2_GPU_HW_TIME") == "1";
    g_log = os::env("PS2_GPU_HW_LOG") == "1";
    if (const std::string r = os::env("PS2_GPU_HW_ROUND"); !r.empty()) g_round = static_cast<float>(std::atof(r.c_str()));
    if (const std::string m = os::env("PS2_GPU_HW_CAP_MB"); !m.empty()) LV.cap_bytes = static_cast<std::uint64_t>(std::atoll(m.c_str())) << 20;
    if (!ctx.painter_ssbo || !build_gpu(ctx)) {
        std::fprintf(stderr, "[hw-live] the card path could not be set up: the painter draws everything\n");
        return false;
    }
    LV.on = true;
    std::fprintf(stderr, "[hw-live] deko3d card path on (PS2_GPU_HW=1): switch min %u, indep max %u, cap %llu MB, dual-source %s%s%s\n", g_switch_min, g_indep_max,
                 static_cast<unsigned long long>(LV.cap_bytes >> 20), g_dual ? "on" : "off", g_eager ? ", EAGER" : "", g_log ? ", LOG" : "");
    return true;
}

}  // namespace ps2::gs::gpu::hw

// The texture cache experiment (hwcache.cpp) is not part of the deko build: inert stand-ins, as gpu_hw_stubs.cpp had them.
namespace ps2::gs::gpu::hwcache {

bool g_on = false;
void init() {}
bool counting() { return false; }
bool verify_on() { return false; }
void configure(std::uint32_t, std::uint32_t, bool) {}
void write_region(std::uint32_t, std::uint32_t, std::uint32_t, int, int, int, int, Writer) {}
void write_pages(const Pages &, Writer) {}
void write_upload(std::uint32_t, std::uint32_t, std::uint32_t, int, int, int, int, bool, const std::uint8_t *, std::size_t) {}
void state_loaded() {}
void clut_load(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t,
               std::uint32_t) {}
void replay_snapshot() {}
void replay_restore() {}
void forget() {}
void capture_pre(std::uint32_t, std::uint32_t, std::size_t, std::size_t) {}
void pending_clear() {}
void replay_compute(std::uint32_t, std::uint32_t) {}
std::uint32_t reserve(const Request &) { return ~0u; }
void stats_reset() {}
void stats_print(const char *) {}
Request request_of(const std::uint32_t *) { return {}; }
Lookup lookup(const Request &) { return {}; }
void set_alpha(std::uint32_t, std::uint8_t, std::uint8_t) {}
void batch_textures(const std::uint32_t *, std::uint32_t, std::uint32_t) {}
void frame_end() {}
void verify(const std::uint8_t *) {}
void report() {}

}  // namespace ps2::gs::gpu::hwcache