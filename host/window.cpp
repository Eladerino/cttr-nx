#include "window.hpp"
#include "big_stack_thread.hpp"

#include "ps2/system.hpp"
#include "ps2/memory.hpp"
#include "texswap.hpp"
#if defined(PS2_SOFT_TLS)
#include "ps2/tls_var.hpp"
#endif

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#include <shellapi.h>
#endif
#include <SDL.h>
#include <SDL_syswm.h>
#ifdef __APPLE__
#include <SDL_metal.h>
#include <mach/mach.h>
#endif
#ifndef _WIN32
#include <sys/resource.h>
#include <unistd.h>
#endif
#ifdef __linux__
#include <csignal>
#include <cerrno>
#include <cstring>
#include <sys/prctl.h>
#include <sys/syscall.h>
#ifdef __GLIBC__
#include <execinfo.h>
#endif
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include "keymap.hpp"
#include "quickmenu.hpp"
#include "cheats.hpp"  // session-only cheats (Step 5): the CHEATS page's mechanism + gate state
// The settings the quick menu changes while the game runs (each also stays in config.txt for the next start).
namespace ps2::iop::spu2 { void set_reverb(bool on); }
namespace ps2::gs { void set_deinterlace(bool on); void set_raster_skip(bool on); void set_mipmaps(bool on); }
#if defined(PS2_GPU) || defined(__SWITCH__)
namespace ps2::gs::gpu { void set_decode_stat(bool on); }
#endif
namespace ps2::kernel { void pace_setup(int every, const char *source); std::uint64_t pictures_made(); }
#if defined(CTTR_UPDATER)
#include "updater_cttr.hpp"  // the self-updater's menu rows (switch/updater_cttr.cpp; builds that define CTTR_UPDATER)
#endif
#include "ps2/crash.hpp"
#include "ps2/frame_timer.hpp"
#include "ps2/hitch.hpp"
#include "ps2/os.hpp"
#include "ps2/pace.hpp"
#include "ps2/video.hpp"
#include "stretch.hpp"
#include "swipe_turn.hpp"
#if defined(PS2_GPU) || defined(__SWITCH__)  // Switch: the deko3d native present takes the panel too
#include "../runtime/src/gs/gpu/overlay.hpp"  // the quick menu's panel in the WebGPU present pass
#endif
// gpu::mode(): the renderer that actually initialised. Deliberately NOT under PS2_GPU: that guard is the
// WebGPU *present pass*, which the Switch build does not use (switch_entry sets PS2_SDL_RENDERER=1, so
// attach_gpu() returns false and the menu presents through SDL) — but the deko painter itself still runs,
// and mode() is unconditional in gpu.hpp/gpu.cpp (no #ifdef PS2_GPU anywhere in gpu.cpp), so it reads here
// on every build that links gpu.cpp.
#include "../runtime/src/gs/gpu/gpu.hpp"
#ifdef __ANDROID__
#include "../android/android_perf.hpp"   // the phone's performance hints
#include "../android/android_touch.hpp"  // the touch pad's seam: the Java pad's state and flags, merged in poll_port
#endif

namespace {

enum Button : std::uint16_t {
    kSelect = 1u << 0, kL3 = 1u << 1, kR3 = 1u << 2, kStart = 1u << 3,
    kUp = 1u << 4, kRight = 1u << 5, kDown = 1u << 6, kLeft = 1u << 7,
    kL2 = 1u << 8, kR2 = 1u << 9, kL1 = 1u << 10, kR1 = 1u << 11,
    kTriangle = 1u << 12, kCircle = 1u << 13, kCross = 1u << 14, kSquare = 1u << 15,
};

struct PadBinding {
    SDL_GameControllerButton button;
    std::uint16_t mask;
};

constexpr PadBinding kPadButtons[] = {
    {SDL_CONTROLLER_BUTTON_A, kCross},          {SDL_CONTROLLER_BUTTON_B, kCircle},
    {SDL_CONTROLLER_BUTTON_X, kSquare},         {SDL_CONTROLLER_BUTTON_Y, kTriangle},
    {SDL_CONTROLLER_BUTTON_LEFTSHOULDER, kL1},  {SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, kR1},
    {SDL_CONTROLLER_BUTTON_LEFTSTICK, kL3},     {SDL_CONTROLLER_BUTTON_RIGHTSTICK, kR3},
    {SDL_CONTROLLER_BUTTON_BACK, kSelect},      {SDL_CONTROLLER_BUTTON_START, kStart},
    {SDL_CONTROLLER_BUTTON_DPAD_UP, kUp},       {SDL_CONTROLLER_BUTTON_DPAD_DOWN, kDown},
    {SDL_CONTROLLER_BUTTON_DPAD_LEFT, kLeft},   {SDL_CONTROLLER_BUTTON_DPAD_RIGHT, kRight},
};

SDL_Window *g_window = nullptr;
#ifdef __APPLE__
SDL_MetalView g_metal_view = nullptr;
#endif
SDL_Renderer *g_renderer = nullptr;
SDL_Texture *g_texture = nullptr;
SDL_AudioDeviceID g_audio = 0;
ps2sound::SoundPipe *g_pipe = nullptr;  // the game's sound: pushed by the emulation thread, played (and stretched) by the device thread, host/stretch.hpp
// the keyboard drives the first controller port along with the first game controller, a second one is player 2
SDL_GameController *g_pads[2] = {};
// PS2_PAD_LOG=1 prints every change of what the two controller ports send to the game, and every rumble request
bool g_pad_log = false;

// --- pad routing: the ports follow the controllers that are actually driven ---
//
// SDL on Switch always lists 8 devices (one per npad slot) and open_pad used to take the first
// two in enumeration order for the two guest ports. A PS2_PAD_LOG run showed that is wrong: a
// virtual pad's presses reached neither assigned port, so its input was invisible even to the
// host logger. Which npad slot a pad occupies is not visible from here, so the ports follow
// ACTIVITY instead of enumeration order: every
// game-controller device is opened as a candidate, and each frame the two ports are given to the
// two most recently active distinct candidates (any button down, or any stick/trigger past a
// quarter of its travel). With no activity yet the ranking is by device index, so a quiet boot
// behaves exactly as before (devices 0 and 1). A device that becomes live later (a controller
// plugged in after startup, the virtual pad attaching) takes a port as soon as it moves, with no
// replug and no restart. If the virtual pad is on an npad slot SDL never reports, no candidate
// ever shows activity and the ports stay on devices 0 and 1; the candidate lines below make
// that visible in a PS2_PAD_LOG run instead of silent.
static constexpr int kPadCandidates = 8;  // SDL on Switch lists 8 npad slots; a PC rarely has more
SDL_GameController *g_pad_candidates[kPadCandidates] = {};
int g_pad_device[kPadCandidates] = {};  // the SDL device index each candidate was opened from
std::uint64_t g_pad_last_active[kPadCandidates] = {};  // SDL_GetTicks() of the last seen input, 0 = never
std::uint32_t g_tex_w = 0, g_tex_h = 0;
std::uint64_t g_last = 0;
std::vector<std::uint32_t> g_pixels;
bool g_gpu_present = false;

// Where the window thread is in its own loop ("asking the system for events", "drawing") and since when. Always on: two stores per
// step. The Linux watchdog prints it when no frame comes, so a window thread that is stuck in one call names the call (docs/linux.md,
// "The window freeze").
std::atomic<const char *> g_window_stage{nullptr};
std::atomic<std::int64_t> g_window_stage_since_ns{0};
void window_stage(const char *name) {
    g_window_stage_since_ns.store(ps2::hitch::now_ns(), std::memory_order_relaxed);
    g_window_stage.store(name, std::memory_order_release);
}

// --- keyboard and mouse (host/keymap.cpp, docs/keys.md) ---
//
// Which key works which button comes from keys.ini (written with the defaults on the first start, read again when the window
// gets the focus back after the file changed). The arrow keys are the D-pad only: they used to push the left stick as well, and
// a menu that reads both moved two entries for one press.
keymap::Config g_keys = keymap::defaults();
std::string g_keys_path;
std::filesystem::file_time_type g_keys_time{};
int g_mouse_sum_x = 0, g_mouse_sum_y = 0;  // mouse counts since the last sample (only while the mouse pushes a stick)
Uint32 g_mouse_sample = 0;
double g_mouse_vx = 0.0, g_mouse_vy = 0.0;  // counts per millisecond, smoothed
Uint32 g_wheel_up_until = 0, g_wheel_down_until = 0;
int g_last_dx = 0, g_last_dy = -1;  // the last direction the walk keys gave, for a roll without one

// The picture look (F2): how the picture is enlarged and smoothed for the window (display only, the game and the saved pictures do not
// change). The choice sits in keys.ini ('look = ...'); PS2_LOOK=0..5 or a look word overrides it for a run and is not written.
int g_look = keymap::kDefaultLook;
bool g_look_forced = false;

// The title shows the speed; for a few seconds after F5, F8 or F9 a message is put in front of it.
std::string g_speed_title = "ps2-native-recomp";
std::string g_game_title;  // optional PS2_WINDOW_TITLE, supplied by the launcher
std::string g_notice_text;
const char *const kStartNotice = "F1 = menu";  // the title for the first 30 s
Uint32 g_notice_until = 0;
// A short tone mixed into the game's sound says that a key worked, which the title cannot do in full screen. 0 none, else the kind of
// the message (1 saved, 2 loaded, 3 report written, 4 trouble). PS2_NO_BEEP=1 turns it off.
std::atomic<int> g_beep_request{0};
bool g_beep_on = true;

// The quick menu (F1, the extra menu key of keys.ini (none by default), hold Select then press Start or the Guide button on a controller;
// host/quickmenu.cpp). While it is open the
// emulation thread waits at the end of its frame (on_vblank), so the game stands still and makes no sound, and the window thread keeps
// drawing the last picture with the panel over it. The game's controller ports get nothing while it is open, and after it a port gets
// nothing until its buttons are all let go (the Enter or Cross that chose "Resume" must not reach the game).
quickmenu::Menu g_menu;
std::atomic<bool> g_menu_hold{false};
std::string g_key_note;  // the keys page's message line: what the last change did
bool g_menu_redraw = false;  // show the picture again: the panel changed while the game sends none
quickmenu::Picture g_menu_picture;
SDL_Texture *g_menu_texture = nullptr;  // the panel for the SDL renderer (PS2_SDL_RENDERER=1)
int g_menu_texture_w = 0, g_menu_texture_h = 0;
Uint32 g_menu_opened_ticks = 0;
bool g_block_input[2] = {};
int g_stick_step[2] = {};  // the left stick moving the highlight: -1 up, 1 down, 0 near the middle
// The inner resolution (PS2_SCALE): the one of this run, and the one keys.ini holds for the next start (the menu changes that one).
int g_scale_now = 1, g_scale_next = 1;
bool g_vsync_now = false, g_vsync_next = false;  // vertical sync of this run (PS2_PRESENT_MODE fifo) and of the next start (keys.ini)
bool g_scale_locked = false;  // PS2_SCALE was set before the start: keys.ini does not count
// The filter of upscaled 2D art (PS2_SHARP_2D: 0 soft, 1 sharp, 2 sharpest), the same way: this run's and keys.ini's for the next start.
int g_sharp_now = 1, g_sharp_next = 1;
bool g_sharp_locked = false;
// A short note drawn over the picture for a moment after the menu is closed ("Saved", "Loaded"): the menu asked for a quick save or load
bool g_note_wanted = false;  // a save or load was asked by the menu: the next message about it is shown over the picture
std::string g_note_text;  // not empty while the note is up
Uint32 g_note_until = 0;
bool g_overlay_on = false;  // g_menu_picture is laid over the game's picture (the menu, the note, or the frame rate counter)
// Show frame rate (PS2_FPS_OVERLAY=1): the counter in the top left corner while the game runs, refreshed once a second by
// show_speed(); g_fps_now is the rate it measured last.
bool g_fps_overlay = false;
double g_fps_now = 0.0;
double g_pictures_now = 0.0;  // Android's counter: new pictures a second (0 when the game never changes the shown buffer) and the speed
int g_speed_now = 0;          // in percent, 100 at the console's own
// The looks of the picture that go into ps2::video_options with the look's own bits. On where nothing was chosen on a phone, off elsewhere.
bool picture_switch(const char *key) {
    const std::string v = ps2::os::env(key);
#ifdef __ANDROID__
    return v != "0";
#else
    return v == "1";
#endif
}
void apply_video_options() {
    ps2::set_video_options(static_cast<std::uint32_t>(g_look) | (picture_switch("PS2_STRONG_EDGES") ? ps2::kStrongEdges : 0u) | (picture_switch("PS2_FULL_COLOURS") ? ps2::kFullColours : 0u));
}

#ifdef __ANDROID__
// Picture size (PS2_PICTURE_FILL: whole, stretch or cut). A phone's screen is wider than 16:9, so the whole picture has bars.
int picture_fill() {
    const std::string word = ps2::os::env("PS2_PICTURE_FILL");
    return word == "stretch" ? 1 : word == "cut" ? 2 : 0;
}
void apply_picture_fill() { ps2::set_picture_fill(picture_fill()); }
#endif
// Vibration (PS2_RUMBLE, on unless "0"): rumble() sends nothing while it is off.
bool g_rumble_on = true;
// A phone put the app in the background: the game stands still until it is back, and that is no hang (the watchdog asks).
std::atomic<bool> g_app_away{false};
// The menu's status line: the answer to the last change, shown in the panel's footer for a few seconds (set_notice() fills
// it; the window title it also goes to does not exist on Switch).
std::string g_menu_status;
Uint32 g_menu_status_until = 0;
bool g_menu_status_shown = false;
std::uint64_t g_script_extra = 0;  // the pad script's clock goes on while the menu is open (the game's frames stand still)

void refresh_title() {
    std::string title = g_speed_title;
    if (!g_notice_text.empty()) title = g_notice_text + "   |   " + title;
    if (!g_game_title.empty()) title = g_game_title + "   |   " + title;
    SDL_SetWindowTitle(g_window, title.c_str());
}

bool create_renderer() {
    g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_ACCELERATED);
    if (!g_renderer) g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_SOFTWARE);
    if (!g_renderer) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    return true;
}

#ifdef __APPLE__
void destroy_metal_view() {
    if (!g_metal_view) return;
    SDL_Metal_DestroyView(g_metal_view);
    g_metal_view = nullptr;
}
#endif

#ifdef __SWITCH__
extern "C" void *nwindowGetDefault(void);  // libnx (NWindow *)
extern "C" void switch_clocks_request(unsigned gpu_mhz);  // switch/switch_entry.cpp: hold this GPU clock now (0 = give it back to the system)
extern "C" unsigned switch_clocks_gpu_now();
extern "C" unsigned switch_face_buttons();  // switch/switch_entry.cpp: A B X Y straight from HID (bits 0-3)  // switch/switch_entry.cpp: the GPU clock running now in MHz (0 = unknown) [READ-BACK, Step 4]
#endif
bool g_deko_present = false;  // D4 native present: the game's pictures go out through deko3d's swapchain, the SDL window is gone

bool attach_gpu() {
#ifdef __SWITCH__
    // Checked before PS2_SDL_RENDERER: switch_entry always sets that one (there is no WebGPU surface on Switch).
    // PS2_DEKO_PRESENT=1 (bridged): SDL's window holds the default NWindow through its EGL surface; destroying the window lets the
    // surface go (SWITCH_DestroyWindow: SDL_EGL_DestroySurface, no nwindowClose), so deko3d can take the window for its swapchain.
    // If deko3d cannot, a new SDL window is made and the SDL renderer path runs as before.
    if (std::getenv("PS2_DEKO_PRESENT")) {
        SDL_DestroyWindow(g_window);
        g_window = nullptr;
        ps2::WindowTarget t;
        t.kind = ps2::WindowTarget::Nx;
        t.surface = nwindowGetDefault();
        t.width = 1280;
        t.height = 720;
        if (ps2::attach_window(t)) {
            g_deko_present = true;
            return true;
        }
        g_window = SDL_CreateWindow("cttr-nx", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, ps2::g_options.widescreen ? 1280 : 960, 720, 0);
        std::fprintf(stderr, "[window] deko3d present unavailable: back to SDL (window %s)\n", g_window ? "remade" : SDL_GetError());
        return false;
    }
#endif
    if (std::getenv("PS2_SDL_RENDERER")) return false;
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(g_window, &info)) {
#ifdef __ANDROID__
        std::fprintf(stderr, "[window] attach_gpu: SDL_GetWindowWMInfo failed: %s\n", SDL_GetError());  // probe: the surface attach's steps say why they stopped
#endif
        return false;
    }
    ps2::WindowTarget target;
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(g_window, &w, &h);
    target.width = static_cast<std::uint32_t>(w);
    target.height = static_cast<std::uint32_t>(h);
    switch (info.subsystem) {
#if defined(__APPLE__) && defined(SDL_VIDEO_DRIVER_COCOA)
    case SDL_SYSWM_COCOA:
        g_metal_view = SDL_Metal_CreateView(g_window);
        if (!g_metal_view) return false;
        target.kind = ps2::WindowTarget::Metal;
        target.surface = SDL_Metal_GetLayer(g_metal_view);
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_X11)
    case SDL_SYSWM_X11:
        target.kind = ps2::WindowTarget::X11;
        target.display = info.info.x11.display;
        target.window = static_cast<std::uint64_t>(info.info.x11.window);
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_WAYLAND)
    case SDL_SYSWM_WAYLAND:
        target.kind = ps2::WindowTarget::Wayland;
        target.display = info.info.wl.display;
        target.surface = info.info.wl.surface;
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_WINDOWS)
    case SDL_SYSWM_WINDOWS:
        target.kind = ps2::WindowTarget::Win32;
        target.display = info.info.win.hinstance;
        target.surface = info.info.win.window;
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_ANDROID)
    case SDL_SYSWM_ANDROID:
        target.kind = ps2::WindowTarget::Android;
        target.surface = info.info.android.window;  // the ANativeWindow; gpu.cpp's wgpu surface source takes it as-is
        break;
#endif
    default:
#ifdef __ANDROID__
        std::fprintf(stderr, "[window] attach_gpu: no surface target for SDL subsystem %d\n", static_cast<int>(info.subsystem));  // probe, as above
#endif
        return false;
    }
    const bool attached = ps2::attach_window(target);
#ifdef __ANDROID__
    if (!attached) std::fprintf(stderr, "[window] attach_gpu: ps2::attach_window failed (subsystem %d)\n", static_cast<int>(info.subsystem));  // probe, as above
#endif
#ifdef __APPLE__
    if (!attached) destroy_metal_view();
#endif
    return attached;
}

std::uint8_t axis(SDL_GameController *pad, SDL_GameControllerAxis a) {
    const int v = SDL_GameControllerGetAxis(pad, a);
    return static_cast<std::uint8_t>(std::clamp((v + 32768) >> 8, 0, 255));
}

void rumble(int port) {
    static double last_strong[2] = {};
    static bool last_weak[2] = {};
    static Uint32 sent[2] = {};
    SDL_GameController *pad = g_pads[port];
#ifdef __ANDROID__
    // On the touch pad the phone itself is the controller, so it does the shaking: its one motor stands in for the pad's two, the
    // large one by how hard it turns and the small one as a light buzz.
    const bool phone = !pad && port == 0 && g_keys.touch_on;
#else
    constexpr bool phone = false;
#endif
    if (!pad && !phone) return;
    const auto send = [&](double large, bool small, Uint32 ms) {
#ifdef __ANDROID__
        if (phone) {
            android_touch::phone_rumble(static_cast<int>(std::lround(std::max(large * 255.0, small ? 70.0 : 0.0))), static_cast<int>(ms));
            return;
        }
#endif
        SDL_GameControllerRumble(pad, static_cast<Uint16>(large * 65535.0), small ? 0xFFFF : 0, ms);
    };
    if (!g_rumble_on) {  // Vibration off: stop a motor that was running when it was turned off, then send nothing
        if (last_strong[port] > 0.0 || last_weak[port]) send(0.0, false, 0);
        last_strong[port] = 0.0;
        last_weak[port] = false;
        return;
    }
    const std::uint16_t motors = ps2::pad_rumble(port);
    const double strong = (motors >> 8) < 16 ? 0.0 : std::sqrt((motors >> 8) / 255.0);
    const bool weak = motors & 1u;
    const Uint32 now = SDL_GetTicks();
    if (std::fabs(strong - last_strong[port]) <= 0.08 && weak == last_weak[port] && (!(strong > 0.0 || weak) || now - sent[port] < 100)) return;
    if (g_pad_log && (strong != last_strong[port] || weak != last_weak[port]))
        std::fprintf(stderr, "[pad] frame %llu port %d rumble: large motor %u, small motor %s\n", static_cast<unsigned long long>(ps2::frames_run()), port + 1,
                     motors >> 8, weak ? "on" : "off");
    last_strong[port] = strong;
    last_weak[port] = weak;
    sent[port] = now;
    send(strong, weak, strong > 0.0 || weak ? 200 : 0);
}

const char *pad_kind(SDL_GameController *pad) {
    switch (SDL_GameControllerGetType(pad)) {
    case SDL_CONTROLLER_TYPE_XBOX360: return "Xbox 360";
    case SDL_CONTROLLER_TYPE_XBOXONE: return "Xbox One/Series";
    case SDL_CONTROLLER_TYPE_PS3: return "DualShock 3";
    case SDL_CONTROLLER_TYPE_PS4: return "DualShock 4";
    case SDL_CONTROLLER_TYPE_PS5: return "DualSense";
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO: return "Switch Pro";
    case SDL_CONTROLLER_TYPE_VIRTUAL: return "virtual";
    default: return "generic";
    }
}

const char *or_unknown(const char *name) { return name ? name : "a controller"; }

// a new controller becomes a candidate for the two guest ports; route_pads() (called every
// frame from poll()) gives the ports to the two most recently active candidates, so the first
// two in enumeration order no longer win by default
void open_pad(int device) {
    const SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(device);
    for (SDL_GameController *pad : g_pad_candidates)
        if (pad && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad)) == id) return;
    for (int i = 0; i < kPadCandidates; ++i)
        if (!g_pad_candidates[i]) {
            g_pad_candidates[i] = SDL_GameControllerOpen(device);
            if (g_pad_candidates[i]) {
                g_pad_device[i] = device;
                std::fprintf(stderr, "[pad] %s (%s) device %d is a candidate\n", or_unknown(SDL_GameControllerName(g_pad_candidates[i])), pad_kind(g_pad_candidates[i]), device);
            } else std::fprintf(stderr, "[pad] cannot open controller %d: %s\n", device, SDL_GetError());
            return;
        }
    std::fprintf(stderr, "[pad] %s is not used: no candidate slot is free\n", or_unknown(SDL_GameControllerNameForIndex(device)));
}

void close_pad(SDL_JoystickID id) {
    for (int i = 0; i < kPadCandidates; ++i) {
        SDL_GameController *pad = g_pad_candidates[i];
        if (!pad || SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad)) != id) continue;
        std::fprintf(stderr, "[pad] %s unplugged (was candidate %d)\n", or_unknown(SDL_GameControllerName(pad)), i);
        SDL_GameControllerClose(pad);
        g_pad_candidates[i] = nullptr;
        g_pad_device[i] = 0;
        g_pad_last_active[i] = 0;
        for (int port = 0; port < 2; ++port)
            if (g_pads[port] == pad) g_pads[port] = nullptr;  // route_pads() reassigns the port next frame
    }
}

