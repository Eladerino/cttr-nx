// PS2_FRAME_TIMER (runtime/src/frame_timer.cpp) with a made-up game, no disc needed: ninja ps2frametimertest. Three threads work and
// wait for known times through the real queues; the printed block must say who worked, who waited and for what.
#include "gs/queue.hpp"
#include "ps2/frame_timer.hpp"
#include "ps2/system.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

using namespace ps2;
using Clock = std::chrono::steady_clock;

static void work_ms(double ms) {
    const auto until = Clock::now() + std::chrono::duration<double, std::milli>(ms);
    while (Clock::now() < until) {}
}
static void sleep_ms(double ms) { std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(ms)); }

// The number after `name` on the first line of the log that holds `line`.
static double number(const std::string &log, const char *line, const char *name) {
    std::size_t at = log.rfind(line);
    if (at == std::string::npos) return -1;
    at = log.find(name, at);
    if (at == std::string::npos || at > log.find('\n', log.rfind(line))) return -1;
    return std::atof(log.c_str() + at + std::string(name).size());
}
static int g_failed = 0;
static void near(const char *what, double got, double want, double slack) {
    const bool ok = got >= want - slack && got <= want + slack;
    std::printf("%s %s: %.2f (about %.2f)\n", ok ? "ok  " : "FAIL", what, got, want);
    if (!ok) ++g_failed;
}

int main() {
    setenv("PS2_FRAME_TIMER", "1", 1);
    const std::string path = "frame_timer_test.txt";
    if (!std::freopen(path.c_str(), "w", stderr)) return 2;
    frame_timer::start();
    gs::queue::render().start(1u << 20);
    std::atomic<bool> done{false};
    std::atomic<std::uint32_t> drawn{0};

    // the window thread: 3 ms of drawing and 8 ms of waiting for the chip per picture, so it is what holds the others up
    std::thread window([&] {
        gs::queue::role() = gs::queue::Role::Render;
        gs::queue::Header h;
        const std::uint8_t *data = nullptr;
        while (!done) {
            while (gs::queue::render().peek(h, data)) {
                work_ms(3);
                {
                    const frame_timer::Span picture(frame_timer::kPicture);
                    const frame_timer::Span chip(frame_timer::kWaitChip);
                    sleep_ms(8);
                }
                frame_timer::count(frame_timer::kShown);
                gs::queue::render().pop(h);
                drawn.fetch_add(1);
                gs::queue::notify(drawn);
            }
            gs::queue::render().wait_for_work(4);
        }
    });
    // a fourth thread that is none of the three (a shader compiled in the background): its chip waits must count for nobody
    std::thread other([&] {
        while (!done) {
            const frame_timer::Span chip(frame_timer::kWaitChip);
            sleep_ms(1);
        }
    });
    const auto from = Clock::now();
    std::uint32_t posted = 0;
    while (Clock::now() - from < std::chrono::milliseconds(5200)) {  // the game thread: 2 ms of game, 1 ms of sound side, then it waits its turn
        work_ms(2);
        {
            const frame_timer::Span side(frame_timer::kSoundSide);
            work_ms(1);
        }
        gs::queue::render().post(gs::queue::kPresent, 0, 0, nullptr, 0);
        ++posted;
        frame_timer::count(frame_timer::kGifQuadwords, 640);
        for (std::uint32_t seen = drawn; posted - seen > 1; seen = drawn) {
            const frame_timer::Span span(frame_timer::kWaitPicture);
            gs::queue::wait(drawn, seen);
        }
        frame_timer::refresh();
    }
    done = true;
    gs::queue::render().wake();
    window.join();
    other.join();
    std::fflush(stderr);

    std::string log;
    if (std::FILE *f = std::fopen(path.c_str(), "r")) {
        char buffer[4096];
        while (const std::size_t n = std::fread(buffer, 1, sizeof buffer, f)) log.append(buffer, n);
        std::fclose(f);
    }
    std::remove(path.c_str());
    std::fputs(log.c_str(), stdout);
    near("the game thread's own work", number(log, "[timer]   game", "game code "), 2.0, 0.6);
    near("its sound side", number(log, "[timer]   game", "sound side "), 1.0, 0.4);
    near("its wait for the window thread", number(log, "[timer]   game", "window thread "), 8.0, 1.5);
    near("the drawing", number(log, "[timer]   window", "drawing "), 3.0, 0.8);
    near("the wait for the chip", number(log, "[timer]   window", "graphics chip "), 8.0, 1.2);
    near("the window thread's share of a core", number(log, "[timer]   window", "on a core "), 27.0, 8.0);
    near("the graphics side's data", number(log, "per refresh:", "vector side, "), 10.0, 0.1);
    return g_failed ? 1 : 0;
}
