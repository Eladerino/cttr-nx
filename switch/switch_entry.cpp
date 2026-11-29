// Switch entry point for the CTTR PS2 port.
//
// host/main.cpp is upstream code and stays untouched: it is compiled with
// -Dmain=ps2_host_main, and this file provides the real main(). The desktop
// program is driven by its command line (the v1.4.1 launcher's Start-Game
// builds the argument set below), so the Switch entry synthesises exactly
// those arguments, rooted at the port's folder on the SD card.
//
// One bridge is needed for a knob the config file cannot reach: window.cpp's
// attach_gpu() reads PS2_SDL_RENDERER with std::getenv directly, not through
// ps2::os::env. Setting it here keeps the window on the SDL renderer path
// (the wgpu present path is not part of this build) exactly as the knob
// intends on the desktop.
//
// The argument paths are rooted at "/" rather than "sdmc:/": stdio opens
// either form, but host/main.cpp validates the game directory through
// std::filesystem, which parses "sdmc:/..." as a relative path, mangles it
// through absolute(), and then fails is_directory(). A leading slash is
// absolute to std::filesystem and resolves through newlib's default device
// (the SD card) for the stdio and stat calls alike.

#include <cstdio>
#include <cstdlib>
#ifdef PS2_DEKO
#include <cstring>
#endif

#include "load_stats.hpp"  // ps2::cost::set_iop_load (the IOP-load switch lives in system.cpp)
#ifdef __SWITCH__
#include <switch.h>  // the clock block below (PcvModuleId, ClkrstSession, clkrst*) and the timers (svcGetInfo / CoreMask)
#endif

int ps2_host_main(int argc, char **argv);
#ifdef CTTR_FIRST_RUN
#include "first_run.hpp"  // first start: builds games/cttr_us/ from the player's own ISO on the SD card
#endif
#ifdef CTTR_UPDATER
#include "updater_cttr.hpp"  // in-app updater: menu-triggered only; init just stores its config
#endif
#ifdef __SWITCH__
void switch_crash_report();  // host/switch_crash.cpp: prints the [crash] startup line

#endif

#ifdef __SWITCH__