// every frame, give the two guest ports to the two most recently active distinct candidates.
// Activity is any button held down or any stick/trigger past a quarter of its travel, read from
// the fresh per-frame SDL state (SDL_PollEvent above already pumped it). A held button keeps
// refreshing, so a hold keeps its port. The ranking is by the tick of the last activity, ties
// broken by candidate index, so with no activity at all the ports are candidates 0 and 1, the
// old behaviour. A change of assignment is logged.
void route_pads() {
    for (int i = 0; i < kPadCandidates; ++i) {
        SDL_GameController *pad = g_pad_candidates[i];
        if (!pad) continue;
        bool active = false;
        for (int b = 0; b < SDL_CONTROLLER_BUTTON_MAX && !active; ++b)
            if (SDL_GameControllerGetButton(pad, static_cast<SDL_GameControllerButton>(b))) active = true;
        for (int a = 0; a < SDL_CONTROLLER_AXIS_MAX && !active; ++a)
            if (std::abs(static_cast<int>(SDL_GameControllerGetAxis(pad, static_cast<SDL_GameControllerAxis>(a)))) > 8000) active = true;
        if (active) g_pad_last_active[i] = SDL_GetTicks();
    }
    int order[kPadCandidates];
    for (int i = 0; i < kPadCandidates; ++i) order[i] = i;
    std::sort(order, order + kPadCandidates, [](int a, int b) {
        if (g_pad_last_active[a] != g_pad_last_active[b]) return g_pad_last_active[a] > g_pad_last_active[b];
        return a < b;
    });
    int want[2] = {-1, -1};
    int found = 0;
    for (int k = 0; k < kPadCandidates && found < 2; ++k)
        if (g_pad_candidates[order[k]]) want[found++] = order[k];
    for (int port = 0; port < 2; ++port) {
        SDL_GameController *next = want[port] >= 0 ? g_pad_candidates[want[port]] : nullptr;
        if (g_pads[port] == next) continue;
        if (next) std::fprintf(stderr, "[pad] %s (%s) device %d now drives port %d\n", or_unknown(SDL_GameControllerName(next)), pad_kind(next), g_pad_device[want[port]], port + 1);
        else std::fprintf(stderr, "[pad] port %d has no controller now\n", port + 1);
        g_pads[port] = next;
    }
}

// --- PS2_PAD_SCRIPT: virtual controllers, to test without hardware ---
//
// PS2_PAD_SCRIPT=<file> plugs in virtual game controllers (SDL's virtual joysticks, which go through the same game controller
// code as a real pad) and plays a sequence on them, one step per line, at a video frame of the game:
//   <frame> plug <n>                          plugs in virtual controller n (0 to 3)
//   <frame> unplug <n>                        pulls it out again
//   <frame> button <n> <name> <frames>        holds a button: a b x y back guide start leftstick rightstick leftshoulder
//                                             rightshoulder dpup dpdown dpleft dpright
//   <frame> axis <n> <name> <value> <frames>  holds a stick or a trigger: leftx lefty rightx righty from -32768 to 32767 (0 is
//                                             the middle, negative is left or up), lefttrigger righttrigger from 0 to 32767
// Lines starting with # are comments. Controller input then counts while the window is in the background too, so a test
// does not depend on which window has the focus.
struct Step {
    enum Kind { kPlug, kUnplug, kButton, kAxis };
    std::uint64_t frame = 0, frames = 0;
    Kind kind = kPlug;
    int pad = 0, control = 0, value = 0;
};

struct Hold {
    std::uint64_t until = 0;
    int pad = 0, control = 0;
    bool axis = false;
};

struct VirtualPad {
    SDL_Joystick *joystick = nullptr;
    Uint16 low = 0, high = 0;
};

std::vector<Step> g_script;
std::size_t g_next_step = 0;
std::vector<Hold> g_holds;
VirtualPad g_virtual[4];

int SDLCALL virtual_rumble(void *user, Uint16 low, Uint16 high) {
    const int n = static_cast<int>(reinterpret_cast<std::intptr_t>(user));
    VirtualPad &v = g_virtual[n];
    if (low != v.low || high != v.high)
        std::fprintf(stderr, "[pad] frame %llu virtual controller %d rumbles: low %u high %u\n", static_cast<unsigned long long>(ps2::frames_run()), n, low, high);
    v.low = low;
    v.high = high;
    return 0;
}

Sint16 raw_axis(int control, int value) {
    // the game controller layer maps a trigger's whole joystick range onto 0..32767, so a trigger at rest is the joystick minimum
    if (control == SDL_CONTROLLER_AXIS_TRIGGERLEFT || control == SDL_CONTROLLER_AXIS_TRIGGERRIGHT)
        return static_cast<Sint16>(std::clamp(value * 2 - 32768, -32768, 32767));
    return static_cast<Sint16>(std::clamp(value, -32768, 32767));
}

void load_pad_script(const std::string &path) {
    std::FILE *f = ps2::os::open(path, "r");
    if (!f) {
        std::fprintf(stderr, "[pad] cannot read %s\n", path.c_str());
        return;
    }
    char line[256];
    int number = 0;
    while (std::fgets(line, sizeof line, f)) {
        ++number;
        char what[32] = {}, name[32] = {};
        unsigned long long frame = 0, frames = 0;
        int pad = 0, value = 0;
        if (line[0] == '#') continue;
        const int fields = std::sscanf(line, "%llu %31s %d %31s", &frame, what, &pad, name);
        if (fields <= 0) continue;
        Step step;
        step.frame = frame;
        step.pad = pad;
        const std::string w = what;
        bool ok = fields >= 3 && pad >= 0 && pad < 4;
        if (ok && (w == "plug" || w == "unplug")) step.kind = w == "plug" ? Step::kPlug : Step::kUnplug;
        else if (ok && w == "button" && std::sscanf(line, "%*u %*s %*d %*s %llu", &frames) == 1) {
            step.kind = Step::kButton;
            step.control = SDL_GameControllerGetButtonFromString(name);
            ok = step.control != SDL_CONTROLLER_BUTTON_INVALID;
        } else if (ok && w == "axis" && std::sscanf(line, "%*u %*s %*d %*s %d %llu", &value, &frames) == 2) {
            step.kind = Step::kAxis;
            step.control = SDL_GameControllerGetAxisFromString(name);
            step.value = value;
            ok = step.control != SDL_CONTROLLER_AXIS_INVALID;
        } else ok = false;
        if (!ok) {
            std::fprintf(stderr, "[pad] %s line %d is not a step: %s", path.c_str(), number, line);
            continue;
        }
        step.frames = frames;
        g_script.push_back(step);
    }
    std::fclose(f);
    std::stable_sort(g_script.begin(), g_script.end(), [](const Step &a, const Step &b) { return a.frame < b.frame; });
    std::fprintf(stderr, "[pad] playing %zu steps from %s on virtual controllers\n", g_script.size(), path.c_str());
}

void plug_virtual(int n, bool on) {
    VirtualPad &v = g_virtual[n];
    if (on == (v.joystick != nullptr)) return;
    if (!on) {
        const SDL_JoystickID id = SDL_JoystickInstanceID(v.joystick);
        SDL_JoystickClose(v.joystick);
        v.joystick = nullptr;
        for (int i = 0; i < SDL_NumJoysticks(); ++i)
            if (SDL_JoystickGetDeviceInstanceID(i) == id) {
                SDL_JoystickDetachVirtual(i);
                break;
            }
        return;
    }
    static const char *const kNames[4] = {"ps2run virtual controller 0", "ps2run virtual controller 1", "ps2run virtual controller 2",
                                          "ps2run virtual controller 3"};
    SDL_VirtualJoystickDesc desc;
    SDL_zero(desc);
    desc.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
    desc.type = SDL_JOYSTICK_TYPE_GAMECONTROLLER;
    desc.naxes = SDL_CONTROLLER_AXIS_MAX;
    desc.nbuttons = SDL_CONTROLLER_BUTTON_DPAD_RIGHT + 1;
    desc.name = kNames[n];
    desc.userdata = reinterpret_cast<void *>(static_cast<std::intptr_t>(n));
    desc.Rumble = virtual_rumble;
    const int device = SDL_JoystickAttachVirtualEx(&desc);
    v.joystick = device >= 0 ? SDL_JoystickOpen(device) : nullptr;
    if (!v.joystick) {
        std::fprintf(stderr, "[pad] cannot attach virtual controller %d: %s\n", n, SDL_GetError());
        return;
    }
    SDL_JoystickSetVirtualAxis(v.joystick, SDL_CONTROLLER_AXIS_TRIGGERLEFT, SDL_JOYSTICK_AXIS_MIN);
    SDL_JoystickSetVirtualAxis(v.joystick, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, SDL_JOYSTICK_AXIS_MIN);
}

// runs before SDL reads its events, which apply the values set here (and bring the plug and unplug events)
void play_pad_script() {
    static Uint32 last_ticks = SDL_GetTicks(), menu_ms = 0;
    const Uint32 ticks = SDL_GetTicks();
    if (g_menu.is_open()) {
        menu_ms += ticks - last_ticks;
        g_script_extra += menu_ms / 17;  // about one frame of the script per 1/60 s while the game waits
        menu_ms %= 17;
    }
    last_ticks = ticks;
    const std::uint64_t now = ps2::frames_run() + g_script_extra;
    for (auto h = g_holds.begin(); h != g_holds.end();) {
        if (now < h->until) {
            ++h;
            continue;
        }
        if (SDL_Joystick *j = g_virtual[h->pad].joystick) {
            if (h->axis) SDL_JoystickSetVirtualAxis(j, h->control, raw_axis(h->control, 0));
            else SDL_JoystickSetVirtualButton(j, h->control, SDL_RELEASED);
        }
        h = g_holds.erase(h);
    }
    for (; g_next_step < g_script.size() && g_script[g_next_step].frame <= now; ++g_next_step) {
        const Step &s = g_script[g_next_step];
        if (s.kind == Step::kPlug || s.kind == Step::kUnplug) {
            plug_virtual(s.pad, s.kind == Step::kPlug);
            continue;
        }
        SDL_Joystick *j = g_virtual[s.pad].joystick;
        if (!j) {
            std::fprintf(stderr, "[pad] frame %llu: virtual controller %d is not plugged in\n", static_cast<unsigned long long>(now), s.pad);
            continue;
        }
        if (s.kind == Step::kAxis) SDL_JoystickSetVirtualAxis(j, s.control, raw_axis(s.control, s.value));
        else SDL_JoystickSetVirtualButton(j, s.control, SDL_PRESSED);
        g_holds.push_back(Hold{now + s.frames, s.pad, s.control, s.kind == Step::kAxis});
    }
}

// --- the key file and the key card ---

void apply_mouse_mode() {
    // a mouse that pushes a stick needs the pointer locked in the window, else it runs into the window's edge
    const bool want = g_window && g_keys.mouse_stick != 0 && !g_menu.is_open() && (SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS);
    if ((SDL_GetRelativeMouseMode() == SDL_TRUE) != want) SDL_SetRelativeMouseMode(want ? SDL_TRUE : SDL_FALSE);
    g_mouse_sum_x = g_mouse_sum_y = 0;
    g_mouse_vx = g_mouse_vy = 0.0;
}

void remember_keys_time() {
    std::error_code error;
    const auto t = std::filesystem::last_write_time(ps2::os::path(g_keys_path), error);
    if (!error) g_keys_time = t;
}

// Reads keys.ini; writes it with the defaults when it is missing. A line that cannot be read is logged and ignored.
void load_keys() {
    std::string text;
    bool have = false;
    if (std::FILE *f = ps2::os::open(g_keys_path, "rb")) {
        char buffer[4096];
        std::size_t n;
        while ((n = std::fread(buffer, 1, sizeof buffer, f)) > 0) text.append(buffer, n);
        std::fclose(f);
        have = true;
    } else if (std::FILE *out = ps2::os::open(g_keys_path, "w")) {
        const std::string defaults = keymap::default_file_text();
        std::fwrite(defaults.data(), 1, defaults.size(), out);
        std::fclose(out);
        std::fprintf(stderr, "[keys] wrote %s with the default keys\n", g_keys_path.c_str());
    } else {
        std::fprintf(stderr, "[keys] cannot write %s: the default keys are used and cannot be changed\n", g_keys_path.c_str());
    }
    keymap::Config config = keymap::defaults();
    std::vector<std::string> problems;
    if (have) keymap::parse(text, config, problems);
    for (const std::string &p : problems) std::fprintf(stderr, "[keys] %s, %s\n", g_keys_path.c_str(), p.c_str());
    g_keys = config;
    // the button prompts follow the face-button layout (texswap.hpp): at the start this only picks the pictures the disc reads get.
    // Switch has one fixed layout (by position), whatever keys.ini says.
#ifdef __SWITCH__
    g_keys.button_layout = 1;
#endif
    ps2::texswap::set_layout(g_keys.button_layout, ps2::g_ram, ps2::kRamSize);
#ifdef __ANDROID__
    android_touch::publish_settings(g_keys.touch_on != 0, g_keys.touch_right, g_keys.touch_opacity, g_pads[0] != nullptr && g_keys.touch_on != 2, g_keys.touch_more);  // the app reads the pad's settings from here
#endif
    if (!g_look_forced && config.look >= 0) g_look = config.look;
    g_keys.look = g_look;
    apply_video_options();
    remember_keys_time();
    std::fprintf(stderr, "[keys] %s: %s%zu problem%s; mouse stick %s\n", g_keys_path.c_str(), have ? "read, " : "defaults, ", problems.size(),
                 problems.size() == 1 ? "" : "s", g_keys.mouse_stick == 0 ? "off" : g_keys.mouse_stick == 1 ? "left" : "right");
    apply_mouse_mode();
}

// when the window gets the focus back, and when the key card opens: pick up changes the player made to keys.ini
void reload_keys_if_changed() {
    if (g_keys_path.empty()) return;
    std::error_code error;
    const auto t = std::filesystem::last_write_time(ps2::os::path(g_keys_path), error);
    if (error || t != g_keys_time) load_keys();  // missing: written again with the defaults
}

#ifdef _WIN32
void edit_keys_file() {
    const std::wstring path = ps2::os::path(g_keys_path).wstring();
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
        ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + path + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}
#endif

// F1 (or the help key, H by default): the key card. A message box of the system. The buttons are the quick save and the quick load,
// for laptops where F5 and F8 need the Fn key.
//
// Windows and macOS: the box blocks the window thread while it is open (Windows keeps answering the window's messages inside the box;
// the game holds: the picture stands, the sound goes quiet, and it goes on where it was when the box closes).
//
// Everywhere else (Linux, the BSDs): the box runs on a thread of its own and the game keeps running behind it. SDL's box there is a
// separate program (zenity) or a window of the compositor, and the window thread must never wait for it: a box that is hidden by the
// compositor, opened on another workspace, or simply not noticed stopped the whole game for as long as it stood (the window thread
// answers the compositor, draws the pictures and takes the emulation's frames; GTA III froze 14 s that way on 2026-10-29,
// docs/linux.md "The window freeze"). The answer is taken in poll(), on the window thread.
#if !defined(_WIN32) && !defined(__APPLE__)
#define PS2_KEY_CARD_ON_A_THREAD 1
#endif

enum KeyCardChoice { kCardClose, kCardSave, kCardLoad, kCardEdit };

struct KeyCard {
    std::string text;
    std::atomic<int> state{0};  // 0 no box, 1 the box is open (its thread is in SDL_ShowMessageBox), 2 closed, the answer waits in poll()
    std::atomic<int> chosen{kCardClose};
    std::atomic<bool> failed{false};
    ps2::hitch::Clock::time_point opened{};
};
// never destroyed: a box that is still open when the program ends must not meet a destroyed object
KeyCard &g_card = *new KeyCard;
Uint32 g_focus_gained_ticks = 0;  // when the window last got the keyboard focus, for the log line when the card opens

void close_menu_if_open(const char *why);

// what happens after the box: the cursor back, the mouse mode again, the button that was chosen
void key_card_answer(int chosen) {
    SDL_ShowCursor(g_menu.is_open() ? SDL_ENABLE : SDL_DISABLE);
    apply_mouse_mode();
    if (chosen == kCardSave || chosen == kCardLoad) {
        close_menu_if_open("a button of the key card");  // the card was opened from the menu, which still holds the game
        g_note_wanted = true;
        ps2::quick_request(chosen == kCardSave ? ps2::QuickKey::save : ps2::QuickKey::load);
    }
#ifdef _WIN32
    else if (chosen == kCardEdit) edit_keys_file();
#endif
}

// the window thread, once per pass of poll(): the box on its thread has closed
void take_key_card_answer() {
#ifdef PS2_KEY_CARD_ON_A_THREAD
    if (g_card.state.load(std::memory_order_acquire) != 2) return;
    const double seconds = ps2::hitch::ms_since(g_card.opened) / 1000.0;
    if (!g_card.failed.load()) std::fprintf(stderr, "[keys] the key card was closed after %.1f s (the game ran on behind it)\n", seconds);
    const int chosen = g_card.chosen.load();
    g_card.state.store(0, std::memory_order_release);
    key_card_answer(chosen);
#endif
}

// why: the name of the key that opened it, for the log (how a card opens that nobody meant to open is the question this answers)
void show_key_card(const char *why) {
#ifdef PS2_KEY_CARD_ON_A_THREAD
    if (g_card.state.load(std::memory_order_acquire) != 0) return;  // one box at a time
#endif
    reload_keys_if_changed();
    g_card.text = keymap::card_text(g_keys);
    if (!g_keys_path.empty())
        g_card.text += "\nTo change keys: \"Change keys\" in the quick menu, or edit this file (the game reads it again when you come back):\n" + g_keys_path + "\n";
    if (g_notice_text == kStartNotice) {
        g_notice_text.clear();
        refresh_title();
    }
    const Uint32 since_focus = SDL_GetTicks() - g_focus_gained_ticks;
    std::fprintf(stderr, "[keys] the key card opens (%s; the window got the keyboard focus %s)\n", why,
                 g_focus_gained_ticks && since_focus < 3000 ? (std::to_string(since_focus) + " ms before").c_str() : "more than 3 s before or never");
    SDL_SetRelativeMouseMode(SDL_FALSE);  // the box needs the pointer
    SDL_ShowCursor(SDL_ENABLE);
    g_card.opened = ps2::hitch::Clock::now();
#ifdef PS2_KEY_CARD_ON_A_THREAD
    g_card.failed.store(false);
    g_card.chosen.store(kCardClose);
    g_card.state.store(1, std::memory_order_release);
    std::thread([] {
        SDL_MessageBoxButtonData buttons[] = {
            {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, kCardClose, "Close"},
            {0, kCardSave, "Quick save (F5)"},
            {0, kCardLoad, "Quick load (F8)"},
        };
        SDL_MessageBoxData box{};
        box.flags = SDL_MESSAGEBOX_INFORMATION;
        box.window = nullptr;  // the box is not tied to the game window, whose thread is not the one that waits for it
        box.title = "Keys (F1)";
        box.message = g_card.text.c_str();
        box.numbuttons = static_cast<int>(std::size(buttons));
        box.buttons = buttons;
        int chosen = kCardClose;
        if (SDL_ShowMessageBox(&box, &chosen) != 0) {
            std::fprintf(stderr, "[keys] cannot show the key card: %s\n", SDL_GetError());
            g_card.failed.store(true);
            chosen = kCardClose;
        }
        g_card.chosen.store(chosen);
        g_card.state.store(2, std::memory_order_release);
    }).detach();
#else
    SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, kCardClose, "Close"},
        {0, kCardSave, "Quick save (F5)"},
        {0, kCardLoad, "Quick load (F8)"},
#ifdef _WIN32
        {0, kCardEdit, "Edit keys.ini"},
#endif
    };
    SDL_MessageBoxData box{};
    box.flags = SDL_MESSAGEBOX_INFORMATION;
    box.window = g_window;
    box.title = "Keys (F1)";
    box.message = g_card.text.c_str();
    box.numbuttons = static_cast<int>(std::size(buttons));
    box.buttons = buttons;
    int chosen = kCardClose;
    if (SDL_ShowMessageBox(&box, &chosen) != 0) {
        std::fprintf(stderr, "[keys] cannot show the key card: %s\n", SDL_GetError());
        chosen = kCardClose;
    }
    key_card_answer(chosen);
#endif
}

// A stick pushed by keys: all the way in a direction; two keys make a diagonal that is as far from the middle as a straight push
// (not 1.4 times as far, which the game would take as a push past the stick's circle).
void push_stick(int dx, int dy, std::uint8_t &x, std::uint8_t &y) {
    const bool diagonal = dx != 0 && dy != 0;
    if (dx) x = diagonal ? static_cast<std::uint8_t>(0x80 + dx * 90) : (dx < 0 ? 0x00 : 0xFF);
    if (dy) y = diagonal ? static_cast<std::uint8_t>(0x80 + dy * 90) : (dy < 0 ? 0x00 : 0xFF);
}

// the mouse as a stick: how fast it moves, sampled every 16 ms (the window thread runs more often than the game's frames)
void mouse_stick_value(std::uint8_t &x, std::uint8_t &y) {
    const Uint32 now = SDL_GetTicks();
    const Uint32 dt = now - g_mouse_sample;
    if (dt >= 16) {
        g_mouse_vx = g_mouse_vx * 0.5 + 0.5 * g_mouse_sum_x / dt;
        g_mouse_vy = g_mouse_vy * 0.5 + 0.5 * g_mouse_sum_y / dt;
        g_mouse_sum_x = g_mouse_sum_y = 0;
        g_mouse_sample = now;
    }
    const auto level = [&](double v) {
        double d = v * 60.0 * g_keys.mouse_speed;
        // past the game's own dead zone at once, so slow mouse moves still turn the camera
        if (std::abs(d) > 2.0) d += std::copysign(g_keys.mouse_deadzone * 127.0, d);
        return static_cast<std::uint8_t>(std::clamp(128.0 + d, 0.0, 255.0));
    };
    x = level(g_keys.mouse_invert & 1 ? -g_mouse_vx : g_mouse_vx);
    y = level(g_keys.mouse_invert & 2 ? -g_mouse_vy : g_mouse_vy);
}

// the keyboard and the mouse as the first controller
void read_keyboard(std::uint16_t &pressed, std::uint8_t &lx, std::uint8_t &ly, std::uint8_t &rx, std::uint8_t &ry) {
    static const std::uint16_t kDpad[] = {kUp, kDown, kLeft, kRight};
    const Uint8 *keys = SDL_GetKeyboardState(nullptr);
    // mouse buttons only count while the window is the one in front (a click on another window is not for the game)
    const bool focus = !g_window || (SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS);
    const Uint32 mouse = focus ? SDL_GetMouseState(nullptr, nullptr) : 0;
    const Uint32 now = SDL_GetTicks();
    const auto down = [&](int input) {
        switch (input) {
        case keymap::kMouseLeft: return (mouse & SDL_BUTTON_LMASK) != 0;
        case keymap::kMouseMiddle: return (mouse & SDL_BUTTON_MMASK) != 0;
        case keymap::kMouseRight: return (mouse & SDL_BUTTON_RMASK) != 0;
        case keymap::kMouseX1: return (mouse & SDL_BUTTON_X1MASK) != 0;
        case keymap::kMouseX2: return (mouse & SDL_BUTTON_X2MASK) != 0;
        case keymap::kWheelUp: return static_cast<Sint32>(g_wheel_up_until - now) > 0;
        case keymap::kWheelDown: return static_cast<Sint32>(g_wheel_down_until - now) > 0;
        default: return input > 0 && input < SDL_NUM_SCANCODES && keys[input] != 0;
        }
    };
    const auto any = [&](int action) {
        for (int input : g_keys.inputs[action])
            if (down(input)) return true;
        return false;
    };
    for (int i = 0; i < 4; ++i)
        if (any(keymap::DpadUp + i)) pressed |= kDpad[i];
    static const struct {
        int action;
        std::uint16_t mask;
    } kButtons[] = {
        {keymap::Cross, kCross}, {keymap::Circle, kCircle}, {keymap::Square, kSquare}, {keymap::Triangle, kTriangle},
        {keymap::L1, kL1},       {keymap::R1, kR1},         {keymap::L2, kL2},         {keymap::R2, kR2},
        {keymap::L3, kL3},       {keymap::R3, kR3},         {keymap::Start, kStart},   {keymap::Select, kSelect},
    };
    for (const auto &b : kButtons)
        if (any(b.action)) pressed |= b.mask;
    if (any(keymap::Rage)) pressed |= kL3 | kR3;
    // two opposite keys together cancel each other
    const int ldx = (any(keymap::LeftRight) ? 1 : 0) - (any(keymap::LeftLeft) ? 1 : 0);
    const int ldy = (any(keymap::LeftDown) ? 1 : 0) - (any(keymap::LeftUp) ? 1 : 0);
    const int rdx = (any(keymap::RightRight) ? 1 : 0) - (any(keymap::RightLeft) ? 1 : 0);
    const int rdy = (any(keymap::RightDown) ? 1 : 0) - (any(keymap::RightUp) ? 1 : 0);
    push_stick(ldx, ldy, lx, ly);
    push_stick(rdx, rdy, rx, ry);
    if (ldx || ldy) {
        g_last_dx = ldx;
        g_last_dy = ldy;
    }
    // The roll: God of War's evade is a push of the right stick. While the roll key is held the walk keys push it too (the left
    // stick keeps its push, so Kratos faces the way he rolls); held with no walk key, it rolls the way he was last walking.
    if (any(keymap::Roll)) {
        const bool walking = ldx || ldy;
        push_stick(walking ? ldx : g_last_dx, walking ? ldy : g_last_dy, rx, ry);
    }
    if (g_keys.mouse_stick) {
        std::uint8_t mx = 0x80, my = 0x80;
        mouse_stick_value(mx, my);
        std::uint8_t &sx = g_keys.mouse_stick == 1 ? lx : rx, &sy = g_keys.mouse_stick == 1 ? ly : ry;
        if (sx == 0x80) sx = mx;
        if (sy == 0x80) sy = my;
    }
}

