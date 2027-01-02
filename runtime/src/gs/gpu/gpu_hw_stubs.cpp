// Inert stand-ins for the hardware-draw path (hwdraw.cpp) and the texture
// cache (hwcache.cpp), linked only by the PS2_DEKO build.
//
// Both neighbours are experiments layered on top of the wgpu painter: the
// hardware path rasterises through wgpu render pipelines, and the cache's
// reporting path drives wgpu buffers. Neither is part of the painter
// contract gpu.hpp exposes, and gpu.cpp reaches them only behind runtime
// gates (hw::enabled(), hwcache::g_on, g_live) that are off unless their
// own knobs turn them on. The deko build does not port them (DEKO-PLAN:
// the 8-slot layout is the painter's private contract; the hw path's buffer
// sharing is explicitly not preserved), so every entry point here answers
// "off / nothing" and gpu.cpp's portable logic runs exactly as it does on
// the desktop with those knobs unset. hwstat.cpp, which has no wgpu
// dependency, is compiled for real and is not stubbed.

#include "setup.hpp"
#include "hwdraw.hpp"
#include "hwcache.hpp"

namespace ps2::gs::gpu::hw {

bool enabled() { return false; }
bool match() { return false; }
bool left_out(const std::uint32_t *, const std::uint32_t *) { return false; }
bool class_enabled() { return false; }
int class_count() { return 0; }
const char *class_name(int) { return ""; }
bool class_is_hardware(int) { return false; }
int shape_class(const std::uint32_t *, const std::uint32_t *) { return 0; }
bool diff_enabled() { return false; }
DiffResult &diff_result() {
    static DiffResult result{};
    return result;
}
bool live_init(Context &) { return false; }
bool live_on() { return false; }
void live_position(std::uint32_t) {}
int live_route(const std::uint32_t *) { return 0; }
bool live_waits() { return false; }
bool live_ready_changed(std::uint64_t &) { return false; }
int live_look() { return -1; }
void live_shape(int, const std::uint32_t *, const std::uint32_t *, bool) {}
bool live_batch(const LiveBatch &) { return false; }
void live_painter(const LiveBatch &) {}
void live_reader(std::uint64_t, std::uint64_t) {}
void live_writer(std::uint64_t, std::uint64_t) {}
bool live_display(const LiveDisplay &, const std::uint32_t *, std::uint32_t) { return false; }
void live_state_loaded() {}
void pal_upload(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t,
                std::uint32_t, const void *, std::size_t, std::uint64_t, std::uint64_t) {}
void pal_write(std::uint32_t, std::uint32_t, std::uint32_t, int, int, int, int) {}
void pal_clut(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, bool) {}
void pal_state(const std::uint32_t *, std::size_t) {}
bool live_pending() { return false; }
bool live_before(std::uint32_t) { return false; }
void live_prepare() {}
WGPUComputePassEncoder live_encode(WGPUCommandEncoder, std::uint32_t, WGPUComputePassEncoder pass) { return pass; }
void live_submitted() {}
void live_stats() {}
void live_report(std::uint64_t, std::uint64_t) {}
std::uint64_t live_clock() { return 0; }
void live_wgpu_time(bool, std::uint64_t, std::uint64_t, std::uint64_t) {}
bool g_memlog = false;
void memlog_report(void *, void *, std::uint64_t) {}
void capture_begin() {}
bool capturing() { return false; }
void capture_batch(std::uint32_t, std::uint32_t, const std::uint32_t *, std::uint32_t, const std::uint32_t *, std::uint32_t) {}
void capture_pre(std::uint32_t, std::uint32_t, bool, std::uint64_t, std::uint64_t) {}
void survey_print() {}
void run(Context &, std::vector<Sub> &, unsigned, void (*)(), void (*)(const char *)) {}

}  // namespace ps2::gs::gpu::hw

namespace ps2::gs::gpu::hwcache {

bool g_on = false;
void init() {}
bool counting() { return false; }
bool verify_on() { return false; }
void configure(std::uint32_t, std::uint32_t, bool) {}
void write_region(std::uint32_t, std::uint32_t, std::uint32_t, int, int, int, int, Writer) {}
void write_pages(const Pages &, Writer) {}
void write_upload(std::uint32_t, std::uint32_t, std::uint32_t, int, int, int, int, bool, const std::uint8_t *, std::size_t) {}
void state_loaded() {}
void clut_load(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t,
               std::uint32_t) {}
void replay_snapshot() {}
void replay_restore() {}
void forget() {}
void capture_pre(std::uint32_t, std::uint32_t, std::size_t, std::size_t) {}
void pending_clear() {}
void replay_compute(std::uint32_t, std::uint32_t) {}
std::uint32_t reserve(const Request &) { return ~0u; }
void stats_reset() {}
void stats_print(const char *) {}
Request request_of(const std::uint32_t *) { return {}; }
Lookup lookup(const Request &) { return {}; }
void set_alpha(std::uint32_t, std::uint8_t, std::uint8_t) {}
void batch_textures(const std::uint32_t *, std::uint32_t, std::uint32_t) {}
void frame_end() {}
void verify(const std::uint8_t *) {}
void report() {}

}  // namespace ps2::gs::gpu::hwcache
