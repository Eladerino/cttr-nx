// The four sets of draw programs (PS2_RASTER_TWO in gs/gpu/gpu.cpp) must paint the same pictures, bit for bit and at every sample of a scaled
// picture: the same random frames by each in turn, all of graphics memory compared. Shapes of every kind, tests, blends and masks of every
// kind, textures with and without palettes and pictures the frame itself drew, and textures and palettes that change between the shapes: the
// first set runs them in the order they came (gpu::gather_uploads), the others gathered.
//     PS2_SCALE=2 ./ps2rastertwotest [frames] [shapes/60]
#include "gs/gpu/gpu.hpp"
#include "gs/gs.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using namespace ps2::gs;
namespace {
constexpr unsigned W = 640, H = 448, kTextures = 9600, kPalette = 9500, kDepth = 150;
std::mt19937 g_rng;
unsigned rnd(unsigned n) { return g_rng() % n; }
State s;

void upload(unsigned at, unsigned wide, unsigned psm, int w, int h, std::size_t size) {
    std::vector<unsigned char> b(size ? size : static_cast<std::size_t>(w * h * 4));
    for (auto &x : b) x = static_cast<unsigned char>(rnd(256));
    s.bitbltbuf = (std::uint64_t{at} << 32) | (std::uint64_t{wide} << 48) | (std::uint64_t{psm} << 56);
    s.trxpos = 0, s.trxreg = static_cast<std::uint64_t>(w) | (static_cast<std::uint64_t>(h) << 32), s.trxdir = 0;
    gpu::image_begin(s);
    gpu::image_data(b.data(), b.size());
}

// One group's state: `hard` turns the rare things on (alpha and destination tests, masks, odd blends, other frame formats).
void state(unsigned prim, bool hard, bool deep) {
    Context &x = s.ctx[0];
    std::memset(&x, 0, sizeof x);
    const bool textured = rnd(8) != 0, blend = rnd(3) == 0;
    x.frame = (W / 64) << 16;
    x.zbuf = kDepth | (std::uint64_t{deep ? 0u : 1u} << 24) | (std::uint64_t{rnd(3) == 0} << 32);
    x.test = (1ull << 16) | (std::uint64_t{rnd(12) ? 2 + rnd(2) : rnd(4)} << 17);
    x.alpha = 0 | (1 << 2) | (0 << 4) | (1 << 6);
    x.scissor = (std::uint64_t{W - 1} << 16) | (std::uint64_t{H - 1} << 48);
    const unsigned tex = rnd(11);
    if (tex < 8) x.tex0 = (kTextures + tex * 64) | (2ull << 14) | (std::uint64_t{PSMT8} << 20) | (7ull << 26) | (7ull << 30) | (1ull << 34) | (std::uint64_t{kPalette + rnd(4) * 4} << 37);
    else if (tex < 10) x.tex0 = (kTextures + 600) | (2ull << 14) | (6ull << 26) | (6ull << 30) | (1ull << 34);
    else x.tex0 = (rnd(4) * 640) | (10ull << 14) | (9ull << 26) | (9ull << 30) | (1ull << 34);  // what the frame drew
    x.tex1 = rnd(4) ? (1 << 5) | (1 << 6) : 0;
    s.pabe = 0, s.colclamp = 1, s.scanmsk = 0;
    if (hard) {
        x.test |= rnd(2) | (rnd(8) << 1) | (rnd(128) << 4) | (std::uint64_t{rnd(4)} << 12) | (std::uint64_t{rnd(4) == 0} << 14) | (std::uint64_t{rnd(2)} << 15);
        x.alpha = rnd(3) | (rnd(3) << 2) | (rnd(3) << 4) | (rnd(3) << 6) | (std::uint64_t{rnd(256)} << 32);
        if (rnd(3) == 0) x.frame |= std::uint64_t{rnd(2) ? 0xFF000000u : g_rng()} << 32;
        if (rnd(4) == 0) {
            static constexpr unsigned kFrames[3] = {PSMCT24, PSMCT16, PSMCT16S};
            x.frame |= std::uint64_t{kFrames[rnd(3)]} << 24;
        }
        if (rnd(4) == 0) {  // 2D work: the depth test is on and lets all through, nothing is written, and the buffer may be anywhere
            x.zbuf = (rnd(2) ? 0u : kDepth) | (std::uint64_t{rnd(2) ? 2u : deep ? 0u : 1u} << 24) | (1ull << 32);
            if (rnd(4)) x.test = (x.test & ~(3ull << 17)) | (1ull << 17);
        }
        x.fba = rnd(4) == 0, s.pabe = rnd(4) == 0, s.colclamp = rnd(5) != 0;
        if (rnd(12) == 0) x.scissor = rnd(200) | (std::uint64_t{300 + rnd(300)} << 16) | (std::uint64_t{rnd(100)} << 32) | (std::uint64_t{200 + rnd(200)} << 48);
    }
    s.prim = prim | (1 << 3) | (textured << 4) | (rnd(3) == 0) << 5 | (blend << 6) | (rnd(2) << 8);
    s.prmodecont = 1, s.texa = 0x8000000000ull, s.texclut = 1, s.fogcol = 0x406080;
    ++g_setup_generation;
    if (textured && tex < 8 && rnd(2)) gpu::load_clut(x.tex0, s.texclut);  // else with the palette loaded last
}

// Small sprites, each with a palette (and now and then a piece of texture) that was sent just before it, often over an earlier one: all in
// one batch, so its uploads and palette loads wait together, and a wrong order of theirs shows in the colours.
void palette_work(unsigned seed) {
    g_rng.seed(seed);
    Context &x = s.ctx[0];
    std::memset(&x, 0, sizeof x);
    x.frame = (W / 64) << 16;
    x.zbuf = kDepth | (1ull << 24) | (1ull << 32);
    x.test = (1ull << 16) | (1ull << 17);
    x.scissor = (std::uint64_t{W - 1} << 16) | (std::uint64_t{H - 1} << 48);
    s.pabe = 0, s.colclamp = 1, s.scanmsk = 0, s.prmodecont = 1, s.texa = 0x8000000000ull, s.texclut = 1;
    for (int i = 0; i < 300; ++i) {
        for (unsigned u = rnd(3); u; --u) upload(kPalette + rnd(5) * 3, 1, PSMCT32, 16, 1 + rnd(16), 0);
        if (rnd(4) == 0) upload(kTextures + 8 * 64 + 100, 2, PSMT8, 64, 32, 64 * 32);  // nothing reads it
        x.tex0 = (kTextures + rnd(8) * 64) | (2ull << 14) | (std::uint64_t{PSMT8} << 20) | (7ull << 26) | (7ull << 30) | (1ull << 34) | (1ull << 35) | (std::uint64_t{kPalette + rnd(4) * 4} << 37);
        s.prim = 6 | (1 << 4) | (1 << 8);
        ++g_setup_generation;
        gpu::load_clut(x.tex0, s.texclut);
        Vertex v[2]{};
        v[0].x = static_cast<int>(rnd(W - 32)) * 16, v[0].y = static_cast<int>(rnd(H - 32)) * 16, v[0].u = rnd(64) * 16, v[0].v = rnd(64) * 16;
        v[1] = v[0];
        v[1].x += 32 * 16, v[1].y += 32 * 16, v[1].u += 32 * 16, v[1].v += 32 * 16;
        gpu::draw(s, v, 2);
    }
    gpu::flush();
    gpu::wait_idle();
}

void frame(unsigned seed, int groups, bool hard, bool deep) {
    g_rng.seed(seed);
    Vertex v[3]{};
    state(6, false, deep);
    s.ctx[0].test = (1ull << 16) | (1ull << 17);
    s.prim = 6;
    ++g_setup_generation;
    v[1].x = W * 16, v[1].y = H * 16, v[1].b = 60, v[1].a = 0x80;
    gpu::draw(s, v, 2);
    for (int m = 0; m < groups; ++m) {
        static constexpr unsigned kKinds[8] = {3, 3, 3, 3, 6, 6, 1, 0};
        const unsigned prim = kKinds[rnd(8)];
        for (unsigned u = rnd(4); u; --u) {  // new palettes and new pieces of textures, in turns, some over the ones before
            if (rnd(2)) upload(kPalette + rnd(5) * 3, 1, PSMCT32, 16, 16, 1024);
            else upload(kTextures + rnd(8) * 64, 2, PSMT8, 64, 32, 64 * 32);
            if (rnd(2)) {
                s.ctx[0].tex0 = kTextures | (2ull << 14) | (std::uint64_t{PSMT8} << 20) | (7ull << 26) | (7ull << 30) | (1ull << 34) | (std::uint64_t{kPalette + rnd(4) * 4} << 37);
                s.texclut = 1;
                gpu::load_clut(s.ctx[0].tex0, s.texclut);
            }
        }
        state(prim, hard && rnd(2), deep);
        const int cx = rnd(W) * 16, cy = rnd(H) * 16, size = (rnd(10) ? 8 + rnd(8) : 60) * 64;
        const unsigned z = 0x100000 + rnd(0xE00000), steps = rnd(4) ? 4000 : 1;  // 1: one depth, where > and >= part
        for (int i = 0; i < 60; ++i) {
            for (Vertex &p : v) {
                p = Vertex{};
                p.x = std::clamp<int>(cx + static_cast<int>(rnd(size)) - size / 2, 0, W * 16);
                p.y = std::clamp<int>(cy + static_cast<int>(rnd(size)) - size / 2, 0, H * 16);
                p.z = (z + rnd(steps)) * (deep ? 256u : 1u);
                p.r = rnd(256), p.g = rnd(256), p.b = rnd(256), p.a = rnd(129), p.u = rnd(2048), p.v = rnd(2048), p.q = 1, p.f = rnd(256);
            }
            if (prim == 3 && rnd(6) == 0) v[1].y = v[0].y, v[2].x = v[0].x, v[1].z = v[2].z = v[0].z;  // half of an upright rectangle
            if (prim == 6 && rnd(2)) {  // a copy, one texel to one pixel
                v[1].u = v[0].u + (v[1].x - v[0].x), v[1].v = v[0].v + (v[1].y - v[0].y);
            }
            gpu::draw(s, v, prim == 3 ? 3 : prim == 0 ? 1 : 2);
        }
    }
    gpu::flush();
    gpu::wait_idle();
}
}