void poll_port(int port) {
    static bool plugged[2] = {};
    SDL_GameController *pad = g_pads[port];
    if (port > 0 && plugged[port] != (pad != nullptr)) {
        plugged[port] = pad != nullptr;
        ps2::set_pad_connected(port, plugged[port]);
    }
    std::uint16_t pressed = 0;
    std::uint8_t l2 = 0xFF, r2 = 0xFF;
    std::uint8_t lx = 0x80, ly = 0x80, rx = 0x80, ry = 0x80;
    if (port == 0) read_keyboard(pressed, lx, ly, rx, ry);
    [[maybe_unused]] const std::uint16_t from_keyboard = pressed;
    if (pad) {
        // button_layout 1 (by position): the bottom button (B) is Cross, the right one (A) Circle, the left one (Y) Square, the top one (X) Triangle
        const auto by_layout = [](std::uint16_t mask) -> std::uint16_t {
            if (g_keys.button_layout != 1) return mask;
            switch (mask) {
            case kCross: return kCircle;
            case kCircle: return kCross;
            case kSquare: return kTriangle;
            case kTriangle: return kSquare;
            default: return mask;
            }
        };
#ifdef __SWITCH__
        // One fixed layout on Switch, where a PlayStation pad has its buttons: B (bottom) is Cross, A (right) Circle, Y (left)
        // Square, X (top) Triangle. The face buttons come from HID by their real names; everything else from SDL as before.
        (void)by_layout;
        {
            const unsigned face = switch_face_buttons();
            if (face & 2u) pressed |= kCross;     // B
            if (face & 1u) pressed |= kCircle;    // A
            if (face & 8u) pressed |= kSquare;    // Y
            if (face & 4u) pressed |= kTriangle;  // X
        }
        for (const PadBinding &b : kPadButtons)
            if (b.button != SDL_CONTROLLER_BUTTON_BACK && b.mask != kCross && b.mask != kCircle && b.mask != kSquare && b.mask != kTriangle &&
                SDL_GameControllerGetButton(pad, b.button))
                pressed |= b.mask;
#else
        for (const PadBinding &b : kPadButtons)
            if (b.button != SDL_CONTROLLER_BUTTON_BACK && SDL_GameControllerGetButton(pad, b.button)) pressed |= by_layout(b.mask);
#endif
#ifdef __ANDROID__
        // Android's own way: the ten rows of the Pad page say which button works each of the PS2 pad's (keymap::kPadMapKey). They start
        // at the same places on both pads: the bottom button is Cross. button_layout is the Switch's (its bottom button is SDL's B) and
        // had Cross on the right button of every Xbox pad here.
        (void)by_layout;
        {
            static constexpr std::uint16_t kBits[keymap::kPadMapCount] = {kCross, kCircle, kSquare, kTriangle, kL1, kR1, kL2, kR2, kL3, kR3};
            static constexpr SDL_GameControllerButton kPhysical[keymap::kPadMapCount] = {
                SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_X, SDL_CONTROLLER_BUTTON_Y,
                SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, SDL_CONTROLLER_BUTTON_INVALID, SDL_CONTROLLER_BUTTON_INVALID,
                SDL_CONTROLLER_BUTTON_LEFTSTICK, SDL_CONTROLLER_BUTTON_RIGHTSTICK};
            for (const std::uint16_t bit : kBits) pressed &= static_cast<std::uint16_t>(~(port == 0 ? bit & ~from_keyboard : bit));
            for (int i = 0; i < keymap::kPadMapCount; ++i) {
                const int from = g_keys.pad_map[i];
                int push = 0;  // 0 to 255
                if (from == 6 || from == 7) {
                    const int v = SDL_GameControllerGetAxis(pad, from == 6 ? SDL_CONTROLLER_AXIS_TRIGGERLEFT : SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
                    push = v <= 2000 ? 0 : std::max(1, v * 255 / 32767);
                } else if (SDL_GameControllerGetButton(pad, kPhysical[from])) {
                    push = 255;
                }
                if (!push) continue;
                pressed |= kBits[i];
                if (kBits[i] == kL2) l2 = static_cast<std::uint8_t>(push);
                if (kBits[i] == kR2) r2 = static_cast<std::uint8_t>(push);
            }
        }
#endif
        // Select, then Start opens the quick menu, and the game must get neither. So the game gets this Select late: once it has been
        // held for 300 ms without Start, or as a short press when it is let go without Start. (Start first and then Select would
        // already have reached the game: the way is Select first.) A Select of the keyboard (Tab) is not held back.
        static Uint32 select_since[2] = {}, select_tap_until[2] = {};
        static bool select_combo[2] = {};
        const bool sel = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_BACK), st = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_START);
        const Uint32 now = SDL_GetTicks();
        bool select_to_game = false;
        if (sel) {
            if (!select_since[port]) select_since[port] = now ? now : 1;
            if (st) select_combo[port] = true;
            select_to_game = !select_combo[port] && now - select_since[port] >= 300;
        } else {
            if (select_since[port] && !select_combo[port]) select_tap_until[port] = now + 80;
            select_since[port] = 0;
            select_combo[port] = false;
        }
        if (select_to_game || static_cast<Sint32>(select_tap_until[port] - now) > 0) pressed |= kSelect;
        if (sel && st) pressed &= ~kStart;
        const auto trigger = [&](SDL_GameControllerAxis a, std::uint16_t bit, std::uint8_t &pressure) {
            const int v = SDL_GameControllerGetAxis(pad, a);
            if (v <= 2000 || (pressed & bit)) return;
            pressed |= bit;
            pressure = static_cast<std::uint8_t>(std::max(1, v * 255 / 32767));
        };
#ifdef __ANDROID__
        (void)trigger;  // (the triggers are two of the ten above)
#else
        trigger(SDL_CONTROLLER_AXIS_TRIGGERLEFT, kL2, l2);
        trigger(SDL_CONTROLLER_AXIS_TRIGGERRIGHT, kR2, r2);
#endif
        // the sticks: the dead zone (keys.ini stick_deadzone, round: the stick's distance from the middle) and the right stick turned
        // round (right_invert); the rest of the travel is spread over the whole range, so the edge is still the edge
        const auto stick = [&](SDL_GameControllerAxis ax, SDL_GameControllerAxis ay, bool right, std::uint8_t &ox, std::uint8_t &oy) {
            double x = SDL_GameControllerGetAxis(pad, ax) / 32767.0, y = SDL_GameControllerGetAxis(pad, ay) / 32767.0;
            const double dz = g_keys.stick_deadzone / 100.0, len = std::sqrt(x * x + y * y);
            if (dz > 0.0) {
                if (len <= dz) x = y = 0.0;
                else {
                    const double k = std::min(1.0, (len - dz) / (1.0 - dz)) / len;
                    x *= k;
                    y *= k;
                }
            }
            if (right && (g_keys.right_invert & 1)) x = -x;
            if (right && (g_keys.right_invert & 2)) y = -y;
            const auto byte = [](double v) { return static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(v * 127.5 + 127.5)), 0, 255)); };
            if (ox == 0x80) ox = byte(x);
            if (oy == 0x80) oy = byte(y);
        };
        stick(SDL_CONTROLLER_AXIS_LEFTX, SDL_CONTROLLER_AXIS_LEFTY, false, lx, ly);
        stick(SDL_CONTROLLER_AXIS_RIGHTX, SDL_CONTROLLER_AXIS_RIGHTY, true, rx, ry);
    }
#ifdef __ANDROID__
    if (port == 0) {
        // A controller coming or going is published like a setting, so the app can put the pad's
        // controls away while one is in use (and bring them back when it goes). The publish
        // itself notices whether anything moved, so calling it every poll costs four loads.
        android_touch::publish_settings(g_keys.touch_on != 0, g_keys.touch_right, g_keys.touch_opacity, g_pads[0] != nullptr && g_keys.touch_on != 2, g_keys.touch_more);
    }
    if (port == 0 && g_keys.touch_on) {
        // The touch pad (android/android_touch.cpp), merged into this port beside the controller, as SPM's
        // seam merges its pad into its runtime's pad path: the game cannot tell the two apart. Its buttons
        // are already this function's PS2 mask (the pad's glyphs are the PS2 buttons), so they join pressed
        // directly, and its Select reaches the game at once: the holdback above exists for the physical
        // Select + Start menu chord, and the touch pad opens the menu with its own MENU button instead.
        // The sticks take a dead zone of their own and the right-stick turning-round the controller's gets, and a
        // stick already pushed (keyboard, mouse, controller) is not overridden, as with the mouse below.
        const android_touch::State t = android_touch::snapshot();
        pressed |= static_cast<std::uint16_t>(t.buttons);
        const auto tstick = [&](float fx, float fy, bool right, std::uint8_t &ox, std::uint8_t &oy) {
            double x = fx, y = fy;
            // The touch page's own dead zone and response, not the controller's: a thumb on glass rests less exactly than one on a
            // stick with a spring, and a worn controller's drift is no reason to dull the screen.
            static constexpr double kDead[3] = {0.0, 0.08, 0.18}, kPower[3] = {1.6, 1.0, 0.65};
            const auto more = [](int id) { return touch_settings::clamped(id, g_keys.touch_more[id]); };
            const double dz = kDead[more(touch_settings::kDead)], len = std::sqrt(x * x + y * y);
            if (len <= dz) x = y = 0.0;
            else {
                const double k = std::pow(std::min(1.0, (len - dz) / (1.0 - dz)), kPower[more(touch_settings::kCurve)]) / len;
                x *= k;
                y *= k;
            }
            if (right && (g_keys.right_invert & 1)) x = -x;
            if (right && (g_keys.right_invert & 2)) y = -y;
            const auto byte = [](double v) { return static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(v * 127.5 + 127.5)), 0, 255)); };
            if (ox == 0x80) ox = byte(x);
            if (oy == 0x80) oy = byte(y);
        };
        tstick(t.lx, t.ly, false, lx, ly);
        // Tilt to steer (off unless the player picks it): the phone turned like a wheel is the left stick's left and right, while
        // nothing else pushes that stick. Its own dead zone is in the app (TiltSense.java).
        if (lx == 0x80 && ly == 0x80 && t.tilt != 0.0f)
            lx = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(t.tilt * 127.5 + 127.5)), 0, 255));
        if (g_keys.touch_right == 1) tstick(t.rx, t.ry, true, rx, ry);  // a right stick on the screen
        // Swipe: the camera turns by as much as the finger travels (host/swipe_turn.hpp says how a stick is made to do that)
        static SwipeTurn turn;
        static double seen_x = 0, seen_y = 0;
        const double by_x = t.sx - seen_x, by_y = t.sy - seen_y;
        seen_x = t.sx, seen_y = t.sy;
        if (g_keys.touch_right != 0 || g_menu.is_open() || g_block_input[0] || rx != 0x80 || ry != 0x80) turn.stop();
        else {
            static constexpr double kSpeed[4] = {0.6, 1.0, 1.6, 2.4};  // the Swipe speed row
            static constexpr double kLeast = 0.25;                     // about where the game's own dead zone ends
            if (by_x != 0 || by_y != 0)
                turn.moved((g_keys.right_invert & 1) ? -by_x : by_x, (g_keys.right_invert & 2) ? -by_y : by_y,
                           kSpeed[touch_settings::clamped(touch_settings::kSwipeSpeed, g_keys.touch_more[touch_settings::kSwipeSpeed])]);
            if (!t.swipe_held) turn.lifted();
            // Now and then, for the next tuning: how much of what the swipes asked for the game's stick was too slow to do.
            static bool was_held = false;
            static int swipes = 0;
            if (was_held && !t.swipe_held && ++swipes % 25 == 0)
                std::fprintf(stderr, "[touch] %d camera swipes so far: they asked for %.0f refreshes of a full push, %.0f of them let go (the stick's top speed)\n", swipes, turn.asked(), turn.dropped());
            was_held = t.swipe_held;
            double x = 0, y = 0;
            turn.push(ps2::frames_run(), kLeast, x, y);
            const auto byte = [](double v) { return static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(v * 127.5 + 127.5)), 0, 255)); };
            if (x != 0 || y != 0) rx = byte(x), ry = byte(y);
        }
    }
#endif
    if (g_menu.is_open()) g_block_input[port] = true;
    if (g_block_input[port]) {
        if (!pressed) g_block_input[port] = false;  // all let go: from the next pass on the game gets this port again
        pressed = 0;
        lx = ly = rx = ry = 0x80;
        l2 = r2 = 0xFF;
    } else {
        rumble(port);  // while the game waits its rumble is not sent again, so it stops after 200 ms
    }
    static std::uint64_t last[2] = {~0ull, ~0ull};
    const std::uint64_t state = pressed | (static_cast<std::uint64_t>(rx) << 16) | (static_cast<std::uint64_t>(ry) << 24) | (static_cast<std::uint64_t>(lx) << 32) |
                                (static_cast<std::uint64_t>(ly) << 40) | (static_cast<std::uint64_t>(l2) << 48) | (static_cast<std::uint64_t>(r2) << 56);
    if (state == last[port]) return;
    last[port] = state;
    if (g_pad_log) {
        static const char *const kNames[16] = {"select", "l3", "r3", "start", "up", "right", "down", "left",
                                               "l2", "r2", "l1", "r1", "triangle", "circle", "cross", "square"};
        std::string names;
        for (int i = 0; i < 16; ++i)
            if (pressed & (1u << i)) names += std::string(" ") + kNames[i];
        std::fprintf(stderr, "[pad] frame %llu port %d buttons %04X%s, left stick %u %u, right stick %u %u, l2 %u r2 %u\n",
                     static_cast<unsigned long long>(ps2::frames_run()), port + 1, pressed, names.empty() ? " none" : names.c_str(), lx, ly, rx, ry,
                     pressed & kL2 ? l2 : 0, pressed & kR2 ? r2 : 0);
    }
    ps2::set_pad_pressure(8, l2, port);
    ps2::set_pad_pressure(9, r2, port);
    ps2::set_pad_buttons(pressed, port);
    ps2::set_pad_axis(0, rx, port);
    ps2::set_pad_axis(1, ry, port);
    ps2::set_pad_axis(2, lx, port);
    ps2::set_pad_axis(3, ly, port);
}

// keys.ini with some lines changed (`change` maps the file's text to the new text, e.g. with keymap::with_look), the other lines as they are
void rewrite_keys_file(const std::function<std::string(const std::string &)> &change, const char *what) {
    if (g_keys_path.empty()) return;
    std::string text;
    if (std::FILE *f = ps2::os::open(g_keys_path, "rb")) {
        char buffer[4096];
        std::size_t n;
        while ((n = std::fread(buffer, 1, sizeof buffer, f)) > 0) text.append(buffer, n);
        std::fclose(f);
    } else {
        text = keymap::default_file_text();
    }
    text = change(text);
    if (std::FILE *out = ps2::os::open(g_keys_path, "wb")) {
        std::fwrite(text.data(), 1, text.size(), out);
        std::fclose(out);
        remember_keys_time();
    } else {
        std::fprintf(stderr, "[keys] cannot write %s: the %s is kept until the game closes\n", g_keys_path.c_str(), what);
    }
}

// F2: the next look (step -1: the one before, from the quick menu). The title says which one, and the choice goes into keys.ini (the
// other lines of the file stay as they are).
void cycle_look(int step = 1) {
    g_look = (g_look + step + keymap::kLookCount) % keymap::kLookCount;
    g_keys.look = g_look;
    apply_video_options();
    g_notice_text = std::string("Picture look (F2): ") + keymap::look_name(g_look);
    g_notice_until = SDL_GetTicks() + 4000;
    refresh_title();
    std::fprintf(stderr, "[video] picture look %d: %s\n", g_look, keymap::look_name(g_look));
    if (g_look_forced) return;
    rewrite_keys_file([](const std::string &t) { return keymap::with_look(t, g_look); }, "look");
}

// --- the quick menu ---

void toggle_fullscreen() {
    const bool full = SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN;
    SDL_SetWindowFullscreen(g_window, full ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
}

void window_pixels(int &w, int &h) {
    if (g_deko_present) {  // no SDL window: the swapchain's size
        w = 1280;
        h = 720;
        return;
    }
    w = h = 0;
    if (g_renderer) SDL_GetRendererOutputSize(g_renderer, &w, &h);
    else SDL_GetWindowSizeInPixels(g_window, &w, &h);
}

// Makes the panel (the menu, or the note after it) for the window's size and hands it to the one who draws (or takes it away).
void menu_paint(bool show_again = true) {
    if (show_again) g_menu_redraw = true;
    g_overlay_on = g_menu.is_open() || !g_note_text.empty() || g_fps_overlay;
    if (!g_overlay_on) {
#if defined(PS2_GPU) || defined(__SWITCH__)  // Switch: the deko3d native present takes the panel too
        if (g_gpu_present) ps2::gs::gpu::set_overlay(nullptr, 0, 0, 0, 0);
#endif
        return;
    }
    int w = 0, h = 0;
    window_pixels(w, h);
    if (g_menu.is_open()) {
        quickmenu::Values v;
        v.look = keymap::look_name(g_look);
        v.scale_now = g_scale_now;
        v.scale_next = g_scale_next;
#ifdef __ANDROID__
        if (ps2::gs::gpu::mode() != ps2::gs::gpu::Mode::off) {  // what the painter really runs at, and what the chip could hold
            v.scale_now = g_scale_now = static_cast<int>(ps2::gs::gpu::scale());
            v.scale_most = static_cast<int>(ps2::gs::gpu::scale_limit());
            v.scale_next = g_scale_next = std::min(g_scale_next, v.scale_most);
        }
#endif
        v.scale_locked = g_scale_locked;
        v.sharp_now = g_sharp_now;
        v.sharp_next = g_sharp_next;
        v.sharp_locked = g_sharp_locked;
        v.fullscreen = SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN;
        v.deadzone = g_keys.stick_deadzone;
        v.invert = g_keys.right_invert;
        v.button_layout = g_keys.button_layout;
#ifdef __ANDROID__
        v.touch_on = g_keys.touch_on;
        v.touch_right = g_keys.touch_right;
        v.touch_opacity = g_keys.touch_opacity;
        for (int i = 0; i < touch_settings::kCount; ++i) v.touch_more[i] = g_keys.touch_more[i];
        for (int i = 0; i < keymap::kPadMapCount; ++i) v.pad_map[i] = g_keys.pad_map[i];
        v.picture_fill = picture_fill();
        v.strong_edges_on = picture_switch("PS2_STRONG_EDGES");
        v.full_colours_on = picture_switch("PS2_FULL_COLOURS");
#endif
        // The config.txt rows (class B: they take effect at the next start). The values are the store's, read
        // through the config layer on Switch and the process environment elsewhere — the same reads the
        // consumers make, so the panel shows what a restart would actually apply.
        v.reverb_on = ps2::os::env("PS2_SPU2_REVERB") != "0";
        v.widescreen_on = ps2::os::env("PS2_WIDESCREEN") != "0";
        v.pace = ps2::os::env("PS2_PACE").empty() ? "30" : ps2::os::env("PS2_PACE");
        v.deinterlace_on = ps2::os::env("PS2_NO_DEINTERLACE") != "1";
        v.renderer_gpu = ps2::os::env("PS2_GS") != "off";  // the Renderer row's chip: the config value, what the next start applies (not the renderer in force — that is v.session below)
        v.mipmaps_on = ps2::os::env("PS2_MIPMAP") != "0";
        v.decode_on = ps2::os::env("PS2_DECODE") != "0";
        v.gpu_mhz = ps2::os::env("PS2_GPU_MHZ") == "0" ? std::string() : ps2::os::env("PS2_GPU_MHZ");
#ifdef __SWITCH__
        v.gpu_mhz_now = std::to_string(switch_clocks_gpu_now());  // READ-BACK (Step 4): the watchdog's cached rate, no clkrst session per call
        if (v.gpu_mhz_now == "0") v.gpu_mhz_now.clear();
#else
        v.gpu_mhz_now.clear();
#endif
        v.gpu_stat_on = std::atoi(ps2::os::env("PS2_GPU_STAT").c_str()) > 0;
        v.raster_skip_on = !ps2::os::env("PS2_RASTER_SKIP").empty();
        v.dec_stat_on = !ps2::os::env("PS2_DECODE_CACHE_STAT").empty();
        v.vu_interp_on = ps2::os::env("PS2_VU_INTERPRET") == "1";
        v.vu_check_on = ps2::os::env("PS2_VU_CHECK") == "1";
        // The cheats page (Step 5, class C: session-only, default OFF, no config keys). The flags come from
        // the cheat module's in-memory state; the warnings value comes from its cache-and-invalidate getter
        // over the in-memory config table — no getter in this draw path touches the disk (design §7 gate 2).
        v.cheat_warnings_on = cheat::warnings_on();
        v.cheat_coins_hold_on = cheat::is_on(cheat::Id::coins_hold);
        v.cheat_movies_on = cheat::is_on(cheat::Id::movies);
        v.cheat_armed = g_menu.cheat_armed_cmd();
        // SESSION: the renderer IN FORCE, from the backend that actually initialised — not from the
        // config value. gpu::mode() is set by gpu::init() only on its success path (gpu.cpp: every failure
        // returns first, leaving Mode::off), so a deko init fallback reads "CPU software" here, where the
        // old PS2_GS != "off" derivation overstated it as "GPU" (and a hand-set PS2_GS="both" reads mirror
        // only if init() accepted it — the deko backend refuses mirror, so it reads "CPU software" on
        // Switch). Build string "0.1.0" (the Step 3 recommendation — the tree
        // has no in-tree build identifier (no VERSION/__DATE__/commit anywhere in host/, switch/ or
        // runtime/include; git has zero commits), so this literal is the approved string, printed
        // verbatim in the SESSION line's parenthetical; the NACP "1.0.0" is a build-script stamp,
        // identical for every build, and is NOT this. The line has no EN/ES variant: the renderer names
        // and the version number need no translation, and entry_label() returns v.session unchanged in
        // both languages.
        const ps2::gs::gpu::Mode renderer_mode = ps2::gs::gpu::mode();
        const char *renderer_name = renderer_mode == ps2::gs::gpu::Mode::primary   ? "GPU"
                                    : renderer_mode == ps2::gs::gpu::Mode::mirror ? "GPU + CPU"
                                                                                  : "CPU software";
        v.session = std::string(quickmenu::tr("Renderer in force: ", "Renderizador: ")) + renderer_name + quickmenu::tr(", scale ", ", escala ") + std::to_string(g_scale_now) + "x";
        v.version = "0.1.0";
#ifdef __ANDROID__
        v.session = std::string(quickmenu::tr("Painted at ", "Pintado a ")) + std::to_string(g_scale_now) + "x" +
                    (renderer_mode == ps2::gs::gpu::Mode::primary ? "" : std::string(", ") + renderer_name);
        v.testing = ps2::os::env("PS2_MENU_TESTING") == "1";
        const std::string timer = ps2::os::env("PS2_FRAME_TIMER");
        v.speed_log_on = !timer.empty() && timer != "0";
        v.chip_draw_on = ps2::os::env("PS2_GPU_HW") == "1";
        // The rows that wait for the next start, against how this run started (the first drawing of the menu is before any change).
        const std::string waits = std::string(v.widescreen_on ? "w" : "-") + (v.renderer_gpu ? "g" : "-") + (v.decode_on ? "d" : "-") + (v.gpu_stat_on ? "s" : "-") +
                                  (v.vu_interp_on ? "i" : "-") + (v.vu_check_on ? "c" : "-") + (v.speed_log_on ? "t" : "-") + (v.chip_draw_on ? "h" : "-");
        static const std::string started = waits;
        v.restart_wanted = waits != started || g_scale_next != g_scale_now || g_sharp_next != g_sharp_now;
#endif
        if (const char *app = std::getenv("CTTR_VERSION"); app && *app) v.version = app;  // Android: the installed app's own (CttrActivity)
        v.fps_on = g_fps_overlay;
#ifdef __ANDROID__
        // Android's menu wears the Signboard look unless the player has chosen classic (Brandon,
        // Dec 29: "it needs to be the signboard one not this ancient thing"). An unset style means
        // Signboard here, first run and config reset included; the Switch keeps its own default.
        v.menu_signboard = ps2::os::env("PS2_MENU_STYLE") != "classic";
#else
        v.menu_signboard = ps2::os::env("PS2_MENU_STYLE") == "cartoon";  // "cartoon" names the Signboard look (kept for old config.txt files)
#endif
        v.rumble_on = g_rumble_on;
        v.prompts_on = ps2::os::env("PS2_TEXSWAP") != "0";
        v.audio_stretch_on = ps2::os::env("PS2_AUDIO_STRETCH") != "0";
        g_menu_status_shown = !g_menu_status.empty() && static_cast<Sint32>(SDL_GetTicks() - g_menu_status_until) < 0;
        if (g_menu_status_shown) v.status = g_menu_status;
#if defined(CTTR_UPDATER)
        cttr_update_set_spanish(quickmenu::spanish());
        v.version = cttr_update_version();
        v.update_label = cttr_update_label();
        v.update_text = cttr_update_state_text();
        if (const char *help = cttr_update_help()) v.update_help = help;
        v.update_later_on = cttr_update_later_visible();
#endif
#if defined(PS2_CONFIG_FILE)
        v.scale_locked = false;  // config.txt is the menu's own store here: the row edits it for the next start
        v.sharp_locked = false;  // (MENU-INPUT-SETTINGS.md §2.3: a class-B knob is never locked on Switch)
#endif
        if (g_menu.on_keys_page()) {
            static const char *const kLabelsEs[keymap::kChangeableCount] = {
                "Cruceta arriba", "Cruceta abajo", "Cruceta izquierda", "Cruceta derecha", "Stick izq. arriba", "Stick izq. abajo", "Stick izq. izquierda",
                "Stick izq. derecha", "Stick der. arriba", "Stick der. abajo", "Stick der. izquierda", "Stick der. derecha", "X (Cruz)", "Círculo",
                "Cuadrado", "Triángulo", "L1", "R1", "L2", "R2", "L3", "R3", "Start", "Select", "Rodar", "Furia (L3 + R3)"};
            for (int a = 0; a < keymap::kChangeableCount; ++a)
                v.key_rows.push_back({quickmenu::spanish() ? kLabelsEs[a] : keymap::action_label(a), keymap::keys_text(g_keys, a)});
            v.key_note = g_key_note;
        }
#ifdef __ANDROID__
        g_menu.set_touch_ui(true);  // the touch board (host/touchboard.inl)
#endif
        g_menu.draw(w, h, v, g_menu_picture);
    } else if (!g_note_text.empty()) {
        quickmenu::Menu::draw_note(w, h, g_note_text, g_menu_picture);
    } else {
#ifdef __ANDROID__
        quickmenu::Menu::draw_speed(w, h, g_pictures_now, g_speed_now, g_menu_picture);
#else
        quickmenu::Menu::draw_fps(w, h, g_fps_now, g_menu_picture);
#endif
    }
    const quickmenu::Picture &p = g_menu_picture;
#if defined(PS2_GPU) || defined(__SWITCH__)  // Switch: the deko3d native present takes the panel too
    if (g_gpu_present) {
        ps2::gs::gpu::set_overlay(p.rgba.data(), static_cast<std::uint32_t>(p.width), static_cast<std::uint32_t>(p.height), static_cast<std::uint32_t>(p.x),
                                  static_cast<std::uint32_t>(p.y));
        return;
    }
#endif
    if (!g_renderer) return;
    if (!g_menu_texture || g_menu_texture_w != p.width || g_menu_texture_h != p.height) {
        if (g_menu_texture) SDL_DestroyTexture(g_menu_texture);
        // ABGR8888 is a packed format: red in the low byte of the 32-bit value, as the panel is made
        g_menu_texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, p.width, p.height);
        if (g_menu_texture) SDL_SetTextureBlendMode(g_menu_texture, SDL_BLENDMODE_BLEND);
        g_menu_texture_w = p.width;
        g_menu_texture_h = p.height;
    }
    if (g_menu_texture) SDL_UpdateTexture(g_menu_texture, nullptr, p.rgba.data(), p.width * 4);
}

