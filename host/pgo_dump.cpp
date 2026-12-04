// Profile-guided Switch build, first step (PS2_PGO_GEN=1 ./deko-build.sh, see docs/switch-build.md). Linked, with the bare-metal
// profile library (scripts/build-profile-rt.sh), into an NRO whose game library was compiled with -fprofile-generate
// (CMake option PS2_PGO_GENERATE). Not part of any other build.
//
// A thread started among the static constructors, before main(), writes the profile counters to the SD card
// every PS2_PGO_PERIOD_S seconds: PS2_PGO_PATH with the dump number filled in, written as <path>.tmp and
// renamed when complete, so a file under the final name is always whole. Counts accumulate from boot, so the
// newest file holds the whole run; the one before it is kept in case the title is closed during a write,
// older ones are deleted. Each dump prints one [pgo] line to stderr (by then main() has sent stderr to
// stderr.log).
//
// The thread object is kept, never detached: on this target pthread_detach is a newlib stub that returns
// ENOSYS, so std::thread::detach() throws std::system_error (see the VU-thread note in host/window.cpp).
// Thrown here, before main() opens its log, that would end the program with no log and no crash report.
// Because main() has not opened stderr.log yet, the constructor reports to a file of its own, PS2_PGO_BOOT:
// one line saying whether the thread started.
//
// The profile library is used in its bare-metal mode (COMPILER_RT_PROFILE_BAREMETAL): it has no file output and
// no start-up code of its own, and the instrumented code expects the hook variable below to be defined.
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <thread>

#ifndef PS2_PGO_PATH
#define PS2_PGO_PATH "sdmc:/switch/cttr-ps2/pgo-%u.profraw"
#endif
#ifndef PS2_PGO_BOOT
#define PS2_PGO_BOOT "sdmc:/switch/cttr-ps2/pgo-boot.txt"
#endif
#ifndef PS2_PGO_PERIOD_S
#define PS2_PGO_PERIOD_S 60
#endif

extern "C" {
int __llvm_profile_runtime = 0;
std::uint64_t __llvm_profile_get_size_for_buffer(void);
int __llvm_profile_write_buffer(char *Buffer);
}

namespace {

void name(char *out, std::size_t size, unsigned n) { std::snprintf(out, size, PS2_PGO_PATH, n); }

void dump(unsigned n) {
    const auto t0 = std::chrono::steady_clock::now();
    const std::uint64_t size = __llvm_profile_get_size_for_buffer();
    char *buffer = static_cast<char *>(std::malloc(size));
    if (!buffer) {
        std::fprintf(stderr, "[pgo] dump %u FAILED: no memory for %llu bytes\n", n, static_cast<unsigned long long>(size));
        return;
    }
    bool ok = __llvm_profile_write_buffer(buffer) == 0;
    char path[128], tmp[136];
    name(path, sizeof path, n);
    std::snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (ok) {
        std::FILE *f = std::fopen(tmp, "wb");
        ok = f && std::fwrite(buffer, 1, size, f) == size;
        if (f && std::fclose(f) != 0) ok = false;
        ok = ok && std::rename(tmp, path) == 0;
    }
    std::free(buffer);
    if (ok && n > 2) {
        char old[128];
        name(old, sizeof old, n - 2);
        std::remove(old);
    }
    const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    std::fprintf(stderr, "[pgo] dump %u %s: %llu bytes, %lld ms\n", n, ok ? "written" : "FAILED", static_cast<unsigned long long>(size), ms);
}

void dump_loop() {
    for (unsigned n = 1;; ++n) {
        std::this_thread::sleep_for(std::chrono::seconds(PS2_PGO_PERIOD_S));
        dump(n);
    }
}

std::thread *g_dumper = nullptr;  // kept for the life of the program: never joined, never detached

struct Start {
    Start() {
        char outcome[192] = "started";
        try {
            g_dumper = new std::thread(dump_loop);
        } catch (const std::exception &e) {
            std::snprintf(outcome, sizeof outcome, "FAILED to start: %s", e.what());
        } catch (...) {
            std::snprintf(outcome, sizeof outcome, "FAILED to start");
        }
        if (std::FILE *f = std::fopen(PS2_PGO_BOOT, "w")) {
            std::fprintf(f, "[pgo] boot: dump thread %s, period %d s\n", outcome, PS2_PGO_PERIOD_S);
            std::fclose(f);
        }
    }
} g_start;

}
