#pragma once
// PS2_IOP_LOAD=1 (porting work): how much real time the emulation thread spends in each part of the sound side of the console
// (the IOP processor and its modules, the sound chip, the disc), printed every 100 frames by report() in system.cpp. Nothing is
// timed and nothing is printed when the variable is not set; the checks cost one load of a bool.
#include <chrono>
#include <cstdint>
#include <cstdlib>

namespace ps2::cost {

enum Part { kSync, kIopRun, kIopExec, kIopJobs, kSpuTick, kSifPump, kDisc, kParts };

// Set by the bridge (switch_entry.cpp) after it setenvs PS2_IOP_LOAD. A
// namespace-scope getenv here runs at static init, before main() sets the
// var, so it read false all boot and r96 printed 0 [load] lines. The
// single strong definition lives in system.cpp; this is an extern
// declaration, so the old weak definitions in the other TUs are overridden
// by it at link time and every Timer reads the same switch.
extern bool g_on;
inline void set_iop_load(bool v) { g_on = v; }
inline std::uint64_t g_ns[kParts] = {}, g_count[kParts] = {}, g_exec_cycles = 0, g_disc_bytes = 0;

class Timer {
public:
    explicit Timer(Part part) : part_(part) {
        if (g_on) start_ = std::chrono::steady_clock::now();
    }
    ~Timer() {
        if (!g_on) return;
        g_ns[part_] += static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start_).count());
        ++g_count[part_];
    }

private:
    Part part_;
    std::chrono::steady_clock::time_point start_;
};

}