// the SDL renderer: the panel on top of the game's picture, in window pixels (the game's picture is drawn with a logical size)
void draw_menu_sdl() {
    if (!g_overlay_on || !g_menu_texture) return;
    int lw = 0, lh = 0;
    SDL_RenderGetLogicalSize(g_renderer, &lw, &lh);
    SDL_RenderSetLogicalSize(g_renderer, 0, 0);
    const SDL_Rect place{g_menu_picture.x, g_menu_picture.y, g_menu_picture.width, g_menu_picture.height};
    SDL_RenderCopy(g_renderer, g_menu_texture, nullptr, &place);
    if (lw && lh) SDL_RenderSetLogicalSize(g_renderer, lw, lh);
}

// the last picture once more, with the panel as it is now: the game sends no new ones while it waits
void menu_show_again() {
    g_menu_redraw = false;
#if defined(PS2_GPU) || defined(__SWITCH__)  // Switch: the deko3d native present takes the panel too
    if (g_gpu_present) {
        ps2::gs::gpu::present_again();
        return;
    }
#endif
    if (!g_renderer || !g_texture) return;
    SDL_RenderClear(g_renderer);
    SDL_RenderCopy(g_renderer, g_texture, nullptr, nullptr);
    draw_menu_sdl();
    SDL_RenderPresent(g_renderer);
}

void open_menu(const char *why) {
    if (g_menu.is_open()) return;
    reload_keys_if_changed();
    g_note_text.clear();
    g_key_note.clear();
    g_menu.open();
    g_menu.set_key_rows(keymap::kChangeableCount);
#ifdef __ANDROID__
    android_touch::set_menu_open(true);  // the app shows the pad's menu face and routes Back here while it is up
#endif
    g_menu_hold.store(true, std::memory_order_release);
    g_menu_opened_ticks = SDL_GetTicks();
    SDL_SetRelativeMouseMode(SDL_FALSE);  // the pointer can click the entries
    SDL_ShowCursor(SDL_ENABLE);
    if (g_notice_text == kStartNotice) {
        g_notice_text.clear();
        refresh_title();
    }
    std::fprintf(stderr, "[menu] the quick menu opens (%s) at frame %llu; the game waits\n", why, static_cast<unsigned long long>(ps2::frames_run()));
    menu_paint();
}

// The menu's config.txt writes (MENU-INPUT-SETTINGS.md §2.2/§2.4): a class-B row changes the config table at
// once and the file when the menu closes, batched — config_flush() rewrites only the changed keys' lines and
// leaves the rest of the hand-maintained file byte for byte. On builds without the config file the same rows
// set the process environment and nothing is flushed.
std::vector<std::string> g_menu_config_changed;


void menu_set_config(const char *key, const std::string &value) {
    ps2::os::set_env(key, value);
#if defined(PS2_CONFIG_FILE)
    if (std::find(g_menu_config_changed.begin(), g_menu_config_changed.end(), key) == g_menu_config_changed.end())
        g_menu_config_changed.emplace_back(key);
#endif
}

void menu_flush_config() {
#if defined(PS2_CONFIG_FILE)
    if (g_menu_config_changed.empty()) return;
    const std::vector<std::string> written = ps2::os::config_flush(g_menu_config_changed);
    for (const std::string &key : written)
        std::fprintf(stderr, "[menu] config.txt: %s=%s (for the next start)\n", key.c_str(), ps2::os::env(key.c_str()).c_str());
    if (written.empty()) std::fprintf(stderr, "[menu] config.txt could not be written; the menu's changes are not saved\n");
    g_menu_config_changed.clear();
#endif
}

// One of the menu's config.txt on/off rows, flipped. `mode` says how the knob reads when the feature is on:
// 0: any value but "0"; 1: only "1"; 2: any value at all (the reader tests presence); -1 and -2: the same
// tests for the knobs that name the off switch instead (PS2_NO_DEINTERLACE). Off is written
// as the empty value for presence knobs (their readers must not see the name at all), "0" for the rest.
void menu_flip_config(const char *key, int mode) {
    const std::string cur = ps2::os::env(key);
    bool on = false;
    switch (mode) {
    case 0: on = cur != "0"; break;
    case 1: on = cur == "1"; break;
    case 2: on = !cur.empty(); break;
    case -1: on = cur != "1"; break;
    case -2: on = cur.empty(); break;
    }
    std::string next;
    if (mode == 2) next = on ? "" : "1";
    else if (mode == -2) next = on ? "1" : "";
    else if (mode == -1) next = on ? "1" : "0";
    else next = on ? "0" : "1";
    menu_set_config(key, next);
}

void close_menu(const char *why) {
    if (!g_menu.is_open()) return;
    g_menu.close();
#ifdef __ANDROID__
    android_touch::set_menu_open(false);
#endif
    menu_flush_config();  // config.txt takes the menu's changes now (§2.4: batched, on close)
    g_block_input[0] = g_block_input[1] = true;
    menu_paint();  // takes the panel away (shown at once, before the game's next picture)
    SDL_ShowCursor(SDL_DISABLE);
    apply_mouse_mode();
    std::fprintf(stderr, "[menu] the quick menu closes (%s) after %.1f s; the game goes on\n", why, (SDL_GetTicks() - g_menu_opened_ticks) / 1000.0);
    g_menu_hold.store(false, std::memory_order_release);
}

void close_menu_if_open(const char *why) { close_menu(why); }

void set_notice(const std::string &text) {
    g_notice_text = text;
    g_notice_until = SDL_GetTicks() + 5000;
    refresh_title();
    g_menu_status = text;  // the window title does not exist on Switch: the open menu's footer says it too
    g_menu_status_until = SDL_GetTicks() + 4000;
}

// the lines of keys.ini for these buttons, written with the keys now in force (comments and every other line stay as they are)
void write_key_lines(const std::vector<int> &actions) {
    if (actions.empty()) return;
    rewrite_keys_file(
        [&](const std::string &text) {
            std::string out = text;
            for (int a : actions) out = keymap::with_inputs(out, a, g_keys.inputs[a]);
            return out;
        },
        "new keys");
}

// the key card's and the menu's idea of a mouse button
int mouse_input(Uint8 button) {
    switch (button) {
    case SDL_BUTTON_LEFT: return keymap::kMouseLeft;
    case SDL_BUTTON_MIDDLE: return keymap::kMouseMiddle;
    case SDL_BUTTON_RIGHT: return keymap::kMouseRight;
    case SDL_BUTTON_X1: return keymap::kMouseX1;
    case SDL_BUTTON_X2: return keymap::kMouseX2;
    default: return 0;
    }
}

// The keys page waits for a key: the next key or mouse button (wheel too) is the highlighted button's new key. Esc or a controller button
// cancels. Always true for the events that belong to input (nothing reaches the game).
bool capture_event(const SDL_Event &e) {
    int input = 0;
    switch (e.type) {
    case SDL_KEYDOWN:
        if (e.key.repeat) return true;
        if (e.key.keysym.scancode == SDL_SCANCODE_ESCAPE) {
            g_menu.stop_capture();
            g_key_note = "Nothing changed.";
            menu_paint();
            return true;
        }
        input = e.key.keysym.scancode;
        break;
    case SDL_MOUSEBUTTONDOWN: input = mouse_input(e.button.button); break;
    case SDL_MOUSEWHEEL: input = e.wheel.y > 0 ? keymap::kWheelUp : e.wheel.y < 0 ? keymap::kWheelDown : 0; break;
    case SDL_CONTROLLERBUTTONDOWN:
        g_menu.stop_capture();
        g_key_note = "Nothing changed.";
        menu_paint();
        return true;
    case SDL_KEYUP: case SDL_MOUSEBUTTONUP: case SDL_MOUSEMOTION: case SDL_CONTROLLERBUTTONUP: case SDL_CONTROLLERAXISMOTION: return true;
    default: return false;
    }
    if (input == 0) return true;
    std::vector<int> changed;
    std::string message;
    const int action = g_menu.key_row();
    if (!keymap::assign_input(g_keys, action, input, changed, message)) {
        g_key_note = message;  // (it stays waiting)
    } else {
        g_menu.stop_capture();
        g_key_note = message;
        write_key_lines(changed);
        std::fprintf(stderr, "[menu] keys: %s\n", message.c_str());
    }
    menu_paint();
    return true;
}

// what an entry does; step is -1 or 1 for left and right (Enter and a click go forward)
void apply_frame_rate();  // below, with the menu's input

#ifdef __ANDROID__
void write_pad_map() {
    rewrite_keys_file([](std::string t) {
        for (int i = 0; i < keymap::kPadMapCount; ++i) t = keymap::with_pad_map(t, i, g_keys.pad_map[i]);
        return t;
    }, "controller's buttons");
}
// PS2 button `which` on the controller's `button`; the one that had it takes the old one, so no button is ever lost or doubled.
void set_pad_button(int which, int button) {
    for (int i = 0; i < keymap::kPadMapCount; ++i)
        if (i != which && g_keys.pad_map[i] == button) g_keys.pad_map[i] = g_keys.pad_map[which];
    g_keys.pad_map[which] = button;
    write_pad_map();
}
#endif

