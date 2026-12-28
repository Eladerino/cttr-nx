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
// M1 has no GPU backend (no PS2_GPU): the picture is the runtime's CPU
// rasteriser, presented through the SDL renderer path, the same present
// path the Switch build uses for its menu. The bridge is the same one the
// Switch entry makes: window.cpp's attach_gpu() reads PS2_SDL_RENDERER
// with std::getenv directly, so it is set here before the host main runs.

#include <cstdio>
#include <cstdlib>
#include <string>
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

}  // namespace

extern "C" int SDL_main(int, char **) {
    const std::string base = base_dir();
    const std::string game = base + "/games/cttr_us";

    // The wgpu present path is not part of this build (no PS2_GPU), so the
    // window presents through the SDL renderer, as on the Switch menu path.
    setenv("PS2_SDL_RENDERER", "1", 1);

    // The run's log lands in files in the app folder, where it can be pulled
    // off the phone; stdout/stderr of an Android app otherwise go nowhere
    // readable.
    const std::string errlog = base + "/stderr.log";
    const std::string outlog = base + "/stdout.log";
    std::freopen(errlog.c_str(), "w", stderr);
    std::freopen(outlog.c_str(), "w", stdout);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::fprintf(stderr, "[cttr-android] base %s\n", base.c_str());

    g_args = {base + "/cttr-nx",
              game + "/patched/SLUS_211.91",
              "--disc", game + "/disc.iso",
              "--window",
              "--game-dir", game,
              "--memcard", game + "/memcard.ps2",
              "--patches", game + "/patches_run.txt",
              "--misses", game + "/misses.txt",
              "--widescreen",
              "--fullscreen"};
    g_argv.clear();
    for (std::string &s : g_args) g_argv.push_back(s.data());
    g_argv.push_back(nullptr);
    return ps2_host_main(static_cast<int>(g_args.size()), g_argv.data());
}
