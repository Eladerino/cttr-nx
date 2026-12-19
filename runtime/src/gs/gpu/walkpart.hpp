#pragma once
// PS2_DEKO_WALKPART=1: where the window thread's time goes between two presents, split into exclusive parts.
//
// Every part is exclusive: entering a part charges the time so far to the part it interrupts, and leaving it charges the part's own
// time and goes back. So the parts of one present add up to the present-to-present wall time on this thread by construction, and
// whatever no scope covers lands in "other" instead of vanishing. That is what lets a flight check its numbers: the sum is the period.
//
// The waits on the GPU (a command slot's fence, the kickoff window, the previous picture's fence) are parts of their own. When the
// GPU is the slow side, those waits are where its time shows up on this thread, and telling them apart from real CPU work decides
// whether the next cut belongs in the walk code or in what the GPU is asked to do.
//
// Off (the default) each scope is one predictable branch on a cached flag and never touches the per-thread state. The state is per
// thread and only the thread that presents reports, so a scope reached from another thread charges nothing anyone reads. The Switch
// build has no native TLS (PS2_SOFT_TLS, see ps2/tls_var.hpp: a clang thread_local faults there), so it keeps the state behind a
// pthread key, as the rest of the runtime does.

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#if defined(PS2_SOFT_TLS)
#include "ps2/tls_var.hpp"
#endif

namespace ps2::gs::gpu::walkpart {

enum Part {
    kOther,        // everything no scope below covers: GS packet decode, register writes, the host loop
    kIdle,         // the window thread waiting for the next message from the rings
    kDraw,         // draw(): shape setup and batching
    kImage,        // image transfers: image_begin/image_data/local_copy/flush_image
    kEmitPre,      // queued uploads and CLUT loads turned into commands
    kFlushBatch,   // a batch closed into commands (painter) or handed to the card
    kSubmitPrep,   // submit() before its slot wait: drain, tile lists, shape placement
    kSlotWait,     // dkFenceWait on the command slot about to be reused (GPU-bound time)
    kInflight,     // the kickoff window's reserve (may wait on the GPU)
    kUpload,       // arena and parameter copies into GPU memory
    kCard,         // the card path's prepare and encode inside the submit
    kEncode,       // command encode, chunk closes and queue flushes
    kFrameWait,    // present(): waiting for earlier pictures' fences (GPU-bound time)
    kPresent,      // present(): acquire, copy, blit, submit and present of the picture
    kParts
};

inline const char *const kName[kParts] = {"other", "idle", "draw", "image", "emit_pre", "flush_batch", "submit_prep", "slot_wait",
                                          "inflight", "upload", "card", "encode", "frame_wait", "present"};

inline bool on() {
    static const bool v = [] {  // function-local: read after main() has bridged config.txt into the environment
        const char *e = std::getenv("PS2_DEKO_WALKPART");
        return e && *e && *e != '0';
    }();
    return v;
}

using Clock = std::chrono::steady_clock;

struct State {
    Part current = kOther;
    Clock::time_point last{};
    bool started = false;
    std::uint64_t ns[kParts] = {};
};
#if defined(PS2_SOFT_TLS)
inline TlsVar<State> g_state_cell;
inline State &state() { return g_state_cell.get(); }
#else
inline thread_local State g_state_cell;
inline State &state() { return g_state_cell; }
#endif

inline void charge(State &s) {
    const Clock::time_point now = Clock::now();
    if (s.started) s.ns[s.current] += static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now - s.last).count());
    s.last = now;
    s.started = true;
}

struct Scope {
    Part previous = kOther;
    bool active = false;
    explicit Scope(Part p) {
        if (!on()) return;
        active = true;
        State &s = state();
        charge(s);
        previous = s.current;
        s.current = p;
    }
    ~Scope() {
        if (!active) return;
        State &s = state();
        charge(s);
        s.current = previous;
    }
    Scope(const Scope &) = delete;
    Scope &operator=(const Scope &) = delete;
};

// Medians and p90 need the samples, not running sums: one present in a few hundred that waits 40 ms moves a mean but not a median,
// and the flight bars are on medians.
constexpr unsigned kWindow = 300;

struct Report {
    std::uint32_t us[kParts][kWindow] = {};
    std::uint32_t total[kWindow] = {};
    unsigned n = 0;
    std::uint64_t presents = 0;
};
inline Report g_report;  // written only by the presenting thread

inline std::uint32_t percentile(const std::uint32_t *samples, unsigned count, unsigned pct) {
    std::uint32_t sorted[kWindow];
    std::copy(samples, samples + count, sorted);
    std::sort(sorted, sorted + count);
    return sorted[std::min(count - 1, count * pct / 100)];
}

// Called once per present, at its end, on the presenting thread: closes this present's parts and starts the next one's.
inline void frame() {
    if (!on()) return;
    State &s = state();
    charge(s);
    Report &r = g_report;
    std::uint64_t sum = 0;
    for (unsigned p = 0; p < kParts; ++p) {
        r.us[p][r.n] = static_cast<std::uint32_t>(std::min<std::uint64_t>(s.ns[p] / 1000, 0xFFFFFFFFu));
        sum += s.ns[p];
        s.ns[p] = 0;
    }
    r.total[r.n] = static_cast<std::uint32_t>(std::min<std::uint64_t>(sum / 1000, 0xFFFFFFFFu));
    ++r.presents;
    if (++r.n < kWindow) return;
    r.n = 0;
    // The first present after start-up has no start point of its own; it is in the window like the rest, and the median ignores it.
    std::fprintf(stderr, "[walkpart] presents %llu, last %u, ms median/p90: total %.2f/%.2f", static_cast<unsigned long long>(r.presents), kWindow,
                 percentile(r.total, kWindow, 50) / 1000.0, percentile(r.total, kWindow, 90) / 1000.0);
    for (unsigned p = 0; p < kParts; ++p) {
        std::uint64_t part_sum = 0;
        for (unsigned i = 0; i < kWindow; ++i) part_sum += r.us[p][i];
        std::fprintf(stderr, " | %s %.2f/%.2f mean %.2f", kName[p], percentile(r.us[p], kWindow, 50) / 1000.0, percentile(r.us[p], kWindow, 90) / 1000.0,
                     part_sum / 1000.0 / kWindow);
    }
    std::fprintf(stderr, "\n");
    // The print above is part of the next present's "other"; it runs once per 300 presents, so it moves the median by nothing.
}

}  // namespace ps2::gs::gpu::walkpart