void menu_command(quickmenu::Command c, int step) {
    using quickmenu::Command;
    switch (c) {
    case Command::none: menu_paint(); return;  // (Quit asked once: the entry shows the question)
    case Command::resume: close_menu("Resume"); return;
    case Command::save:
        close_menu("Quick save");
        g_note_wanted = true;  // the answer ("Saved") is shown over the picture
        ps2::quick_request(ps2::QuickKey::save);
        return;
    case Command::load:
        close_menu("Quick load");
        g_note_wanted = true;
        ps2::quick_request(ps2::QuickKey::load);
        return;
    case Command::look: cycle_look(step); break;
    case Command::scale:
#if defined(PS2_CONFIG_FILE)
        // On Switch the store is config.txt and the menu edits it: the row is never locked there (§2.3). This
        // run keeps its scale; the file's value is for the next start, like the keys.ini write below.
        g_scale_next = (g_scale_next - 1 + step + 4) % 4 + 1;
        menu_set_config("PS2_SCALE", std::to_string(g_scale_next));
        set_notice("Resolution " + std::to_string(g_scale_next) + "x: used when the game starts the next time");
        std::fprintf(stderr, "[menu] resolution %dx written to config.txt for the next start (this run: %dx)\n", g_scale_next, g_scale_now);
        break;
#endif
        if (g_scale_locked) {
            set_notice("The resolution is set by PS2_SCALE; remove it to choose here");
            break;
        }
        g_scale_next = (g_scale_next - 1 + step + 4) % 4 + 1;
        g_keys.scale = g_scale_next;
        rewrite_keys_file([](const std::string &t) { return keymap::with_scale(t, g_scale_next); }, "resolution");
        set_notice("Resolution " + std::to_string(g_scale_next) + "x" + (g_scale_next == g_scale_now ? "" : ": used when the game starts the next time"));
        std::fprintf(stderr, "[menu] resolution %dx for the next start (this run: %dx)\n", g_scale_next, g_scale_now);
        break;
    case Command::sharp_2d:
#if defined(PS2_CONFIG_FILE)
        g_sharp_next = (g_sharp_next + step + 3) % 3;
        menu_set_config("PS2_SHARP_2D", std::to_string(g_sharp_next));
        set_notice(std::string("Text and menus: ") + keymap::sharp_2d_word(g_sharp_next) + ", used when the game starts the next time");
        std::fprintf(stderr, "[menu] 2D art %s written to config.txt for the next start (this run: %s)\n", keymap::sharp_2d_word(g_sharp_next), keymap::sharp_2d_word(g_sharp_now));
        break;
#endif
        if (g_sharp_locked) {
            set_notice("Text and menus are set by PS2_SHARP_2D; remove it to choose here");
            break;
        }
        g_sharp_next = (g_sharp_next + step + 3) % 3;
        g_keys.sharp_2d = g_sharp_next;
        rewrite_keys_file([](const std::string &t) { return keymap::with_sharp_2d(t, g_sharp_next); }, "2D art filter");
        set_notice(std::string("Text and menus: ") + keymap::sharp_2d_word(g_sharp_next) + (g_sharp_next == g_sharp_now ? "" : ", used when the game starts the next time"));
        std::fprintf(stderr, "[menu] 2D art %s for the next start (this run: %s)\n", keymap::sharp_2d_word(g_sharp_next), keymap::sharp_2d_word(g_sharp_now));
        break;
    case Command::fullscreen: toggle_fullscreen(); break;
    case Command::deadzone:  // Class A (immediate + write-through): g_keys updates at once and the pad
        // path reads g_keys.stick_deadzone live every poll, so the running game feels the new dead zone at
        // once; keys.ini is rewritten at once, so it survives the next start.
        g_keys.stick_deadzone = std::clamp(g_keys.stick_deadzone + 5 * step, 0, 40);
        rewrite_keys_file([](const std::string &t) { return keymap::with_stick_deadzone(t, g_keys.stick_deadzone); }, "stick dead zone");
        break;
    case Command::invert:  // Class A, as deadzone above (live g_keys.right_invert + immediate keys.ini rewrite).
        g_keys.right_invert = (g_keys.right_invert + step + 4) % 4;
        rewrite_keys_file([](const std::string &t) { return keymap::with_right_invert(t, g_keys.right_invert); }, "right stick");
        break;
#ifdef __ANDROID__
    // The touch rows (class A, as deadzone: live g_keys + immediate keys.ini rewrite; the values are
    // published to the seam, whose revision the app polls).
    case Command::touch_on:
        g_keys.touch_on = (g_keys.touch_on + (step < 0 ? 2 : 1)) % 3;
        rewrite_keys_file([](const std::string &t) { return keymap::with_touch(t, g_keys.touch_on); }, "touch controls");
        android_touch::publish_settings(g_keys.touch_on != 0, g_keys.touch_right, g_keys.touch_opacity, g_pads[0] != nullptr && g_keys.touch_on != 2, g_keys.touch_more);
        break;
    case Command::touch_right:
        g_keys.touch_right = (g_keys.touch_right + (step < 0 ? 2 : 1)) % 3;
        rewrite_keys_file([](const std::string &t) { return keymap::with_touch_right(t, g_keys.touch_right); }, "touch right side");
        android_touch::publish_settings(g_keys.touch_on != 0, g_keys.touch_right, g_keys.touch_opacity, g_pads[0] != nullptr && g_keys.touch_on != 2, g_keys.touch_more);
        break;
    case Command::touch_opacity: {
        static const int kOpacitySteps[] = {25, 40, 60, 80, 100};
        int at = 0;
        for (int i = 0; i < 5; ++i)
            if (g_keys.touch_opacity >= kOpacitySteps[i]) at = i;
        at = (at + (step < 0 ? 4 : 1)) % 5;
        g_keys.touch_opacity = kOpacitySteps[at];
        rewrite_keys_file([](const std::string &t) { return keymap::with_touch_opacity(t, g_keys.touch_opacity); }, "touch pad opacity");
        android_touch::publish_settings(g_keys.touch_on != 0, g_keys.touch_right, g_keys.touch_opacity, g_pads[0] != nullptr && g_keys.touch_on != 2, g_keys.touch_more);
        break;
    }
    case Command::touch_edit:  // the app opens the pad's layout editor over the game; the menu closes behind it
        android_touch::ask(android_touch::kEditLayout);
        close_menu("the touch layout editor");
        return;
    case Command::share_logs: android_touch::ask(android_touch::kShareLogs); return;  // the app does these over the open menu
    case Command::share_recordings: android_touch::ask(android_touch::kShareRecordings); return;
    case Command::save_out:
        ps2::flush_memory_card();  // the copy is made from the file, so what the game saved last has to be in it
        android_touch::ask(android_touch::kSaveOut);
        return;
    case Command::save_in: android_touch::ask(android_touch::kSaveIn); return;
    case Command::touch_area:
        android_touch::ask(android_touch::kEditArea);
        close_menu("the stick area editor");
        return;
    case Command::touch_size: case Command::touch_swap: case Command::touch_press: case Command::touch_stick: case Command::touch_stick_size:
    case Command::touch_follow: case Command::touch_hide: case Command::touch_swipe_speed: case Command::touch_tilt:
    case Command::touch_reach: case Command::touch_dead: case Command::touch_curve: case Command::touch_shake: case Command::touch_look:
    case Command::touch_names: case Command::touch_race: case Command::touch_gas: {
        const int id = quickmenu::touch_more_id(c), steps = touch_settings::kTable[id].steps;
        g_keys.touch_more[id] = (g_keys.touch_more[id] + (step < 0 ? steps - 1 : 1)) % steps;
        rewrite_keys_file([id](const std::string &t) { return keymap::with_touch_more(t, id, g_keys.touch_more[id]); }, touch_settings::kTable[id].key);
        android_touch::publish_settings(g_keys.touch_on != 0, g_keys.touch_right, g_keys.touch_opacity, g_pads[0] != nullptr && g_keys.touch_on != 2, g_keys.touch_more);
        break;
    }
    case Command::touch_reset: {
        const keymap::Config fresh;
        g_keys.touch_on = fresh.touch_on, g_keys.touch_right = fresh.touch_right, g_keys.touch_opacity = fresh.touch_opacity;
        for (int i = 0; i < touch_settings::kCount; ++i) g_keys.touch_more[i] = fresh.touch_more[i];
        rewrite_keys_file([](std::string t) {
            t = keymap::with_touch_opacity(keymap::with_touch_right(keymap::with_touch(t, g_keys.touch_on), g_keys.touch_right), g_keys.touch_opacity);
            for (int i = 0; i < touch_settings::kCount; ++i) t = keymap::with_touch_more(t, i, g_keys.touch_more[i]);
            return t;
        }, "touch controls");
        android_touch::ask(android_touch::kResetLayout);  // the places of the buttons are the app's
        android_touch::publish_settings(g_keys.touch_on != 0, g_keys.touch_right, g_keys.touch_opacity, g_pads[0] != nullptr && g_keys.touch_on != 2, g_keys.touch_more);
        break;
    }
    case Command::pad_cross: case Command::pad_circle: case Command::pad_square: case Command::pad_triangle: case Command::pad_l1:
    case Command::pad_r1: case Command::pad_l2: case Command::pad_r2: case Command::pad_l3: case Command::pad_r3: {
        const int id = quickmenu::pad_map_id(c);
        set_pad_button(id, (g_keys.pad_map[id] + (step < 0 ? keymap::kPadMapCount - 1 : 1)) % keymap::kPadMapCount);
        break;
    }
    case Command::pad_reset:
        for (int i = 0; i < keymap::kPadMapCount; ++i) g_keys.pad_map[i] = i;
        write_pad_map();
        break;
    case Command::strong_edges: case Command::full_colours: {
        const char *const key = c == Command::strong_edges ? "PS2_STRONG_EDGES" : "PS2_FULL_COLOURS";
        menu_set_config(key, picture_switch(key) ? "0" : "1");
        apply_video_options();
        break;
    }
    case Command::picture_fill: {
        static const char *const kWords[] = {"whole", "stretch", "cut"};
        menu_set_config("PS2_PICTURE_FILL", kWords[(picture_fill() + (step < 0 ? 2 : 1)) % 3]);
        apply_picture_fill();
        break;
    }
    case Command::speed_log: menu_flip_config("PS2_FRAME_TIMER", 1); break;
    case Command::chip_draw: menu_flip_config("PS2_GPU_HW", 1); break;
    case Command::restart:
        std::fprintf(stderr, "[menu] Restart the game: the memory card is written, the game ends and the app starts it again\n");
        android_touch::ask(android_touch::kRestart);
        cheat::reset_all();
        ps2::flush_memory_card();
        close_menu("Restart the game");  // config.txt is written here, before the game can end
        ps2::halt("restart from the quick menu");
        return;
#endif
    case Command::button_layout:
        g_keys.button_layout = g_keys.button_layout == 1 ? 0 : 1;
        rewrite_keys_file([](const std::string &t) { return keymap::with_button_layout(t, g_keys.button_layout); }, "button layout");
        // the prompts the game already holds are redrawn in its memory now; the ones it reads later come off the disc already right
        ps2::texswap::set_layout(g_keys.button_layout, ps2::g_ram, ps2::kRamSize);
        set_notice(g_keys.button_layout == 1 ? quickmenu::tr("Buttons by position: B is Cross, A is Circle", "Botones por posición: B es Cruz, A es Círculo")
                                             : quickmenu::tr("Buttons by label: A is Cross, B is Circle", "Botones por letra: A es Cruz, B es Círculo"));
        break;
    // The config.txt rows (class B): the value changes in the store now and in the file when the menu
    // closes; the running game keeps this run's values, as the entries' "at the next start" says.
    case Command::reverb:  // live: the next notes take it
        menu_flip_config("PS2_SPU2_REVERB", 0);
        ps2::iop::spu2::set_reverb(ps2::os::env("PS2_SPU2_REVERB") != "0");
        break;
    case Command::widescreen: menu_flip_config("PS2_WIDESCREEN", 0); break;
    case Command::pace: {  // live: the kernel's picture hold takes the new pace at the next picture
        const std::string next = ps2::os::env("PS2_PACE") == "60" ? "30" : "60";
        menu_set_config("PS2_PACE", next);
        if (const int every = ps2::pace::parse(next)) ps2::kernel::pace_setup(every, ("quick menu: pace = " + next).c_str());
        apply_frame_rate();
        break;
    }
    case Command::deinterlace:  // live
        menu_flip_config("PS2_NO_DEINTERLACE", -1);
        ps2::gs::set_deinterlace(ps2::os::env("PS2_NO_DEINTERLACE") != "1");
        break;
    case Command::renderer: menu_set_config("PS2_GS", ps2::os::env("PS2_GS") == "off" ? "gpu" : "off"); break;
    case Command::mipmaps:  // live: every draw reads it, so the next frame shows it
        menu_flip_config("PS2_MIPMAP", 0);
        ps2::gs::set_mipmaps(ps2::os::env("PS2_MIPMAP") != "0");
        break;
    case Command::decode: menu_flip_config("PS2_DECODE", 0); break;
    case Command::gpu_clock: {
        // Stock, then the console's own GPU rates (307.2, 384, 460.8 and 768 MHz), left or right through the list; kept in
        // config.txt for the next start and applied at once (switch_entry.cpp clocks). Nothing above the official rates.
        static const char *const kRates[] = {"0", "307", "384", "460", "768"};
        constexpr int kCount = static_cast<int>(sizeof(kRates) / sizeof(kRates[0]));
        const std::string now = ps2::os::env("PS2_GPU_MHZ");
        int at = 0;
        for (int i = 0; i < kCount; ++i)
            if (now == kRates[i]) at = i;
        const std::string next = kRates[(at + (step < 0 ? -1 : 1) + kCount) % kCount];
        menu_set_config("PS2_GPU_MHZ", next);
        set_notice(next == "0" ? std::string(quickmenu::tr("GPU clock: system", "Reloj de GPU: sistema")) : std::string(quickmenu::tr("GPU clock: ", "Reloj de GPU: ")) + next + " MHz");
#ifdef __SWITCH__
        switch_clocks_request(static_cast<unsigned>(std::atoi(next.c_str())));
#endif
    } break;
    case Command::gpu_stat: menu_flip_config("PS2_GPU_STAT", 1); break;
    case Command::raster_skip:  // live
        menu_flip_config("PS2_RASTER_SKIP", 2);
        ps2::gs::set_raster_skip(!ps2::os::env("PS2_RASTER_SKIP").empty());
        break;
    case Command::dec_stat:  // live
        menu_flip_config("PS2_DECODE_CACHE_STAT", 2);
#if defined(PS2_GPU) || defined(__SWITCH__)
        ps2::gs::gpu::set_decode_stat(!ps2::os::env("PS2_DECODE_CACHE_STAT").empty());
#endif
        break;
    case Command::vu_interp: menu_flip_config("PS2_VU_INTERPRET", 1); break;
    case Command::vu_check: menu_flip_config("PS2_VU_CHECK", 1); break;
    // The cheats page (Step 5, class C: session-only, default OFF, no config keys — host/cheats.hpp).
    // No cheat case below calls menu_set_config() / menu_flip_config() except cheat_warnings, the page's
    // ONLY persisted row (design §6.5); the toggles go straight to the cheat module, which owns the flags
    // and the Patch entries. The progress rows reach here only on the second press (the first arms them).
    case Command::cheat_warnings: {
        const bool on = cheat::warnings_on();  // the displayed value (cached getter)
        menu_set_config("PS2_CHEAT_WARNINGS", on ? "0" : "1");
        cheat::invalidate_warnings();  // the cache drops, so the next draw reads the new value
        if (on) {  // just turned off: a short second warning, kept short so it fits the menu's footer (Standard) and page
                   // note (Signboard), where Switch shows it, as well as the window title
            set_notice(quickmenu::tr("Cheat warning off. Progress cheats still ask twice.",
                                     "Aviso de trucos apagado. Los trucos de progreso piden confirmar."));
            std::fprintf(stderr, "[menu] cheat warnings off: the warning stays away; the confirmations on progress cheats remain\n");
        }
        break;
    }
    case Command::cheat_coins_hold: cheat::set(cheat::Id::coins_hold, !cheat::is_on(cheat::Id::coins_hold)); break;
    case Command::cheat_movies: cheat::set(cheat::Id::movies, !cheat::is_on(cheat::Id::movies)); break;
    case Command::cheat_coins_max:
        cheat::set(cheat::Id::coins_max, true);
        set_notice(std::string(quickmenu::tr("Coins set to 9,999,999", "Monedas puestas en 9.999.999")));
        break;
    case Command::cheat_crystals:
        cheat::set(cheat::Id::crystals, true);
        set_notice(std::string(quickmenu::tr("Power Crystals set to 142", "Cristales de poder puestos en 142")));
        break;
    case Command::cheat_tracks:
        cheat::set(cheat::Id::tracks, true);
        set_notice(std::string(quickmenu::tr("All 15 tracks marked complete", "Los 15 circuitos marcados como completados")));
        break;
    case Command::cheat_arenas:
        cheat::set(cheat::Id::arenas, true);
        set_notice(std::string(quickmenu::tr("All 4 arenas marked complete", "Las 4 arenas marcadas como completadas")));
        break;
    case Command::cheat_dieoramas:
        cheat::set(cheat::Id::dieoramas, true);
        set_notice(std::string(quickmenu::tr("All 34 Die-O-Ramas collected", "Los 34 Die-O-Ramas recogidos")));
        break;
    case Command::cheat_vehicles:
        cheat::set(cheat::Id::vehicles, true);
        set_notice(std::string(quickmenu::tr("All 8 vehicles unlocked", "Los 8 vehículos desbloqueados")));
        break;
    case Command::cheat_psp:
        cheat::set(cheat::Id::psp, true);
        set_notice(std::string(quickmenu::tr("PSP content unlocked", "Contenido de PSP desbloqueado")));
        break;
    case Command::fps_overlay:  // live: the counter shows as soon as the menu closes; config.txt keeps it
        g_fps_overlay = !g_fps_overlay;
        menu_set_config("PS2_FPS_OVERLAY", g_fps_overlay ? "1" : "0");
        break;
    case Command::rumble:  // live
        g_rumble_on = !g_rumble_on;
        menu_set_config("PS2_RUMBLE", g_rumble_on ? "1" : "0");
        break;
    case Command::prompts:
        // PS2_TEXSWAP names the swap file, or "0" for none. On is written as the empty value, which means the default file
        // beside the program (disc.cpp); writing "1" would name a file called "1" and switch the prompts off.
        menu_set_config("PS2_TEXSWAP", ps2::os::env("PS2_TEXSWAP") == "0" ? "" : "0");
        break;
    case Command::audio_stretch:  // live: the sound device takes it at its next block
        menu_flip_config("PS2_AUDIO_STRETCH", 0);
        if (g_pipe) g_pipe->set_stretch(ps2::os::env("PS2_AUDIO_STRETCH") != "0");
        break;
    case Command::menu_style:  // the menu's own look: the next panel is drawn from the store, so it changes at once
#ifdef __ANDROID__
        // Flip from the effective look (above), so the first toggle on a fresh Android install,
        // where the style is unset and the look is already Signboard, lands on classic.
        menu_set_config("PS2_MENU_STYLE", ps2::os::env("PS2_MENU_STYLE") != "classic" ? "classic" : "cartoon");
#else
        menu_set_config("PS2_MENU_STYLE", ps2::os::env("PS2_MENU_STYLE") == "cartoon" ? "classic" : "cartoon");
#endif
        break;
    case Command::menu_language:
        quickmenu::set_language(quickmenu::spanish() ? "en" : "es");
        menu_set_config("PS2_MENU_LANG", quickmenu::spanish() ? "es" : "en");
        break;
    case Command::update_check:
#if defined(CTTR_UPDATER)
        cttr_update_tap();
#endif
        break;
    case Command::update_later:
#if defined(CTTR_UPDATER)
        cttr_update_later();
#endif
        break;
    case Command::session: break;  // read-only: the info page's answer to "what am I running"
    case Command::change_keys: g_key_note.clear(); break;  // (the menu has switched to its keys page)
    case Command::key_edit: g_key_note.clear(); break;     // (the highlighted line waits for a key now)
    case Command::key_defaults: {
        std::vector<int> changed;
        keymap::restore_default_inputs(g_keys, changed);
        write_key_lines(changed);
        g_key_note = changed.empty() ? "These are the default keys already." : "The default keys are back.";
        std::fprintf(stderr, "[menu] the default keys are back (%zu button%s changed)\n", changed.size(), changed.size() == 1 ? "" : "s");
        break;
    }
    case Command::keys:
        // the menu stays open behind the card (the game keeps holding); the card's own buttons close it when they save or load
        show_key_card("Keys in the quick menu");
        break;
    case Command::quit:
        std::fprintf(stderr, "[menu] Quit the game: the memory card is written, the game ends\n");
        cheat::reset_all();  // session-only cheats end with the run (design §6.4b); the flags vanish with the process in any case
        ps2::flush_memory_card();  // right away, as when the window is closed
        ps2::halt("quit from the quick menu");
        close_menu("Quit the game");  // a game that waits for the menu must go on to see the halt
        return;
    }
    menu_paint();
}

bool is_help_key(SDL_Scancode k) {
    const std::vector<int> &keys = g_keys.inputs[keymap::Help];
    return std::find(keys.begin(), keys.end(), static_cast<int>(k)) != keys.end();
}

bool is_menu_key(SDL_Scancode k) {
    const std::vector<int> &keys = g_keys.inputs[keymap::Menu];
    return k == SDL_SCANCODE_F1 || std::find(keys.begin(), keys.end(), static_cast<int>(k)) != keys.end();
}

// the pointer in window pixels (events can be in the SDL renderer's logical units; the mouse state is not)
bool menu_pointer_select() {
    int x = 0, y = 0, ww = 1, wh = 1, pw = 0, ph = 0;
    SDL_GetMouseState(&x, &y);
    SDL_GetWindowSize(g_window, &ww, &wh);
    window_pixels(pw, ph);
    return g_menu.select_at(x * pw / std::max(ww, 1), y * ph / std::max(wh, 1));
}

// The CHEATS gate (Step 5, JSRF gate pattern): first entry to the CHEATS page in a session opens the
// BEFORE YOU CHEAT modal — verbatim title/body/buttons from OVERLAY-STEP0-REPORT.md §3.1 — unless the
// CHEAT WARNINGS preference is off or the warning was already accepted this session. "GO BACK" returns
// to the page stepped from and re-arms the gate for the next attempt; "I UNDERSTAND" accepts it for
// the session. Called after every page_step that can land on CHEATS (Tab, L1, R1 below).
void maybe_cheat_gate() {
    if (!g_menu.on_cheats_page()) return;
    if (cheat::warned() || !cheat::warnings_on()) return;
    g_menu.open_modal("BEFORE YOU CHEAT",
                      "Cheats change the game's live state. Most are session-only and vanish when the game closes, but map jumps can move your story progress, and the game may offer to save it that way. Back up your save first, or use a separate save for cheat runs.",
                      "A I UNDERSTAND", "B GO BACK");
}

// The CHEATS gate's two answers, shared by the menu's events and the touch pad's menu tick: confirm
// accepts the warning for the session; cancel (and choosing GO BACK) leaves CHEATS and re-arms the gate.
void menu_gate_choose() {
    switch (g_menu.modal_choose()) {
    case quickmenu::ModalChoice::confirm:
        cheat::set_warned(true);  // accepted for this session; the gate stays away until the next game start
        menu_paint();
        break;
    case quickmenu::ModalChoice::cancel:
        g_menu.return_to_previous_page();  // GO BACK: leave CHEATS, re-armed for the next attempt
        menu_paint();
        break;
    case quickmenu::ModalChoice::none: break;
    }
}

void menu_gate_cancel() {
    g_menu.modal_cancel();
    g_menu.return_to_previous_page();  // GO BACK: leave CHEATS, re-armed for the next attempt
    menu_paint();
}

// The menu's confirm and back buttons by their Switch names: SDL on Switch reports the face buttons by position (its A is
// the bottom button, labelled B), so A (confirm) and B (back) are swapped back here. Elsewhere SDL's A and B stay as they are.
int menu_button(int b) {
#ifdef __SWITCH__
    if (b == SDL_CONTROLLER_BUTTON_A) return SDL_CONTROLLER_BUTTON_B;
    if (b == SDL_CONTROLLER_BUTTON_B) return SDL_CONTROLLER_BUTTON_A;
#endif
    return b;
}

// The frame rate row. CTTR's 60 FPS patch (asasega's, in the install's patches_run.txt: the game's frame interval at
// 0x7A9E5C forced from 2 to 1 every frame) is what makes the game run at 60; the engine's pace hold cannot undo it, since the
// game then simply has work for every refresh. So Native 30 leaves that one patch out and puts the game's own 2 back, and
// Double 60 lets it run again. PS2_PACE: "60" is Double 60; anything else, or nothing, is Native 30, as the menu shows.
void apply_frame_rate() {
    constexpr std::uint32_t kFrameInterval = 0x007A9E5Cu;
    const bool sixty = ps2::os::env("PS2_PACE") == "60";
    ps2::set_patch_skip(kFrameInterval, !sixty, 2u);
    std::fprintf(stderr, "[menu] frame rate: %s\n", sixty ? "double 60 (the 60 FPS patch runs)" : "native 30 (the 60 FPS patch is left out)");
}

// Keys, buttons and the mouse for the menu. True when the event was the menu's (while it is open every key and button is).
bool menu_event(const SDL_Event &e) {
    using quickmenu::Command;
    if (!g_menu.is_open()) {
        if (e.type == SDL_KEYDOWN && !e.key.repeat && is_menu_key(e.key.keysym.scancode)) {
            open_menu((std::string("key ") + SDL_GetScancodeName(e.key.keysym.scancode)).c_str());
            return true;
        }
        if (e.type == SDL_CONTROLLERBUTTONDOWN) {
            SDL_GameController *pad = SDL_GameControllerFromInstanceID(e.cbutton.which);
            const int b = e.cbutton.button;
            const bool both = pad && ((b == SDL_CONTROLLER_BUTTON_START && SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_BACK)) ||
                                      (b == SDL_CONTROLLER_BUTTON_BACK && SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_START)));
            if (b == SDL_CONTROLLER_BUTTON_GUIDE || both) {
                open_menu(b == SDL_CONTROLLER_BUTTON_GUIDE ? "the controller's Guide button" : "Select + Start on the controller");
                return true;
            }
        }
        return false;
    }
    const auto side = [](int step) { menu_command(g_menu.side(step), step); };
    const auto move = [](int step) {
        g_menu.move(step);
        menu_paint();
    };
    // Esc, Circle, the right mouse button: one page back on the keys page, else the menu closes
    const auto back = [](const char *why) {
        if (g_menu.back()) menu_paint();
        else close_menu(why);
    };
    if (g_menu.capturing()) return capture_event(e);
    if (g_menu.modal_open()) {
        // The gate modal owns the pad: D-pad/keys move between its two buttons, A activates the focused
        // one, B goes back. Nothing else reaches the menu while it is up — the menu's own move/page_step/
        // choose/side/select_at already refuse (the focus trap's other half), and the held-repeat tick
        // early-outs too, so a held direction cannot queue a move for when the modal closes.
        switch (e.type) {
        case SDL_KEYDOWN:
            if (e.key.repeat) return true;
            switch (e.key.keysym.scancode) {
            case SDL_SCANCODE_LEFT: case SDL_SCANCODE_A: g_menu.modal_move(-1); menu_paint(); break;
            case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_D: g_menu.modal_move(1); menu_paint(); break;
            case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE: menu_gate_choose(); break;
            case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_BACKSPACE: menu_gate_cancel(); break;
            default: break;  // every other key is swallowed: the pad belongs to the dialog
            }
            return true;
        case SDL_KEYUP: return true;
        case SDL_CONTROLLERBUTTONDOWN:
            switch (menu_button(e.cbutton.button)) {
            case SDL_CONTROLLER_BUTTON_DPAD_LEFT: g_menu.modal_move(-1); menu_paint(); break;
            case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: g_menu.modal_move(1); menu_paint(); break;
            case SDL_CONTROLLER_BUTTON_A: menu_gate_choose(); break;
            case SDL_CONTROLLER_BUTTON_B: menu_gate_cancel(); break;
            default: break;  // every other button is swallowed: the pad belongs to the dialog
            }
            return true;
        case SDL_CONTROLLERBUTTONUP: return true;
        case SDL_CONTROLLERAXISMOTION: return true;
        case SDL_MOUSEMOTION: case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: case SDL_MOUSEWHEEL: return true;
        default: break;  // anything else (window events, quit) falls through to the normal path below
        }
    }
    switch (e.type) {
    case SDL_KEYDOWN: {
        const SDL_Scancode k = e.key.keysym.scancode;
        if (!e.key.repeat && is_menu_key(k)) {
            close_menu("its key");
            return true;
        }
        switch (k) {
        case SDL_SCANCODE_UP: case SDL_SCANCODE_W: move(-1); break;
        case SDL_SCANCODE_DOWN: case SDL_SCANCODE_S: move(1); break;
        case SDL_SCANCODE_LEFT: case SDL_SCANCODE_A: side(-1); break;
        case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_D: side(1); break;
        case SDL_SCANCODE_TAB:
            if (!e.key.repeat) {
                g_menu.page_step(e.key.keysym.mod & KMOD_SHIFT ? -1 : 1);
                maybe_cheat_gate();  // first CHEATS entry per session opens BEFORE YOU CHEAT
                menu_paint();
            }
            break;
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE:
            if (!e.key.repeat) menu_command(g_menu.choose(), 1);
            break;
        case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_BACKSPACE:
            if (!e.key.repeat) back(k == SDL_SCANCODE_ESCAPE ? "Esc" : "Backspace");
            break;
        // the program's keys keep working; those that need the game running close the menu first
        case SDL_SCANCODE_F2: if (!e.key.repeat) menu_command(Command::look, 1); break;
        case SDL_SCANCODE_F5: if (!e.key.repeat) menu_command(Command::save, 1); break;
        case SDL_SCANCODE_F8: if (!e.key.repeat) menu_command(Command::load, 1); break;
        case SDL_SCANCODE_F9:
            if (!e.key.repeat) {
                close_menu("F9");
                ps2::quick_request(ps2::QuickKey::report);
            }
            break;
        case SDL_SCANCODE_F11: if (!e.key.repeat) menu_command(Command::fullscreen, 1); break;
        default:
            if (!e.key.repeat && is_help_key(k)) menu_command(Command::keys, 1);
            break;
        }
        return true;
    }
    case SDL_KEYUP: return true;
    case SDL_CONTROLLERBUTTONDOWN:
        switch (menu_button(e.cbutton.button)) {
        case SDL_CONTROLLER_BUTTON_DPAD_UP: move(-1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: move(1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: side(-1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: side(1); break;
        case SDL_CONTROLLER_BUTTON_A: menu_command(g_menu.choose(), 1); break;  // Cross (the bottom button)
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: g_menu.page_step(-1); maybe_cheat_gate(); menu_paint(); break;   // L1: the page before
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: g_menu.page_step(1); maybe_cheat_gate(); menu_paint(); break;   // R1: the page after
        case SDL_CONTROLLER_BUTTON_B: back("Circle"); break;              // Circle (the right one)
        case SDL_CONTROLLER_BUTTON_GUIDE: close_menu("the Guide button"); break;
        case SDL_CONTROLLER_BUTTON_START:
            // Minus + Plus opens the menu; the Plus of that same press (or its bounce) must not close it during the fade-in
            if (SDL_GetTicks() - g_menu_opened_ticks >= 400) close_menu("Start");
            break;
        default: break;
        }
        return true;
    case SDL_CONTROLLERBUTTONUP: return true;
    case SDL_CONTROLLERAXISMOTION:
        if (e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
            // the left stick moves the highlight once per push
            int &was = g_stick_step[g_pads[1] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[1])) == e.caxis.which ? 1 : 0];
            const int now = e.caxis.value < -20000 ? -1 : e.caxis.value > 20000 ? 1 : (std::abs(e.caxis.value) < 8000 ? 0 : was);
            if (now && now != was) move(now);
            was = now;
        }
        return true;
    case SDL_MOUSEMOTION:
        if ((e.motion.xrel || e.motion.yrel) && menu_pointer_select()) menu_paint();  // only a pointer that moved (not one that the window moved under)
        return true;
    case SDL_MOUSEBUTTONDOWN:
        if (e.button.button == SDL_BUTTON_LEFT && menu_pointer_select()) menu_command(g_menu.choose(), 1);
        else if (e.button.button == SDL_BUTTON_RIGHT) back("the right mouse button");
        return true;
    case SDL_MOUSEBUTTONUP: return true;
    case SDL_MOUSEWHEEL:
        if (e.wheel.y) move(e.wheel.y > 0 ? -1 : 1);
        return true;
    default: return false;
    }
}