// D4 GPU floor: the clocks this process runs at. [clocks] prints CPU / GPU / memory (EMC) at the start; PS2_GPU_MHZ /
// PS2_EMC_MHZ / PS2_CPU_MHZ (config.txt, bridged above) ask clkrst for those rates, and a watchdog thread reads them every
// PS2_CLOCK_WATCH_MS while a rate is held (default 20 ms), once a second otherwise; it prints any change (the system
// can set a mode's clocks again on a performance-mode change) and asks again.
// Without the keys only the startup line and the change log run.
#include <thread>
#include <chrono>
#include <atomic>
#include <string>
namespace {
struct ClockWant {
    PcvModuleId module;
    const char *name, *key;
    std::atomic<u32> want_hz;
    u32 last_hz;
};
ClockWant g_clocks[3] = {{PcvModuleId_CpuBus, "cpu", "PS2_CPU_MHZ", {0u}, 0u}, {PcvModuleId_GPU, "gpu", "PS2_GPU_MHZ", {0u}, 0u}, {PcvModuleId_EMC, "emc", "PS2_EMC_MHZ", {0u}, 0u}};
bool g_clkrst_ok = false;
u32 clock_read(PcvModuleId m) {
    ClkrstSession s;
    u32 hz = 0;
    if (R_SUCCEEDED(clkrstOpenSession(&s, m, 3))) {
        clkrstGetClockRate(&s, &hz);
        clkrstCloseSession(&s);
    }
    return hz;
}
Result clock_set(PcvModuleId m, u32 hz) {
    ClkrstSession s;
    Result r = clkrstOpenSession(&s, m, 3);
    if (R_SUCCEEDED(r)) {
        r = clkrstSetClockRate(&s, hz);
        clkrstCloseSession(&s);
    }
    return r;
}
void clocks_apply(const char *when) {
    static std::uint64_t reapplied = 0, polls = 0;
    ++polls;
    for (ClockWant &c : g_clocks) {
        const u32 now = clock_read(c.module);
        const u32 want = c.want_hz.load(std::memory_order_relaxed);
        const u32 diff = now > want ? now - want : want - now;
        if (want && diff > 2000000u) {  // the table's rate can differ from the asked one by a fraction of a MHz (921 -> 921.6)
            const Result r = clock_set(c.module, want);
            ++reapplied;
            if (reapplied <= 6 || reapplied % 1000 == 0)
                std::fprintf(stderr, "[clocks] %s: %s %u MHz -> asked %u MHz (rc 0x%x), now %u MHz (re-applied %llu times in %llu polls)\n", when, c.name, now / 1000000u,
                             want / 1000000u, (unsigned)r, clock_read(c.module) / 1000000u, static_cast<unsigned long long>(reapplied),
                             static_cast<unsigned long long>(polls));
        } else if (now != c.last_hz && c.last_hz) {
            std::fprintf(stderr, "[clocks] %s: %s changed %u -> %u MHz\n", when, c.name, c.last_hz / 1000000u, now / 1000000u);
        }
        c.last_hz = clock_read(c.module);
    }
}
}  // namespace
void switch_clocks_start() {
    const Result rc = clkrstInitialize();
    if (R_FAILED(rc)) {
        std::fprintf(stderr, "[clocks] clkrst unavailable (rc 0x%x): clocks not read or set\n", (unsigned)rc);
        return;
    }
    g_clkrst_ok = true;
    for (ClockWant &c : g_clocks) {
        if (const char *v = std::getenv(c.key)) c.want_hz.store(static_cast<u32>(std::strtoul(v, nullptr, 10)) * 1000000u);
        c.last_hz = clock_read(c.module);
    }
    // the quick menu's GPU clock row writes only PS2_GPU_MHZ: 460 and up bring memory to 1600 MHz (Nintendo's own 460.8 MHz mode does)
    if (g_clocks[1].want_hz.load() >= 460000000u && !g_clocks[2].want_hz.load()) g_clocks[2].want_hz.store(1600000000u);
    std::fprintf(stderr, "[clocks] start: cpu %u MHz, gpu %u MHz, emc %u MHz; asked cpu %u gpu %u emc %u (0 = leave)\n", g_clocks[0].last_hz / 1000000u,
                 g_clocks[1].last_hz / 1000000u, g_clocks[2].last_hz / 1000000u, g_clocks[0].want_hz.load() / 1000000u, g_clocks[1].want_hz.load() / 1000000u,
                 g_clocks[2].want_hz.load() / 1000000u);
    clocks_apply("start");
    // PS2_CLOCK_WATCH_MS (bridged; default 20): the system sets a performance mode's GPU rate again every few seconds (the
    // 10 s watch found GPU back at 384 MHz every time), so a held rate needs a short poll, as sys-clk does.
    // A held rate is polled every PS2_CLOCK_WATCH_MS (default 20); with nothing asked the watch only logs changes, once a second.
    static const unsigned watch_ms = [] { const char *v = std::getenv("PS2_CLOCK_WATCH_MS"); const unsigned n = v ? static_cast<unsigned>(std::strtoul(v, nullptr, 10)) : 0u; return n ? n : 20u; }();
    std::fprintf(stderr, "[clocks] watch every %u ms while a rate is held, 1000 ms otherwise\n", watch_ms);
    static std::thread *watch = new std::thread([] {
        for (;;) {
            const bool held = g_clocks[0].want_hz.load() || g_clocks[1].want_hz.load() || g_clocks[2].want_hz.load();
            std::this_thread::sleep_for(std::chrono::milliseconds(held ? watch_ms : 1000u));
            clocks_apply("watch");
        }
    });
    (void)watch;
}
// The quick menu's GPU clock row (host/window.cpp): hold this GPU rate from now on (0 = stop holding; the system's mode clock
// comes back at its next reset). 460 and up also hold memory at 1600 MHz.
extern "C" void switch_clocks_request(unsigned gpu_mhz) {
    if (!g_clkrst_ok) return;
    g_clocks[1].want_hz.store(gpu_mhz * 1000000u);
    g_clocks[2].want_hz.store(gpu_mhz >= 460 ? 1600000000u : 0u);
    std::fprintf(stderr, "[clocks] menu: gpu %s\n", gpu_mhz ? std::to_string(gpu_mhz).c_str() : "stock");
}
// The menu's read-back (Step 4, not in vuprof-tree): the GPU clock running now in MHz (0 = unknown:
// clkrst unavailable or never started). Reads the watchdog's cached rate, not the hardware: no clkrst
// session per call.
extern "C" unsigned switch_clocks_gpu_now() {
    if (!g_clkrst_ok) return 0;
    return g_clocks[1].last_hz / 1000000u;
}
// The four face buttons as the console itself names them, read straight from HID (window.cpp's pad read): bit 0 A,
// 1 B, 2 X, 3 Y. SDL's controller mapping on Switch did not give the PlayStation layout under either setting, so the
// face buttons skip it. Reading the shared HID state here is side by side with SDL's own reader and changes nothing for it.
extern "C" unsigned switch_face_buttons() {
    static PadState pad;
    static bool ready = false;
    if (!ready) {
        padInitializeAny(&pad);  // every controller and handheld, so a second pad or a test pad drives it too
        ready = true;
    }
    padUpdate(&pad);
    const u64 held = padGetButtons(&pad);
    return ((held & HidNpadButton_A) ? 1u : 0u) | ((held & HidNpadButton_B) ? 2u : 0u) | ((held & HidNpadButton_X) ? 4u : 0u) |
           ((held & HidNpadButton_Y) ? 8u : 0u);
}
#endif