int main(int argc, char **argv) {
    setenv("PS2_GS", "gpu", 1);
    setenv("PS2_RASTER_TWO", "ab", 1);
    setenv("PS2_RASTER_LITE", "wait", 1);  // every program is there from the first shape on
    const int frames = argc > 1 ? std::atoi(argv[1]) : 4, groups = argc > 2 ? std::atoi(argv[2]) : 24;
    init();
    if (!gpu::draw_programs(false)) {
        std::printf("FAIL: the second set of draw programs is not there\n");
        return 1;
    }
    {
        const std::string a = gpu::draw_programs(true), b = gpu::draw_programs(true), c = gpu::draw_programs(true), d = gpu::draw_programs(true);
        if (a == b || b == c || a == c || a == d || b == d || c == d || a != gpu::draw_programs(false)) {
            std::printf("FAIL: the draw programs do not take turns: %s, %s, %s, %s\n", a.c_str(), b.c_str(), c.c_str(), d.c_str());
            return 1;
        }
    }
    std::vector<std::uint32_t> start, clut, want, got, palettes;
    std::uint32_t scale = 1;
    g_rng.seed(1);
    for (int t = 0; t < 8; ++t) upload(kTextures + t * 64, 2, PSMT8, 128, 128, 128 * 128);
    upload(kPalette, 1, PSMCT32, 16, 16, 1024);
    upload(kTextures + 600, 2, PSMCT32, 64, 64, 64 * 64 * 4);
    gpu::flush();
    gpu::wait_idle();
    gpu::read_state(start, scale, clut);
    int failed = 0;
    for (int f = 0; f < frames; ++f) {
        std::string first;
        for (int kind = 0; kind < 4; ++kind) {
            gpu::gather_uploads(kind != 0);
            gpu::write_state(start, scale, clut);
            const std::string name = gpu::draw_programs(false);
            frame(100 + f, groups, f & 1, f & 2);
            palette_work(200 + f);
            gpu::read_state(kind ? got : want, scale, palettes);
            if (!kind) first = name;
            else {
                std::size_t differ = 0;
                for (std::size_t i = 0; i < want.size(); ++i) differ += want[i] != got[i];
                failed += differ != 0;
                std::printf("%s frame %d at %ux%s%s: %s against %s, %zu of %zu words differ\n", differ ? "FAIL" : "ok  ", f, scale, f & 1 ? ", rare states" : "",
                            f & 2 ? ", 32-bit depth" : "", name.c_str(), first.c_str(), differ, want.size());
            }
            gpu::draw_programs(true);
        }
    }
    std::printf("draw programs: %d failed\n", failed);
    std::fflush(stdout);
    std::_Exit(failed ? 1 : 0);
}