void show_notice() {
    ps2::QuickNotice n;
    if (ps2::quick_notice(n)) {
        g_notice_text = n.text;
        g_notice_until = SDL_GetTicks() + (n.kind == 0 ? 5000u : 6000u);
        if (g_note_wanted && n.kind > 0) {  // the answer to a save or load that the menu asked for: shown over the picture for a moment
            g_note_wanted = false;
            if (!g_menu.is_open()) {
                g_note_text = n.text;
                g_note_until = SDL_GetTicks() + 2500;
                menu_paint(false);
            }
        }
        if (n.kind == 2 && g_pipe) g_pipe->flush();  // the sound from before the load (the tone comes on top of the game's sound, so it stays)
        if (g_beep_on && n.kind > 0) g_beep_request = n.kind;
        refresh_title();
    } else if (!g_notice_text.empty() && static_cast<Sint32>(SDL_GetTicks() - g_notice_until) >= 0) {
        g_notice_text.clear();
        refresh_title();
    }
    if (!g_note_text.empty() && static_cast<Sint32>(SDL_GetTicks() - g_note_until) >= 0) {
        g_note_text.clear();
        if (!g_menu.is_open()) menu_paint(false);
    }
}

// PS2_HITCH_LOG=<ms>: SDL_PollEvent also pumps the system's messages and looks for controllers; say when it, or the handling of
// one event, took long (docs/hitches.md).
bool timed_poll_event(SDL_Event &e) {
    window_stage("asking the system for window events (SDL_PollEvent)");
    if (!ps2::hitch::on()) return SDL_PollEvent(&e) != 0;
    const auto t0 = ps2::hitch::Clock::now();
    const bool got = SDL_PollEvent(&e) != 0;
    const double ms = ps2::hitch::ms_since(t0);
    if (ms > ps2::hitch::threshold_ms() / 3)
        std::fprintf(stderr, "[hitch] SDL_PollEvent took %.1f ms (it returned %s, event type 0x%x)%s", ms, got ? "an event" : "nothing", got ? e.type : 0u, "\n");
    return got;
}

struct EventTimer {
    Uint32 type;
    ps2::hitch::Clock::time_point t0 = ps2::hitch::on() ? ps2::hitch::Clock::now() : ps2::hitch::Clock::time_point{};
    ~EventTimer() {
        if (!ps2::hitch::on()) return;
        const double ms = ps2::hitch::ms_since(t0);
        if (ms > ps2::hitch::threshold_ms() / 3) std::fprintf(stderr, "[hitch] handling the event of type 0x%x took %.1f ms%s", type, ms, "\n");
    }
};

// Held-direction repeat for the open menu (MENU-INPUT-SETTINGS.md §1.4): SDL gives no repeat for controller
// buttons, so the menu's loop watches the pads' state here — the first repeat 275 ms after the direction is
// first seen held, then every 50 ms (JSRF's proven numbers), fed into the same move()/side() the button events
// use. The events stay the primary path; this only repeats a direction that is still held.
void menu_repeat_tick() {
    static int held_x = 0, held_y = 0;  // the direction now held (d-pad or left stick)
    static Uint32 since = 0, last = 0;  // when it was first seen held, and when the last repeat fired
    if (!g_menu.is_open() || g_menu.capturing() || g_menu.modal_open()) {
        held_x = held_y = 0;  // a held direction during the gate modal queues nothing for when it closes
        return;
    }
    int x = 0, y = 0;
    for (SDL_GameController *pad : g_pads) {
        if (!pad) continue;
        if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_LEFT)) x = -1;
        if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) x = 1;
        if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_UP)) y = -1;
        if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_DOWN)) y = 1;
        const Sint16 sx = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX);
        const Sint16 sy = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY);
        if (!x && sx < -20000) x = -1;
        if (!x && sx > 20000) x = 1;
        if (!y && sy < -20000) y = -1;
        if (!y && sy > 20000) y = 1;
        if (x || y) break;
    }
#ifdef __ANDROID__
    if (!x && !y) {  // the touch pad's held directions repeat too (its presses are touch_menu_tick's)
        const android_touch::State t = android_touch::snapshot();
        if (t.buttons & kLeft) x = -1;
        if (t.buttons & kRight) x = 1;
        if (t.buttons & kUp) y = -1;
        if (t.buttons & kDown) y = 1;
        if (!x && t.lx < -0.6f) x = -1;
        if (!x && t.lx > 0.6f) x = 1;
        if (!y && t.ly < -0.6f) y = -1;
        if (!y && t.ly > 0.6f) y = 1;
    }
#endif
    const Uint32 now = SDL_GetTicks();
    if (x != held_x || y != held_y) {
        held_x = x;
        held_y = y;
        since = last = now;
        return;
    }
    if ((!x && !y) || now - since < 275 || now - last < 50) return;
    last = now;
    if (y) {
        g_menu.move(y, true);  // a held direction stops at the first and last rows instead of going round
        menu_paint();
    }
    if (x) menu_command(g_menu.side(x), x);
}

#ifdef __ANDROID__
// Applying a dropdown pick: cycle the row's own command (the same path Left/Right take) from its
// current option to the picked one, so the row's behaviour and persistence are exactly its own.
// The current indexes are the window's own state, in options_of's order (host/quickmenu.cpp).
void menu_dropdown_apply(quickmenu::Command c, int target) {
    using quickmenu::Command;
    int cur = -1, count = 0;
    switch (c) {
    case Command::look: cur = g_look; count = keymap::kLookCount; break;
    case Command::scale: cur = g_scale_next - 1; count = 4; break;  // (the list stops at what the chip holds, so the steps never pass it)
    case Command::sharp_2d: cur = g_sharp_next; count = 3; break;
    case Command::invert: cur = g_keys.right_invert; count = 4; break;
    case Command::touch_right: cur = g_keys.touch_right; count = 3; break;
    case Command::touch_on: cur = g_keys.touch_on; count = 3; break;
    case Command::picture_fill: cur = picture_fill(); count = 3; break;
    default:
        if (const int id = quickmenu::pad_map_id(c); id >= 0) {  // straight there: stepping would trade places with every button on the way
            if (target >= 0 && target < keymap::kPadMapCount) set_pad_button(id, target);
            menu_paint();
            return;
        }
        if (const int id = quickmenu::touch_more_id(c); id >= 0) {
            cur = g_keys.touch_more[id];
            count = touch_settings::kTable[id].steps;
            break;
        }
        return;
    }
    if (cur < 0 || target < 0 || target >= count) return;
    const int steps = (target - cur + count) % count;
    for (int i = 0; i < steps; ++i) menu_command(c, 1);
    menu_paint();
}

// The touch pad's menu side, worked in poll() on the window thread (the thread that owns the menu):
// the flags android_touch holds, nothing more. The pad's MENU button toggles the menu. While it is
// open the pad stands aside, as in SPM and Encore, and every finger is the board's (Menu::touch).
// What is left below for the pad's own buttons covers a press that was on its way as the menu opened.
void touch_menu_tick() {
    static std::uint32_t prev = 0;  // the touch buttons at the last pass, for the edges
    bool touched = false;           // the board needs painting once for all the finger did since
    if (android_touch::take_menu_button()) {
        if (g_menu.is_open()) close_menu("the touch pad's menu button");
        else open_menu("the touch pad's menu button");
    }
    if (android_touch::take_menu_back() && g_menu.is_open()) {
        if (g_menu.dropdown_open()) {  // Back closes the picker first, like Circle does
            g_menu.dropdown_cancel();
            menu_paint();
        } else if (g_menu.back()) menu_paint();
        else close_menu("the app's Back button");
    }
    // The finger on the board. The menu says what it did (Menu::touch); carrying it out is this side's, by the same calls a
    // controller's buttons make. Whatever is left when the menu closes belongs to nobody.
    android_touch::Pointer finger;
    while (android_touch::take_menu_pointer(finger)) {
        if (!g_menu.is_open()) continue;
        int w = 0, h = 0;
        window_pixels(w, h);
        const quickmenu::Menu::TouchAct act =
            g_menu.touch(static_cast<quickmenu::Menu::TouchPhase>(finger.phase), finger.x * w, finger.y * h, finger.seconds);
        if (act.close) {
            close_menu("a tap on the cross or beside the board");
            continue;
        }
        if (act.answer) {
            if (act.answer > 0) menu_gate_choose();
            else menu_gate_cancel();
            continue;
        }
        if (act.paged) maybe_cheat_gate();
        if (act.pick >= 0) menu_dropdown_apply(act.command, act.pick);
        else if (act.command != quickmenu::Command::none) menu_command(act.command, act.step);
        if (act.repaint && g_menu.is_open()) touched = true;
    }
    if (touched) menu_paint();
    if (!g_menu.is_open()) {
        prev = 0;
        return;
    }
    const std::uint32_t held = android_touch::snapshot().buttons;
    const std::uint32_t edges = held & ~prev;
    prev = held;
    if (g_menu.capturing()) return;  // the keys page is not Android's (Change keys is hidden there)
    if (g_menu.modal_open()) {
        if (edges & kLeft) {
            g_menu.modal_move(-1);
            menu_paint();
        }
        if (edges & kRight) {
            g_menu.modal_move(1);
            menu_paint();
        }
        if (edges & kCross) menu_gate_choose();
        if (edges & kCircle) menu_gate_cancel();
        return;
    }
    if (g_menu.dropdown_open()) {  // the picker owns the pad while it is open
        if (edges & kUp) {
            g_menu.dropdown_move(-1);
            menu_paint();
        }
        if (edges & kDown) {
            g_menu.dropdown_move(1);
            menu_paint();
        }
        if (edges & kCross) {
            const quickmenu::Command c = g_menu.dropdown_command();
            const int picked = g_menu.dropdown_pick();
            if (picked >= 0) menu_dropdown_apply(c, picked);
            else menu_paint();
        }
        if (edges & kCircle) {
            g_menu.dropdown_cancel();
            menu_paint();
        }
        return;
    }
    if (edges & kUp) {
        g_menu.move(-1);
        menu_paint();
    }
    if (edges & kDown) {
        g_menu.move(1);
        menu_paint();
    }
    if (edges & kLeft) menu_command(g_menu.side(-1), -1);
    if (edges & kRight) menu_command(g_menu.side(1), 1);
    if (edges & kCross) {
        if (g_menu.dropdown_begin()) menu_paint();  // a list row opens its picker instead of cycling
        else menu_command(g_menu.choose(), 1);
    }
    if (edges & kCircle) {
        if (g_menu.back()) menu_paint();
        else close_menu("Circle on the touch pad");
    }
    if (edges & kL1) {
        g_menu.page_step(-1);
        maybe_cheat_gate();
        menu_paint();
    }
    if (edges & kR1) {
        g_menu.page_step(1);
        maybe_cheat_gate();
        menu_paint();
    }
    if ((edges & kStart) && SDL_GetTicks() - g_menu_opened_ticks >= 400) close_menu("Start on the touch pad");
}
#endif

void reopen_audio_device();  // defined with the rest of the sound device's life, below

void poll() {
    window_stage("window thread: starting a pass of poll()");
    if (!g_script.empty()) play_pad_script();
    ps2::quick_watchdog();
    take_key_card_answer();
    SDL_Event e;
    while (timed_poll_event(e)) {
        window_stage("handling a window event");
        const EventTimer event_timer{e.type};
        if (e.type == SDL_QUIT) {
            ps2::flush_memory_card();  // right away: a save made a moment ago must not wait for the emulation to wind down
            ps2::halt("window closed");
            close_menu("the window was closed");  // a game that waits for the menu must go on to see the halt
        }
        if (e.type == SDL_APP_WILLENTERBACKGROUND) {
            // The phone is putting the game away (the event is SDL's mobile one; a desktop window never sends it).
            // Android may kill the process while it sits in the background, with no SDL_QUIT and no clean exit to
            // flush at, so the card is written now, while the process is certainly still alive.
            g_app_away.store(true);
            ps2::flush_memory_card();
            std::fprintf(stderr, "[window] the app is going to the background: the memory card is written\n");
        }
        if (e.type == SDL_APP_DIDENTERBACKGROUND) {
            std::fprintf(stderr, "[window] the app is in the background\n");
        }
        if (e.type == SDL_APP_WILLENTERFOREGROUND) {
            std::fprintf(stderr, "[window] the app is coming back to the foreground\n");
        }
        if (e.type == SDL_APP_DIDENTERFOREGROUND) {
            g_app_away.store(false);
            std::fprintf(stderr, "[window] the app is back in the foreground\n");
            reopen_audio_device();  // SDL's own resume of the sound device has no recovery when it fails; see reopen_audio_device below
        }
        if (menu_event(e)) continue;
        if (e.type == SDL_KEYDOWN && e.key.keysym.scancode == SDL_SCANCODE_F11 && !e.key.repeat) toggle_fullscreen();
        // F1 the quick menu (menu_event), F5 quick save, F8 quick load, F9 "something is wrong here" (the game's own buttons: keys.ini,
        // host/keymap.cpp); a help key of the player's own shows the key card at once
        if (e.type == SDL_KEYDOWN && !e.key.repeat) {
            if (is_help_key(e.key.keysym.scancode))
                show_key_card((std::string("key ") + SDL_GetScancodeName(e.key.keysym.scancode) + " went down").c_str());
            if (e.key.keysym.scancode == SDL_SCANCODE_F2) cycle_look();
            if (e.key.keysym.scancode == SDL_SCANCODE_F5) ps2::quick_request(ps2::QuickKey::save);
            else if (e.key.keysym.scancode == SDL_SCANCODE_F8) ps2::quick_request(ps2::QuickKey::load);
            else if (e.key.keysym.scancode == SDL_SCANCODE_F9) ps2::quick_request(ps2::QuickKey::report);
        }
        if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED && g_gpu_present) {
            int w = 0, h = 0;
            SDL_GetWindowSizeInPixels(g_window, &w, &h);
            ps2::resize_window(static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h));
        }
        if (e.type == SDL_WINDOWEVENT && (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || e.window.event == SDL_WINDOWEVENT_EXPOSED) && g_overlay_on)
            menu_paint();  // the panel for the new size
        if (e.type == SDL_WINDOWEVENT && (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED || e.window.event == SDL_WINDOWEVENT_FOCUS_LOST)) {
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                g_focus_gained_ticks = SDL_GetTicks();
                reload_keys_if_changed();
            }
            apply_mouse_mode();
        }
        if (e.type == SDL_MOUSEMOTION && g_keys.mouse_stick) {
            g_mouse_sum_x += e.motion.xrel;
            g_mouse_sum_y += e.motion.yrel;
        }
        if (e.type == SDL_MOUSEWHEEL) {
            // a turn of the wheel is a press of about a tenth of a second, which the game sees for a few frames
            (e.wheel.y > 0 ? g_wheel_up_until : g_wheel_down_until) = SDL_GetTicks() + 100;
        }
        if (e.type == SDL_CONTROLLERDEVICEADDED) open_pad(e.cdevice.which);
        if (e.type == SDL_CONTROLLERDEVICEREMOVED) close_pad(e.cdevice.which);
        if (e.type == SDL_JOYDEVICEADDED && !SDL_IsGameController(e.jdevice.which))
            std::fprintf(stderr, "[pad] %s is not used: SDL knows no button layout for it (docs/sound-pad.md: gamecontrollerdb.txt)\n",
                         or_unknown(SDL_JoystickNameForIndex(e.jdevice.which)));
    }
    window_stage("reading the controllers");
    const auto after_events = ps2::hitch::on() ? ps2::hitch::Clock::now() : ps2::hitch::Clock::time_point{};
#ifdef __ANDROID__
    // The surface lifecycle's eyes: Android replaces the native window under a running app
    // (pause/resume, rotation), and SDL holds the current one. Reporting it every tick is a
    // pointer compare in the renderer; a changed pointer is what tells the presenter its
    // surface is gone and a new one can be made. Only in surface mode: in the SDL-renderer
    // mode there is no surface to watch.
    if (g_gpu_present) {
        SDL_SysWMinfo info;
        SDL_VERSION(&info.version);
        if (SDL_GetWindowWMInfo(g_window, &info) && info.subsystem == SDL_SYSWM_ANDROID) {
            int w = 0, h = 0;
            SDL_GetWindowSizeInPixels(g_window, &w, &h);
            ps2::note_window(info.info.android.window, static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h));
        }
    }
#endif
    route_pads();
    poll_port(0);
    poll_port(1);
    show_notice();
#ifdef __ANDROID__
    touch_menu_tick();
#endif
    menu_repeat_tick();
    if (g_menu.is_open()) {
        // motion (the opening fade, the highlight gliding, a page fading in): a new panel about every 16 ms until it settles
        static Uint32 last_anim = 0;
        if (g_menu.animating() && SDL_GetTicks() - last_anim >= 16) {
            last_anim = SDL_GetTicks();
            menu_paint();
        }
        // the footer's status line goes away when its time is up
        if (g_menu_status_shown && static_cast<Sint32>(SDL_GetTicks() - g_menu_status_until) >= 0) menu_paint();
#if defined(CTTR_UPDATER)
        static unsigned update_seen = 0;
        if (cttr_update_generation() != update_seen) {
            update_seen = cttr_update_generation();
            menu_paint();
        }
#endif
    }
#if defined(CTTR_UPDATER)
    if (cttr_update_wants_quit()) {  // the new version is installed and its start is queued: leave the way Quit does
        static bool quitting = false;
        if (!quitting) {
            quitting = true;
            if (!g_menu.is_open()) open_menu("the updater's restart");
            menu_command(quickmenu::Command::quit, 1);
        }
    }
#endif
    if (g_menu_redraw) menu_show_again();
    if (ps2::hitch::on() && ps2::hitch::ms_since(after_events) > ps2::hitch::threshold_ms() / 3)
        std::fprintf(stderr, "[hitch] reading the controllers and the notice took %.1f ms%s", ps2::hitch::ms_since(after_events), "\n");
}

void show_pixels(const std::uint32_t *rgba, std::uint32_t w, std::uint32_t h) {
    if (w != g_tex_w || h != g_tex_h) {
        if (g_texture) SDL_DestroyTexture(g_texture);
        g_texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, static_cast<int>(w), static_cast<int>(h));
        SDL_RenderSetLogicalSize(g_renderer, static_cast<int>(w), static_cast<int>(w) * (ps2::g_options.widescreen ? 9 : 3) / (ps2::g_options.widescreen ? 16 : 4));
        g_tex_w = w;
        g_tex_h = h;
    }
    // Window probe (D4 window stage, PS2_DEKO_PRESENTLOG): upload / draw / present split, sums over 300 pictures.
    static const bool wprobe = std::getenv("PS2_DEKO_PRESENTLOG") != nullptr;
    using wclock = std::chrono::steady_clock;
    const auto w0 = wprobe ? wclock::now() : wclock::time_point{};
    SDL_UpdateTexture(g_texture, nullptr, rgba, static_cast<int>(w * 4));
    const auto w1 = wprobe ? wclock::now() : wclock::time_point{};
    SDL_RenderClear(g_renderer);
    SDL_RenderCopy(g_renderer, g_texture, nullptr, nullptr);
    draw_menu_sdl();
    const auto w2 = wprobe ? wclock::now() : wclock::time_point{};
    SDL_RenderPresent(g_renderer);
    if (wprobe) {
        static std::uint64_t s_up = 0, s_draw = 0, s_pres = 0, s_pres_max = 0, s_n = 0;
        const auto w3 = wclock::now();
        const auto us = [](wclock::time_point a, wclock::time_point b) { return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(b - a).count()); };
        s_up += us(w0, w1); s_draw += us(w1, w2); s_pres += us(w2, w3); s_pres_max = std::max(s_pres_max, us(w2, w3));
        if (++s_n == 300) {
            std::fprintf(stderr, "[winprobe] 300 pictures %ux%u, ms per picture: update %.2f draw %.2f present %.2f (max %.2f)\n", w, h, s_up / 3e5, s_draw / 3e5, s_pres / 3e5, s_pres_max / 1e3);
            s_up = s_draw = s_pres = s_pres_max = s_n = 0;
        }
    }
}

void present() {
    if (g_gpu_present) {
        ps2::present_frame();
        return;
    }
    std::uint32_t w = 0, h = 0;
    if (ps2::display_frame(g_pixels, w, h)) show_pixels(g_pixels.data(), w, h);
}

double audio_seconds() { return static_cast<double>(SDL_GetPerformanceCounter()) / static_cast<double>(SDL_GetPerformanceFrequency()); }

double queued_ms() { return g_pipe ? g_pipe->queued_ms() : 0.0; }  // the game's sound waiting for the device, in milliseconds of game time

void write_audio_dumps();
void note_audio();

// PS2_NO_LIMIT=1 (docs/speed.md): a window run goes as fast as it can, with no wait for the sound device and no wait for the clock, to
// measure what the processor threads and the graphics chip can do. The sound plays out of step (it is dropped when it runs too far
// behind). Off unless set; "0" counts as off.
bool no_limit() {
    static const bool on = [] {
        const std::string value = ps2::os::env("PS2_NO_LIMIT");
        const bool set = !value.empty() && value != "0";
        if (set) std::fprintf(stderr, "[pace] PS2_NO_LIMIT is set: the game runs with no speed limit; the sound plays out of step\n");
        return set;
    }();
    return on;
}

// PS2_PACE=audio: the sound device paces the game (the game waits while more than ~80 ms of sound is waiting), as before. A device
// that takes its sound in large blocks (wireless headsets over WASAPI) then makes the frames uneven: seven of 20 ms, one of 30 ms, one
// of 3 ms, about six times a second (measured with Urban Reign and a Corsair HS80), which shows as judder in every camera pan even
// at a steady 50 fps. By default the clock paces the game instead, one frame every 1/50 or 1/60 s, and the sound only steers that
// clock: frames up to 1% longer while more sound than kSteerMs is waiting, up to 1% shorter while less. The sound stretcher still
// covers a game that runs slow.
bool audio_paced() {
    static const bool on = ps2::os::env("PS2_PACE") == "audio";
    return on;
}

constexpr double kSteerMs = 90.0;  // the sound the clock-paced game keeps waiting for the device: enough that a device taking large blocks does not dip it under the stretcher's gap guard (~45 ms with a 20 ms frame), which would stretch the sound for no reason

// Waits until the performance counter reaches `target`: sleeps while more than 2 ms are left, then spins, for a frame edge within
// a few microseconds (SDL_Delay alone wakes up to a millisecond late, which is the unevenness this is meant to remove).
void wait_until(std::uint64_t target) {
    const std::uint64_t frequency = SDL_GetPerformanceFrequency();
    for (;;) {
        const std::uint64_t now = SDL_GetPerformanceCounter();
        if (now >= target) return;
        const double left_ms = static_cast<double>(target - now) * 1000.0 / static_cast<double>(frequency);
        if (left_ms > 2.0) SDL_Delay(static_cast<Uint32>(left_ms - 1.5));
        else std::this_thread::yield();
    }
}

