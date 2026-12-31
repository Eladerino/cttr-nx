#include "android_perf.hpp"

#include "ps2/os.hpp"

#include <dlfcn.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <vector>

// The calls are looked up as the app runs: the app also installs on phones older than they are.
struct APerformanceHintManager;
struct APerformanceHintSession;

namespace {

constexpr std::int64_t kTarget = 16'666'667;  // ns, one refresh

std::mutex g_lock;
std::vector<std::int32_t> g_threads;
bool g_new_thread = false;

struct Calls {
    APerformanceHintManager *(*manager)() = nullptr;
    APerformanceHintSession *(*create)(APerformanceHintManager *, const std::int32_t *, std::size_t, std::int64_t) = nullptr;
    int (*report)(APerformanceHintSession *, std::int64_t) = nullptr;
    void (*close)(APerformanceHintSession *) = nullptr;
    bool ok = false;
};

Calls look_up() {
    Calls c;
    void *lib = dlopen("libandroid.so", RTLD_NOW);
    if (!lib) return c;
    c.manager = reinterpret_cast<decltype(c.manager)>(dlsym(lib, "APerformanceHint_getManager"));
    c.create = reinterpret_cast<decltype(c.create)>(dlsym(lib, "APerformanceHint_createSession"));
    c.report = reinterpret_cast<decltype(c.report)>(dlsym(lib, "APerformanceHint_reportActualWorkDuration"));
    c.close = reinterpret_cast<decltype(c.close)>(dlsym(lib, "APerformanceHint_closeSession"));
    c.ok = c.manager && c.create && c.report && c.close;
    return c;
}

}  // namespace

namespace android_perf {

void join() {
    const std::lock_guard<std::mutex> held(g_lock);
    const auto id = static_cast<std::int32_t>(gettid());
    if (std::find(g_threads.begin(), g_threads.end(), id) != g_threads.end()) return;
    g_threads.push_back(id);
    g_new_thread = true;
}

void refresh(double work_ms) {
    static const Calls calls = ps2::os::env("PS2_PERF_HINT") == "0" ? Calls{} : look_up();
    static APerformanceHintSession *session = nullptr;
    if (!calls.ok) return;
    {
        const std::lock_guard<std::mutex> held(g_lock);
        if (g_new_thread) {  // (a session's threads are fixed when it is made)
            g_new_thread = false;
            if (session) calls.close(session);
            APerformanceHintManager *manager = calls.manager();
            session = manager ? calls.create(manager, g_threads.data(), g_threads.size(), kTarget) : nullptr;
            std::fprintf(stderr, "[perf] performance hints: %s, %zu threads\n", session ? "on" : "this phone has none", g_threads.size());
        }
    }
    // A stop (a load, the menu, the app away) is not work that took long.
    if (session && work_ms > 0 && work_ms < 250) calls.report(session, static_cast<std::int64_t>(work_ms * 1e6));
}

}  // namespace android_perf
