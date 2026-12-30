// Android entry point for the CTTR PS2 port (M1 bring-up).
//
// host/main.cpp is upstream code and stays untouched: it is compiled with
// -Dmain=ps2_host_main, and this file provides the SDL_main() that SDL2's
// Android port (SDLActivity + libSDL2main) calls. The desktop program is
// driven by its command line, so, exactly like switch/switch_entry.cpp does
// for the SD card, this entry synthesises those arguments, rooted at the
// app's external files folder (Android/data/<package>/files), which is
// where the player's game folder lives:
//
//   <base>/games/cttr_us/patched/SLUS_211.91   the game's program
//   <base>/games/cttr_us/disc.iso              the player's own disc image
//   <base>/games/cttr_us/memcard.ps2           the memory card file
//   <base>/games/cttr_us/patches_run.txt       the run-time patches
//   <base>/stderr.log, <base>/stdout.log       the run's logs
//
// Since M2 the build carries the GPU painter (PS2_GPU against Dawn), and
// the picture presents through a real Dawn surface on the SDL window's
// native window: the surface-present probe (Dec 28) proved the painter's
// output was always good and the GPU -> CPU readback -> SDL texture
// presenter was the defect (and no surveyed shipping port presents that
// way), so the surface is the production default. The bridge is the same
// one the Switch entry makes: window.cpp's attach_gpu() reads
// PS2_SDL_RENDERER with std::getenv directly, so it is set here before
// the host main runs. PS2_ANDROID_SURFACE=0 in config.txt is the one way
// back to the readback presenter, kept for A/B and diagnosis (see
// SDL_main).

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <vector>

#include <SDL.h>  // SDL_AndroidGetExternalStoragePath / SDL_AndroidGetInternalStoragePath

int ps2_host_main(int argc, char **argv);

namespace {

// The argument strings live here for the whole run: ps2_host_main keeps
// pointers into argv (the options hold the paths as strings it copies, but
// the log header prints the command line back).
std::vector<std::string> g_args;
std::vector<char *> g_argv;

std::string base_dir() {
    // SDL 2.32 returns a const char * owned by SDL here (older SDL2 returned a
    // char * to free); copy it out and leave the original alone.
    if (const char *p = SDL_AndroidGetExternalStoragePath()) {
        if (*p) return p;
    }
    if (const char *p = SDL_AndroidGetInternalStoragePath()) {
        if (*p) return p;
    }
    return ".";
}

bool file_exists(const std::string &p) {
    struct stat st;
    return ::stat(p.c_str(), &st) == 0;
}

// The files the argument set below opens at start, mirroring the
// installed() check in switch/first_run.cpp (the boot name is
// kGameUs.boot_name in extractor/src/install_files.hpp, the same name
// the synthesised argv already names). The shell's CttrActivity checks
// the same six files and routes to the setup screen before SDL starts;
// this gate is the backstop, so a launch that somehow reaches SDL_main
// without the folder still stops here with the reason in the log
// instead of synthesising arguments for a game that is not there.
bool installed(const std::string &game) {
    return file_exists(game + "/disc.iso") && file_exists(game + "/patched/SLUS_211.91") &&
           file_exists(game + "/patches_run.txt") && file_exists(game + "/patches.txt") &&
           file_exists(game + "/region.json") && file_exists(game + "/keys.ini");
}

}  // namespace

