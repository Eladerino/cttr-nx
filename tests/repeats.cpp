// No game data: refreshes whose picture the screen has already are not handed to it again (gs/gpu/repeat.hpp, PS2_PRESENT_REPEATS=0).
// 1. The rule itself and the chip's clock (ChipTime) with made-up writes and times.
// 2. With a screen (Linux, an X server and a graphics adapter; `xvfb-run -a ./ps2repeattest --window`): a made-up game draws, copies and uploads
//    into the shown buffer or beside it, moves the picture and shows a panel, in a fixed random order. The window after every refresh has to be
//    the same whether all refreshes are handed over or only the new ones.
// ninja ps2repeattest
#include "gs/gpu/repeat.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if defined(__linux__) && !defined(__ANDROID__) && defined(PS2_TEST_X11)
#include "gs/gpu/gpu.hpp"
#include "gs/gpu/overlay.hpp"
#include "gs/gs.hpp"
#include "ps2/frame_timer.hpp"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <unistd.h>
#define WITH_WINDOW 1
#endif

using namespace ps2::gs;

namespace {
int failed = 0;
void check(bool ok, const char *what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    failed += ok ? 0 : 1;
}

void rule() {
    using gpu::Repeats;
    Repeats r;
    Repeats::Look a{1, 2, 3}, b{1, 2, 4};
    const auto ask = [&](const Repeats::Look &look, bool blends = false) { return r.repeats(0, 0x10000, 0x40000, 0x42000, look, blends); };
    check(!ask(a), "the first picture is new");
    check(ask(a), "nothing written: the same picture");
    r.wrote(0x10000, 0x20000);
    check(ask(a), "a write right behind the picture does not count");
    r.wrote(0xFFFF, 0x10001);
    check(!ask(a), "a write into its last page does");
    r.wrote(0x41000, 0x41004);
    check(!ask(a), "a write into the second circuit's picture does");
    r.wrote(0x3FF000, 0x401000);
    check(!ask(a), "a write round the end of the memory does");
    check(!ask(b), "shown another way: new");
    check(ask(b), "and then the same");
    r.lost();
    check(!ask(b), "the screen lost it: handed over again");
    r.wrote(0, 4);
    check(!ask(b, true) && !ask(b, true) && ask(b, true), "blended fields: one more hand-over after a change, then the same");
    int over = 0;
    for (int i = 0; i < 300; ++i) over += ask(b, true) ? 0 : 1;
    check(over == 300 / static_cast<int>(Repeats::kAtMost), "a still picture is handed over now and then");

    gpu::ChipTime t;
    t.result(1'000'000, 3'000'000);
    check(t.ms() == 2.0, "the chip's time of one submit");
    t.result(1'500'000, 7'000'000);  // started on paper while the first was still worked on
    check(t.ms() == 6.0, "overlapping submits count once");
    t.missed();
    t.result(10'000'000, 11'000'000);
    check(t.ms() == 8.0, "a submit nobody measured counts like the next one");
}

#ifdef WITH_WINDOW
constexpr std::uint32_t kW = 256, kH = 128;  // the shown picture: PSMCT32, 4 wide, at block 0; the other buffer at 0x800
std::uint32_t g_seed = 1;
std::uint32_t rnd(std::uint32_t n) { return (g_seed = g_seed * 1103515245u + 12345u) / 65536u % n; }

void sprite(std::uint32_t fbp, std::uint32_t x0, std::uint32_t y0, std::uint32_t x1, std::uint32_t y1, std::uint32_t colour) {
    State s{};
    s.prim = 6u;
    s.prmodecont = 1;
    Context &c = s.ctx[0];
    c.frame = fbp / 32 | (std::uint64_t{4} << 16) | (std::uint64_t{PSMCT32} << 24);
    c.zbuf = std::uint64_t{0x100} | (std::uint64_t{1} << 32);
    c.scissor = (kW - 1ull) << 16 | ((kH - 1ull) << 48);
    c.test = std::uint64_t{1} << 16 | std::uint64_t{1} << 17;
    Vertex v[2]{};
    v[0].x = x0 * 16, v[0].y = y0 * 16, v[1].x = x1 * 16, v[1].y = y1 * 16;
    for (Vertex &p : v) p.r = colour & 255, p.g = colour >> 8 & 255, p.b = colour >> 16 & 255, p.a = 0x80, p.q = 1.0f;
    ++g_setup_generation;
    gpu::draw(s, v, 2);
}
State transfer(std::uint32_t from, std::uint32_t to, std::uint32_t x, std::uint32_t y, std::uint32_t w, std::uint32_t h) {
    State s{};
    s.bitbltbuf = from | std::uint64_t{4} << 16 | std::uint64_t{to} << 32 | std::uint64_t{4} << 48;
    s.trxpos = std::uint64_t{x} | std::uint64_t{y} << 16 | std::uint64_t{x} << 32 | std::uint64_t{y} << 48;
    s.trxreg = w | std::uint64_t{h} << 32;
    return s;
}

int window_run(bool halved) {
    Display *d = XOpenDisplay(nullptr);
    if (!d) return std::printf("no X server\n"), 2;
    const Window w = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 320, 240, 0, 0, 0);
    XMapWindow(d, w);
    XSync(d, False);
    gpu::SurfaceTarget target{};
    target.kind = gpu::SurfaceTarget::X11;
    target.display = d;
    target.window = w;
    target.width = 320, target.height = 240;
    ps2::frame_timer::g_on = true;  // Dawn times the chip only for the speed log
    init();
    if (gpu::mode() != gpu::Mode::primary || !gpu::attach_surface(target)) return std::printf("no graphics adapter or surface\n"), 2;
    gpu::DisplaySource src{0, 4, PSMCT32, 0, 0, kW, kH, halved, {}};
    std::vector<std::uint32_t> panel(64 * 32, 0xFF20C0FFu);
    bool shown = false;  // the panel
    for (int refresh = 0; refresh < 90; ++refresh) {
        const std::uint32_t what = refresh < 2 ? 1 : rnd(14), x = rnd(200), y = rnd(100), colour = rnd(1 << 24) | rnd(256) << 16;
        if (what == 0) sprite(0, x, y, x + 40, y + 20, colour);
        else if (what == 1) sprite(0x800, 0, 0, kW, kH, colour), gpu::local_copy(transfer(0x800, 0, 0, 0, kW, kH));
        else if (what <= 4) sprite(0x800, x, y, x + 40, y + 20, colour);  // beside the picture
        else if (what == 5) {
            std::vector<std::uint32_t> texels(32 * 16, colour);
            gpu::image_begin(transfer(0, 0, x, y, 32, 16));
            gpu::image_data(reinterpret_cast<const std::uint8_t *>(texels.data()), texels.size() * 4);
        } else if (what == 6) src.dby ^= 8;
        else if (what == 7) gpu::set_overlay((shown = !shown) ? panel.data() : nullptr, 64, 32, 10, 10);
        gpu::present(src);
        gpu::wait_idle();
        usleep(25000);
        XSync(d, False);
        XImage *image = XGetImage(d, w, 0, 0, 320, 240, AllPlanes, ZPixmap);
        std::uint64_t hash = 1469598103934665603ull;
        for (int i = 0; image && i < 240; ++i)
            for (int k = 0; k < 320; ++k) hash = (hash ^ (XGetPixel(image, k, i) & 0xFFFFFFu)) * 1099511628211ull;
        if (image) XDestroyImage(image);
        std::printf("shot %d %u %016llx\n", refresh, what, static_cast<unsigned long long>(hash));
    }
    std::printf("left out %llu, chip %.1f ms\n", static_cast<unsigned long long>(gpu::repeats_left_out()), gpu::busy_ms());
    std::fflush(stdout);
    _exit(0);
}

