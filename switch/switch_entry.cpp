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

int ps2_host_main(int argc, char **argv);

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
    std::freopen("sdmc:/switch/cttr-ps2/stdout.log", "w", stdout);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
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
    // PS2_MIPMAP, PS2_DECODE and PS2_GPU_STAT are copied verbatim (their
    // readers test the value); PS2_NO_DEINTERLACE and PS2_VU_INTERPRET are
    // set only when the config value is "1" (their readers test presence
    // alone, so any other value must leave the name unset); PS2_WIDESCREEN
    // is not an environment knob at all — it is read into `widescreen`
    // above and acted on where the argument list is built. Knobs whose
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
            } else if (const char *value = value_of("PS2_NO_DEINTERLACE")) {
                if (std::strcmp(value, "1") == 0) setenv("PS2_NO_DEINTERLACE", "1", 1);
            } else if (const char *value = value_of("PS2_VU_INTERPRET")) {
                if (std::strcmp(value, "1") == 0) setenv("PS2_VU_INTERPRET", "1", 1);
            } else if (const char *value = value_of("PS2_WIDESCREEN")) {
                widescreen = std::strcmp(value, "0") != 0;
            }
        }
        std::fclose(config);
    }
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
