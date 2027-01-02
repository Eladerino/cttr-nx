#pragma once

#include "../gs.hpp"

#include <cstdint>
#include <vector>

namespace ps2::gs::gpu {

enum class Mode { off, mirror, primary };

struct DisplaySource {
    std::uint32_t fbp, fbw, psm, dbx, dby, width, height;
    bool halved;
    DisplayOverlay overlay;
};

struct SurfaceTarget {
    enum Kind { X11, Wayland, Canvas, Win32, Metal, Nx, Android } kind;  // Nx: the Switch's default NWindow (surface), for the deko3d swapchain; Android: the ANativeWindow (surface). Appended last: must keep matching ps2::WindowTarget::Kind, whose values arrive here by int cast.
    void *display;
    std::uint64_t window;
    void *surface;
    const char *selector;
    std::uint32_t width, height;
};

extern Mode g_current_mode;  // set by init(); read through mode() on every shape, so it is not a call
inline Mode mode() { return g_current_mode; }
bool init(Mode m);
void draw(const State &s, const Vertex *v, int count);
void image_begin(const State &s);
void image_data(const std::uint8_t *data, std::size_t bytes);
void local_copy(const State &s);
void load_clut(std::uint64_t tex0, std::uint64_t texclut);
void flush();
void texflush();
void wait_idle();
void download(std::uint8_t *memory, std::uint32_t offset = 0, std::uint32_t bytes = kMemorySize);
bool download_async(std::uint8_t *memory, std::uint32_t offset, std::uint32_t bytes, std::uint32_t serial);
bool finish_download(std::uint32_t serial);
void read_state(std::vector<std::uint32_t> &vram, std::uint32_t &scale, std::vector<std::uint32_t> &clut);
void write_state(const std::vector<std::uint32_t> &vram, std::uint32_t scale, const std::vector<std::uint32_t> &clut);
bool display(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height);
bool display_async(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height);
bool attach_surface(const SurfaceTarget &target);
void resize_surface(std::uint32_t width, std::uint32_t height);
void note_surface_window(void *native, std::uint32_t width, std::uint32_t height);
bool has_surface();
bool present(const DisplaySource &src);
double busy_ms();            // what the chip worked since the start, where it can say so
std::uint64_t repeats_left_out();  // refreshes present() did not hand over, because the screen had their picture (repeat.hpp)
void gather_uploads(bool on);  // on as it comes; off, uploads and palette loads reach the chip in the order they came (tests/raster_two.cpp)
const char *draw_programs(bool next);  // the set of draw programs in use (PS2_RASTER_TWO), null when there is only one; `next`: a block of the speed log has ended
std::uint32_t scale();       // the resolution painted at: PS2_SCALE, or less when the graphics chip cannot hold that
std::uint32_t scale_limit(); // the largest it can hold (4 until init() has asked it)
void stats();

}