void pace() {
    if (no_limit()) return;
    static bool stuck = false;  // the device took no sound for a second; the clock paces the game until it takes some again
    if (g_audio && !audio_paced() && !stuck) {
        g_pipe->frame(audio_seconds());
        const double started = audio_seconds();
        const double frequency = static_cast<double>(SDL_GetPerformanceFrequency());
        const double steer = std::clamp((g_pipe->queued_ms() - kSteerMs) / kSteerMs * 0.02, -0.01, 0.01);
        const auto period = static_cast<std::uint64_t>(frequency / (ps2::g_options.pal ? 50.0 : 60.0) * (1.0 + steer));
        const std::uint64_t now = SDL_GetPerformanceCounter();
        // more than two frames behind (a load, a hold): start counting again from now rather than rushing to catch up
        if (g_last && now < g_last + 2 * period) {
            const ps2::frame_timer::Span span(ps2::frame_timer::kWaitClock);
            g_last += period;
            wait_until(g_last);
        } else {
            g_last = now;
        }
        // a device that takes far less than the game makes (or none at all) must still hold the game: the old wait, as a ceiling
        const double hold = audio_seconds();
        {
            const ps2::frame_timer::Span span(ps2::frame_timer::kWaitSound);
            while (g_pipe->queued_ms() > 3.0 * kSteerMs && audio_seconds() - hold < 1.0) SDL_Delay(1);
        }
        const double waited = audio_seconds() - started;
        g_pipe->note_wait(waited);
        note_audio();
        if (audio_seconds() - hold >= 1.0) {
            std::fprintf(stderr, "[audio] the sound device took no sound for a second (unplugged?); the clock paces the game until it does\n");
            stuck = true;
        }
        return;
    }
    if (g_audio && !(stuck && g_pipe->full())) {
        // The audio device clock paces emulation: wait while more than ~80 ms of sound is waiting. The pipe times the game between
        // the frames (how much it slows down decides how much the sound is stretched) and does not count this wait as slowness.
        g_pipe->frame(audio_seconds());
        const double started = audio_seconds();
        {
            const ps2::frame_timer::Span span(ps2::frame_timer::kWaitSound);
            while (g_pipe->full() && audio_seconds() - started < 1.0) SDL_Delay(1);  // at most a second: a stopped device must not hold the game
        }
        const double waited = audio_seconds() - started;
        g_pipe->note_wait(waited);
        note_audio();
        if (!stuck && waited >= 1.0) std::fprintf(stderr, "[audio] the sound device took no sound for a second (unplugged?); the clock paces the game until it does\n");
        stuck = waited >= 1.0;
        return;
    }
    const std::uint64_t frequency = SDL_GetPerformanceFrequency();
    const std::uint64_t period = frequency / (ps2::g_options.pal ? 50 : 60);
    const std::uint64_t now = SDL_GetPerformanceCounter();
    if (g_last && now - g_last < period) {
        const ps2::frame_timer::Span span(ps2::frame_timer::kWaitClock);
        SDL_Delay(static_cast<Uint32>((period - (now - g_last)) * 1000 / frequency));
        g_last += period;
    } else {
        g_last = now;
    }
}

double process_cpu_seconds() {
#ifdef _WIN32
    FILETIME created, exited, kernel, user;
    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    const auto ticks = [](const FILETIME &t) { return static_cast<double>((static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime); };
    return (ticks(kernel) + ticks(user)) / 1e7;
#else
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    return static_cast<double>(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) + static_cast<double>(usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) / 1e6;
#endif
}

double resident_mb() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof counters);
    return static_cast<double>(counters.WorkingSetSize) / (1024.0 * 1024.0);
#elif defined(__APPLE__)
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &count) != KERN_SUCCESS) return 0.0;
    return static_cast<double>(info.resident_size) / (1024.0 * 1024.0);
#else
    long pages = 0, resident = 0;
    if (std::FILE *f = std::fopen("/proc/self/statm", "r")) {
        if (std::fscanf(f, "%ld %ld", &pages, &resident) != 2) resident = 0;
        std::fclose(f);
    }
    return static_cast<double>(resident) * static_cast<double>(sysconf(_SC_PAGESIZE)) / (1024.0 * 1024.0);
#endif
}

void show_speed() {
    static std::uint64_t start = 0, frames = 0;
    static double cpu_start = 0.0, gpu_start = 0.0;
    const std::uint64_t now = SDL_GetPerformanceCounter();
    if (!start) {
        start = now;
        cpu_start = process_cpu_seconds();
        gpu_start = ps2::gpu_busy_ms();
    }
    ++frames;
    const double seconds = static_cast<double>(now - start) / static_cast<double>(SDL_GetPerformanceFrequency());
    if (seconds < 1.0) return;
    const double cpu = process_cpu_seconds(), gpu = ps2::gpu_busy_ms();
    char title[192];
    const double queued = queued_ms();
    char stretched[40] = "";  // "audio 62 ms" is the game's sound waiting; when it is played slower, by how much
    if (g_pipe && g_pipe->tempo() < 0.995) std::snprintf(stretched, sizeof stretched, ", stretched x%.1f", 1.0 / g_pipe->tempo());
    g_fps_now = static_cast<double>(frames) / seconds;
#ifdef __ANDROID__
    static std::uint64_t pictures_before = 0;
    const std::uint64_t pictures = ps2::kernel::pictures_made();
    g_pictures_now = static_cast<double>(pictures - pictures_before) / seconds;
    pictures_before = pictures;
    g_speed_now = static_cast<int>(std::lround(g_fps_now / (ps2::g_options.pal ? 50.0 : 60.0) * 100.0));
    // Two seconds of pictures at a raised resolution or with fast drawing: this phone can start with it, so the entry's count of failed starts ends.
    static int seconds_shown = 0;
    if (seconds_shown < 2 && ++seconds_shown == 2)
        if (const char *trying = std::getenv("PS2_SCALE_TRYING")) std::remove(trying);
#endif
    if (g_fps_overlay && !g_menu.is_open() && g_note_text.empty()) menu_paint(false);  // the counter, with its new number
    std::snprintf(title, sizeof title, "ps2-native-recomp  %.1f fps  CPU %.0f%%  GPU %.0f%%  RAM %.0f MB  audio %.0f ms%s", static_cast<double>(frames) / seconds,
                  (cpu - cpu_start) / seconds * 100.0, (gpu - gpu_start) / (seconds * 10.0), resident_mb(), queued, stretched);
    g_speed_title = title;
    refresh_title();
    start = now;
    frames = 0;
    cpu_start = cpu;
    gpu_start = gpu;
}

// PS2_PRESENT_LOG=1: once a second, how long the emulation thread waited per frame for the window thread (post_present: the
// window thread is two pictures behind) and for the sound (pace), and how the window thread's time was spent (docs/speed.md).
struct WaitLog {
    using Clock = std::chrono::steady_clock;
    bool on = std::getenv("PS2_PRESENT_LOG") != nullptr;
    Clock::time_point since = Clock::now();
    double post = 0, sound = 0, seen_working = 0, seen_idle = 0;
    std::atomic<double> working{0}, idle{0};  // written by the window thread, read by the emulation thread
    std::uint32_t frames = 0;
    static double ms(Clock::time_point from) { return std::chrono::duration<double, std::milli>(Clock::now() - from).count(); }
    void emulation_frame() {
        if (++frames < 60) return;
        const double seconds = std::chrono::duration<double>(Clock::now() - since).count();
        std::fprintf(stderr, "[waits] %.1f frames/s; emulation thread per frame: waiting for the window thread %.2f ms, for the sound %.2f ms; window thread per second: rendering %.0f ms, no work %.0f ms\n",
                     frames / seconds, post / frames, sound / frames, (working.load() - seen_working) / seconds, (idle.load() - seen_idle) / seconds);
        since = Clock::now();
        post = sound = 0;
        seen_working = working.load();
        seen_idle = idle.load();
        frames = 0;
    }
};
WaitLog g_waits;

// PS2_FRAME_SPLIT=1: every 60 frames, one line splitting the frame's time into WORKING and WAITING, the question the
// overclock test left open (a big overclock of CPU, GPU and memory together showed no clear gain, which says the time
// is not all work). Working is the emulation thread's frame body plus the window thread's drawing, less the swap-chain
// acquire inside that drawing (an acquire is a wait for the screen, however busy the thread looks while it blocks).
// Waiting is the hand-over to the window thread (post_present), the pace (the clock's wait, the sound's steering and
// blocking, and the menu hold, which all live in pace()/hold_for_menu()), the window thread's idle wait for work, and
// the acquire. What the split cannot do is look INSIDE the emulation body: a wait for the VU thread or for room in the
// drawing queue in the middle of a frame counts as emulation working time here, because the thread is inside the frame
// while it waits. The window thread's own remainder (event polling, the loop itself) is printed as unaccounted so the
// two threads' accounts can be checked against the wall clock. Off unless set; "0" counts as off. On Android the
// variable is forwarded from config.txt by android/android_entry.cpp, like PS2_PRESENT_LOG.
struct FrameSplit {
    using Clock = std::chrono::steady_clock;
    bool on = [] {
        const char *value = std::getenv("PS2_FRAME_SPLIT");
        return value && *value && std::string(value) != "0";
    }();
    // The emulation thread's account, written and read on that thread alone.
    Clock::time_point since = Clock::now(), last_end{};
    bool have_last = false;
    double body = 0, post = 0, pace = 0;
    std::uint32_t frames = 0;
    // The window thread's spans, written there and read here at the summary (the WaitLog pattern).
    std::atomic<double> win_working{0}, win_idle{0};
    double seen_working = 0, seen_idle = 0;
    ps2::hitch::PictureTotals seen_totals{};
    static double ms(Clock::time_point from, Clock::time_point to) { return std::chrono::duration<double, std::milli>(to - from).count(); }
    // One vblank of the emulation thread: `entered` is when this vblank began, post_ms the post_present inside it,
    // pace_ms the pace and menu hold after it. The body of the frame is what passed between the last vblank's end
    // and this one's start.
    void emulation_frame(double post_ms, double pace_ms, Clock::time_point entered) {
        const auto done = Clock::now();
        if (have_last) {
            body += ms(last_end, entered);
            post += post_ms;
            pace += pace_ms;
            ++frames;
        }
        last_end = done;
        have_last = true;
        if (frames < 60) return;
        const double seconds = std::chrono::duration<double>(done - since).count();
        const double f = frames;
        const ps2::hitch::PictureTotals totals = ps2::hitch::picture_totals();
        const double acquire = (totals.acquire - seen_totals.acquire) / f;
        const std::uint64_t pictures = totals.pictures - seen_totals.pictures;
        const double drawing = (win_working.load() - seen_working) / f, idle = (win_idle.load() - seen_idle) / f;
        const double working = body / f + drawing - acquire, waiting = post / f + pace / f + idle + acquire;
        const double unaccounted = seconds * 1000.0 / f - drawing - idle;
        std::fprintf(stderr,
                     "[split] %.1f frames/s; per frame: working %.2f ms (emulation %.2f, window drawing %.2f), waiting %.2f ms (hand-over %.2f, pace/sound/menu %.2f, window idle %.2f, screen picture %.2f over %llu pictures); window unaccounted %.2f ms\n",
                     f / seconds, working, body / f, drawing, waiting, post / f, pace / f, idle, pictures ? (totals.acquire - seen_totals.acquire) / static_cast<double>(pictures) : 0.0,
                     static_cast<unsigned long long>(pictures), unaccounted);
        since = done;
        body = post = pace = 0;
        seen_working = win_working.load();
        seen_idle = win_idle.load();
        seen_totals = totals;
        frames = 0;
    }
};
FrameSplit g_split;

// PS2_FRAME_LOG=<file>: one line per emulated frame, to find what happens when a scene suddenly gets slow (docs/speed.md, the arena).
// Columns: frame number, milliseconds since the previous frame, CPU milliseconds all the threads used meanwhile, milliseconds the emulation
// thread waited for the window thread and for the sound, shapes drawn, vector programs run by the slow interpreter, sound queued (ms).
struct FrameLog {
    std::FILE *file = nullptr;
    std::uint64_t last_counter = 0, last_prims = 0, last_interpreted = 0;
    double last_cpu = 0;
    FrameLog() {
        const std::string path = ps2::os::env("PS2_FRAME_LOG");
        if (!path.empty()) {
            file = ps2::os::open(path, "w");
            if (file) std::fprintf(file, "frame wall_ms cpu_ms wait_window_ms wait_sound_ms shapes interpreted audio_ms\n");
        }
    }
    void frame(double wait_window_ms, double wait_sound_ms, double queued_ms) {
        const std::uint64_t now = SDL_GetPerformanceCounter();
        const double cpu = process_cpu_seconds();
        const std::uint64_t prims = ps2::primitives_drawn(), interpreted = ps2::vu1_interpreted_calls();
        if (last_counter)
            std::fprintf(file, "%llu %.2f %.2f %.2f %.2f %llu %llu %.0f\n", static_cast<unsigned long long>(ps2::frames_run()),
                         static_cast<double>(now - last_counter) * 1000.0 / static_cast<double>(SDL_GetPerformanceFrequency()), (cpu - last_cpu) * 1000.0,
                         wait_window_ms, wait_sound_ms, static_cast<unsigned long long>(prims - last_prims), static_cast<unsigned long long>(interpreted - last_interpreted), queued_ms);
        last_counter = now;
        last_cpu = cpu;
        last_prims = prims;
        last_interpreted = interpreted;
        if (ps2::frames_run() % 60 == 0) std::fflush(file);
    }
};
FrameLog g_frame_log;

void on_vblank() {
    show_speed();
    poll();
    present();
    pace();
    if (g_frame_log.file) g_frame_log.frame(0.0, 0.0, queued_ms());
    if (g_menu.is_open()) {  // the quick menu: this thread is the window's too, so it answers the window while the game waits
        const double since = audio_seconds();
        while (g_menu.is_open()) {
            poll();
            SDL_Delay(10);
        }
        if (g_pipe) g_pipe->note_wait(audio_seconds() - since);  // the wait is no slowness of the game: no stretched sound after it
        g_last = 0;
    }
}

// The quick menu with threads: the emulation thread waits here, at the end of its frame, until the menu closes.
void hold_for_menu() {
    if (!g_menu_hold.load(std::memory_order_acquire)) return;
    const double since = audio_seconds();
    const ps2::frame_timer::Span span(ps2::frame_timer::kWaitMenu);
    while (g_menu_hold.load(std::memory_order_acquire)) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    if (g_pipe) g_pipe->note_wait(audio_seconds() - since);  // the wait is no slowness of the game: no stretched sound after it
    g_last = 0;
}

// PS2_AUDIO_DUMP=<file.wav>: the sound exactly as the stretcher hands it to the sound device (no silence where it ran short),
// PS2_AUDIO_HEARD=<file.wav>: what the speaker got, silence included. 48000 Hz 16-bit stereo. The header is brought up to date
// about once a second, so a run that is killed keeps a file that plays up to there.
class WavOut {
public:
    ~WavOut() { close(); }
    bool open(const std::string &path) {
        file_ = ps2::os::open(path, "wb");
        if (!file_) std::fprintf(stderr, "[audio] cannot write %s\n", path.c_str());
        path_ = path;
        if (file_) header();
        return file_ != nullptr;
    }
    void write(const std::int16_t *samples, std::size_t frames) {
        if (!file_ || frames_ + frames > (0xFFFFFFFFull - 36) / 4) return;
        std::fwrite(samples, 4, frames, file_);
        frames_ += frames;
        if (frames_ - synced_ >= 48000) header();
    }
    void close() {
        if (!file_) return;
        header();
        std::fclose(file_);
        file_ = nullptr;
        std::fprintf(stderr, "[audio] wrote %llu samples (%.2f s) to %s\n", static_cast<unsigned long long>(frames_), static_cast<double>(frames_) / 48000.0, path_.c_str());
    }

private:
    void header() {
        const std::uint32_t bytes = static_cast<std::uint32_t>(frames_ * 4);
        const std::uint32_t words[] = {0x46464952u, 36 + bytes, 0x45564157u, 0x20746D66u, 16, 0x00020001u, 48000, 48000 * 4, 0x00100004u, 0x61746164u, bytes};
        std::fseek(file_, 0, SEEK_SET);
        std::fwrite(words, 4, sizeof words / 4, file_);
        std::fseek(file_, 0, SEEK_END);
        std::fflush(file_);
        synced_ = frames_;
    }
    std::FILE *file_ = nullptr;
    std::string path_;
    std::uint64_t frames_ = 0, synced_ = 0;
};

WavOut g_dump, g_heard;

// PS2_AUDIO_PUSHLOG=<file>: when the sound chip pushed its sound and when each video frame ended (time in seconds, kind and size, waiting
// ms, frame), written at the end. tests/stretch_test.cpp replay <file> runs the sound pipe on the real timing (docs/sound.md).
struct PushLog {
    struct Row {
        double time;
        int kind, frames;
        float waiting;
        unsigned frame;
    };
    std::vector<Row> rows;
    std::string path = ps2::os::env("PS2_AUDIO_PUSHLOG");
    void add(int kind, int frames, double now) {
        if (!path.empty()) rows.push_back({now, kind, frames, static_cast<float>(queued_ms()), static_cast<unsigned>(ps2::frames_run())});
    }
    void write() {
        if (path.empty()) return;
        if (std::FILE *f = ps2::os::open(path, "w")) {
            for (const Row &r : rows) std::fprintf(f, "%.6f %d %.1f %u\n", r.time, r.kind * 100000 + r.frames, static_cast<double>(r.waiting), r.frame);
            std::fclose(f);
        }
        path.clear();
    }
};
PushLog g_pushlog;

struct Tone {
    int hz, ms;
};
constexpr Tone kBeepSaved[] = {{1047, 90}};
constexpr Tone kBeepLoaded[] = {{784, 80}, {0, 40}, {1047, 80}};
constexpr Tone kBeepReport[] = {{1047, 70}, {0, 40}, {784, 70}, {0, 40}, {523, 110}};
constexpr Tone kBeepTrouble[] = {{196, 300}};
bool g_beep_running = false;

// Adds the tone that was asked for to the game's sound (48000 Hz stereo), in place. Runs on the sound device's thread.
void mix_beep(std::int16_t *samples, std::size_t frames) {
    static const Tone *seq = nullptr;
    static std::size_t count = 0, index = 0;
    static int left = 0, total = 0;
    static double phase = 0.0;
    if (const int kind = g_beep_request.exchange(0)) {
        seq = kind == 1 ? kBeepSaved : kind == 2 ? kBeepLoaded : kind == 3 ? kBeepReport : kBeepTrouble;
        count = kind == 1 ? std::size(kBeepSaved) : kind == 2 ? std::size(kBeepLoaded) : kind == 3 ? std::size(kBeepReport) : std::size(kBeepTrouble);
        index = 0;
        total = left = seq[0].ms * 48;
        phase = 0.0;
    }
    g_beep_running = seq != nullptr;
    for (std::size_t i = 0; seq && i < frames; ++i) {
        while (left == 0) {
            if (++index >= count) {
                seq = nullptr;
                g_beep_running = false;
                return;
            }
            total = left = seq[index].ms * 48;
            phase = 0.0;
        }
        const int position = total - left--;
        if (!seq[index].hz) continue;
        const double ramp = std::min({1.0, position / 240.0, left / 240.0});  // 5 ms in and out, so the tone does not click
        const int v = static_cast<int>(std::sin(phase) * ramp * 3500.0);
        phase += 2.0 * 3.14159265358979 * seq[index].hz / 48000.0;
        for (int ch = 0; ch < 2; ++ch) samples[i * 2 + ch] = static_cast<std::int16_t>(std::clamp(samples[i * 2 + ch] + v, -32768, 32767));
    }
}

// The sound chip's batches of 32 frames arrive here on the emulation thread.
void queue_audio(const std::int16_t *samples, std::size_t frames) {
    const double now = audio_seconds();
    g_pushlog.add(0, static_cast<int>(frames), now);
    g_pipe->push(samples, frames, now);
}

// The sound device asks for its next block (its own thread): the pipe hands over the game's sound, stretched when the game is slow,
// and the tone for F5, F8 and F9 is mixed on top.
void audio_callback(void *, Uint8 *stream, int length) {
#if defined(PS2_SOFT_TLS)
    static ps2::TlsVar<bool> named{false};  // the sound device's own thread
#else
    static thread_local bool named = false;  // the sound device's own thread
#endif
    if (!named) {
        named = true;
        ps2::crash::enter_thread(ps2::crash::Thread::Sound);
    }
    ps2::crash::test_poll(ps2::crash::Thread::Sound);
    g_pipe->render(reinterpret_cast<std::int16_t *>(stream), static_cast<std::size_t>(length) / 4, audio_seconds(), mix_beep);
}

void write_audio_dumps() {
    static std::vector<std::int16_t> chunk;
    if (g_pipe->device_tap.on) {
        chunk.clear();
        g_pipe->device_tap.take(chunk);
        g_dump.write(chunk.data(), chunk.size() / 2);
    }
    if (g_pipe->heard_tap.on) {
        chunk.clear();
        g_pipe->heard_tap.take(chunk);
        g_heard.write(chunk.data(), chunk.size() / 2);
    }
}

// once per video frame (from pace): the dump files, and a line when the sound had to stop for lack of sound
void note_audio() {
    static std::uint64_t seen = 0, last_report = 0;
    write_audio_dumps();
    g_pushlog.add(1, 0, audio_seconds());
    const std::uint64_t dry = g_pipe->stats().dry;
    const std::uint64_t now = SDL_GetPerformanceCounter();
    if (dry > seen && (!last_report || now - last_report > 5 * SDL_GetPerformanceFrequency())) {
        std::fprintf(stderr, "[audio] the sound ran dry at frame %llu (%llu times so far): the game runs slower than real time%s\n", static_cast<unsigned long long>(ps2::frames_run()),
                     static_cast<unsigned long long>(dry), g_pipe->config().stretch ? " than the sound can be stretched to" : "");
        last_report = now;
    }
    seen = dry;
}

// at the end of a window run: how much sound the game made, how it was played, and how much silence there was
void finish_audio() {
    if (g_audio && g_pipe) {
        SDL_CloseAudioDevice(g_audio);  // the device thread stops here
        g_audio = 0;
        write_audio_dumps();
        const ps2sound::PipeStats s = g_pipe->stats();
        const double wall = s.first >= 0.0 ? s.last - s.first : 0.0;
        std::fprintf(stderr, "[audio] the device got %.2f s of sound in %.2f s; the queue ran dry %llu times (about %.2f s of silence in between), %llu samples dropped\n",
                     static_cast<double>(s.pushed) / 48000.0, wall, static_cast<unsigned long long>(s.dry), static_cast<double>(s.silence) / 48000.0,
                     static_cast<unsigned long long>(s.dropped));
        if (g_pipe->config().stretch)
            std::fprintf(stderr, "[audio] stretching: %.2f s of game sound played as %.2f s, %.2f s of that stretched (slowest tempo x%.2f; %.2f s at the limit of x%.1f, where it runs dry like without stretching)\n",
                         s.consumed / 48000.0, static_cast<double>(s.played) / 48000.0, static_cast<double>(s.stretched) / 48000.0, 1.0 / s.slowest,
                         static_cast<double>(s.at_cap) / 48000.0, g_pipe->config().max_ratio);
        else
            std::fprintf(stderr, "[audio] stretching is off (PS2_AUDIO_STRETCH=0)\n");
        g_pushlog.write();
        g_dump.close();
        g_heard.close();
    }
}

// The return to the foreground: the sound device is closed and opened again. SDL pauses the sound
// device while the app is in the background and resumes it on the way back, but the resume is the
// audio driver's own and nothing behind it recovers a stream that does not come back: the OpenSL ES
// driver's resume only asks the stream to play again and logs a failure, the AAudio driver's resume
// only logs one, and this host never reopened the device either, so a failed resume was silence for
// the rest of the run (the dead-stream shape the SPM lane found on Dec 29, and Brandon's report the
// same day: back from a switch-out, no sound, and it never returns). A device that did come back
// loses a fraction of a second of sound to the reopen; one that did not is replaced by a fresh
// device. The pipe is flushed so sound queued before the backgrounding is not played late.
void reopen_audio_device() {
    if (!g_pipe) return;
    if (g_audio) {
        SDL_CloseAudioDevice(g_audio);
        g_audio = 0;
    }
    SDL_AudioSpec want{}, have{};
    want.freq = 48000;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    want.callback = audio_callback;
    g_audio = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (!g_audio) {
        std::fprintf(stderr, "[audio] reopening the sound device on the return to the foreground failed: %s\n", SDL_GetError());
        return;
    }
    g_pipe->flush();
    SDL_PauseAudioDevice(g_audio, 0);
    ps2::set_audio_sink(queue_audio);
    std::fprintf(stderr, "[audio] the sound device was reopened on the return to the foreground (%s)\n", SDL_GetCurrentAudioDriver());
}

}