extern "C" int SDL_main(int, char **) {
    const std::string base = base_dir();
    const std::string game = base + "/games/cttr_us";

    // The present path's switch, read before anything else: config.txt is the only
    // place an Android start can be told anything (the forwards below follow the same pattern),
    // and this one has to be known before the SDL-renderer bridge right after it. The surface
    // present is the default: no file, no line, or any value but 0 leaves PS2_SDL_RENDERER
    // unset, so window.cpp's attach_gpu() goes on to its Android case and the painter presents
    // through a real Dawn surface on the SDL window's native window, the way the desktop build
    // presents through its surface (and window.cpp makes a Vulkan window for it, keyed off the
    // PS2_ANDROID_SURFACE environment variable set here). PS2_ANDROID_SURFACE=0 is the one way
    // back: it sets PS2_SDL_RENDERER, and the window presents through the SDL renderer (the
    // painter's picture read back to the CPU), kept reachable for A/B and diagnosis. The run's
    // log (below, once the log file is open) says which present path was asked for, so a run's
    // evidence never has to guess.
    bool surface = true;
    std::string surface_value;
    if (FILE *f = std::fopen((base + "/config.txt").c_str(), "r")) {
        char line[256];
        while (std::fgets(line, sizeof line, f)) {
            const char *key = "PS2_ANDROID_SURFACE=";
            const std::size_t n = std::strlen(key);
            if (std::strncmp(line, key, n) != 0) continue;
            surface_value = line + n;
            while (!surface_value.empty() && (surface_value.back() == '\n' || surface_value.back() == '\r' || surface_value.back() == ' ' || surface_value.back() == '\t')) surface_value.pop_back();
            surface = surface_value != "0";
            break;
        }
        std::fclose(f);
    }
    if (surface) {
        setenv("PS2_ANDROID_SURFACE", "1", 1);
    } else {
        setenv("PS2_SDL_RENDERER", "1", 1);
    }

    // The game is a landscape game, as are the sibling ports' Android
    // builds. SDL's Android glue asks the activity for an orientation
    // when the window is created and, the window being resizable, asks
    // for "full user" with no hint - which a phone with rotation locked
    // reads as portrait, squeezing the game, the menu and the touch pad
    // into a portrait letterbox. The orientations hint is the lever the
    // C side owns: landscape both ways, so the activity is asked for
    // sensor landscape whatever the phone's lock says.
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");

    // The run's log lands in files in the app folder, where it can be pulled
    // off the phone; stdout/stderr of an Android app otherwise go nowhere
    // readable.
    const std::string errlog = base + "/stderr.log";
    const std::string outlog = base + "/stdout.log";
    // The two runs before this one are kept (stderr.1.log the last, stderr.2.log the one before): a player who reports a problem has
    // usually started the game again since.
    for (const std::string &name : {base + "/stderr", base + "/stdout"}) {
        std::rename((name + ".1.log").c_str(), (name + ".2.log").c_str());
        std::rename((name + ".log").c_str(), (name + ".1.log").c_str());
    }
    std::freopen(errlog.c_str(), "w", stderr);
    std::freopen(outlog.c_str(), "w", stdout);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::fprintf(stderr, "[cttr-android] base %s\n", base.c_str());
    std::fprintf(stderr, "[cttr-android] PS2_ANDROID_SURFACE=%s (%s): %s\n", surface ? "1" : "0",
                 surface_value.empty() ? "the default" : "from config.txt",
                 surface ? "presenting through a Dawn surface" : "presenting through SDL (the readback presenter)");

    if (!installed(game)) {
        std::fprintf(stderr,
                     "[cttr-android] %s is not set up; the setup screen runs first\n",
                     game.c_str());
        return 1;
    }

    // Vector programs the build does not know are written here as the game meets them, for the next build to translate. The host
    // records only when the folders exist, and nothing made them on a phone, so playing there never taught the library anything.
    ::mkdir((game + "/vu0").c_str(), 0777);
    ::mkdir((game + "/vu1").c_str(), 0777);

    // A memory card the player brought in (CttrActivity's Bring a save in) takes its place now, before anything opens the card. The
    // one it replaces is kept under a name of its own, never over an earlier one.
    const std::string card = game + "/memcard.ps2", brought = game + "/memcard.brought.ps2";
    if (file_exists(brought)) {
        std::string kept;
        for (int n = 1; kept.empty() || file_exists(kept); ++n) kept = game + "/memcard.kept-" + std::to_string(n) + ".ps2";
        const bool had = file_exists(card);
        if (had && std::rename(card.c_str(), kept.c_str()) != 0) {
            std::fprintf(stderr, "[cttr-android] the card brought in was not used: the old one could not be put aside\n");
        } else if (std::rename(brought.c_str(), card.c_str()) != 0) {
            if (had) std::rename(kept.c_str(), card.c_str());
            std::fprintf(stderr, "[cttr-android] the card brought in was not used: it could not be moved into place\n");
        } else {
            std::fprintf(stderr, "[cttr-android] playing on with the card brought in%s%s\n", had ? "; the old one is " : "", had ? kept.c_str() : "");
        }
    }

    // The settings file, as on Switch (config.txt beside the card folder there; here at the top of the
    // app's files folder). The runtime keeps the quick menu's settings in it (PS2_CONFIG_FILE, os.hpp),
    // but the path belongs to the package and is only known now, so it is named for the runtime here,
    // before the host runs and anything reads the table. The Widescreen row is read back out of it the
    // way switch_entry.cpp reads it: the flag below is passed only when the setting is on, and the
    // setting itself is put in the environment so the menu's shown state agrees with the picture. No
    // file, or no line in it, keeps the launcher default: widescreen on.
    const std::string config = base + "/config.txt";
    setenv("PS2_CONFIG_PATH", config.c_str(), 1);
    bool widescreen = true;
    if (FILE *f = std::fopen(config.c_str(), "r")) {
        char line[256];
        while (std::fgets(line, sizeof line, f)) {
            const char *key = "PS2_WIDESCREEN=";
            const std::size_t n = std::strlen(key);
            if (std::strncmp(line, key, n) != 0) continue;
            const char *value = line + n;
            widescreen = std::strncmp(value, "0", 1) != 0;
            std::fprintf(stderr, "[cttr-android] PS2_WIDESCREEN=%s (from config.txt)\n", widescreen ? "1" : "0");
            break;
        }
        std::fclose(f);
    }
    setenv("PS2_WIDESCREEN", widescreen ? "1" : "0", 1);

    // The display compare's setting, the same way again: gs.cpp reads PS2_GS_COMPARE with getenv
    // (the mirror mode's GPU-vs-CPU picture check, PS2_GS=both), which no Android start would
    // otherwise see. Forwarding it here makes the check reachable on the phone for diagnosis;
    // no line keeps it off, and it costs nothing when off.
    if (FILE *f = std::fopen(config.c_str(), "r")) {
        char line[256];
        while (std::fgets(line, sizeof line, f)) {
            const char *key = "PS2_GS_COMPARE=";
            const std::size_t n = std::strlen(key);
            if (std::strncmp(line, key, n) != 0) continue;
            std::string value(line + n);
            while (!value.empty() && (value.back() == '\n' || value.back() == '\r' || value.back() == ' ' || value.back() == '\t')) value.pop_back();
            if (!value.empty()) {
                setenv("PS2_GS_COMPARE", value.c_str(), 1);
                std::fprintf(stderr, "[cttr-android] PS2_GS_COMPARE=%s (from config.txt)\n", value.c_str());
            }
            break;
        }
        std::fclose(f);
    }

    // The one-thread switch, the same way again: host/window.cpp reads PS2_ONE_THREAD with getenv
    // (the runtime's supported single-thread mode: emulation and window on one thread). Forwarding
    // it lets a diagnosis run serialise the GPU work on one thread; no line keeps the threaded run.
    if (FILE *f = std::fopen(config.c_str(), "r")) {
        char line[256];
        while (std::fgets(line, sizeof line, f)) {
            const char *key = "PS2_ONE_THREAD=";
            const std::size_t n = std::strlen(key);
            if (std::strncmp(line, key, n) != 0) continue;
            std::string value(line + n);
            while (!value.empty() && (value.back() == '\n' || value.back() == '\r' || value.back() == ' ' || value.back() == '\t')) value.pop_back();
            if (!value.empty()) {
                setenv("PS2_ONE_THREAD", value.c_str(), 1);
                std::fprintf(stderr, "[cttr-android] PS2_ONE_THREAD=%s (from config.txt)\n", value.c_str());
            }
            break;
        }
        std::fclose(f);
    }

    // The Renderer row's setting, the same way: the menu writes PS2_GS to the config file (window.cpp),
    // and the GS reads it with getenv when it starts (gs.cpp), which no Android start would otherwise
    // see. A line naming it is put in the environment here so the row means what it says on Android
    // too; no line keeps the default (the GPU painter).
    if (FILE *f = std::fopen(config.c_str(), "r")) {
        char line[256];
        while (std::fgets(line, sizeof line, f)) {
            const char *key = "PS2_GS=";
            const std::size_t n = std::strlen(key);
            if (std::strncmp(line, key, n) != 0) continue;
            std::string value(line + n);
            while (!value.empty() && (value.back() == '\n' || value.back() == '\r' || value.back() == ' ' || value.back() == '\t')) value.pop_back();
            if (!value.empty()) {
                setenv("PS2_GS", value.c_str(), 1);
                std::fprintf(stderr, "[cttr-android] PS2_GS=%s (from config.txt)\n", value.c_str());
            }
            break;
        }
        std::fclose(f);
    }

    // The present log's switch, the same way again: gpu.cpp's PresentLog reads PS2_PRESENT_LOG with
    // std::getenv (a per-second count of presented pictures, the runtime's own counter). Forwarding
    // it lets a diagnosis or A/B run count pictures on the phone; no line keeps it off.
    if (FILE *f = std::fopen(config.c_str(), "r")) {
        char line[256];
        while (std::fgets(line, sizeof line, f)) {
            const char *key = "PS2_PRESENT_LOG=";
            const std::size_t n = std::strlen(key);
            if (std::strncmp(line, key, n) != 0) continue;
            std::string value(line + n);
            while (!value.empty() && (value.back() == '\n' || value.back() == '\r' || value.back() == ' ' || value.back() == '\t')) value.pop_back();
            if (!value.empty()) {
                setenv("PS2_PRESENT_LOG", value.c_str(), 1);
                std::fprintf(stderr, "[cttr-android] PS2_PRESENT_LOG=%s (from config.txt)\n", value.c_str());
            }
            break;
        }
        std::fclose(f);
    }

    // The present-mode and frame-latency switches, the same way a third time: build_surface reads
    // PS2_PRESENT_MODE and PS2_FRAME_LATENCY with os::env (the tree's present experiments,
    // docs/speed.md). Without a forward, a config line naming them silently does nothing on the
    // phone (the w8 pass's first Fifo/Mailbox runs measured the default twice before this was
    // spotted in their logs). Forward both; no line keeps the surface's own choice.
    // PS2_GPU_STAT rides the same loop: hwstat.cpp reads it with std::getenv, and the quick
    // menu's GPU statistics row writes it to config.txt on Android — without a forward that row
    // silently does nothing on the phone too (the w8 pass's first GPU-stats run logged no stats
    // before this was spotted).
    // PS2_FRAME_SPLIT rides it too: window.cpp's working/waiting split reads it with std::getenv,
    // and gpu.cpp's PresentLog times the present steps while it is set.
    for (const char *name : {"PS2_PRESENT_MODE", "PS2_FRAME_LATENCY", "PS2_GPU_STAT", "PS2_FRAME_SPLIT"}) {
        if (FILE *f = std::fopen(config.c_str(), "r")) {
            char line[256];
            const std::string key = std::string(name) + "=";
            while (std::fgets(line, sizeof line, f)) {
                if (std::strncmp(line, key.c_str(), key.size()) != 0) continue;
                std::string value(line + key.size());
                while (!value.empty() && (value.back() == '\n' || value.back() == '\r' || value.back() == ' ' || value.back() == '\t')) value.pop_back();
                if (!value.empty()) {
                    setenv(name, value.c_str(), 1);
                    std::fprintf(stderr, "[cttr-android] %s=%s (from config.txt)\n", name, value.c_str());
                }
                break;
            }
            std::fclose(f);
        }
    }

    g_args = {base + "/cttr-nx",
              game + "/patched/SLUS_211.91",
              "--disc", game + "/disc.iso",
              "--window",
              "--game-dir", game,
              "--memcard", game + "/memcard.ps2",
              "--patches", game + "/patches_run.txt",
              "--misses", game + "/misses.txt"};
    if (widescreen) g_args.emplace_back("--widescreen");
    g_args.emplace_back("--fullscreen");
    g_argv.clear();
    for (std::string &s : g_args) g_argv.push_back(s.data());
    g_argv.push_back(nullptr);
    return ps2_host_main(static_cast<int>(g_args.size()), g_argv.data());
}
