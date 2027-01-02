#include "ps2/frame_timer.hpp"

#include "gs/queue.hpp"
#include "hw.hpp"
#include "ps2/hitch.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
#include <sched.h>
#elif !defined(_WIN32) && !defined(__APPLE__) && !defined(__EMSCRIPTEN__)
// The Switch build: libnx's calls, declared here because the runtime's units are compiled without its headers (as system.cpp does).
extern "C" {
unsigned int svcGetCurrentProcessorNumber(void);
unsigned int svcGetInfo(std::uint64_t *out, std::uint32_t id0, std::uint32_t handle, std::uint64_t id1);
}
#define PS2_FRAME_TIMER_HORIZON 1
#endif

namespace ps2::frame_timer {

bool g_on = false;

namespace {

std::uint64_t now_ns() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

// Processor time this thread has used, in ns; 0 where the system does not say.
std::uint64_t cpu_ns() {
#if defined(PS2_FRAME_TIMER_HORIZON)
    // InfoType_ThreadTickCount: 0xF0000002 up to 12.x, 25 since; -1 counts every core; ticks of the 19.2 MHz system counter
    static std::atomic<std::uint32_t> id{0xF0000002u};
    std::uint64_t ticks = 0;
    if (svcGetInfo(&ticks, id.load(std::memory_order_relaxed), 0xFFFF8000u, ~std::uint64_t{0}) != 0) {
        id.store(25u, std::memory_order_relaxed);
        if (svcGetInfo(&ticks, 25u, 0xFFFF8000u, ~std::uint64_t{0}) != 0) return 0;
    }
    return ticks * 625u / 12u;
#else
    return static_cast<std::uint64_t>(hitch::thread_cpu_ms() * 1e6);
#endif
}

int core_now() {
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
    return sched_getcpu();
#elif defined(PS2_FRAME_TIMER_HORIZON)
    return static_cast<int>(svcGetCurrentProcessorNumber());
#else
    return -1;
#endif
}

// The clock the core runs at this moment in MHz, where the system lets a program read it (Linux and Android); 0 elsewhere.
int core_mhz([[maybe_unused]] int core) {
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
    if (core < 0) return 0;
    char path[96];
    std::snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", core);
    std::FILE *f = std::fopen(path, "r");
    if (!f) return 0;
    int khz = 0;
    if (std::fscanf(f, "%d", &khz) != 1) khz = 0;
    std::fclose(f);
    return khz / 1000;
#else
    return 0;
#endif
}

// A fixed chain of dependent sums, about 20 to 60 us: the same work everywhere, so its time says how fast this thread's core really
// runs now, whatever the system claims.
std::uint32_t probe_ns() {
    static volatile std::uint32_t sink;
    const std::uint64_t from = now_ns();
    std::uint32_t x = 0x9E3779B9u;
    for (int i = 0; i < 20000; ++i) {
        x = x * 1664525u + 1013904223u;
        __asm__ volatile("" : "+r"(x));  // each step for real: the compiler would otherwise fold many into one
    }
    sink = x;
    (void)sink;
    return static_cast<std::uint32_t>(now_ns() - from);
}

constexpr int kThreads = 3;
constexpr std::uint64_t kSampleNs = 100'000'000;

// Written by its own thread only; the game thread reads it when it prints. The fields are read one by one, so a line can be off by the
// stage that changes at that moment: microseconds in two seconds.
struct alignas(64) Thread {
    std::atomic<std::uint64_t> ns[kStages] = {};
    std::atomic<std::uint64_t> since{0};  // when the present stage began; 0: the thread has not been seen yet
    std::atomic<std::uint32_t> stage{kWork};
    std::atomic<std::uint64_t> cpu{0}, cpu_at{0};  // processor time used, and when that was read
    std::atomic<std::uint64_t> probe{0}, probes{0}, probe_min{~0ull}, mhz{0};
    std::atomic<std::uint64_t> cores{0};  // a bit per core seen
    std::uint64_t next_sample = 0;
};
Thread g_threads[kThreads];
std::atomic<std::uint64_t> g_counts[kCounts] = {};
std::atomic<std::uint64_t> g_idle_cycles{0};

struct Seen {
    std::uint64_t ns[kStages] = {}, cpu = 0, cpu_at = 0, probe = 0, probes = 0, mhz = 0;
};
Seen g_seen[kThreads];
std::uint64_t g_every_ns = 2'000'000'000, g_last = 0, g_refreshes = 0, g_seen_counts[kCounts] = {}, g_seen_idle = 0, g_seen_skipped = 0, g_seen_time = 0, g_seen_interpreted = 0;

Thread &self() { return g_threads[static_cast<int>(gs::queue::role())]; }

void sample(Thread &t, std::uint64_t now) {
    if (now < t.next_sample) return;
    t.next_sample = now + kSampleNs;
    t.cpu.store(cpu_ns(), std::memory_order_relaxed);
    t.cpu_at.store(now, std::memory_order_relaxed);
    const int core = core_now();
    if (core >= 0) t.cores.fetch_or(1ull << (core & 63), std::memory_order_relaxed);
    const std::uint32_t p = probe_ns();
    t.probe.fetch_add(p, std::memory_order_relaxed);
    if (p < t.probe_min.load(std::memory_order_relaxed)) t.probe_min.store(p, std::memory_order_relaxed);
    t.mhz.fetch_add(static_cast<std::uint64_t>(core_mhz(core)), std::memory_order_relaxed);
    t.probes.fetch_add(1, std::memory_order_relaxed);
}

Stage change(Stage to) {
    Thread &t = self();
    const std::uint64_t now = now_ns();
    const Stage was = static_cast<Stage>(t.stage.load(std::memory_order_relaxed));
    if (const std::uint64_t since = t.since.load(std::memory_order_relaxed)) t.ns[was].store(t.ns[was].load(std::memory_order_relaxed) + (now - since), std::memory_order_relaxed);
    t.stage.store(to, std::memory_order_relaxed);
    t.since.store(now, std::memory_order_relaxed);
    if (to < kFirstWait && was >= kFirstWait) sample(t, now);  // on the way back to work, so the probe is counted as work on a running core
    return was;
}

const char *const kThreadName[kThreads] = {"game", "vector", "window"};
const char *const kStageName[kStages] = {"", "sound side", "picture", "events", "vector thread", "queue room", "window thread", "graphics read", "clock (early)", "sound", "menu", "graphics chip", "screen", "hand-over", "nothing to do"};
const char *const kWorkName[kThreads] = {"game code", "vector programs", "drawing"};

}  // namespace

void start() {
    const std::string value = os::env("PS2_FRAME_TIMER");
    if (value.empty() || value == "0") return;
    const int seconds = std::atoi(value.c_str());
    if (seconds > 1) g_every_ns = static_cast<std::uint64_t>(std::min(seconds, 60)) * 1'000'000'000ull;
    g_on = true;
    std::fprintf(stderr, "[timer] PS2_FRAME_TIMER is on: a block every %llu s; times are ms per refresh, 16.67 is full speed\n", static_cast<unsigned long long>(g_every_ns / 1'000'000'000ull));
}

// The window thread's own stages come from code that other threads can run too (a shader compiled in the background, the window's first
// events before it has drawn anything): only the window thread's count.
void enter(Stage stage, Stage &before) {
    const bool window_only = stage == kPicture || stage == kEvents || stage == kWaitChip || stage == kWaitScreen || stage == kWaitHandOver;
    before = window_only && gs::queue::role() != gs::queue::Role::Render ? kStages : change(stage);
}
void leave(Stage before) {
    if (before != kStages) change(before);
}
void add(Count what, std::uint64_t n) { g_counts[what].fetch_add(n, std::memory_order_relaxed); }
std::uint64_t idle_cycles() { return g_idle_cycles.load(std::memory_order_relaxed); }
void note_idle_cycles(std::uint64_t cycles) {
    if (g_on) g_idle_cycles.store(g_idle_cycles.load(std::memory_order_relaxed) + cycles, std::memory_order_relaxed);
}

void refresh() {
    if (!g_on) return;
    ++g_refreshes;
    const std::uint64_t now = now_ns();
    const bool first = !g_last;
    if (!first && now - g_last < g_every_ns) return;
    const double wall_ms = static_cast<double>(now - g_last) / 1e6, n = static_cast<double>(g_refreshes);

    std::uint64_t counts[kCounts];
    for (std::uint32_t k = 0; k < kCounts; ++k) {
        const std::uint64_t v = g_counts[k].load(std::memory_order_relaxed);
        counts[k] = v - g_seen_counts[k];
        g_seen_counts[k] = v;
    }
    const std::uint64_t idle = idle_cycles(), skipped = hw::spin_skipped_cycles(), time = ps2::now(), interpreted = vu1_interpreted_calls();
    const double console = static_cast<double>(std::max<std::uint64_t>(time - g_seen_time, 1));
    const double busy = 100.0 * std::clamp(1.0 - static_cast<double>((idle - g_seen_idle) + (skipped - g_seen_skipped)) / console, 0.0, 1.0);
    const std::uint64_t slow_programs = interpreted - g_seen_interpreted;
    g_seen_idle = idle, g_seen_skipped = skipped, g_seen_time = time, g_seen_interpreted = interpreted;

    struct Row {
        double stage[kStages], working = 0, waiting = 0, cpu = -1, probe = 0, mhz = 0;
    } rows[kThreads];
    int busiest = 0;
    for (int i = 0; i < kThreads; ++i) {
        Thread &t = g_threads[i];
        Seen &s = g_seen[i];
        Row &r = rows[i];
        const std::uint32_t open = t.stage.load(std::memory_order_relaxed);
        const std::uint64_t since = t.since.load(std::memory_order_relaxed);
        for (std::uint32_t k = 0; k < kStages; ++k) {
            std::uint64_t v = t.ns[k].load(std::memory_order_relaxed);
            if (k == open && since && now > since) v += now - since;
            v = std::max(v, s.ns[k]);
            r.stage[k] = static_cast<double>(v - s.ns[k]) / 1e6 / n;
            s.ns[k] = v;
            (k < kFirstWait ? r.working : r.waiting) += r.stage[k];
        }
        const std::uint64_t cpu = t.cpu.load(std::memory_order_relaxed), at = t.cpu_at.load(std::memory_order_relaxed);
        if (cpu && s.cpu && at > s.cpu_at) r.cpu = 100.0 * static_cast<double>(cpu - s.cpu) / static_cast<double>(at - s.cpu_at);
        s.cpu = cpu, s.cpu_at = at;
        const std::uint64_t probe = t.probe.load(std::memory_order_relaxed), probes = t.probes.load(std::memory_order_relaxed), mhz = t.mhz.load(std::memory_order_relaxed);
        if (probes > s.probes) {
            r.probe = static_cast<double>(probe - s.probe) / 1e3 / static_cast<double>(probes - s.probes);
            r.mhz = static_cast<double>(mhz - s.mhz) / static_cast<double>(probes - s.probes);
        }
        s.probe = probe, s.probes = probes, s.mhz = mhz;
        if (r.working > rows[busiest].working) busiest = i;
    }
    g_last = now;
    g_refreshes = 0;
    if (first) return;  // the first call only sets the marks

    // What the graphics chip itself worked, where it can say so (timestamps on every submit, ChipTime in gs/gpu/repeat.hpp): the window thread waits for it
    // only when the chip is far behind, so its waits alone do not show a chip that is nearly full.
    static double chip_seen = 0;
    const double chip_ms = ps2::gpu_busy_ms(), chip_now = (chip_ms - chip_seen) / n;
    chip_seen = chip_ms;
    char chip[96] = "";
    const char *const programs = ps2::draw_programs(true);  // with PS2_RASTER_TWO=ab the next block is drawn by the next ones
    if (chip_now > 0) std::snprintf(chip, sizeof chip, ", graphics chip busy %.2f ms%s%s", chip_now, programs ? ", drawn by: " : "", programs ? programs : "");
    const double seconds = wall_ms / 1000.0;
    std::fprintf(stderr, "[timer] frame %llu: %.1f refreshes/s (%.0f%% speed), %.1f new pictures/s, %.1f shown/s; the game's own code keeps the console %.0f%% busy; busiest thread: %s, %.0f%% working\n",
                 static_cast<unsigned long long>(frames_run()), n / seconds, 100.0 * n / seconds / (g_options.pal ? 50.0 : 60.0), static_cast<double>(counts[kNewPictures]) / seconds,
                 static_cast<double>(counts[kShown] - std::min(counts[kShown], counts[kRepeats])) / seconds, busy, kThreadName[busiest], 100.0 * rows[busiest].working / (wall_ms / n));
    std::fprintf(stderr, "[timer]   per refresh: %.0f KB to the vector side, %.0f KB to the graphics side, %.1f vector programs (%.1f interpreted), %.1f small ones interpreted, %.1f lone yields, %.1f graphics reads%s\n",
                 static_cast<double>(counts[kVif1Quadwords]) / 64.0 / n, static_cast<double>(counts[kGifQuadwords]) / 64.0 / n, static_cast<double>(counts[kVectorRuns]) / n,
                 static_cast<double>(slow_programs) / n, static_cast<double>(counts[kSmallSlow]) / n, static_cast<double>(counts[kLoneYields]) / n, static_cast<double>(counts[kReadBacks]) / n, chip);
    if (const std::string missing = vu1_miss_report(n); !missing.empty()) std::fprintf(stderr, "[timer]   %s\n", missing.c_str());
    for (int i = 0; i < kThreads; ++i) {
        const Row &r = rows[i];
        if (!g_threads[i].since.load(std::memory_order_relaxed)) continue;
        std::string line;
        char part[96];
        std::snprintf(part, sizeof part, "[timer]   %-6s %6.2f ms = working %.2f (%s %.2f", kThreadName[i], r.working + r.waiting, r.working, kWorkName[i], r.stage[kWork]);
        line = part;
        for (std::uint32_t k = 1; k < kFirstWait; ++k)
            if (r.stage[k] >= 0.005) std::snprintf(part, sizeof part, ", %s %.2f", kStageName[k], r.stage[k]), line += part;
        std::snprintf(part, sizeof part, ") + waiting %.2f", r.waiting);
        line += part;
        bool open = false;
        for (std::uint32_t k = kFirstWait; k < kStages; ++k)
            if (r.stage[k] >= 0.005) std::snprintf(part, sizeof part, "%s%s %.2f", open ? ", " : " (", kStageName[k], r.stage[k]), line += part, open = true;
        if (open) line += ")";
        // on a core clearly less than it is "working": a wait nobody marked, or another program on the core
        if (r.cpu >= 0) std::snprintf(part, sizeof part, " | on a core %.0f%%", r.cpu), line += part;
        if (r.probe > 0) std::snprintf(part, sizeof part, ", fixed sum %.1f us", r.probe), line += part;
        if (r.mhz > 0) std::snprintf(part, sizeof part, " at %.0f MHz", r.mhz), line += part;
        const std::uint64_t cores = g_threads[i].cores.exchange(0, std::memory_order_relaxed);
        if (cores) {
            line += ", core";
            for (int c = 0; c < 64; ++c)
                if (cores >> c & 1u) line += " " + std::to_string(c);
        }
        std::fprintf(stderr, "%s\n", line.c_str());
    }
}

}  // namespace ps2::frame_timer