int main(int, char **) {
    setenv("PS2_SDL_RENDERER", "1", 1);
    // Force SDL's software renderer: window.cpp asks for
    // SDL_RENDERER_ACCELERATED first, which on Switch is the
    // EGL/Mesa GL stack; in an hbloader applet that stack took
    // the whole system down (fatal 2168-0001) seconds after the
    // window opened. SDL reads this hint from the environment.
    setenv("SDL_RENDER_DRIVER", "software", 1);

    // The desktop build copies stderr to a log file with a pipe-and-pump tee;
    // pipe() is stubbed on Switch (see switch/shims.cpp), so send the streams
    // to files directly and the run's log still lands on disk.
    std::freopen("sdmc:/switch/cttr-ps2/stderr.log", "w", stderr);
#ifdef CTTR_FIRST_RUN
    // Before anything opens the screen, and before stdout goes to its log file (the setup screen
    // is the libnx text console, which draws whatever is printed to stdout): when the game folder
    // is not set up, show the setup screen, set it up from the player's ISO, then carry on.
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    if (!cttr_first_run_setup()) return 0;
#endif
    std::freopen("sdmc:/switch/cttr-ps2/stdout.log", "w", stdout);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
#ifdef CTTR_UPDATER
    cttr_update_init();  // no network: resumes an update downloaded on an earlier run, if any
#endif
#ifdef __SWITCH__
    switch_crash_report();  // M3 passenger (ps22switch crash tooling): proves the fault handler is linked in
#endif
#ifdef __SWITCH__
    // Timers (riders Q2, re-applied): read the process core mask once
    // at startup, before the threads spawn in ps2_host_main().
    // allowed == 0x7 -> 3 cores; allowed == 0xF -> 4 cores.
    { u64 allowed = 0; const Result r = svcGetInfo(&allowed, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0); std::fprintf(stderr, "[coremask] query=0x%x allowed=0x%llx\n", (unsigned)r, (unsigned long long)allowed); }
#endif
    bool widescreen = true;  // the desktop launcher's default; config.txt's PS2_WIDESCREEN=0 drops the flag below
#ifdef PS2_DEKO
    // The deko build chooses its backend the way gs.cpp always has, through
    // PS2_GS, but gs.cpp reads that knob with std::getenv, which the config
    // file cannot reach. Bridge it here, for the same reason PS2_SDL_RENDERER
    // is set above: a PS2_GS= line in config.txt is honoured, and without
    // one gs.cpp's own default (the GPU path) rules.
    //
    // The same pass bridges the other knobs the quick menu writes to
    // config.txt whose readers use std::getenv rather than ps2::os::env:
    // PS2_MIPMAP, PS2_DECODE, PS2_GPU_STAT, PS2_VU_TIME,
    // PS2_DEKO_PRESENTLOG and PS2_QUEUE_STATS are copied verbatim
    // (their readers test the value; the throttle timer tests
    // presence); PS2_NO_DEINTERLACE,
    // PS2_VU_INTERPRET, PS2_VU_COUNT, PS2_VU_TIMER, PS2_VU_STAMP, PS2_VU0_STATS, PS2_IOP_LOAD and PS2_CORES are
    // set only when the config value is "1" (their readers test presence
    // alone, so any other value must leave the name unset); PS2_WIDESCREEN
    // is not an environment knob at all — it is read into `widescreen`
    // above and acted on where the argument list is built. PS2_GPU_MHZ, PS2_EMC_MHZ,
    // PS2_CPU_MHZ and PS2_CLOCK_WATCH_MS are copied verbatim when non-empty:
    // switch_clocks_start() below reads them with std::getenv, and the menu's GPU clock
    // row writes PS2_GPU_MHZ. Knobs whose
    // readers use ps2::os::env (PS2_PACE, PS2_SPU2_REVERB, PS2_RASTER_SKIP,
    // PS2_DECODE_CACHE_STAT, PS2_NO_LOG_COPY) need no bridge: on this build
    // the config table is their environment.
    if (FILE *config = std::fopen("sdmc:/switch/cttr-ps2/config.txt", "r")) {
        char line[256];
        while (std::fgets(line, sizeof line, config)) {
            const auto value_of = [&line](const char *key) -> char * {
                const std::size_t n = std::strlen(key);
                if (std::strncmp(line, key, n) != 0 || line[n] != '=') return nullptr;
                char *value = line + n + 1;
                value[std::strcspn(value, "\r\n ")] = '\0';
                return value;
            };
            if (const char *value = value_of("PS2_GS")) {
                if (*value) {
                    setenv("PS2_GS", value, 1);
                    std::fprintf(stderr, "[cttr-nx] PS2_GS=%s (from config.txt)\n", value);
                }
            } else if (const char *value = value_of("PS2_MIPMAP")) {
                if (*value) setenv("PS2_MIPMAP", value, 1);
            } else if (const char *value = value_of("PS2_DECODE")) {
                if (*value) setenv("PS2_DECODE", value, 1);
            } else if (const char *value = value_of("PS2_GPU_STAT")) {
                if (*value) setenv("PS2_GPU_STAT", value, 1);
            } else if (const char *value = value_of("PS2_VU_TIME")) {
                if (*value) setenv("PS2_VU_TIME", value, 1);
            } else if (const char *value = value_of("PS2_DEKO_PRESENTLOG")) {
                if (*value) setenv("PS2_DEKO_PRESENTLOG", value, 1);
            } else if (const char *value = value_of("PS2_QUEUE_STATS")) {
                if (*value) setenv("PS2_QUEUE_STATS", value, 1);
            } else if (const char *value = value_of("PS2_CORES")) {
                if (std::strcmp(value, "1") == 0) setenv("PS2_CORES", "1", 1);
            } else if (const char *value = value_of("PS2_VU_COUNT")) {
                if (std::strcmp(value, "1") == 0) setenv("PS2_VU_COUNT", "1", 1);
            } else if (const char *value = value_of("PS2_VU_TIMER")) {
                if (std::strcmp(value, "1") == 0) setenv("PS2_VU_TIMER", "1", 1);
            } else if (const char *value = value_of("PS2_VU_STAMP")) {
                if (std::strcmp(value, "1") == 0) setenv("PS2_VU_STAMP", "1", 1);
            } else if (const char *value = value_of("PS2_VU_CHECK")) {
                if (std::strcmp(value, "1") == 0) setenv("PS2_VU_CHECK", "1", 1);
            } else if (const char *value = value_of("PS2_VU_NOHANDOFF")) {
                if (std::strcmp(value, "1") == 0) setenv("PS2_VU_NOHANDOFF", "1", 1);
            } else if (const char *value = value_of("PS2_ASYNC_PRESENT")) {
                if (std::strcmp(value, "1") == 0 || std::strcmp(value, "2") == 0) setenv("PS2_ASYNC_PRESENT", value, 1);  // 2 = in-boot A/B
            } else if (const char *value = value_of("PS2_DEKO_PRESENT")) {
                if (std::strcmp(value, "1") == 0) setenv("PS2_DEKO_PRESENT", "1", 1);
            } else if (const char *value = value_of("PS2_CLOCK_WATCH_MS")) {
                if (*value) setenv("PS2_CLOCK_WATCH_MS", value, 1);
            } else if (const char *value = value_of("PS2_VU0_STATS")) {
                if (std::strcmp(value, "1") == 0) setenv("PS2_VU0_STATS", "1", 1);
            } else if (const char *value = value_of("PS2_IOP_LOAD")) {
                if (std::strcmp(value, "1") == 0) { setenv("PS2_IOP_LOAD", "1", 1); ps2::cost::set_iop_load(true); }
            } else if (const char *value = value_of("PS2_NO_DEINTERLACE")) {
                if (std::strcmp(value, "1") == 0) setenv("PS2_NO_DEINTERLACE", "1", 1);
            } else if (const char *value = value_of("PS2_VU_INTERPRET")) {
                if (std::strcmp(value, "1") == 0) setenv("PS2_VU_INTERPRET", "1", 1);
            } else if (const char *value = value_of("PS2_VU_CHECK")) {
                if (std::strcmp(value, "1") == 0) setenv("PS2_VU_CHECK", "1", 1);
            } else if (const char *value = value_of("PS2_VU_TIMER")) {
                if (std::strcmp(value, "1") == 0) setenv("PS2_VU_TIMER", "1", 1);
            } else if (const char *value = value_of("PS2_VU_STAMP")) {
                if (std::strcmp(value, "1") == 0) setenv("PS2_VU_STAMP", "1", 1);
            } else if (const char *value = value_of("PS2_WIDESCREEN")) {
                widescreen = std::strcmp(value, "0") != 0;
            } else if (const char *value = value_of("PS2_CLOCK_WATCH_MS")) {
                if (*value) setenv("PS2_CLOCK_WATCH_MS", value, 1);
            } else if (const char *value = value_of("PS2_GPU_MHZ")) {
                if (*value) setenv("PS2_GPU_MHZ", value, 1);
            } else if (const char *value = value_of("PS2_EMC_MHZ")) {
                if (*value) setenv("PS2_EMC_MHZ", value, 1);
            } else if (const char *value = value_of("PS2_CPU_MHZ")) {
                if (*value) setenv("PS2_CPU_MHZ", value, 1);
            }
        }
        std::fclose(config);
    }
#endif
#ifdef __SWITCH__
    switch_clocks_start();
#endif


    static char arg0[] = "/switch/cttr-ps2/cttr-ps2.nro";
    static char arg1[] = "/switch/cttr-ps2/games/cttr_us/patched/SLUS_211.91";
    static char a_disc[] = "--disc";
    static char v_disc[] = "/switch/cttr-ps2/games/cttr_us/disc.iso";
    static char a_window[] = "--window";
    static char a_gamedir[] = "--game-dir";
    static char v_gamedir[] = "/switch/cttr-ps2/games/cttr_us";
    static char a_memcard[] = "--memcard";
    static char v_memcard[] = "/switch/cttr-ps2/games/cttr_us/memcard.ps2";
    static char a_patches[] = "--patches";
    static char v_patches[] = "/switch/cttr-ps2/games/cttr_us/patches_run.txt";
    // --misses mirrors the desktop conversion loop's games/<name>/misses.txt, the
    // game-folder convention the VU machinery already records by (games/<name>/{vu1,vu0}).
    // Without it g_options.misses_path stays empty and record_miss writes nothing, so
    // Switch EE translation misses would leave no record for the next conversion.
    static char a_misses[] = "--misses";
    static char v_misses[] = "/switch/cttr-ps2/games/cttr_us/misses.txt";
    static char a_widescreen[] = "--widescreen";
    static char a_fullscreen[] = "--fullscreen";
    static char *argv[] = {arg0,     arg1,       a_disc,  v_disc,     a_window, a_gamedir, v_gamedir,
                           a_memcard, v_memcard,  a_patches, v_patches, a_misses,  v_misses, a_widescreen,
                           a_fullscreen, nullptr};
    // PS2_WIDESCREEN=0 in config.txt (the quick menu's Widescreen row writes it) drops the flag: the
    // --fullscreen entry takes its slot, so the count the program is handed stays exact.
    if (!widescreen) {
        argv[13] = a_fullscreen;
        argv[14] = nullptr;
        return ps2_host_main(14, argv);
    }
    return ps2_host_main(15, argv);
}