std::vector<std::string> shots(const std::string &self, const char *env, const char *mode, int &left_out, double &chip) {
    std::vector<std::string> lines;
    std::FILE *p = popen((std::string(env) + " PS2_GS=gpu PS2_SCALE=1 " + self + " " + mode + " 2>/dev/null").c_str(), "r");
    char line[256];
    while (p && std::fgets(line, sizeof line, p)) {
        if (!std::strncmp(line, "shot", 4)) lines.emplace_back(line);
        std::sscanf(line, "left out %d, chip %lf", &left_out, &chip);
    }
    if (p) pclose(p);
    return lines;
}

void window(const std::string &self) {
    for (const char *mode : {"--run", "--run-fields"})
        for (const char *more : {"PS2_GPU_SUBMIT_THREAD=0", "PS2_GPU_SUBMIT_THREAD=1", "PS2_GPU_HW=1 PS2_GPU_HW_SWITCH_MIN=0"}) {
            int none = -1, some = -1;
            double chip[2] = {};
            const auto all = shots(self, (std::string(more) + " PS2_PRESENT_REPEATS=1").c_str(), mode, none, chip[0]);
            const auto fresh = shots(self, (std::string(more) + " PS2_PRESENT_REPEATS=0").c_str(), mode, some, chip[1]);
            int differ = 0;
            for (std::size_t i = 0; i < all.size() && i < fresh.size(); ++i)
                if (all[i] != fresh[i]) {
                    if (differ++ < 3) std::printf("  all   %s  fresh %s", all[i].c_str(), fresh[i].c_str());
                }
            char text[200];
            std::snprintf(text, sizeof text, "%s %s: %zu refreshes, %d left out (%d with all), %d look different; chip %.1f and %.1f ms", mode, more, fresh.size(), some, none, differ, chip[0], chip[1]);
            check(all.size() == 90 && fresh.size() == 90 && !differ && none == 0 && some > 15 && chip[1] > 0, text);
        }
}
#endif
}  // namespace

int main(int argc, char **argv) {
    const std::string mode = argc > 1 ? argv[1] : "";
#ifdef WITH_WINDOW
    if (mode == "--run" || mode == "--run-fields") return window_run(mode == "--run-fields");
#endif
    rule();
#ifdef WITH_WINDOW
    if (mode == "--window") window(argv[0]);
#endif
    std::printf("repeat test: %d failed\n", failed);
    return failed ? 1 : 0;
}