void poll_input() { poll(); }

bool open_window(bool fullscreen) {
    const std::string script = ps2::os::env("PS2_PAD_SCRIPT"), pad_log = ps2::os::env("PS2_PAD_LOG"), no_beep = ps2::os::env("PS2_NO_BEEP");
    g_beep_on = no_beep.empty() || no_beep == "0";
    g_pad_log = !pad_log.empty() && pad_log != "0";
    if (!script.empty()) SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    // button layouts for pads SDL does not know by itself: a gamecontrollerdb.txt next to ps2run (SDL_GAMECONTROLLERCONFIG_FILE
    // and SDL_GAMECONTROLLERCONFIG work too)
    if (char *base = SDL_GetBasePath()) {
        const std::string db = std::string(base) + "gamecontrollerdb.txt";
        SDL_free(base);
        if (SDL_RWops *file = SDL_RWFromFile(db.c_str(), "rb")) std::fprintf(stderr, "[pad] %d button layouts from %s\n", SDL_GameControllerAddMappingsFromRW(file, 1), db.c_str());
    }
    if (!script.empty()) load_pad_script(script);
    g_keys_path = ps2::os::env("PS2_KEYS");
    if (g_keys_path.empty()) g_keys_path = ps2::quick_folder("keys.ini");  // next to the memory card, like the quick saves
    if (const std::string word = ps2::os::env("PS2_LOOK"); !word.empty()) {
        for (int i = 0; i < keymap::kLookCount; ++i)
            if (word == keymap::look_word(i) || word == std::to_string(i)) g_look = i, g_look_forced = true;
        if (!g_look_forced) std::fprintf(stderr, "[video] PS2_LOOK=%s is not crisp, crisp_edges, soft, soft_edges, sharp, sharp_edges or 0 to 5, ignored\n", word.c_str());
    }
    load_keys();
    // The inner resolution: PS2_SCALE when it is set, else the 'scale' line of keys.ini (the quick menu writes it), else 1. It is read
    // when the graphics start (run_window, after this), so setting it here is in time.
    g_scale_locked = !ps2::os::env("PS2_SCALE").empty();
    if (!g_scale_locked && g_keys.scale >= 1 && g_keys.scale <= 4) {
        ps2::os::set_env("PS2_SCALE", std::to_string(g_keys.scale));
        std::fprintf(stderr, "[video] resolution %dx from %s (scale = %d)\n", g_keys.scale, g_keys_path.c_str(), g_keys.scale);
    }
    // The picture pace (ps2/pace.hpp): the 'pace' line of keys.ini, unless PS2_PACE is set. The runtime reads it at boot, after this.
    if (!g_keys.pace.empty() && ps2::os::env("PS2_PACE").empty()) {
        ps2::os::set_env("PS2_PACE", g_keys.pace);
        ps2::os::set_env("PS2_PACE_FROM", g_keys_path);
    }
#ifdef __ANDROID__
    // The menu speaks the phone's language until the player picks one (CttrActivity hands it over).
    if (ps2::os::env("PS2_MENU_LANG").empty()) quickmenu::set_language(std::getenv("CTTR_LANGUAGE") ? std::getenv("CTTR_LANGUAGE") : "");
    else
#endif
    quickmenu::set_language(ps2::os::env("PS2_MENU_LANG"));
#ifdef __ANDROID__
    apply_picture_fill();
#endif
    g_fps_overlay = ps2::os::env("PS2_FPS_OVERLAY") == "1";
    g_rumble_on = ps2::os::env("PS2_RUMBLE") != "0";
    apply_frame_rate();
    // vertical sync: PS2_PRESENT_MODE wins; else the 'vsync' line of keys.ini (on: the picture waits for the screen's refresh, fifo)
    // Android: the vsync-on fill names Mailbox instead. Measured on the S25 (Dec 28, matched windows,
    // the runtime's own counters): Mailbox 1384 pictures against Fifo's 1312 and a lower present wait
    // in every sampled bucket. build_surface still falls back to its own pick on a surface that does
    // not offer Mailbox, and an explicit PS2_PRESENT_MODE from the player still wins over the fill.
    if (ps2::os::env("PS2_PRESENT_MODE").empty() && g_keys.vsync == 1)
#ifdef __ANDROID__
        ps2::os::set_env("PS2_PRESENT_MODE", "mailbox");
#else
        ps2::os::set_env("PS2_PRESENT_MODE", "fifo");
#endif
    {
        std::string mode = ps2::os::env("PS2_PRESENT_MODE");
        for (char &ch : mode) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        g_vsync_now = mode == "fifo" || mode == "relaxed";
        g_vsync_next = g_keys.vsync == 1 || (g_keys.vsync < 0 && g_vsync_now);
    }
    g_scale_now = std::clamp(std::atoi(ps2::os::env("PS2_SCALE").c_str()), 1, 4);
    g_scale_next = g_scale_locked ? g_scale_now : (g_keys.scale >= 1 ? g_keys.scale : g_scale_now);
    // the 2D art filter the same way: PS2_SHARP_2D, else the 'sharp_2d' line of keys.ini, else sharp (gpu.cpp reads it at its start)
    g_sharp_locked = !ps2::os::env("PS2_SHARP_2D").empty();
    if (!g_sharp_locked && g_keys.sharp_2d >= 0) ps2::os::set_env("PS2_SHARP_2D", std::to_string(g_keys.sharp_2d));
    g_sharp_now = ps2::os::env("PS2_SHARP_2D").empty() ? 1 : std::clamp(std::atoi(ps2::os::env("PS2_SHARP_2D").c_str()), 0, 2);
    g_sharp_next = g_sharp_locked ? g_sharp_now : (g_keys.sharp_2d >= 0 ? g_keys.sharp_2d : g_sharp_now);
    Uint32 flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | (fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0u);
#ifdef __ANDROID__
    // Surface mode (PS2_ANDROID_SURFACE, set by android_entry; the Android default): SDL's Android driver connects
    // the window to EGL when it is created, and Vulkan's one-consumer rule then refuses Dawn's surface on the same
    // native window (VK_ERROR_NATIVE_WINDOW_IN_USE_KHR in Dawn's log, the surface probe, Dec 28). Asking SDL for a
    // Vulkan window leaves the window unconnected, so Dawn can take it. The flag rides with surface mode
    // permanently: it is simply how a Vulkan window is made (the surveyed Android ports do the same).
    if (std::getenv("PS2_ANDROID_SURFACE")) flags |= SDL_WINDOW_VULKAN;
#endif
#ifdef __APPLE__
    if (!std::getenv("PS2_SDL_RENDERER")) flags |= SDL_WINDOW_METAL;
#endif
    g_game_title = ps2::os::env("PS2_WINDOW_TITLE");
    const std::string initial_title = g_game_title.empty() ? g_speed_title : g_game_title + "   |   " + g_speed_title;
    g_window = SDL_CreateWindow(initial_title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, ps2::g_options.widescreen ? 1280 : 960, 720, flags);
    if (!g_window) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    // the window's icon (title bar, taskbar): a 32-bit BMP the launcher names in PS2_WINDOW_ICON
    if (const std::string icon_path = ps2::os::env("PS2_WINDOW_ICON"); !icon_path.empty()) {
        if (SDL_Surface *icon = SDL_LoadBMP(icon_path.c_str())) {
            SDL_SetWindowIcon(g_window, icon);
            SDL_FreeSurface(icon);
        } else {
            std::fprintf(stderr, "[window] icon %s: %s\n", icon_path.c_str(), SDL_GetError());
        }
    }
    SDL_ShowWindow(g_window);
    SDL_RaiseWindow(g_window);
#ifdef _WIN32
    SDL_SysWMinfo wm_info;
    SDL_VERSION(&wm_info.version);
    if (SDL_GetWindowWMInfo(g_window, &wm_info) && wm_info.subsystem == SDL_SYSWM_WINDOWS) {
        ShowWindow(static_cast<HWND>(wm_info.info.win.window), SW_SHOWNORMAL);
        SetForegroundWindow(static_cast<HWND>(wm_info.info.win.window));
    }
#endif
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    SDL_AudioSpec want{}, have{};
    want.freq = 48000;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    // PS2_AUDIO_STRETCH=0 plays the sound as it comes (silence where it runs short); PS2_AUDIO_STRETCH_MAX=<ratio> changes the limit
    static ps2sound::PipeConfig config;
    const std::string stretch = ps2::os::env("PS2_AUDIO_STRETCH"), stretch_max = ps2::os::env("PS2_AUDIO_STRETCH_MAX");
    config.stretch = stretch != "0";
    if (const double limit = std::atof(stretch_max.c_str()); limit >= 1.5 && limit <= 20.0) config.max_ratio = limit;
    static ps2sound::SoundPipe pipe(config);
    g_pipe = &pipe;
    want.callback = audio_callback;
    g_audio = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (g_audio) {
        // SDL converts the 48000 Hz stereo queue to whatever the device itself runs at
        SDL_AudioSpec device{};
        char *name = nullptr;
        if (SDL_GetDefaultAudioInfo(&name, &device, 0) == 0)
            std::fprintf(stderr, "[audio] sound device %s (%s): %d Hz, %d channels; the game's sound is 48000 Hz stereo\n", name ? name : "?",
                         SDL_GetCurrentAudioDriver(), device.freq, device.channels);
        SDL_free(name);
        const std::string dump = ps2::os::env("PS2_AUDIO_DUMP");
        if (!dump.empty() && g_dump.open(dump)) {
            g_pipe->device_tap.on = true;
            std::fprintf(stderr, "[audio] writing the sound that goes to the device to %s\n", dump.c_str());
        }
        const std::string heard = ps2::os::env("PS2_AUDIO_HEARD");
        if (!heard.empty() && g_heard.open(heard)) {
            g_pipe->heard_tap.on = true;
            std::fprintf(stderr, "[audio] writing what the speaker plays (silence included) to %s\n", heard.c_str());
        }
        std::fprintf(stderr, "[audio] %s\n", config.stretch ? "when the game runs slower than real time its sound is played slower, with the same pitch (PS2_AUDIO_STRETCH=0 switches that off)"
                                                          : "stretching is off: the sound is played as it comes, with silence where the game was too slow");
        SDL_PauseAudioDevice(g_audio, 0);
        ps2::set_audio_sink(queue_audio);
    } else {
        std::fprintf(stderr, "[audio] no sound device: %s\n", SDL_GetError());
    }
    for (int i = 0; i < SDL_NumJoysticks(); ++i)
        if (SDL_IsGameController(i)) open_pad(i);
    SDL_ShowCursor(SDL_DISABLE);  // no pointer over the game (the title bar and the window's edge still show it)
    g_notice_text = kStartNotice;
    std::fprintf(stderr, "[menu] the quick menu: F1%s on the keyboard, hold Select then press Start (or Guide) on a controller\n",
                 g_keys.inputs[keymap::Menu].empty() ? "" : (" or " + keymap::input_name(g_keys.inputs[keymap::Menu][0])).c_str());
    g_notice_until = SDL_GetTicks() + 30000;
    refresh_title();
    apply_mouse_mode();
    return true;
}

#ifdef __linux__
// A window run whose game stops (no new frame) used to stay silent: the owner closed the window, nothing answered, the compositor's
// "not responding" window killed the process, and the log ended without a word about where the threads were. This watches the frame
// counter; after kWatchdogSeconds without a new frame it writes one line and the stack of every thread (each thread is sent SIGUSR2 and
// writes its own, which is what the unwinder needs), once per stall. Nothing here touches the game.
namespace {
constexpr int kWatchdogSeconds = 10;
std::atomic<int> g_stack_done{0};

void write_number(long long value) {
    char digits[24];
    int n = 0;
    unsigned long long v = value < 0 ? 0ull : static_cast<unsigned long long>(value);
    do digits[n++] = static_cast<char>('0' + v % 10);
    while ((v /= 10) && n < 23);
    char text[24];
    for (int i = 0; i < n; ++i) text[i] = digits[n - 1 - i];
    ssize_t ignored = write(2, text, static_cast<std::size_t>(n));
    (void)ignored;
}

void on_stack_request(int) {
    const int saved = errno;
    char name[32] = {};
    prctl(PR_GET_NAME, name, 0, 0, 0);
    ssize_t ignored = write(2, "[watchdog] thread ", 18);
    write_number(syscall(SYS_gettid));
    ignored = write(2, " (", 2);
    ignored = write(2, name, std::strlen(name));
    ignored = write(2, "):\n", 3);
    (void)ignored;
#ifdef __GLIBC__
    void *frames[48];
    const int count = backtrace(frames, 48);
    backtrace_symbols_fd(frames, count, 2);
#endif
    g_stack_done.fetch_add(1);
    errno = saved;
}

void report_threads(std::uint64_t frame, int stalled_seconds) {
    std::fprintf(stderr, "[watchdog] no new frame for %d s (stuck at frame %llu); the stack of every thread, as addresses in ps2run (addr2line -f -C -e ps2run <address>):\n", stalled_seconds,
                 static_cast<unsigned long long>(frame));
    {
        const ps2::hitch::PresentStage &stage = ps2::hitch::present_stage();
        const char *where = stage.name.load(std::memory_order_acquire);
        if (where)
            std::fprintf(stderr, "[watchdog] the window thread has been in \"%s\" for %.1f s\n", where,
                         static_cast<double>(ps2::hitch::now_ns() - stage.since_ns.load(std::memory_order_relaxed)) / 1e9);
        else
            std::fprintf(stderr, "[watchdog] the window thread is not in the hand-over of a picture to the screen\n");
        const char *loop = g_window_stage.load(std::memory_order_acquire);
        if (loop)
            std::fprintf(stderr, "[watchdog] the window thread's loop has been in \"%s\" for %.1f s\n", loop,
                         static_cast<double>(ps2::hitch::now_ns() - g_window_stage_since_ns.load(std::memory_order_relaxed)) / 1e9);
        if (g_card.state.load() == 1) std::fprintf(stderr, "[watchdog] the key card is open (its box runs on a thread of its own)\n");
    }
    std::fflush(stderr);
    const pid_t self = getpid();
    std::error_code error;
    for (const auto &entry : std::filesystem::directory_iterator("/proc/self/task", error)) {
        const long tid = std::strtol(entry.path().filename().string().c_str(), nullptr, 10);
        if (tid <= 0 || tid == syscall(SYS_gettid)) continue;
        const int before = g_stack_done.load();
        if (syscall(SYS_tgkill, self, tid, SIGUSR2) != 0) continue;
        for (int waited = 0; g_stack_done.load() == before && waited < 500; ++waited) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if (g_stack_done.load() == before) std::fprintf(stderr, "[watchdog] thread %ld did not answer in 1 s (blocked inside the kernel)\n", tid);
    }
}

void watchdog() {
    ps2::crash::enter_thread(ps2::crash::Thread::Watchdog);
    std::signal(SIGUSR2, on_stack_request);
#ifdef __GLIBC__
    void *warm[2];
    backtrace(warm, 2);  // loads the unwinder now, not inside the handler
#endif
    std::uint64_t seen = ps2::frames_run();
    auto since = std::chrono::steady_clock::now();
    bool reported = false;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        const std::uint64_t frame = ps2::frames_run();
        const auto now = std::chrono::steady_clock::now();
        const int stalled = static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(now - since).count());
        if (g_menu_hold.load() || g_app_away.load()) since = now;  // the game waits for the quick menu, or the phone put it away: no stall
        if (frame != seen) {
            if (reported) std::fprintf(stderr, "[watchdog] the game runs again at frame %llu after %d s\n", static_cast<unsigned long long>(frame), stalled);
            seen = frame;
            since = now;
            reported = false;
        } else if (!reported && stalled >= kWatchdogSeconds) {
            reported = true;
            report_threads(frame, stalled);
        }
    }
}
}  // namespace
#endif

int run_window(const std::function<int()> &emulate) {
    // The timing switches of this file are read here, not where the objects are made: those are made while the program loads, and on
    // Android and the Switch the entry only puts config.txt's lines into the environment after that. PS2_FRAME_SPLIT was set for a
    // whole phone run (45,100 frames) and printed nothing because of it.
    g_waits.on = std::getenv("PS2_PRESENT_LOG") != nullptr;
    if (const char *split = std::getenv("PS2_FRAME_SPLIT")) g_split.on = *split && std::string(split) != "0";
    ps2::frame_timer::start();
#ifdef __ANDROID__
    ps2::helper_started = android_perf::join;
#endif
    ps2::init_graphics();
    g_gpu_present = attach_gpu();
    std::fprintf(stderr, "[window] %s\n", g_gpu_present ? "presenting through WebGPU" : "presenting through SDL");
    if (!g_gpu_present && !create_renderer()) return 1;
    const bool threads = !std::getenv("PS2_ONE_THREAD") && !std::getenv("PS2_TIME") && ps2::g_options.frames_dir.empty();
    if (!threads) {
        ps2::g_options.on_vblank = on_vblank;
        // The game runs on this thread, so while it waits for a live translation (15 to 35 s) it must still take the window's messages, or
        // Windows marks the window "not responding" and ends the program when it is clicked (ee_live.cpp, while_pumping).
        ps2::g_options.keep_alive = [] { poll(); };
        const int result = emulate();
        finish_audio();
#ifdef __APPLE__
        destroy_metal_view();
#endif
        return result;
    }
    ps2::g_options.on_vblank = [] {
        const auto t0 = WaitLog::Clock::now();
        ps2::post_present();
        const auto t1 = WaitLog::Clock::now();
#ifdef __ANDROID__
        static WaitLog::Clock::time_point work_from = t1;  // the end of the last refresh's waits
        static const bool joined = (android_perf::join(), true);
        (void)joined;
        android_perf::refresh(std::chrono::duration<double, std::milli>(t1 - work_from).count());
#endif
        pace();
        hold_for_menu();
#ifdef __ANDROID__
        work_from = WaitLog::Clock::now();
#endif
        if (ps2::hitch::on()) {  // PS2_HITCH_LOG=<ms>: a frame of the emulation thread that took long, and what it waited for (docs/hitches.md)
            static auto last = WaitLog::Clock::now();
            static double last_cpu = ps2::hitch::thread_cpu_ms();
            const auto now = WaitLog::Clock::now();
            const double frame_ms = std::chrono::duration<double, std::milli>(now - last).count(), cpu = ps2::hitch::thread_cpu_ms();
            if (frame_ms > ps2::hitch::threshold_ms())
                std::fprintf(stderr, "[hitch] frame %llu took %.1f ms: waited for the window thread %.1f ms, for the sound %.1f ms; the emulation thread itself used %.1f ms of CPU; sound queued %.0f ms\n",
                             static_cast<unsigned long long>(ps2::frames_run()), frame_ms, std::chrono::duration<double, std::milli>(t1 - t0).count(), WaitLog::ms(t1), cpu - last_cpu, queued_ms());
            last = now;
            last_cpu = cpu;
        }
        if (g_frame_log.file)
            g_frame_log.frame(std::chrono::duration<double, std::milli>(t1 - t0).count(), WaitLog::ms(t1), queued_ms());
        if (g_waits.on) {
            g_waits.post += std::chrono::duration<double, std::milli>(t1 - t0).count();
            g_waits.sound += WaitLog::ms(t1);
            g_waits.emulation_frame();
        }
        if (g_split.on) g_split.emulation_frame(std::chrono::duration<double, std::milli>(t1 - t0).count(), WaitLog::ms(t1), t0);
    };
    ps2::start_render_thread();
    if (!std::getenv("PS2_NO_VU_THREAD")) {
        ps2::start_vu_thread();
        // Campaign (Switch): the thread object is deliberately leaked
        // instead of detached. pthread_detach resolves to a newlib stub
        // that always returns ENOSYS on this target, so
        // std::thread::detach() throws std::system_error -- boot 5 died
        // on exactly that, uncaught, with the VU thread itself running
        // fine. Nobody joins this thread; leaking the object is the
        // correct lifetime.
#ifdef __ANDROID__
        static std::thread *vu_thread = new std::thread([] {
            android_perf::join();
            ps2::run_vu_thread();
        });
#else
        static std::thread *vu_thread = new std::thread(ps2::run_vu_thread);
#endif
        (void)vu_thread;
    }
#ifdef __linux__
    if (!std::getenv("PS2_NO_WATCHDOG")) std::thread(watchdog).detach();
#endif
#ifdef __ANDROID__
    android_perf::join();  // (this one draws)
#endif
    std::atomic<bool> done{false};
    int result = 0;
    ps2::host::BigStackThread emulation([&] {
        result = emulate();
        done.store(true);
        ps2::wake_render_thread();
    });
    const std::function<void(const std::uint32_t *, std::uint32_t, std::uint32_t)> copy = show_pixels, none;
    while (!done.load()) {
        if (ps2::hitch::on()) {  // PS2_HITCH_LOG=<ms>: the window's own event handling
            const auto p0 = WaitLog::Clock::now();
            poll();
            const double p_ms = WaitLog::ms(p0);
            if (p_ms > ps2::hitch::threshold_ms() / 3) std::fprintf(stderr, "[hitch] window event polling took %.1f ms (around frame %llu)\n", p_ms, static_cast<unsigned long long>(ps2::frames_run()));
        } else {
#ifdef __ANDROID__
            // This loop turns once for every few pieces of drawing, thousands of times a second in a busy place, and each look asks SDL,
            // the pads and the menu again: 500 looks a second are plenty for a game that reads its pad 30 or 60 times.
            static WaitLog::Clock::time_point next_look{};
            const auto look = WaitLog::Clock::now();
            if (look >= next_look) {
                next_look = look + std::chrono::milliseconds(2);
#else
            {
#endif
                const ps2::frame_timer::Span span(ps2::frame_timer::kEvents);
                poll();
            }
        }
        window_stage("drawing the pictures of the emulation (render_pending)");
        if (!g_waits.on && !g_split.on) {
            if (ps2::render_pending(g_gpu_present, g_gpu_present ? none : copy, show_speed, 8.0) == ps2::Rendered::idle) {
                window_stage("waiting for the emulation to post work (wait_render_work)");
                ps2::wait_render_work(4);
            }
            continue;
        }
        const auto t0 = WaitLog::Clock::now();
        const bool idle = ps2::render_pending(g_gpu_present, g_gpu_present ? none : copy, show_speed, 8.0) == ps2::Rendered::idle;
        const auto t1 = WaitLog::Clock::now();
        if (idle) {
            window_stage("waiting for the emulation to post work (wait_render_work)");
            ps2::wait_render_work(4);
        }
        g_waits.working.store(g_waits.working.load() + std::chrono::duration<double, std::milli>(t1 - t0).count());
        if (idle) g_waits.idle.store(g_waits.idle.load() + WaitLog::ms(t1));
        if (g_split.on) {
            g_split.win_working.store(g_split.win_working.load() + std::chrono::duration<double, std::milli>(t1 - t0).count());
            if (idle) g_split.win_idle.store(g_split.win_idle.load() + WaitLog::ms(t1));
        }
    }
    emulation.join();
    ps2::flush_memory_card();
    finish_audio();
#ifdef __APPLE__
    destroy_metal_view();
#endif
    if (g_card.state.load() == 0) SDL_Quit();  // a key card still open is on a thread inside SDL: the program ends without taking SDL down under it
    if (ps2::g_options.on_exit) ps2::g_options.on_exit();  // the host's log copy hands over the last lines before the process ends
    std::fflush(nullptr);
    std::_Exit(result);
}
