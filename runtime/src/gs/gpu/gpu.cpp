#include "gpu.hpp"
#include "hwdraw.hpp"
#include "overlay.hpp"
#include "repeat.hpp"
#include "setup.hpp"
#include "tiles.hpp"
#include "ps2/hitch.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"
#include "ps2/video.hpp"

#include "wgpu_compat.hpp"
#ifdef PS2_DEKO
#include <deko3d.h>
#include "hwdraw_deko.hpp"
#include <functional>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#ifdef __linux__
#include <pthread.h>
#endif

#include "trusted.hpp"
#include "hwcache.hpp"
#include "hwstat.hpp"
#include "chip_wait.hpp"  // last: it wraps the graphics library's waiting calls

extern const char kGsShader[];
extern const char kBlitShader[];

namespace ps2::gs {
void swizzle_tables(std::vector<std::uint32_t> &out);
bool weave_off();  // gs.cpp: PS2_NO_DEINTERLACE, or the quick menu's deinterlace row
bool mipmap_off();  // gs.cpp: PS2_MIPMAP=0, or the quick menu's mipmaps row
}

namespace ps2::gs::gpu {

namespace {

enum Pipeline { kUpload, kCopyRead, kCopyWrite, kLoadClut, kDisplay, kRaster, kResolve, kSnapshot, kDecode, kPipelines };
const char *const kEntryPoints[kPipelines] = {"upload", "copy_read", "copy_write", "load_clut", "display", "raster", "resolve", "snapshot", "decode"};

constexpr std::uint32_t kParamStride = 256;
constexpr std::uint32_t kClutSlots = 2048;
constexpr std::uint32_t kClutEntries = 512;
constexpr std::uint32_t kPrimWords = 28;
static_assert(kPrimWords == tiles::kPrimWords, "the tile lists (tiles.cpp) read the shape records");
// word 1 of a shape: its kind (0 triangle, 1 sprite, 2 line, 3 point) in the low byte, and kUpscaledSource when its texture is an
// upscaled picture the GS drew (gs.wgsl reads both)
constexpr std::uint32_t kKindMask = 0xFFu, kUpscaledSource = 0x100u;
static_assert(kKindMask == tiles::kKindMask, "the tile lists (tiles.cpp) read the shape records");
constexpr std::uint32_t kSetupWords = 40;  // 25 fields, then the texture, frame and depth formats as the shader needs them (fmt_words)
constexpr std::uint32_t kMipWords = 8;     // the mipmap words of a setup, in a table beside the setups (Batch::mips, make_mip)
constexpr std::uint32_t kDecodedWords = 4u << 20;
constexpr std::uint32_t kDecodePrims = 64;


Mode g_mode = Mode::off;
bool g_live = false;  // PS2_GPU_HW=1 (experimental, off by default; see the top of hwdraw.cpp): the plain shapes go through the card path
std::uint64_t g_dispatches[kPipelines] = {}, g_submits = 0;
std::uint64_t g_mip_setups = 0, g_mip_shapes = 0, g_filter_setups = 0, g_filter_shapes = 0;  // the mipmaps line of stats(): setups and shapes that read levels above 0 / only pick the filter per pixel

#ifndef PS2_DEKO
WGPUInstance g_instance = nullptr;
WGPUAdapter g_adapter = nullptr;
WGPUSurface g_surface = nullptr;
WGPUTextureFormat g_surface_format = WGPUTextureFormat_Undefined;
WGPUPresentMode g_present_mode = WGPUPresentMode_Fifo;
std::uint32_t g_frame_latency = 0;  // pictures the swap chain may keep in flight; 0 = the library's default (2)
std::uint32_t g_surface_width = 0, g_surface_height = 0;
WGPURenderPipeline g_blit = nullptr;
WGPUBindGroup g_blit_group = nullptr;
WGPUBuffer g_blit_params = nullptr;
WGPUTextureFormat g_blit_format = WGPUTextureFormat_Undefined;  // the format g_blit (and the overlay's pipeline) was built for
WGPUTextureFormat g_overlay_format = WGPUTextureFormat_Undefined;  // the format the overlay's pipeline was built for (make_overlay_pipeline)
bool g_surface_presenter = false;  // a surface presenter is attached (set by a successful attach_surface, never cleared):
                                   // has_surface()'s meaning. On Android the surface itself can die and be remade under
                                   // the running game (the lifecycle below); the presenter — and the game's presents — go on.
#endif  // !PS2_DEKO
// The overlay (overlay.hpp): the quick menu's panel, drawn over the game's picture in the present pass with alpha blending. Its pixels
// sit in a storage buffer like everything else here (no texture: the same code on every backend and in the browser build).
struct Overlay {
    WGPURenderPipeline pipeline = nullptr;
    WGPUBindGroupLayout layout = nullptr;
    WGPUBindGroup group = nullptr;
    WGPUBuffer pixels = nullptr, rect = nullptr;
    std::uint64_t capacity = 0;  // bytes of `pixels`
    std::uint32_t x = 0, y = 0, width = 0, height = 0;
    bool on = false;
} g_overlay;
std::uint32_t g_field = 0, g_last_width = 0, g_last_height = 0;
bool g_have_previous = false;
std::uint32_t g_scale_limit = 4;  // the largest PS2_SCALE this chip's buffers allow (init)
std::uint32_t g_scale = 1, g_copy_words = 1u << 20, g_field_words = 1u << 19;
// Round 14 (D2-ROUND13-DIAGNOSIS.md §4.2): the gather/scatter pair arena
// appended to scratch -- 65,536 (final word, shift, mask, value) pairs.
// GS_PAIR_BASE is the pre-round-14 scratch total in words at SCALE=1
// (g_copy_words + 2 * g_field_words); the deko backend bakes SCALE=1.
constexpr std::uint64_t GS_PAIR_WORDS = 65536ull * 4;
constexpr std::uint32_t GS_PAIR_BASE = 2097152u;
std::uint32_t g_sharp_2d = 1;

// Where the game's picture goes in a window `w` x `h` (ps2::set_picture_fill): the rectangle of the window it covers, the size all of it
// would have there, and what of it does not fit, for the last word of blit.wgsl's options.
struct PictureFit {
    float x, y, w, h;
    std::uint32_t full_w, full_h, lost;
};
[[maybe_unused]] PictureFit fit_picture(float w, float h) {
    const float aspect = g_options.widescreen ? 16.0f / 9.0f : 4.0f / 3.0f;
    const int how = ps2::picture_fill();
    if (how == 1 || w < 1 || h < 1) return {0, 0, w, h, static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), 0};
    if (how == 2) {
        const float fw = std::max(w, h * aspect), fh = fw / aspect;
        const auto share = [](float seen, float all) { return static_cast<std::uint32_t>(std::clamp((1.0f - seen / all) * 4096.0f, 0.0f, 4095.0f)); };
        return {0, 0, w, h, static_cast<std::uint32_t>(fw), static_cast<std::uint32_t>(fh), share(w, fw) << 8 | share(h, fh) << 20};
    }
    const float fw = std::min(w, h * aspect), fh = fw / aspect;
    return {(w - fw) * 0.5f, (h - fh) * 0.5f, fw, fh, static_cast<std::uint32_t>(fw), static_cast<std::uint32_t>(fh), 0};
}

std::uint32_t field_base(std::uint32_t field) { return g_copy_words + (field & 1u) * g_field_words; }

bool g_timestamps = false;
std::uint32_t g_vendor_id = 0;  // PCI vendor id of the chosen adapter (0x8086 Intel), 0 when unknown
#ifndef PS2_DEKO
// A ring of timed submits: each has its two queries and its own buffer to read them from, so a submit is measured while the ones before
// are still on their way back.
constexpr std::uint32_t kTimed = 8;
enum class Timed : std::uint8_t { kFree, kWaiting, kReady, kFailed };
WGPUQuerySet g_queries = nullptr;
WGPUBuffer g_query_resolve = nullptr, g_query_read[kTimed] = {};
Timed g_timed[kTimed] = {};
std::uint32_t g_timed_next = 0, g_timed_oldest = 0;
ChipTime g_chip_time;
#endif
Repeats g_repeats;
std::uint32_t g_overlay_version = 0;  // the panel over the picture changed (set_overlay)
std::uint64_t g_repeats_left_out = 0;
[[maybe_unused]] std::uint64_t g_surface_generation = 0;  // bumped at every successful surface (re)creation
std::uint64_t g_measured_ns = 0, g_measured = 0, g_total_passes = 0;
#ifdef PS2_DEKO
// The deko3d backend's device state. The painter's buffers keep the names
// the wgpu build uses, behind a small record for a memory block and its
// addresses, so the portable logic above the mechanics layer never learns
// which backend is underneath.
struct DkBuf {
    DkMemBlock mem = nullptr;
    DkGpuAddr addr = 0;
    std::uint8_t *cpu = nullptr;
    std::uint64_t size = 0;  // the size the shaders are bound with
};
DkDevice g_device = nullptr;
DkQueue g_queue = nullptr;
DkCmdBuf g_cmdbuf = nullptr;
DkBuf *g_vram = nullptr, *g_tables = nullptr, *g_params = nullptr, *g_data = nullptr, *g_clut = nullptr, *g_scratch = nullptr, *g_readback = nullptr, *g_decoded = nullptr;
// Round 36 (D2-ROUND35-DESK.md section 4): g_params and g_data are the
// CURRENT command slot's blocks, re-pointed by submit() after it waits
// the slot's fence; the per-slot blocks live in deko::g_params_ring /
// deko::g_data_ring and are grown uniformly by ensure_capacity().
DkShader g_pipelines[kPipelines];
DkShader g_raster_mip_shader;
bool g_raster_mip_ok = false;
DkShader g_raster_lite_shader;  // D4 raster specialization (raster_lite.dksh, optional): fixed PSMCT32 frame, rare flags compiled out
bool g_raster_lite_ok = false;
DkShader g_raster_tc_shader;  // D4: raster_lite plus the per-pixel frame/depth register cache (raster_tc.dksh, optional)
bool g_raster_tc_ok = false;
std::uint64_t g_presentlog_frames_fwd();  // the present counter (for PS2_RASTER_LITE=2's in-boot A/B blocks)
DkShader g_echo_shader, g_echo1_shader;  // round 10: params-echo instrument programs (not pipeline entries; see deko_bind_probes)
bool g_echo_ok = false, g_echo1_ok = false;
DkShader g_echov_shader, g_echoas_shader, g_echoav_shader, g_echop_shader;  // round 11: one-variable ladder arms (not pipeline entries; see deko_bind_probes)
bool g_echov_ok = false, g_echoas_ok = false, g_echoav_ok = false, g_echop_ok = false;
DkShader g_upload_gather_shader, g_upload_scatter_shader, g_copywrite_gather_shader;  // round 14: two-dispatch gather/scatter split (not pipeline entries; see deko_bind_probes)
bool g_split_shaders_ok = false;
DkShader g_echoedge_shader;  // round 15: edge echo at the pair-arena base (not a pipeline entry; see deko_bind_probes)
bool g_echoedge_ok = false;
DkShader g_upload_expand_shader, g_copywrite_expand_shader, g_texel_locate_shader, g_texel_fetch_shader, g_texel_store_shader;  // round 16: L3 kernel-split stages (not pipeline entries; see deko_bind_probes)
bool g_split3_shaders_ok = false;
DkShader g_mp_vram_shader, g_mp_scratch_shader;  // micro-probe: per-lane constant store pair (not pipeline entries; see deko_bind_probes)
bool g_mp_ok = false;
DkShader g_mp2_v1_shader, g_mp2_v2_shader, g_mp2_v3w_shader, g_mp2_v3_shader;  // round 19: feed-path bisection ladder off the micro-probe (not pipeline entries; see deko_bind_probes)
bool g_mp2_ok = false;
DkShader g_mp7_touch_shader, g_mp7_copy_shader;  // round 24: arena-truth provenance pair (not pipeline entries; see deko_bind_probes)
bool g_mp7_ok = false;
bool g_split3_enabled = false;  // PS2_DEKO_SPLIT3, read once in deko_load_shaders
bool g_split3_armed = false;    // set once the init self-test has run: production submits only
bool g_split_enabled = false;  // PS2_DEKO_SPLIT, read once in deko_load_shaders
bool g_split_armed = false;    // set once the init self-test has run: production submits only
bool g_ts_enabled = false;  // PS2_DEKO_TIMESTAMPS, read once in deko_load_shaders (D4-PERF-PLAN.md section 6.2)
bool g_enclog_enabled = false;  // PS2_DEKO_ENCLOG, read once in deko_load_shaders (round 32 instrument, D2-ROUND31-DESK.md section 5)
bool g_flushlog_enabled = false;  // PS2_DEKO_FLUSHLOG, read once in deko_load_shaders (round 40 instrument, D2-ROUND39-DESK.md section 5)
bool g_presentlog_enabled = false;  // PS2_DEKO_PRESENTLOG, read once in deko_load_shaders (D4 present-path instrument, D4-PRESENT-BUILD.md)
void ensure_capacity();  // defined with the capacity section below; deko_submit_commands re-runs it after pushing split records
DkBuf *deko_new_buffer(std::uint64_t size);  // defined with the deko section below
#else
WGPUDevice g_device = nullptr;
WGPUQueue g_queue = nullptr;
WGPUBuffer g_vram = nullptr, g_tables = nullptr, g_params = nullptr, g_data = nullptr, g_clut = nullptr, g_scratch = nullptr, g_readback = nullptr, g_decoded = nullptr;
#endif
std::uint32_t g_decoded_used = 0;
bool g_rendered[512] = {};
bool g_decode = true;
bool g_forcedec_enabled = false;  // PS2_DEKO_FORCEDEC, read once in deko_load_shaders (D4 T-B probe); plan_decodes reads it on every backend, so it is declared with the shared decode state (it stood in the deko section, which left the wgpu builds without it)
std::uint64_t g_params_size = 0, g_data_size = 0;
#ifndef PS2_DEKO
WGPUBindGroupLayout g_layout = nullptr;
WGPUPipelineLayout g_pipeline_layout = nullptr;
WGPUBindGroup g_group = nullptr;
WGPUComputePipeline g_pipelines[kPipelines] = {};
WGPUComputePipeline g_upload_packed = nullptr;  // upload_packed in gs.wgsl; null when a shader file loaded with PS2_GS_SHADER has no such program, and the plain upload program then serves every command
#endif
// The draw program with mipmap levels (HAS_MIP = true in gs.wgsl) takes as long to translate as all the others together on FXC, so it is built
// in the background after the plain programs; a batch that needs it waits for it (pipeline_of), every other batch never does.
#ifndef PS2_DEKO
WGPUComputePipeline g_raster_mip = nullptr;
std::thread *g_raster_mip_thread = nullptr;  // never destroyed: a running thread's destructor at exit would end the program
std::atomic<bool> g_raster_mip_ready{false};
std::mutex g_raster_mip_lock;
WGPUComputePipeline g_raster_once = nullptr, g_raster_lite = nullptr;  // the cut-down draw programs (ONCE, and ONCE with LITE, in gs.wgsl)
std::atomic<bool> g_raster_cut_ready{false};
std::thread *g_raster_cut_thread = nullptr;  // never destroyed either
// The draw programs of the second text (two_shader): their own layout, in which all but graphics memory is read only, and their own group.
// PS2_RASTER_TWO: 0 the programs above, 1 the same way of drawing with plain memory, 2 raster_two (gs.wgsl), 3 raster_two with the records read
// four words at a time, and raster with them for what needs shared words; ab: one after the other, a block of the speed log each, and the log
// says which; 23: 2 and 3 in turns.
WGPUBindGroupLayout g_two_layout = nullptr;
WGPUPipelineLayout g_two_pipeline_layout = nullptr;
WGPUBindGroup g_two_group = nullptr;
constexpr int kTwoKinds = 4;                  // PS2_RASTER_TWO=0 to 3
constexpr const char *kTwoNames[kTwoKinds] = {"cut-down", "plain memory", "two passes", "short reads"};
WGPUComputePipeline g_two_raster[kTwoKinds][2] = {};  // [PS2_RASTER_TWO][ONCE alone, with LITE]
WGPUComputePipeline g_fours_raster[2] = {};   // PS2_RASTER_TWO=3, the batches without ONCE: [the whole program, with LITE]
std::atomic<int> g_two{0};                    // the one asked for
int g_two_first = 0;                          // where the turns start again
int g_two_now = 0;                            // the one of this submit
std::atomic<bool> g_two_turns{false};
std::atomic<unsigned> g_errors{0};            // what the graphics library complained about so far (on_error)
unsigned g_two_errors = 0;                    // the count before the second set was made
#endif  // !PS2_DEKO

struct Command {
    Pipeline pipeline;
    std::uint32_t x, y;
    std::uint32_t param;
    bool mip = false;  // kRaster only: the batch carries a mipmap table, so it needs the draw program built with HAS_MIP (g_raster_mip)
    bool lite = false;  // kRaster only: every setup is a PSMCT32 frame without DATE/DATM/ATE/PABE/FBA/AEM (raster_lite can draw it)
    bool tc = false;    // kRaster only: lite, and the depth buffer is one 32-bit word per pixel (or untested): raster_tc can draw it
    bool once = false;  // kRaster only: a PSMCT32 frame whose depth buffer is one 32-bit word per pixel (or untested), whatever the flags (ONCE in gs.wgsl)
    bool packed = false;  // kUpload only: most of its texels are 4- or 8-bit, so it runs the program that writes those a word at a time (upload_packed in gs.wgsl)
};

// The program a draw command runs. A batch with a mipmap table runs the HAS_MIP program, and waits here, once, until it is built.
#ifdef PS2_DEKO
DkShader *pipeline_of(const Command &c) {
    if (c.mip && c.pipeline == kRaster && g_raster_mip_ok) return &g_raster_mip_shader;
    if (c.lite && c.pipeline == kRaster && (g_raster_lite_ok || g_raster_tc_ok)) {
        // PS2_RASTER_LITE: unset or 1 = the best variant that fits (tc, then lite); 0 = plain only; 2 = blocks of 300 pictures
        // alternate plain / lite; 3 = blocks cycle plain / lite / tc (the in-boot A/B at one GPU clock).
        static const int mode = [] { const std::string v = os::env("PS2_RASTER_LITE"); return v.empty() ? 1 : std::atoi(v.c_str()); }();  // config table, no bridge
        const std::uint64_t blk = g_presentlog_frames_fwd() / 300;
        if (mode == 1) {
            if (c.tc && g_raster_tc_ok) return &g_raster_tc_shader;
            if (g_raster_lite_ok) return &g_raster_lite_shader;
        } else if (mode == 2) {
            if ((blk & 1) && g_raster_lite_ok) return &g_raster_lite_shader;
        } else if (mode == 3) {
            if (blk % 3 == 1 && g_raster_lite_ok) return &g_raster_lite_shader;
            if (blk % 3 == 2 && c.tc && g_raster_tc_ok) return &g_raster_tc_shader;
        }
    }
    return &g_pipelines[c.pipeline];
}

#else
WGPUComputePipeline pipeline_of(const Command &c) {
    if (c.packed && g_upload_packed) return g_upload_packed;
    if (c.pipeline != kRaster) return g_pipelines[c.pipeline];
    if (!c.mip) {
        // PS2_RASTER_LITE: 0 the plain program for every batch, else the most cut-down one that fits (the Switch's setting of the same name).
        // They are built in the background; until then the plain one draws the same picture.
        if (!g_raster_cut_ready.load(std::memory_order_acquire)) return g_pipelines[kRaster];
        if (g_two_now && c.once)
            if (WGPUComputePipeline two = g_two_raster[g_two_now][c.tc]) return two;
        if (g_two_now == 3 && !c.once)
            if (WGPUComputePipeline fours = g_fours_raster[c.lite]) return fours;
        if (c.tc && g_raster_lite) return g_raster_lite;
        if (c.once && g_raster_once) return g_raster_once;
        return g_pipelines[kRaster];
    }
    if (!g_raster_mip_ready.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lock(g_raster_mip_lock);
        if (!g_raster_mip_ready.load(std::memory_order_acquire)) {
            const auto start = std::chrono::steady_clock::now();
            if (g_raster_mip_thread && g_raster_mip_thread->joinable()) g_raster_mip_thread->join();
            g_raster_mip_ready.store(true, std::memory_order_release);
            std::fprintf(stderr, "[gpu] waited %.0f ms for the mipmap draw program\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        }
    }
    return g_raster_mip ? g_raster_mip : g_pipelines[kRaster];
}

// Whether pipeline_of's answer is one of the second text's, which take their own group.
bool is_two(const Command &c, WGPUComputePipeline program) {
    return g_two_now && !c.mip && c.pipeline == kRaster && program == (c.once ? g_two_raster[g_two_now][c.tc] : g_two_now == 3 ? g_fours_raster[c.lite] : nullptr) && program;
}

// gs.wgsl for the draw programs alone. Atomic words are what the uploads need, whose threads share them; to a phone's chip they are slow,
// and so is a buffer that could be written while it is read. With ONCE a thread's pixel is its own, so memory can be plain words here, and
// what only the other programs write (palettes, copies, decoded textures) is read only. Empty when the text is not as expected.
// `plain` false: for the batches whose threads do share words (16-bit frames and the like): memory stays atomic, the rest is the same.
// `fours`: the records of the shapes and setups are read four words at a time (the second body of rec, sw and the *_load functions of
// gs.wgsl). A shape's record and its setup are 68 words, every thread reads most of them for every shape it draws, and they were a read
// each: a picture-wide rectangle, one shape, cost an Adreno 830 5 ms at 2x. Records lie on multiples of four words (flush_batch, place_shapes).
constexpr const char *kFours = R"(
@group(0) @binding(8) var<storage, read> fours: array<vec4<u32>>;
var<private> rec_now: array<vec4<u32>, 7>;
var<private> rec_head_of: u32 = 0xFFFFFFFFu;
var<private> rec_cover_of: u32 = 0xFFFFFFFFu;
var<private> rec_all_of: u32 = 0xFFFFFFFFu;
var<private> setup_now: array<vec4<u32>, 10>;
var<private> setup_head_of: u32 = 0xFFFFFFFFu;
var<private> setup_all_of: u32 = 0xFFFFFFFFu;
fn rec_load_head(p: u32) {
    if (rec_head_of == p) {
        return;
    }
    rec_now[0] = fours[p >> 2u];
    rec_head_of = p;
    rec_cover_of = 0xFFFFFFFFu;
    rec_all_of = 0xFFFFFFFFu;
}
fn rec_load_cover(p: u32) {
    rec_load_head(p);
    if (rec_cover_of == p) {
        return;
    }
    let at = p >> 2u;
    rec_now[1] = fours[at + 1u];
    rec_now[2] = fours[at + 2u];
    rec_now[6] = fours[at + 6u];
    rec_cover_of = p;
}
fn rec_load(p: u32) {
    rec_load_cover(p);
    if (rec_all_of == p) {
        return;
    }
    let at = p >> 2u;
    rec_now[3] = fours[at + 3u];
    rec_now[4] = fours[at + 4u];
    rec_now[5] = fours[at + 5u];
    rec_all_of = p;
}
fn setup_load_head(at: u32) {
    if (setup_head_of == at) {
        return;
    }
    let f = at >> 2u;
    setup_now[0] = fours[f];
    setup_now[1] = fours[f + 1u];
    setup_now[2] = fours[f + 2u];
    setup_now[5] = fours[f + 5u];
    setup_head_of = at;
    setup_all_of = 0xFFFFFFFFu;
}
fn setup_load_all(at: u32) {
    setup_load_head(at);
    if (setup_all_of == at) {
        return;
    }
    let f = at >> 2u;
    setup_now[3] = fours[f + 3u];
    setup_now[4] = fours[f + 4u];
    setup_now[6] = fours[f + 6u];
    setup_now[7] = fours[f + 7u];
    setup_now[8] = fours[f + 8u];
    setup_now[9] = fours[f + 9u];
    setup_all_of = at;
}
fn rec(p: u32, n: u32) -> u32 { return rec_now[n >> 2u][n & 3u]; }
fn sw(at: u32, n: u32) -> u32 { return setup_now[n >> 2u][n & 3u]; }
)";
std::string two_shader(const char *text, bool plain, bool fours) {
    std::string t(text);
    const auto swap = [&t](const char *from, const char *to) {
        const std::size_t at = t.find(from);
        if (at == std::string::npos) return false;
        t.replace(at, std::strlen(from), to);
        return true;
    };
    bool ok = swap("var<storage, read_write> clut:", "var<storage, read> clut:") && swap("var<storage, read_write> scratch:", "var<storage, read> scratch:") &&
              swap("var<storage, read_write> decoded:", "var<storage, read> decoded:");
    if (plain)
        ok = ok && swap("var<storage, read_write> vram: array<atomic<u32>>;", "var<storage, read_write> vram: array<u32>;") && swap("{ return atomicLoad(&vram[w]); }", "{ return vram[w]; }") &&
             swap("{ atomicStore(&vram[w], v); }", "{ vram[w] = v; }") && swap("{ atomicXor(&vram[w], bits); }", "{ vram[w] = vram[w] ^ bits; }");
    if (fours && ok) {
        const std::size_t from = t.find("//[records\n"), to = t.find("//records]");
        ok = from != std::string::npos && to != std::string::npos && from < to;
        if (ok) t.replace(from, to - from, kFours);
    }
    for (std::size_t from; ok && (from = t.find("//[not for drawing")) != std::string::npos;) {
        const std::size_t to = t.find("//]", from);
        if (to == std::string::npos) ok = false;
        else t.erase(from, to + 3 - from);
    }
    return ok ? t : std::string();
}

#endif  // PS2_DEKO
struct CommandInfo {
    std::size_t index;
    std::uint32_t values[8];
};
std::vector<CommandInfo> g_command_info;

// PS2_HITCH_LOG=<ms>: what the graphics chip was given between two pictures (commands and workgroups per kind, bytes of data), kept for the
// last few pictures, so a slow hand-over can say what the chip was busy with (the Intel driver has no timestamp queries here).
struct HitchWork {
    std::uint32_t commands[16] = {};
    std::uint64_t groups[16] = {};
    std::uint64_t arena_bytes = 0;
    std::uint32_t submits = 0;
};
HitchWork g_hitch_now, g_hitch_before[3];

// PS2_GPU_BENCH=<vblank>,<reps>: measuring aid (docs/speed.md, "Measuring the chip"). Keeps the chip work of the frame ending at that vblank, then replays it
// many times from the same starting memory and times it, kind of work by kind of work and drawing run by drawing run.
struct BenchInfo {
    std::size_t index = 0;
    std::uint32_t prims = 0, tiles = 0, entries = 0, snapshot = 0;
    std::uint32_t kinds[4] = {};  // triangles, sprites, lines, points
    std::uint32_t textured = 0, blended = 0, ztest = 0, zwrite = 0, atest = 0, bilinear = 0, fog = 0, date = 0;
    std::uint32_t fpsm = 0, tpsm = 0, setups = 0;
    double area = 0, bbox = 0;  // pixels the shapes cover (triangles: from their area, sprites: the rectangle) and pixels in their bounding boxes
};
struct BenchSubmit {
    std::vector<Command> commands;
    std::vector<std::uint32_t> params, arena;
    std::vector<BenchInfo> info;
};
struct Bench {
    bool configured = false, capturing = false, done = false;
    std::uint64_t vblank = 0, reps = 20;
    std::vector<BenchSubmit> subs;
    WGPUBuffer vram_copy = nullptr;
} g_bench;
std::vector<BenchInfo> g_bench_info;
std::uint64_t g_vblanks = 0;

// PS2_BATCH_LOG=1: once per frame, why the drawing batches ended (docs/speed.md, "The arena dip")
enum Why { kWhyKey, kWhyTexel, kWhyUnder, kWhyOverlap, kWhyZ, kWhyUpload, kWhyClut, kWhyCopy, kWhySize, kWhyFlush,
kWhyRoute,
kWhys };
const char *const kWhyName[kWhys] = {"buffers", "texel", "drawn-under", "overlap", "depth", "upload", "palette", "copy", "size", "other"
, "route"
};
Why g_why = kWhyFlush;
std::uint32_t g_why_runs[kWhys] = {}, g_why_prims[kWhys] = {};
const bool g_batch_log = std::getenv("PS2_BATCH_LOG") != nullptr;
const unsigned long long g_batch_log_frame = std::getenv("PS2_BATCH_LOG") ? std::strtoull(std::getenv("PS2_BATCH_LOG"), nullptr, 10) : 0;  // >1: print every "drawn-under" end of that frame
// PS2_GPU_WGPU_TIME=<frames>: the drawing thread's time inside each kind of wgpu call (wall clock, so the waits show as waits), and the
// calls, per frame, printed every <frames> vblanks (default 300). Off: one predictable branch per call site.
namespace wt {
enum Kind { kEncoder, kBeginPass, kSetPipeline, kSetGroup, kDispatch, kEndPass, kRenderPass, kFinish, kSubmit, kWrite, kPoll, kAcquire, kPresent,
            kWait, kCopy, kDrain, kKinds };
const char *const kName[kKinds] = {"create encoder", "begin compute pass", "set pipeline", "set bind group", "dispatch", "end compute pass", "present pass encode",
                                   "finish", "submit", "write buffer", "poll", "acquire (wait)", "present", "read-back waits", "copy/map other",
                                   "waiting for the submit thread"};
std::uint64_t g_post_ns = 0, g_post_jobs = 0;  // the submit thread's totals at the block's start (post::State)
bool post_totals(std::uint64_t &ns, std::uint64_t &jobs);
const unsigned g_every = [] {
    const char *v = std::getenv("PS2_GPU_WGPU_TIME");
    return v ? std::max(1u, static_cast<unsigned>(std::strtoul(v, nullptr, 10) ? std::strtoul(v, nullptr, 10) : 300)) : 0u;
}();
const bool g_on = g_every != 0;
std::uint64_t g_ns[kKinds] = {}, g_cpu[kKinds] = {}, g_calls[kKinds] = {}, g_bytes = 0, g_frames = 0, g_submits = 0;
std::chrono::steady_clock::time_point g_since;
double g_cpu_since = 0;
// The thread's own processor clock for the calls that may wait (not per dispatch: the clock costs a little): on Windows the thread's
// cycle counter, which counts at the time-stamp counter's rate (calibrated against the wall clock below), elsewhere CLOCK_THREAD_CPUTIME_ID in ns.
#if defined(_WIN32) && defined(__x86_64__)
extern "C" __declspec(dllimport) int __stdcall QueryThreadCycleTime(void *thread, unsigned long long *cycles);
extern "C" __declspec(dllimport) void *__stdcall GetCurrentThread();
std::uint64_t cpu_ticks() {
    unsigned long long c = 0;
    QueryThreadCycleTime(GetCurrentThread(), &c);
    return c;
}
double ticks_per_ns() {  // the time-stamp counter against the wall clock, measured once over 50 ms
    static const double rate = [] {
        const auto t0 = std::chrono::steady_clock::now();
        const std::uint64_t c0 = __builtin_ia32_rdtsc();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const std::uint64_t c1 = __builtin_ia32_rdtsc();
        return static_cast<double>(c1 - c0) / static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
    }();
    return rate;
}
#elif defined(CLOCK_THREAD_CPUTIME_ID)
std::uint64_t cpu_ticks() {
    timespec t{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return static_cast<std::uint64_t>(t.tv_sec) * 1000000000ull + static_cast<std::uint64_t>(t.tv_nsec);
}
double ticks_per_ns() { return 1.0; }
#else
std::uint64_t cpu_ticks() { return 0; }
double ticks_per_ns() { return 1.0; }
#endif
constexpr bool kClocked[kKinds] = {false, false, false, false, false, true, true, true, true, true, true, true, true, true, true, true};
struct Scope {
    Kind kind;
    std::chrono::steady_clock::time_point from;
    std::uint64_t cpu_from = 0;
    explicit Scope(Kind k) : kind(k) {
        if (!g_on) return;
        from = std::chrono::steady_clock::now();
        if (kClocked[k]) cpu_from = cpu_ticks();
    }
    ~Scope() {
        if (!g_on) return;
        if (kClocked[kind]) g_cpu[kind] += cpu_ticks() - cpu_from;
        g_ns[kind] += static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - from).count());
        ++g_calls[kind];
    }
};
void restart() {
    for (int k = 0; k < kKinds; ++k) g_ns[k] = g_cpu[k] = g_calls[k] = 0;
    g_bytes = g_submits = 0;
    g_since = std::chrono::steady_clock::now();
    g_cpu_since = ps2::hitch::thread_cpu_ms();
    post_totals(g_post_ns, g_post_jobs);
}
// One line per block: wall ms a vblank, the thread's processor ms a vblank (GetThreadTimes / CLOCK_THREAD_CPUTIME_ID), and per kind of call
// "wall/processor ms (calls)" a vblank; the processor part only for the calls that may wait. Own work = thread processor ms - the calls' processor ms.
void frame() {
    if (!g_on) return;
    ++g_frames;
    if (g_frames <= g_every) {  // the first block only starts the clock: start-up and warm-up are left out
        if (g_frames == g_every) ticks_per_ns(), restart();
        return;
    }
    if (g_frames % g_every) return;
    const double f = g_every, wall = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - g_since).count() / f;
    const double thread = (ps2::hitch::thread_cpu_ms() - g_cpu_since) / f, rate = ticks_per_ns();
    double sum = 0, sum_cpu = 0;
    for (int k = 0; k < kKinds; ++k) {
        sum += static_cast<double>(g_ns[k]) / 1e6 / f;
        sum_cpu += kClocked[k] ? static_cast<double>(g_cpu[k]) / rate / 1e6 / f : static_cast<double>(g_ns[k]) / 1e6 / f;
    }
    std::fprintf(stderr, "[wgpu-time] %u vblanks: %.2f ms a vblank, thread processor %.2f ms, in wgpu %.3f ms (processor %.3f), own work %.2f ms, %.1f submits, %.0f KiB written;",
                 g_every, wall, thread, sum, sum_cpu, thread - sum_cpu, static_cast<double>(g_submits) / f, static_cast<double>(g_bytes) / 1024.0 / f);
    for (int k = 0; k < kKinds; ++k) {
        if (!g_calls[k]) continue;
        if (kClocked[k]) std::fprintf(stderr, " %s %.3f/%.3f ms (%.1f),", kName[k], static_cast<double>(g_ns[k]) / 1e6 / f, static_cast<double>(g_cpu[k]) / rate / 1e6 / f, static_cast<double>(g_calls[k]) / f);
        else std::fprintf(stderr, " %s %.3f ms (%.1f),", kName[k], static_cast<double>(g_ns[k]) / 1e6 / f, static_cast<double>(g_calls[k]) / f);
    }
    std::uint64_t post_ns = 0, post_jobs = 0;
    if (post_totals(post_ns, post_jobs))
        std::fprintf(stderr, " on the submit thread %.3f ms (%.1f jobs: writes, finish, submit, poll, present)", static_cast<double>(post_ns - g_post_ns) / 1e6 / f,
                     static_cast<double>(post_jobs - g_post_jobs) / f);
    std::fprintf(stderr, "\n");
    restart();
}
inline void write(WGPUQueue queue, WGPUBuffer buffer, std::uint64_t offset, const void *data, std::size_t size) {
    Scope s(kWrite);
    if (g_on) g_bytes += size;
#ifdef PS2_DEKO
        (void)queue;
        if (buffer && data && size) std::memcpy(static_cast<DkBuf *>(buffer)->cpu + offset, data, size);
#else
    wgpuQueueWriteBuffer(queue, buffer, offset, data, size);
#endif
}
}  // namespace wt

std::FILE *g_profile_out = nullptr;
std::uint64_t g_profile_from = 0, g_profile_to = 0;
WGPUQuerySet g_profile_queries = nullptr;
WGPUBuffer g_profile_resolve = nullptr, g_profile_read = nullptr;

// PS2_GPU_STAGES=<refreshes>: once in that many refreshes, two of them are timed on the graphics chip a step at a time, and the log gets what each
// kind of work cost ([chip] lines). Those two wait for the chip, a hitch of a picture or so. With the speed log on a phone it is on (1200), 0 is off.
// g_stages_now changes only at the end of a submit, so all of a submit's commands are noted or none.
#ifndef PS2_DEKO
std::uint64_t g_stages_every = 0, g_stages_next = 0, g_stages_from = 0;
bool g_stages_now = false;
struct StageCost {
    std::uint64_t ns = 0, count = 0, shapes = 0, tiles = 0;
};
StageCost g_stage_kind[kPipelines], g_stage_card;
std::map<std::string, StageCost> g_stage_raster;  // the draw commands by what they draw and with which program
bool noting_commands() { return g_profile_out || g_stages_now; }
#else
bool noting_commands() { return g_profile_out != nullptr; }
#endif

std::vector<Command> g_commands;
std::vector<std::array<std::uint32_t, kParamStride / 4>> g_param_records;
struct Arena {
    std::unique_ptr<std::uint32_t[]> words;
    std::size_t used = 0, capacity = 0;

    std::uint32_t *grow(std::size_t count) {
        if (used + count > capacity) {
            std::size_t next = std::max<std::size_t>(capacity * 2, 1u << 20);
            while (next < used + count) next *= 2;
            auto bigger = std::make_unique_for_overwrite<std::uint32_t[]>(next);
            if (used) std::memcpy(bigger.get(), words.get(), used * 4);
            words = std::move(bigger);
            capacity = next;
        }
        std::uint32_t *at = words.get() + used;
        used += count;
        return at;
    }
    std::size_t size() const { return used; }
    bool empty() const { return !used; }
    void clear() { used = 0; }
    std::uint32_t *data() { return words.get(); }
    std::uint32_t &operator[](std::size_t i) { return words[i]; }
} g_arena;
std::uint32_t g_clut_slot = 0, g_clut_loads = 0, g_texflushes = 0;
std::uint32_t g_setup_serials = 0;  // numbers the rebuilds of g_setup_cache

struct Image {
    bool active = false;
    std::uint32_t dbp = 0, dbw = 0, dpsm = 0, dsax = 0, dsay = 0, rrw = 0, total = 0, done = 0, bpp = 32, lead_bits = 0, id = 0;
    std::vector<std::uint8_t> pending;
} g_image;
std::uint32_t g_image_ids = 0;

struct Range {
    std::uint64_t lo = ~0ull, hi = 0;
    bool overlaps(std::uint64_t a, std::uint64_t b) const { return lo < b && a < hi; }
    void add(std::uint64_t a, std::uint64_t b) {
        lo = std::min(lo, a);
        hi = std::max(hi, b);
    }
};

using tiles::Words;

// The shape records of the frame, in the order the batches were flushed, followed by the records of the open batch. draw() writes a record here once
// and the chip reads it from here: at submit this array goes into the data buffer right after the arena (place_shapes), so the records are not copied
// into the arena at flush any more. The open batch sees only its own records (`data()`, `size()` count from `begin`).
// The tile helper reads the records of the batches it builds while this thread goes on appending; when the array has to move to grow, the old block is
// kept until the next submit, where every job is finished (`retired`).
struct Shapes {
    Words words;
    std::size_t begin = 0;  // the first word of the open batch
    std::vector<std::unique_ptr<std::uint32_t[]>> retired;

    void append(const std::uint32_t *from, std::size_t count) {
        if (words.used + count > words.capacity) {
            std::size_t next = std::max<std::size_t>(words.capacity * 2, 1u << 20);
            while (next < words.used + count) next *= 2;
            auto bigger = std::make_unique_for_overwrite<std::uint32_t[]>(next);
            if (words.used) std::memcpy(bigger.get(), words.words.get(), words.used * 4);
            if (tiles::backlog()) retired.push_back(std::move(words.words));  // a job may still read the old block: keep it until submit
            words.words = std::move(bigger);
            words.capacity = next;
        }
        std::memcpy(words.words.get() + words.used, from, count * 4);
        words.used += count;
    }
    // the open batch
    std::size_t size() const { return words.used - begin; }
    bool empty() const { return words.used == begin; }
    std::uint32_t *data() { return words.data() + begin; }
    const std::uint32_t *data() const { return words.data() + begin; }
    std::uint32_t &operator[](std::size_t i) { return words[begin + i]; }
    const std::uint32_t &operator[](std::size_t i) const { return words[begin + i]; }
    void clear() { words.used = begin; }  // drops the open batch's records (a batch the card took, a test)
    // flush: the open batch's records stay for the chip; returns their first word
    std::uint32_t commit() {
        const std::size_t at = begin;
        begin = words.used;
        return static_cast<std::uint32_t>(at);
    }
    // submit, once every tile job is finished: the flushed records have been uploaded; the open batch's (if any) move to the front
    void restart() {
        const std::size_t open = size();
        if (open && begin) std::memmove(words.data(), words.data() + begin, open * 4);
        words.used = open;
        begin = 0;
        retired.clear();
    }
} g_shapes;
std::vector<std::uint32_t> g_shape_params;  // the parameter records of this submit's raster commands: word 1 (the records' offset) gets the arena's size added at submit

// The submit thread. wgpu's part of a submit is the same work every frame: copying the frame's data into its staging memory
// (wgpuQueueWriteBuffer, 5 to 8 MB a frame in the fights), turning the recorded commands into the backend's command list
// (wgpuCommandEncoderFinish), the submit, and the present. On Direct3D 12 that is 1.5 to 2.5 ms of the drawing thread a frame. This
// thread does it instead, while the drawing thread goes on with the next frame: submit() records the commands and hands the encoder over,
// with the frame's arena, shape records and parameter records (swapped, not copied), and the surface texture to present.
// Exactness: the queue sees the same operations in the same order. Only one hand-over is in flight, and every other queue or surface
// operation (a buffer write, a read-back, the next acquire, a resize) waits for it first (drain()), so nothing can slip in between.
// PS2_GPU_SUBMIT_THREAD=1 turns it on (off by default, see mode()). Always off in the browser build, with the card path, and with the
// diagnostics that time the present (PS2_PRESENT_LOG, PS2_HITCH_LOG).
namespace post {
struct Job {
    WGPUCommandEncoder enc = nullptr;
    WGPUTexture texture = nullptr;  // present this surface texture after the submit (with its view)
    WGPUTextureView view = nullptr;
    WGPUBuffer data = nullptr, params = nullptr;
    std::uint32_t timed = 0;  // the measurement's place in the ring
    bool measure = false, writes = false;  // writes: the job writes the arena, shape and parameter records first
    bool blit = false;                     // and before them present()'s picture parameters
    std::uint32_t blit_words[8] = {};
    Arena arena;
    Words shapes;
    std::size_t shape_words = 0;
    std::vector<std::array<std::uint32_t, kParamStride / 4>> records;
};
struct State {
    std::mutex mutex;
    std::condition_variable cv;
    bool busy = false;
    Job job;
    std::atomic<std::uint64_t> ns{0}, jobs{0};  // the thread's time in jobs, for PS2_GPU_WGPU_TIME
};
State *g_state = nullptr;  // made at the first hand-over and never freed (a detached thread may still wait on it at exit)
void drain();
WGPUTexture g_present_texture = nullptr;  // present() sets it around submit(view): the texture the job presents and releases
bool g_presented_async = false;           // the last submit() handed its picture over: the job presents it
std::uint32_t g_blit[8] = {};             // present()'s picture parameters for the present pass, written by the next submit
bool g_blit_pending = false;
// 0 off, 1 everything on the submit thread, 2 the writes stay on the drawing thread. Off by default on Windows and macOS: on a laptop with Intel graphics it frees
// the drawing thread but costs the emulation thread 1 to 2 ms a frame (two fast cores, now four busy threads), and Silent Hill 2, held by that
// thread, lost 1.5 % with it on (the God of War fights, held by the chip, gained 0.5 to 1 %). On by default on Linux (measured on a 16-thread
// desktop in a window, limit off: God of War ship +14 %, film +7 %, Silent Hill 2 a tie); PS2_GPU_SUBMIT_THREAD=0 turns it off there.
int mode() {
#if defined(__EMSCRIPTEN__) || defined(PS2_DEKO) || defined(PS2_WGPU_DAWN)
    return 0;  // Dawn: its Tick is itself a submission point (pump calls it), so a second thread submitting races it ("Concurrent buffer operations are not allowed" at Queue.Submit, then a driver crash on the S25's Adreno, frame 3 of the first w5 run); submits stay on the drawing thread, as in the browser build
#else
    static const int m = [] {
        const char *v = std::getenv("PS2_GPU_SUBMIT_THREAD");
        if (std::getenv("PS2_PRESENT_LOG")) return 0;
#ifdef __linux__
        const int def = 1;
#else
        const int def = 0;
#endif
        const int r = v ? std::atoi(v) : def;
        if (r != 0 && !v) std::fprintf(stderr, "[gpu] submit thread on by default (PS2_GPU_SUBMIT_THREAD=0 turns it off)\n");
        return r;
    }();
    return m;
#endif
}
bool enabled() { return mode() != 0; }
}  // namespace post

struct Batch {
    Shapes &prims = g_shapes;
    std::vector<std::uint32_t> setups;
    std::vector<std::uint32_t> mips;  // kMipWords per setup, the same index as `setups` (make_mip)
    bool any_mip = false;             // a setup of the batch has mipmap words that are not zero: the table goes to the chip
    std::uint32_t setup_serial = 0;  // the cache serial of the setup that is the last one of `setups`; 0: none (see draw)
    std::uint64_t key = ~0ull;
    int minx = 1 << 30, miny = 1 << 30, maxx = -1, maxy = -1;
    std::uint32_t fbp = 0, fbw = 0, fpsm = 0, zbp = 0, zpsm = 0;
    bool zte = false, zwrite = false;
    int route = 0;  // 1 when the card path draws this batch, else the painter
    std::uint32_t texflushes = 0;
    int rx0 = 0, ry0 = 0, rx1 = -2, ry1 = -2;
    Range fb_range, z_range;
} g_batch;

struct SetupCache {
    std::uint32_t generation = ~0u, clut = ~0u, serial = 0;
    std::uint64_t attr = ~0ull;
    std::uint32_t setup[kSetupWords] = {};
    std::uint32_t mip[kMipWords] = {};
    std::uint32_t mip_top = 0;  // the highest mip level a pixel of this setup can read (make_mip); 0: only the base texture
    std::uint32_t flags = 0;
    std::uint64_t key = 0;
    Range tex;
    int route = 0;  // hw::live_route of this setup: 0 painter, 1 card, 2 either
    int look = -1;  // hw::live_look of this setup
    bool waits = false;  // routed to the painter only because a pipeline was still being made: ask again when one finishes
    std::uint64_t ready_seen = 0;
} g_setup_cache;

struct PreOp {
    bool clut = false;
    std::uint32_t rec[12] = {};
    Range range;
    std::uint32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0, image = 0;
};

bool uploads_overlap(const PreOp &a, const PreOp &b) {
    if (a.image && a.image == b.image) return false;
    if (!a.range.overlaps(b.range.lo, b.range.hi)) return false;
    if (a.rec[0] != b.rec[0] || a.rec[1] != b.rec[1] || a.rec[2] != b.rec[2]) return true;
    return a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1;
}

// Uploads and CLUT loads run before the pending primitive batch unless they touch memory it reads or writes.
std::vector<PreOp> g_pre;
std::vector<Range> g_batch_reads;

// The words of graphics memory that the sprites of the open batch write, one bit per 32-bit word. The page and box tests that cut a batch
// before a shape that reads what the batch draws are all that most shapes need, but a sprite that reads memory in another layout than the frame (Metal
// Gear Solid 3 expands 8-bit indices in place into 32-bit pixels, 7,168 sprites of 16 pixels per frame) touches the same pages as the sprites before it
// and almost never the same words. The set is built when the first such sprite asks (from every shape of the batch, which must all be small sprites)
// and then grows with each sprite that joins; state 2 means a shape the set cannot hold is in the batch, and then the old tests decide alone.
struct Exact {
    std::vector<std::uint64_t> written;
    std::vector<std::uint32_t> dirty;  // the parts of `written` that are not zero, so a reset does not clear 128 KB
    int state = 0;                     // 0 not built, 1 holds every shape of the batch, 2 cannot
    Range reads;                       // state 1: the range of bytes that the reads of the region-repeat sprites of the batch span (what their snapshot has to cover)
    bool reads_ok = true;              // false when one of those sprites cannot be listed: the snapshot then takes the whole texture
    Range pending;                     // the reads of the sprite exact_clear just allowed, until exact_follow has seen it appended
    bool pending_valid = false;
    std::uint32_t tests = 0, merged = 0, hazards = 0, refused = 0;  // PS2_BATCH_LOG: sprites asked, joined, kept out by a real overlap, kept out because no exact set could be made
    std::uint64_t ns[2] = {};                                         // PS2_BATCH_LOG: processor time spent asking (exact_clear) and following (exact_follow)
} g_exact;

// Adds the time of its scope to g_exact.ns[which] when PS2_BATCH_LOG is on.
struct ExactTimer {
    bool on;
    int which;
    std::chrono::steady_clock::time_point start;
    explicit ExactTimer(int w);
    ~ExactTimer();
};
std::vector<std::uint32_t> g_swizzle;  // the processor's copy of the shader's address tables (swizzle_tables)

ExactTimer::ExactTimer(int w) : on(g_batch_log), which(w), start(g_batch_log ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{}) {}
ExactTimer::~ExactTimer() {
    if (on) {
        const auto d = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
        g_exact.ns[which] += d;
    }
}

void exact_reset() {
    for (const std::uint32_t i : g_exact.dirty) g_exact.written[i] = 0;
    g_exact.dirty.clear();
    g_exact.state = 0;
    g_exact.reads = Range{};
    g_exact.reads_ok = true;
    g_exact.pending_valid = false;
}

// The shader's addr() (gs.wgsl) for the format words `f` of a setup (fmt_words): the word of graphics memory that texel or pixel (x, y) lives in.
std::uint32_t word_at(const std::uint32_t *f, std::uint32_t x, std::uint32_t y) {
    const std::uint32_t pws = f[3] & 15u, phs = (f[3] >> 4) & 15u, nbit = (f[3] >> 10) & 1u;
    const std::uint32_t n = g_swizzle[f[2] + ((y & ((1u << phs) - 1u)) << pws) + (x & ((1u << pws) - 1u))];
    const std::uint32_t a = f[0] + ((x >> pws) + (y >> phs) * f[1]) * 8192u + (n >> nbit);
    return (a & 0x3FFFFFu) >> 2;
}

constexpr std::uint32_t kExactPixels = 1024;  // the largest sprite whose pixels are listed word by word, and the most texels one sprite is asked about

// The whole texel coordinates (before the wrap mode, `lo` to `hi` on each axis) that the pixels of a sprite can read, worked out the way the draw program does it
// (shade_at, sample in gs.wgsl): a pixel's position is x + j / SCALE (upscaled, moved back by (1 - 1 / SCALE) / 2), the texture coordinate is linear in it, a nearest read takes floor(u) and a bilinear one the
// four texels from floor(u - 0.5) on. A texel more on each side only where the 32-bit float arithmetic of the draw program may not give exactly the number worked out here: in
// the plain case (texture coordinates in 12.4 fixed point, a sprite whose width in pixels is a power of two) every step is exact and a coordinate that lies on a texel edge
// (the usual half-texel offset of a bilinear sprite) is not widened, so the sprite does not touch the row above it.
bool sprite_taps(const std::uint32_t *rec, const std::uint32_t *setup, int minx, int miny, int maxx, int maxy, int lo[2], int hi[2]) {
    if ((rec[1] & kKindMask) != 1 || !(setup[0] & 2u)) return false;
    const bool fst = setup[0] & 16u, bilinear = setup[0] & 16384u;
    float f[4], uv[6];
    std::memcpy(f, rec + 4, sizeof f);
    std::memcpy(uv, rec + 15, sizeof uv);
    const double samples = static_cast<double>(g_scale);
    for (int axis = 0; axis < 2; ++axis) {
        const double origin = f[axis], d = f[2 + axis], a = uv[axis], b = uv[3 + axis];
        const int from = axis ? miny : minx, to = axis ? maxy : maxx;
        double k = 1.0 / 16.0;
        bool exact = true;
        if (!fst) {
            double q = uv[5];
            if (q == 0.0) q = 1.0;
            k = static_cast<double>(1u << (axis ? (setup[15] >> 8) : (setup[15] & 0xFFu))) / q;
            exact = false;
        }
        int exponent;
        if (!(std::fabs(d) < 4096.0) || (d != 0.0 && std::frexp(std::fabs(d), &exponent) != 0.5) || to - from > 63 || !(std::fabs(a) < 32768.0) || !(std::fabs(b) < 32768.0) || (g_scale != 1 && g_scale != 2)) exact = false;
        const auto at = [&](double p) { return (a + (b - a) * (d != 0.0 ? (p - origin) / d : 0.0)) * k; };
        // upscaled, a sample stands for the centre of its place less half a pixel (shade_at), up to (1 - 1 / SCALE) / 2 before x
        const double centre = g_scale > 1 ? 0.5 / samples - 0.5 : 0.0;
        double u0 = at(static_cast<double>(from) + centre), u1 = at(static_cast<double>(to) + (samples - 1.0) / samples);
        if (u0 > u1) std::swap(u0, u1);
        const double m = exact ? 0.0 : 1.0 / 64.0;
        if (!(std::fabs(u0) < 1e6) || !(std::fabs(u1) < 1e6)) return false;
        int l = static_cast<int>(std::floor(u0 - m)), h = static_cast<int>(std::floor(u1 + m));
        if (bilinear) {
            l = std::min(l, static_cast<int>(std::floor(u0 - 0.5 - m)));
            h = std::max(h, static_cast<int>(std::floor(u1 - 0.5 + m)) + 1);
        }
        lo[axis] = l;
        hi[axis] = h;
    }
    return true;
}

// The coordinates one axis reaches through the wrap mode (the shader's wrap_coord) when the whole coordinates `a` to `b` are asked for. False when there would be more than 32.
bool tap_axis(std::uint32_t mode, int a, int b, int size, std::uint32_t minv, std::uint32_t maxv, int *out, int &n) {
    n = 0;
    if (b - a > 31 || (mode == 2 && maxv < minv)) return false;
    for (int t = a; t <= b; ++t) {
        int r;
        switch (mode) {
        case 0: r = t & (size - 1); break;
        case 1: r = std::clamp(t, 0, size - 1); break;
        case 2: r = std::clamp(t, static_cast<int>(minv), static_cast<int>(maxv)); break;
        default: r = static_cast<int>((static_cast<std::uint32_t>(t) & minv) | maxv); break;
        }
        bool seen = false;
        for (int i = 0; i < n && !seen; ++i) seen = out[i] == r;
        if (!seen) out[n++] = r;
    }
    return true;
}

// Calls visit(word) for every word of graphics memory that the texture reads of a sprite can touch (the same word may come more than once). False, with nothing
// visited, when they cannot be listed: not a sprite, not textured, or more than kExactPixels texels.
template <typename Visit>
bool sprite_reads(const std::uint32_t *rec, const std::uint32_t *setup, int minx, int miny, int maxx, int maxy, Visit visit) {
    if (g_swizzle.empty()) return false;
    int lo[2], hi[2], us[32], vs[32], nu, nv;
    if (!sprite_taps(rec, setup, minx, miny, maxx, maxy, lo, hi) ||
        !tap_axis((setup[7] >> 24) & 3u, lo[0], hi[0], 1 << (setup[15] & 0xFFu), setup[18] & 0xFFFFu, setup[18] >> 16, us, nu) ||
        !tap_axis((setup[7] >> 26) & 3u, lo[1], hi[1], 1 << (setup[15] >> 8), setup[19] & 0xFFFFu, setup[19] >> 16, vs, nv) || nu * nv > static_cast<int>(kExactPixels))
        return false;
    for (int j = 0; j < nv; ++j)
        for (int i = 0; i < nu; ++i) visit(word_at(setup + 25, static_cast<std::uint32_t>(us[i]), static_cast<std::uint32_t>(vs[j])));
    return true;
}

// A textured sprite whose draw program reads (u & MINU) | MAXU on an axis: the range its reads span is not the range of its corners.
bool region_repeat(const std::uint32_t *setup) { return (setup[0] & 2u) && ((((setup[7] >> 24) & 3u) == 3u) || (((setup[7] >> 26) & 3u) == 3u)); }

// The words from the first to the last that the texture reads of a sprite can touch, as a range of bytes; false when they cannot be listed.
bool sprite_read_range(const std::uint32_t *rec, const std::uint32_t *setup, int minx, int miny, int maxx, int maxy, Range &out) {
    std::uint32_t first = ~0u, last = 0;
    if (!sprite_reads(rec, setup, minx, miny, maxx, maxy, [&](std::uint32_t word) {
            first = std::min(first, word);
            last = std::max(last, word);
        }))
        return false;
    out = Range{};
    out.add(static_cast<std::uint64_t>(first) * 4, static_cast<std::uint64_t>(last) * 4 + 4);
    return true;
}

// Adds the words a sprite of the batch writes in the frame (every pixel of its box). False when the shape is no sprite, is larger than kExactPixels, or the frame is not a
// colour format. The depth buffer is not listed: a read that comes near it cuts the batch by pages (draw).
bool exact_add(const std::uint32_t *rec, const std::uint32_t *setup) {
    const std::uint32_t fpsm = setup[3];
    if ((rec[1] & kKindMask) != 1 || (fpsm != PSMCT32 && fpsm != PSMCT24 && fpsm != PSMCT16 && fpsm != PSMCT16S)) return false;
    const std::uint32_t x0 = rec[2] & 0xFFFFu, y0 = rec[2] >> 16, x1 = rec[3] & 0xFFFFu, y1 = rec[3] >> 16;
    if (x1 < x0 || y1 < y0 || static_cast<std::uint64_t>(x1 - x0 + 1) * (y1 - y0 + 1) > kExactPixels) return false;
    Exact &e = g_exact;
    for (std::uint32_t y = y0; y <= y1; ++y)
        for (std::uint32_t x = x0; x <= x1; ++x) {
            const std::uint32_t word = word_at(setup + 30, x, y);
            std::uint64_t &part = e.written[word >> 6];
            if (!part) e.dirty.push_back(word >> 6);
            part |= 1ull << (word & 63u);
        }
    return true;
}

void exact_fail() {
    exact_reset();
    g_exact.state = 2;
}

// Adds a region-repeat sprite's reads to the range the batch's snapshot has to cover; with `known` the range was just worked out by exact_clear.
void exact_reads(const std::uint32_t *rec, const std::uint32_t *setup, bool known) {
    Exact &e = g_exact;
    if (!region_repeat(setup)) return;
    Range r;
    if (known) r = e.pending;
    else if (!sprite_read_range(rec, setup, static_cast<int>(rec[2] & 0xFFFFu), static_cast<int>(rec[2] >> 16), static_cast<int>(rec[3] & 0xFFFFu), static_cast<int>(rec[3] >> 16), r)) {
        e.reads_ok = false;
        return;
    }
    e.reads.add(r.lo, r.hi);
}

// Called after a shape joined the batch: the set follows it, or is given up for this batch.
void exact_follow(const std::uint32_t *rec, const std::uint32_t *setup) {
    Exact &e = g_exact;
    const bool known = e.pending_valid;
    e.pending_valid = false;
    if (e.state != 1) return;
    const ExactTimer timer(1);
    if (!exact_add(rec, setup)) exact_fail();
    else exact_reads(rec, setup, known);
}

// True when the sprite about to join the batch (`rec` with its box, before it is appended) reads no word that a shape of the batch writes in the frame, so that every read of
// the batch copy is also what the shapes in drawing order would have read; `reads` is the range of bytes its reads span. False means a word is shared, or "cannot say": the old
// tests decide. (The depth buffer is judged by pages by the caller.)
bool exact_clear(const std::uint32_t *rec, const std::uint32_t *setup, int minx, int miny, int maxx, int maxy, Range &reads) {
    Exact &e = g_exact;
    const ExactTimer timer(0);
    ++e.tests;
    e.pending_valid = false;
    if (g_swizzle.empty()) {
        ++e.refused;
        return false;
    }
    if (e.state == 0) {
        Batch &b = g_batch;
        if (e.written.empty()) e.written.assign(kMemorySize / 4 / 64, 0);
        e.state = 1;
        const std::size_t prims = b.prims.size() / kPrimWords;
        for (std::size_t i = 0; i < prims && e.state == 1; ++i) {
            const std::uint32_t *r = b.prims.data() + i * kPrimWords;
            const std::uint32_t *rs = b.setups.data() + r[0] * kSetupWords;
            if (!exact_add(r, rs)) exact_fail();
            else exact_reads(r, rs, false);
        }
    }
    bool shared = false;
    std::uint32_t first = ~0u, last = 0;
    if (e.state != 1 || !sprite_reads(rec, setup, minx, miny, maxx, maxy, [&](std::uint32_t word) {
            shared = shared || (e.written[word >> 6] >> (word & 63u)) & 1u;
            first = std::min(first, word);
            last = std::max(last, word);
        })) {
        ++e.refused;
        return false;
    }
    if (shared) {
        ++e.hazards;
        return false;
    }
    reads = Range{};
    reads.add(static_cast<std::uint64_t>(first) * 4, static_cast<std::uint64_t>(last) * 4 + 4);
    e.pending = reads;
    e.pending_valid = true;
    ++e.merged;
    return true;
}

int g_tile = 8;  // pixels along one side of a screen tile (one workgroup of the raster program): 8 was the cheaper of 16, 8 and 4 on the arena and hall test frames; PS2_TILE=4, 8 or 16 to try others

WGPUStringView view(const char *s) { return WGPUStringView{s, WGPU_STRLEN}; }

std::uint32_t bits_per_pixel(std::uint32_t psm) {
    switch (psm) {
    case PSMCT24: case PSMZ24: return 24;
    case PSMCT16: case PSMCT16S: case PSMZ16: case PSMZ16S: return 16;
    case PSMT8: case PSMT8H: return 8;
    case PSMT4: case PSMT4HL: case PSMT4HH: return 4;
    default: return 32;
    }
}

void page_size(std::uint32_t psm, std::uint32_t &pw, std::uint32_t &ph) {
    switch (psm) {
    case PSMCT16: case PSMCT16S: case PSMZ16: case PSMZ16S: pw = 64; ph = 64; break;
    case PSMT8: pw = 128; ph = 64; break;
    case PSMT4: pw = 128; ph = 128; break;
    default: pw = 64; ph = 32; break;
    }
}

Range region(std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, int x0, int y0, int x1, int y1) {
    std::uint32_t pw, ph;
    page_size(psm, pw, ph);
    const std::uint64_t per_row = std::max<std::uint32_t>(1, bw * 64 / pw);
    const auto page = [&](int x, int y) {
        return static_cast<std::uint64_t>(bp) * 256 + (static_cast<std::uint64_t>(std::max(x, 0)) / pw + static_cast<std::uint64_t>(std::max(y, 0)) / ph * per_row) * 8192;
    };
    Range r;
    r.add(std::min(page(x0, y0), static_cast<std::uint64_t>(bp) * 256), page(x1, y1) + 8192);
    return r;
}

std::uint32_t z_max(std::uint32_t psm) {
    switch (psm) {
    case PSMZ24: return 0xFFFFFFu;
    case PSMZ16: case PSMZ16S: return 0xFFFFu;
    default: return 0xFFFFFFFFu;
    }
}

std::uint32_t f2u(float f) {
    std::uint32_t v;
    std::memcpy(&v, &f, 4);
    return v;
}

std::uint32_t push_params(const std::initializer_list<std::uint32_t> values) {
    std::array<std::uint32_t, kParamStride / 4> record{};
    std::size_t i = 0;
    for (std::uint32_t v : values) record[i++] = v;
    g_param_records.push_back(record);
    return static_cast<std::uint32_t>(g_param_records.size() - 1);
}

void dispatch_linear(Pipeline p, std::uint32_t items, std::uint32_t param) {
    const std::uint32_t groups = (items + 63) / 64;
    if (!groups) return;
    g_commands.push_back({p, std::min(groups, 1024u), (groups + 1023) / 1024, param});
}

constexpr std::uint32_t kCacheWords = 4u << 20;
constexpr std::size_t kCacheMinBytes = 256;

struct CacheEntry {
    std::uint64_t key;
    std::uint32_t offset, words;
    std::size_t bytes;
    std::uint64_t used;
    std::uint64_t uid;  // a number no other entry ever had: two uploads that find the same entry uploaded the same bytes (the decode cache's identities)
};

#ifdef PS2_DEKO
DkBuf *g_cache = nullptr;
#else
WGPUBuffer g_cache = nullptr;
#endif
std::vector<std::uint32_t> g_cache_copy;
std::deque<CacheEntry> g_cache_ring;
std::unordered_multimap<std::uint64_t, CacheEntry *> g_cache_index;
std::unordered_map<std::uint64_t, std::uint32_t> g_cache_seen;
std::uint32_t g_cache_head = 0;
std::uint64_t g_serial = 1;
std::uint64_t g_tsum_tiles = 0, g_tsum_entries = 0, g_tsum_batches = 0;  // raster binning totals since the last [gpu-ts] line
std::unordered_map<std::uint64_t, std::uint64_t> g_feat_prims, g_feat_batches;  // [gpu-feat]: per (fpsm, mip, flag union) shapes and batches
std::uint64_t g_feat_setups = 0;
std::unordered_map<std::uint32_t, std::uint64_t> g_feat_tpsm;  // [gpu-feat]: textured setups per (tpsm, cpsm)
#ifdef PS2_DEKO
// Cache hazard guard (D4, found by the async-present crash): wt::write on this backend is a plain CPU memcpy into g_cache, not a
// queue-ordered write, so evicting an entry that an already-submitted list still reads lets the CPU overwrite data the GPU is
// about to use. Every serial below g_gpu_done_serial is known finished (set after each full drain); evicting an entry used at or
// after it waits for the queue first. Rare (the cache has to wrap within the in-flight window); it also covers the vblank submits.
std::uint64_t g_gpu_done_serial = 0;
std::uint64_t g_cache_guard_waits = 0;
#endif
std::uint64_t g_cache_uids = 0, g_cache_uid = 0;  // entries made so far; the uid of the entry the last cache_find / cache_insert gave

std::uint64_t content_key(const std::uint8_t *p, std::size_t n) {
    std::uint64_t h = static_cast<std::uint64_t>(n) * 0x9E3779B97F4A7C15ull;
    const auto mix = [&h](std::uint64_t v) {
        h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
        h *= 0xBF58476D1CE4E5B9ull;
    };
    const std::size_t step = std::max<std::size_t>(8, (n / 64) & ~static_cast<std::size_t>(7));
    std::uint64_t v;
    for (std::size_t i = 0; i + 8 <= n; i += step) {
        std::memcpy(&v, p + i, 8);
        mix(v);
    }
    v = 0;
    std::memcpy(&v, p + n - std::min<std::size_t>(n, 8), std::min<std::size_t>(n, 8));
    mix(v);
    return h;
}

bool cache_find(std::uint64_t key, const std::uint8_t *bytes, std::size_t n, std::uint32_t &offset) {
    const auto [first, last] = g_cache_index.equal_range(key);
    for (auto it = first; it != last; ++it) {
        CacheEntry &e = *it->second;
        if (e.bytes != n || std::memcmp(g_cache_copy.data() + e.offset, bytes, n) != 0) continue;
        e.used = g_serial;
        offset = e.offset;
        g_cache_uid = e.uid;
        return true;
    }
    return false;
}

bool cache_insert(std::uint64_t key, const std::uint8_t *bytes, std::size_t n, std::uint32_t &offset) {
    const auto words = static_cast<std::uint32_t>((n + 3) / 4 + 1);
    if (words > kCacheWords / 4) return false;
    const auto evict_front = [] {
        CacheEntry &front = g_cache_ring.front();
        if (front.used == g_serial) return false;
#ifdef PS2_DEKO
        if (front.used >= g_gpu_done_serial) {  // a submitted list may still read it
            dkQueueWaitIdle(g_queue);
            g_gpu_done_serial = g_serial;
            if (++g_cache_guard_waits <= 5 || g_cache_guard_waits % 100 == 0)
                std::fprintf(stderr, "[gpu-deko] [cacheguard] wait %llu before evicting a cache entry of serial %llu (now %llu)\n",
                             static_cast<unsigned long long>(g_cache_guard_waits), static_cast<unsigned long long>(front.used), static_cast<unsigned long long>(g_serial));
        }
#endif
        const auto [first, last] = g_cache_index.equal_range(front.key);
        for (auto it = first; it != last; ++it)
            if (it->second == &front) {
                g_cache_index.erase(it);
                break;
            }
        g_cache_ring.pop_front();
        return true;
    };
    if (g_cache_head + words > kCacheWords) {
        while (!g_cache_ring.empty() && g_cache_ring.front().offset >= g_cache_head)
            if (!evict_front()) return false;
        g_cache_head = 0;
    }
    // Only what lies where this entry goes: until the ring has gone round once the oldest entry is behind the head, and it stays. (Without the first
    // test every new entry threw all others out, and the second one of a submit made a submit of its own.)
    while (!g_cache_ring.empty() && g_cache_ring.front().offset >= g_cache_head && g_cache_ring.front().offset < g_cache_head + words)
        if (!evict_front()) return false;
    offset = g_cache_head;
    std::uint32_t *to = g_cache_copy.data() + offset;
    to[words - 1] = 0;
    to[words - 2] = 0;
    std::memcpy(to, bytes, n);
    post::drain();
    wt::write(g_queue, g_cache, static_cast<std::uint64_t>(offset) * 4, to, static_cast<std::uint64_t>(words) * 4);
    g_cache_ring.push_back({key, offset, words, n, g_serial, ++g_cache_uids});
    g_cache_uid = g_cache_uids;
    g_cache_index.emplace(key, &g_cache_ring.back());
    g_cache_head += words;
    return true;
}

std::uint32_t arena_append(const void *bytes, std::size_t size) {
    const std::uint32_t offset = static_cast<std::uint32_t>(g_arena.size());
    const std::size_t words = (size + 3) / 4 + 1;
    std::uint32_t *to = g_arena.grow(words);
    to[words - 2] = 0;
    to[words - 1] = 0;
    std::memcpy(to, bytes, size);
    return offset;
}

// The next thing in the arena starts on a multiple of four words: what the draw programs read four words at a time (two_shader, `fours`).
void arena_to_four() {
    while (g_arena.size() & 3u) *g_arena.grow(1) = 0;
}

float u2f(std::uint32_t u) {
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}

bool reads_own_word(const std::uint32_t *rec, const std::uint32_t *setup) {
    const std::uint32_t fpsm = setup[3], tpsm = setup[14];
    if ((rec[1] & kKindMask) != 1 || (setup[0] & (16u | 16384u)) != 16u || setup[12] != setup[1] || setup[13] != setup[2]) return false;
    float f[6], uv[6];
    std::memcpy(f, rec + 4, sizeof f);
    std::memcpy(uv, rec + 15, sizeof uv);
    const float du = (uv[3] - uv[0]) / 16.0f, dv = (uv[4] - uv[1]) / 16.0f;
    if (f[2] == 0.0f || f[3] == 0.0f || std::fabs(du - f[2]) > 0.0005f * std::fabs(f[2]) || std::fabs(dv - f[3]) > 0.0005f * std::fabs(f[3])) return false;
    const int x0 = static_cast<int>(rec[2] & 0xFFFFu), y0 = static_cast<int>(rec[2] >> 16), x1 = static_cast<int>(rec[3] & 0xFFFFu), y1 = static_cast<int>(rec[3] >> 16);
    const auto texel = [](float a, float b, float origin, float span, int p) {
        return static_cast<int>(std::floor((a + (b - a) * ((static_cast<float>(p) - origin) / span)) / 16.0f));
    };
    for (const int y : {y0, y1})
        if (texel(uv[1], uv[4], f[1], f[3], y) != y) return false;
    const int ox = texel(uv[0], uv[3], f[0], f[2], x0) - x0;
    if (texel(uv[0], uv[3], f[0], f[2], x1) - x1 != ox) return false;
    const auto wide = [](std::uint32_t psm) { return psm == PSMCT32 || psm == PSMCT24 || psm == PSMT8H || psm == PSMT4HL || psm == PSMT4HH; };
    if (ox == 0) return tpsm == fpsm || (wide(fpsm) && wide(tpsm));
    const bool half = fpsm == PSMCT16 || fpsm == PSMCT16S;
    return half && tpsm == fpsm && (ox == 8 || ox == -8) && x1 - x0 < 8 && (x0 & 8) == (x1 & 8) && ((x0 ^ 8) == x0 + ox);
}

Range read_range(const std::uint32_t *rec, const std::uint32_t *setup, const Range &whole) {
    if ((rec[1] & kKindMask) != 1 || !(setup[0] & 16u)) return whole;
    // Wrap mode 3 (region repeat) reads (u & MINU) | MAXU, which need not lie between the corners of the sprite: the range is that of the words it can touch, else the whole texture.
    if (region_repeat(setup)) {
        Range r;
        return sprite_read_range(rec, setup, static_cast<int>(rec[2] & 0xFFFFu), static_cast<int>(rec[2] >> 16), static_cast<int>(rec[3] & 0xFFFFu), static_cast<int>(rec[3] >> 16), r) ? r : whole;
    }
    float uv[6];
    std::memcpy(uv, rec + 15, sizeof uv);
    const int u0 = static_cast<int>(std::floor(std::min(uv[0], uv[3]) / 16.0f)) - 1, u1 = static_cast<int>(std::ceil(std::max(uv[0], uv[3]) / 16.0f)) + 1;
    const int v0 = static_cast<int>(std::floor(std::min(uv[1], uv[4]) / 16.0f)) - 1, v1 = static_cast<int>(std::ceil(std::max(uv[1], uv[4]) / 16.0f)) + 1;
    const int tw = std::max(1 << (setup[15] & 0xFFu), static_cast<int>(setup[18] >> 16) + 1), th = std::max(1 << (setup[15] >> 8), static_cast<int>(setup[19] >> 16) + 1);
    if (u0 < 0 || v0 < 0 || u1 >= tw || v1 >= th) return whole;
    return region(setup[12], setup[13], setup[14], u0, v0, u1, v1);
}

Range pages(std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, int x0, int y0, int x1, int y1) {
    std::uint32_t pw, ph;
    page_size(psm, pw, ph);
    const std::uint64_t per_row = std::max<std::uint32_t>(1, bw * 64 / pw);
    const auto page = [&](int x, int y) {
        return static_cast<std::uint64_t>(bp) * 256 + (static_cast<std::uint64_t>(std::max(x, 0)) / pw + static_cast<std::uint64_t>(std::max(y, 0)) / ph * per_row) * 8192;
    };
    Range r;
    r.add(page(x0, y0), page(x1, y1) + 8192);
    return r;
}

void mark_rendered(const Range &r) {
    g_repeats.wrote(r.lo, r.hi);
    for (std::uint64_t at = r.lo; at < r.hi; at += 8192) g_rendered[(at >> 13) & 511u] = true;
}

bool rendered(const Range &r) {
    for (std::uint64_t at = r.lo; at < r.hi; at += 8192)
        if (g_rendered[(at >> 13) & 511u]) return true;
    return false;
}

// ---- The decode cache -----------------------------------------------------------------------------------------------------
// Decoded textures stay in the first part of the decoded buffer (kCachedWords) across batches, submits and frames, and are used again while what
// they were decoded from is unchanged. "Unchanged" is decided by identities, the idea of the card path's texture identities (hwcache.cpp) written
// again here for the painter: every 256-byte block of graphics memory has a number that is equal when its bytes are equal.
// - A host-to-local upload gives every block it writes completely a number made of where it wrote and which bytes: the upload cache's entry when
//   the bytes are in it (found there byte for byte), a hash of the bytes when the upload is too small for that cache, else a new number. So the same
//   upload again gives the same number whatever happened in between. A block it writes in part (an edge of the rectangle, or a format that keeps
//   bits of the word: 24-bit, 8H, 4HL, 4HH) mixes its old number in.
// - A draw, a local-to-local copy and a loaded state give every page they write a number nobody had (whole pages, a superset of what they write:
//   cheaper than blocks for the full-screen passes). Pages last written by a draw or a copy hold pictures: textures there are decoded per submit as
//   before (the transient part of the buffer) and not kept.
// - A palette load gives the groups of 16 entries it writes in its slot a number made of its parameters and the numbers of the blocks it reads; the
//   slot starts as a copy of the slot before it, as the load program does.
// A decoded texture is found again by its set-up words (base, width, format, size, palette format and start, TEXA, AEM), the folded numbers of every
// block its texels lie in and the numbers of the palette groups it reads. The numbers change in the order of the command stream: an upload or a palette
// load when it is queued (emit_all dispatches every queued one before the batch whose decodes are then planned), a draw after its batch, a copy when it
// is dispatched. Off with PS2_DECODE_CACHE=0; PS2_DECODE_CACHE_STAT=1 prints what it did every 300 frames.
constexpr std::uint32_t kCachedOrder = 23;  // 8 Mi words (32 MB), handed out in powers of two (a decoded texture is 2^(tw + th) words)
constexpr std::uint32_t kCachedWords = 1u << kCachedOrder;
bool g_dec_on = true, g_dec_small = true, g_dec_stat = false;
std::uint64_t g_hw_dec_keep = 4;  // PS2_HW_DECODE_KEEP: with the hardware path on, a texture of at most this many texels per pixel its shapes cover is decoded into the kept cache and found there by content on later submits, instead of being decoded again in every submit (plan_decodes). 0: per-submit decodes only, as the hardware path always did. Read where the other decode switches are (the wgpu and deko starts).

// Read through os::env, so the config file names the switch too (the menu's file on Switch, the
// app's config.txt on Android), not only the process environment.
void read_hw_decode_keep() {
    const std::string v = os::env("PS2_HW_DECODE_KEEP");
    if (!v.empty()) g_hw_dec_keep = std::strtoull(v.c_str(), nullptr, 10);
}

// PS2_GPU_UPLOAD_PACKED=0: upload commands never run the packed program (upload_packed in gs.wgsl); the plain upload
// program serves all of them, as before the split. On by default: the split exists so that uploads which never take the
// packed path do not pay for its code in the one program they share (see gs.wgsl).
bool g_upload_packed_on = true;
void read_upload_packed() {
    const std::string v = os::env("PS2_GPU_UPLOAD_PACKED");
    if (!v.empty()) g_upload_packed_on = v != "0";
}

// PS2_GPU_MIRROR_SKIP=0: host uploads always run the upload program into the graphics-memory mirror, as
// before. On by default: an upload whose every block is a whole block and whose identity (id_upload) equals
// the number each block already has cannot change the mirror, so queue_upload drops its PreOp and only the
// identity stamp runs, giving the numbers the blocks already have. The skip is taken only while the two
// consumers that observe uploads are off (the card path's live routing, g_live, and the hardware texture
// cache, hwcache::g_on); with either on, uploads are queued and notified exactly as before.
// PS2_MIRROR_SKIP_STAT=1 prints what was skipped every 300 frames, beside the decode cache's line.
bool g_mirror_skip_on = true, g_mirror_skip_stat = false;
struct MirrorSkipStat {
    std::uint64_t uploads = 0, bytes = 0;
} g_mirror_skip_count;
void read_mirror_skip() {
    const std::string v = os::env("PS2_GPU_MIRROR_SKIP");
    if (!v.empty()) g_mirror_skip_on = v != "0";
    g_mirror_skip_stat = !os::env("PS2_MIRROR_SKIP_STAT").empty();
}

void fmt_words(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t *out);

std::uint64_t mix64(std::uint64_t a, std::uint64_t b) {
    std::uint64_t z = a ^ (b + 0x9E3779B97F4A7C15ull + (a << 6) + (a >> 2));
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

struct DecStat {
    std::uint64_t walks = 0, cells = 0, picture_walks = 0, asked = 0, found = 0, decoded = 0, decoded_words = 0, pictures = 0, picture_words = 0, evicted = 0, refused = 0, in_place = 0;
} g_dec_count;

struct Identities {
    std::uint64_t block[16384] = {}, block_seq[16384] = {};  // a block's own number and when it was set
    std::uint64_t page[512] = {}, page_seq[512] = {};        // a page's number and when it was set: newer than a block's own, it is the block's
    std::uint64_t touched[512] = {};                         // the last write of any kind into the page
    std::uint64_t block_write[512] = {};                     // the last write of a block's own number in the page
    bool page_drawn[512] = {};
    std::uint64_t seq = 0, fresh = 0;
    std::vector<std::array<std::uint64_t, 32>> slot;  // palette slots: the number of each group of 16 entries
} g_id;

std::uint64_t fresh_id() { return mix64(0xF7E5Bull, ++g_id.fresh) | 1; }

inline std::uint64_t block_id(std::uint32_t b, bool &drawn) {
    const std::uint32_t p = b >> 5;
    if (g_id.page_seq[p] > g_id.block_seq[b]) {
        drawn = drawn || g_id.page_drawn[p];
        return mix64(g_id.page[p], b);
    }
    return g_id.block[b];
}

// Every page the bytes lo .. hi - 1 lie in gets a new number.
void stamp_pages(const Range &r, bool drawn) {
    if (r.hi <= r.lo) return;
    const std::uint64_t first = r.lo >> 13, last = (r.hi - 1) >> 13;
    for (std::uint64_t q = first; q <= last && q - first < 512; ++q) {
        const std::uint32_t p = static_cast<std::uint32_t>(q & 511u);
        g_id.page[p] = fresh_id();
        g_id.page_seq[p] = g_id.touched[p] = ++g_id.seq;
        g_id.page_drawn[p] = drawn;
    }
}

// The blocks of the rectangle x0..x1, y0..y1 of a format (fmt_words `f`), one call per block-sized cell: fn(block, cell x0, y0, x1, y1). A block of
// the GS holds a whole aligned cell of 8 x 8 (32-bit), 16 x 8 (16-bit), 16 x 16 (8-bit) or 32 x 16 (4-bit) pixels.
template <typename Fn> void for_cells(const std::uint32_t *f, std::uint32_t x0, std::uint32_t y0, std::uint32_t x1, std::uint32_t y1, Fn &&fn) {
    const std::uint32_t pws = f[3] & 15u, phs = (f[3] >> 4) & 15u;
    const std::uint32_t bw = pws == 7 ? (phs == 7 ? 32u : 16u) : (phs == 6 ? 16u : 8u), bh = pws == 7 ? 16u : 8u;
    for (std::uint32_t cy = y0 / bh; cy <= y1 / bh; ++cy)
        for (std::uint32_t cx = x0 / bw; cx <= x1 / bw; ++cx) fn(word_at(f, cx * bw, cy * bh) >> 6, cx * bw, cy * bh, cx * bw + bw - 1, cy * bh + bh - 1);
}

void everything_fresh() {
    g_repeats.wrote(0, kMemorySize);
    stamp_pages(Range{0, kMemorySize}, false);
    for (auto &s : g_id.slot)
        for (auto &g : s) g = fresh_id();
}

// A host-to-local upload (`rec` as queue_upload builds it: dbp, dbw, dpsm, dsax, dsay, rrw, done, pixels, offset, lead bits, bits per pixel) of
// bytes whose number is `content`.
void id_upload(const std::uint32_t *rec, std::uint64_t content) {
    const std::uint32_t rrw = rec[5], done = rec[6], pixels = rec[7], psm = rec[2];
    if (!rrw || !pixels) return;
    const std::uint32_t x0 = rec[3], x1 = rec[3] + rrw - 1, y0 = rec[4] + done / rrw, y1 = rec[4] + (done + pixels - 1) / rrw;
    if (x1 > 2047 || y1 > 2047) {  // wraps around the 2048 x 2048 space: not followed, everything counts as written
        everything_fresh();
        return;
    }
    const std::uint32_t full0 = rec[4] + (done + rrw - 1) / rrw, full_end = rec[4] + (done + pixels) / rrw;  // the rows written whole
    const bool whole_words = psm != 0x01 && psm != 0x31 && psm != 0x1B && psm != 0x24 && psm != 0x2C;
    std::uint64_t chunk = mix64(content, 0x0B10Cull);
    for (int k : {0, 1, 2, 3, 4, 5, 6, 7, 9}) chunk = mix64(chunk, rec[k]);
    chunk = mix64(chunk, rec[10] & 0x7FFFFFFFu);
    std::uint32_t f[5];
    fmt_words(psm, rec[0], rec[1], f);
    for_cells(f, x0, y0, x1, y1, [&](std::uint32_t b, std::uint32_t cx0, std::uint32_t cy0, std::uint32_t cx1, std::uint32_t cy1) {
        const bool full = whole_words && cx0 >= x0 && cx1 <= x1 && cy0 >= full0 && cy1 < full_end;
        bool drawn = false;
        g_id.block[b] = (full ? mix64(chunk, b) : mix64(mix64(block_id(b, drawn), chunk), b)) | 1;
        g_id.block_seq[b] = ++g_id.seq;
        g_id.touched[b >> 5] = g_id.block_write[b >> 5] = g_id.seq;
    });
}

// The same walk as id_upload, asking instead what it would give: true only when the upload writes every
// block whole and the number it would give each block is the number that block already has, so the bytes
// are in the mirror already and the upload program would write them again unchanged (the mirror skip in
// queue_upload). A block written in part mixes its old number in, so its number can never match; the
// formats that keep bits of the word write every block in part, so their uploads never match either.
bool upload_redundant(const std::uint32_t *rec, std::uint64_t content) {
    const std::uint32_t rrw = rec[5], done = rec[6], pixels = rec[7], psm = rec[2];
    if (!rrw || !pixels) return false;
    const std::uint32_t x0 = rec[3], x1 = rec[3] + rrw - 1, y0 = rec[4] + done / rrw, y1 = rec[4] + (done + pixels - 1) / rrw;
    if (x1 > 2047 || y1 > 2047) return false;  // id_upload stamps everything fresh there: nothing is unchanged
    if (psm == 0x01 || psm == 0x31 || psm == 0x1B || psm == 0x24 || psm == 0x2C) return false;
    const std::uint32_t full0 = rec[4] + (done + rrw - 1) / rrw, full_end = rec[4] + (done + pixels) / rrw;
    std::uint64_t chunk = mix64(content, 0x0B10Cull);
    for (int k : {0, 1, 2, 3, 4, 5, 6, 7, 9}) chunk = mix64(chunk, rec[k]);
    chunk = mix64(chunk, rec[10] & 0x7FFFFFFFu);
    std::uint32_t f[5];
    fmt_words(psm, rec[0], rec[1], f);
    bool same = true;
    for_cells(f, x0, y0, x1, y1, [&](std::uint32_t b, std::uint32_t cx0, std::uint32_t cy0, std::uint32_t cx1, std::uint32_t cy1) {
        if (!same) return;
        if (cx0 < x0 || cx1 > x1 || cy0 < full0 || cy1 >= full_end) {  // a block this upload writes in part
            same = false;
            return;
        }
        bool drawn = false;
        const std::uint64_t cur = block_id(b, drawn);
        if (drawn || cur != (mix64(chunk, b) | 1)) same = false;
    });
    return same;
}

std::uint64_t bytes_id(const std::uint8_t *p, std::size_t n) {
    std::uint64_t h = mix64(0xB17E5ull, n), v;
    std::size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        std::memcpy(&v, p + i, 8);
        h = mix64(h, v);
    }
    v = 0;
    std::memcpy(&v, p + i, n - i);
    return mix64(h, v) | 1;
}

// A palette load (`rec` as load_clut builds it: from slot, to slot, cbp, cpsm, csm, csa, 8-bit, cbw, cou, cov), as the load program in gs.wgsl does it.
void id_clut(const std::uint32_t *rec) {
    const std::uint32_t cpsm = rec[3], csm = rec[4], csa = rec[5], entries = rec[6] ? 256u : 16u;
    std::uint64_t h = 0xC1u;
    for (int k = 2; k < 10; ++k) h = mix64(h, rec[k]);
    std::uint32_t f[5];
    fmt_words(cpsm, rec[2], csm ? rec[7] : 1u, f);
    const auto fold = [&](std::uint32_t b, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {
        bool drawn = false;
        h = mix64(h, block_id(b, drawn));
    };
    if (csm) for_cells(f, rec[8] * 16, rec[9], rec[8] * 16 + entries - 1, rec[9], fold);
    else if (entries == 256) for_cells(f, 0, 0, 15, 15, fold);
    else for_cells(f, 0, 0, 7, 1, fold);
    h |= 1;
    std::array<std::uint64_t, 32> next = g_id.slot[rec[0] % kClutSlots];
    if (csm)
        for (std::uint32_t g = 0; g < entries / 16; ++g) next[(csa + g) & 31u] = mix64(h, g);
    else if (entries == 256)
        for (std::uint32_t g = 0; g < 16; ++g) next[g] = mix64(h, g);
    else next[csa & 15u] = h;
    g_id.slot[rec[1] % kClutSlots] = next;
}

// The palette groups a set-up's texture reads (convert in gs.wgsl): 0 to 255 for 8-bit indices, the 16 entries at CSA for 4-bit ones.
std::uint64_t palette_id(const std::uint32_t *w) {
    const std::uint32_t psm = w[14];
    const bool eight = psm == 0x13 || psm == 0x1B, four = psm == 0x14 || psm == 0x24 || psm == 0x2C;
    if (!eight && !four) return 0;
    const std::array<std::uint64_t, 32> &s = g_id.slot[w[22] % kClutSlots];
    if (four) return mix64(s[w[17] & 15u], 4);
    std::uint64_t h = 8;
    for (std::uint32_t g = 0; g < 16; ++g) h = mix64(h, s[g]);
    return h;
}

// The folded numbers of the blocks a texture's texels lie in (2^tw x 2^th from its base); false when one of them holds a picture. A texture asked for
// again while none of its pages was written since gives the remembered answer; one that has a page drawn over as a whole since is a picture at once
// (the pages a texture lies in are remembered, they depend only on its base, width, format and size).
struct TexMemo {
    std::uint64_t ident = 0, seq = 0;
    bool picture = false;
    std::vector<std::uint16_t> pages;
};
std::unordered_map<std::uint64_t, TexMemo> g_tex_memo;

bool texture_id(const std::uint32_t *w, std::uint64_t &ident) {
    const std::uint64_t key = mix64(mix64(mix64(w[12], w[13]), w[14]), w[15]);
    auto it = g_tex_memo.find(key);
    if (it != g_tex_memo.end()) {
        const TexMemo &m = it->second;
        bool valid = true;
        for (std::uint16_t p : m.pages) {
            if (g_id.page_drawn[p] && g_id.page_seq[p] > g_id.block_write[p]) return false;  // every block of the page is drawn
            valid = valid && g_id.touched[p] <= m.seq;
        }
        if (valid) {
            ident = m.ident;
            return !m.picture;
        }
    } else {
        if (g_tex_memo.size() >= 4096) g_tex_memo.clear();
        it = g_tex_memo.emplace(key, TexMemo{}).first;
    }
    TexMemo &m = it->second;
    m.pages.clear();
    m.seq = g_id.seq;
    std::uint64_t h = key;
    bool drawn = false;
    const std::uint32_t tw = w[15] & 0xFFu, th = w[15] >> 8;
    const std::uint32_t *f = w + 25;  // the texture's format words (fmt_words)
    for_cells(f, 0, 0, (1u << tw) - 1, (1u << th) - 1, [&](std::uint32_t b, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {
        h = mix64(h, block_id(b, drawn));
        const std::uint16_t p = static_cast<std::uint16_t>(b >> 5);
        if (m.pages.empty() || m.pages.back() != p) m.pages.push_back(p);
    });
    std::sort(m.pages.begin(), m.pages.end());
    m.pages.erase(std::unique(m.pages.begin(), m.pages.end()), m.pages.end());
    m.ident = ident = h;
    m.picture = drawn;
    ++g_dec_count.walks;
    g_dec_count.picture_walks += drawn;
    g_dec_count.cells += (1ull << (tw + th)) * 32 / ((1ull << (f[3] & 15u)) << ((f[3] >> 4) & 15u));
    return !drawn;
}

// The decoded textures kept, and the free space of the kept part (a buddy allocator: a free block of 2^k words at an offset that is a multiple of it).
struct Kept {
    std::uint32_t key[8];
    std::uint64_t pal, ident, used, batch;
    std::uint32_t offset, order;
    bool live;
};
std::vector<Kept> g_kept;
std::vector<std::uint32_t> g_kept_free;
std::unordered_multimap<std::uint64_t, std::uint32_t> g_kept_index;
std::vector<std::uint32_t> g_space[kCachedOrder + 1];
std::uint64_t g_dec_batch = 0;

void key_of(const std::uint32_t *w, std::uint32_t *key) {
    static const int kWords[] = {12, 13, 14, 15, 16, 17, 20};
    for (int k = 0; k < 7; ++k) key[k] = w[kWords[k]];
    key[7] = w[0] & 32768u;  // AEM
}

std::uint64_t kept_hash(const std::uint32_t *key, std::uint64_t pal, std::uint64_t ident) {
    std::uint64_t h = mix64(pal, ident);
    for (int k = 0; k < 8; ++k) h = mix64(h, key[k]);
    return h;
}

void space_free(std::uint32_t offset, std::uint32_t order) {
    while (order < kCachedOrder) {
        std::vector<std::uint32_t> &list = g_space[order];
        const auto buddy = std::find(list.begin(), list.end(), offset ^ (1u << order));
        if (buddy == list.end()) break;
        *buddy = list.back();
        list.pop_back();
        offset &= ~(1u << order);
        ++order;
    }
    g_space[order].push_back(offset);
}

bool space_take(std::uint32_t order, std::uint32_t &offset) {
    std::uint32_t k = order;
    while (k <= kCachedOrder && g_space[k].empty()) ++k;
    if (k > kCachedOrder) return false;
    offset = g_space[k].back();
    g_space[k].pop_back();
    while (k > order) {  // split, keep the lower half
        --k;
        g_space[k].push_back(offset + (1u << k));
    }
    return true;
}

void kept_drop(std::uint32_t i) {
    Kept &e = g_kept[i];
    const auto [first, last] = g_kept_index.equal_range(kept_hash(e.key, e.pal, e.ident));
    for (auto it = first; it != last; ++it)
        if (it->second == i) {
            g_kept_index.erase(it);
            break;
        }
    space_free(e.offset, e.order);
    e.live = false;
    g_kept_free.push_back(i);
}

void dec_reset() {
    g_kept.clear();
    g_kept_free.clear();
    g_kept_index.clear();
    for (auto &list : g_space) list.clear();
    g_space[kCachedOrder].push_back(0);
    g_tex_memo.clear();
    if (g_id.slot.empty()) g_id.slot.assign(kClutSlots, {});
    everything_fresh();
}

// Room for 2^order words: the least recently used textures leave as needed (never one this batch reads; none at all while the frame is captured for
// PS2_GPU_BENCH, whose replays use what was kept before the frame and must find it unchanged).
bool kept_room(std::uint32_t order, std::uint32_t &offset) {
    for (;;) {
        if (space_take(order, offset)) return true;
        if (g_bench.capturing) return false;
        std::uint32_t victim = ~0u;
        for (std::uint32_t i = 0; i < g_kept.size(); ++i) {
            const Kept &e = g_kept[i];
            if (e.live && e.batch != g_dec_batch && (victim == ~0u || e.used < g_kept[victim].used)) victim = i;
        }
        if (victim == ~0u) return false;
        kept_drop(victim);
        ++g_dec_count.evicted;
    }
}

void dec_stat_frame() {
    if (!g_dec_stat || frame_count() % 300 != 0) return;
    const DecStat &c = g_dec_count;
    std::uint64_t live = 0, words = 0;
    for (const Kept &e : g_kept)
        if (e.live) ++live, words += 1ull << e.order;
    std::fprintf(stderr, "[decode-cache] frame %llu, last 300 frames: %llu asked, %llu found (%.1f %%), %llu decoded (%.1f MB), %llu pictures decoded (%.1f MB), %llu evicted, "
                         "%llu refused, %llu read in place; kept %llu (%.1f MB); %llu walks (%llu of pictures), %llu cells\n",
                 static_cast<unsigned long long>(frame_count()), static_cast<unsigned long long>(c.asked), static_cast<unsigned long long>(c.found),
                 c.asked ? 100.0 * static_cast<double>(c.found) / static_cast<double>(c.asked) : 0.0, static_cast<unsigned long long>(c.decoded),
                 static_cast<double>(c.decoded_words) * 4 / 1e6, static_cast<unsigned long long>(c.pictures), static_cast<double>(c.picture_words) * 4 / 1e6,
                 static_cast<unsigned long long>(c.evicted), static_cast<unsigned long long>(c.refused), static_cast<unsigned long long>(c.in_place), static_cast<unsigned long long>(live),
                 static_cast<double>(words) * 4 / 1e6, static_cast<unsigned long long>(c.walks), static_cast<unsigned long long>(c.picture_walks),
                 static_cast<unsigned long long>(c.cells));
    g_dec_count = DecStat{};
}

void mirror_skip_stat_frame() {
    if (!g_mirror_skip_stat || frame_count() % 300 != 0) return;
    const MirrorSkipStat &c = g_mirror_skip_count;
    std::fprintf(stderr, "[mirror-skip] frame %llu, last 300 frames: %llu uploads skipped (%.1f MB)\n",
                 static_cast<unsigned long long>(frame_count()), static_cast<unsigned long long>(c.uploads),
                 static_cast<double>(c.bytes) / 1e6);
    g_mirror_skip_count = MirrorSkipStat{};
}

struct Decode {
    std::uint32_t setup, offset, words;
};
std::vector<Decode> g_decodes;   // the decodes this batch dispatches
bool g_plan_card = false;  // deko card path: plan_decodes runs for a batch the card draws (flush_batch)
std::vector<Decode> g_assigned;  // every decoded texture a setup of this batch reads, dispatched or kept, for setups that share it
std::vector<double> g_setup_taps;  // per setup of the batch: pixels in the boxes of its shapes (plan_decodes, filled when first asked)

void plan_decodes(std::uint32_t prims) {
    Batch &b = g_batch;
    g_decodes.clear();
    g_assigned.clear();
    g_setup_taps.clear();
    if (!g_decode) return;
#ifdef PS2_DEKO
    const bool big = prims > kDecodePrims, cache = g_dec_on && (!hw::enabled() || g_live);  // the deko card path stamps its writes (flush_batch)
#else
    const bool big = prims > kDecodePrims, cache = g_dec_on && !hw::enabled();
#endif
    if (!big && !(cache && g_dec_small)) return;  // a small batch decodes nothing, but may read what is kept
    ++g_dec_batch;
    const std::uint32_t setups = static_cast<std::uint32_t>(b.setups.size() / kSetupWords);
    static const int kKey[] = {12, 13, 14, 15, 16, 17, 20, 22};
    for (std::uint32_t i = 0; i < setups; ++i) {
        std::uint32_t *w = b.setups.data() + i * kSetupWords;
        if (!(w[0] & 2u)) continue;
        const std::uint32_t tw = w[15] & 0xFFu, th = w[15] >> 8;
#ifdef PS2_DEKO
        if (g_plan_card) {  // a card batch: no decode of a texture the card holds newer data of (flush_batch)
            w[24] = 0xFFFFFFFFu;
            const Range tr = pages(w[12], w[13], w[14], 0, 0, (1 << tw) - 1, (1 << th) - 1);
            if (hw::live_dirty(tr.lo, tr.hi)) continue;
        }
#endif
        const std::uint32_t mu = (w[7] >> 24) & 3u, mv = (w[7] >> 26) & 3u;
        const auto inside = [](std::uint32_t mode, std::uint32_t region, std::uint32_t size) { return mode < 2 || ((region & 0x3FFu) < (1u << size) && (region >> 16) < (1u << size)); };
        // every set-up checks its own clamp or repeat region against the texture, also one that would share a decode (it reads past it otherwise)
        if (!inside(mu, w[18], tw) || !inside(mv, w[19], th)) continue;
        bool shared = false;
        for (const Decode &d : g_assigned) {
            const std::uint32_t *o = b.setups.data() + d.setup * kSetupWords;
            bool same = (o[0] & 32768u) == (w[0] & 32768u);
            for (int k : kKey) same = same && o[k] == w[k];
            if (same) {
                w[24] = d.offset;
                shared = true;
                break;
            }
        }
        if (shared) continue;
        const std::uint32_t words = 1u << (tw + th);
        // Decoding costs the chip about one read per texel of the whole texture, reading in place about one per tap of the pixels that use it.
        // A texture whose shapes cover few pixels is read in place, as a small batch's are (the same texels either way): Silent Hill 2 draws
        // its 512 x 512 palette pages with a few pixels per set-up and many palettes, and decoded 6 to 8 million texels a frame for that.
        // The pixels are the shapes' boxes (more than they cover), four taps each when filtered, and decoding wins from an eighth of the texels on.
        const auto worth = [&] {
            if (g_setup_taps.empty()) {
                g_setup_taps.assign(setups, 0.0);
                for (std::uint32_t q = 0; q < prims; ++q) {
                    const std::uint32_t *rec = b.prims.data() + q * kPrimWords;
                    if (rec[0] < setups)
                        g_setup_taps[rec[0]] += static_cast<double>((rec[3] & 0xFFFFu) - (rec[2] & 0xFFFFu) + 1) * static_cast<double>((rec[3] >> 16) - (rec[2] >> 16) + 1);
                }
            }
            const double taps = g_setup_taps[i] * ((w[0] & 16384u) ? 4.0 : 1.0) * g_scale * g_scale;
            return taps * 8.0 >= static_cast<double>(words);
        };
        if (cache && tw <= 10 && th <= 10) {
            std::uint64_t ident;
            if (texture_id(w, ident) && !(g_scale > 1 && rendered(pages(w[12], w[13], w[14], 0, 0, (1 << tw) - 1, (1 << th) - 1)))) {
                ++g_dec_count.asked;
                std::uint32_t key[8];
                key_of(w, key);
                const std::uint64_t pal = palette_id(w);
                const auto [first, last] = g_kept_index.equal_range(kept_hash(key, pal, ident));
                Kept *found = nullptr;
                for (auto it = first; it != last && !found; ++it) {
                    Kept &e = g_kept[it->second];
                    if (e.pal == pal && e.ident == ident && std::equal(key, key + 8, e.key)) found = &e;
                }
                if (found) {
                    ++g_dec_count.found;
                    found->used = g_serial;
                    found->batch = g_dec_batch;
                    w[24] = found->offset;
                    g_assigned.push_back({i, found->offset, words});
                    continue;
                }
                if (!big) continue;
                if (!g_forcedec_enabled && !worth()) {
                    ++g_dec_count.in_place;
                    continue;
                }
                std::uint32_t offset;
                if (kept_room(tw + th, offset)) {
                    std::uint32_t at;
                    if (!g_kept_free.empty()) {
                        at = g_kept_free.back();
                        g_kept_free.pop_back();
                    } else {
                        at = static_cast<std::uint32_t>(g_kept.size());
                        g_kept.emplace_back();
                    }
                    Kept &e = g_kept[at];
                    std::copy(key, key + 8, e.key);
                    e.pal = pal, e.ident = ident, e.used = g_serial, e.batch = g_dec_batch, e.offset = offset, e.order = tw + th, e.live = true;
                    g_kept_index.emplace(kept_hash(key, pal, ident), at);
                    ++g_dec_count.decoded;
                    g_dec_count.decoded_words += words;
                    w[24] = offset;
                    g_decodes.push_back({i, offset, words});
                    g_assigned.push_back({i, offset, words});
                    continue;
                }
                ++g_dec_count.refused;
            }
        }
        if (!big) continue;
        // a picture (or no room): decoded for this submit only, after the kept part
        if (!g_forcedec_enabled && !worth()) {
            ++g_dec_count.in_place;
            continue;
        }
        // PS2_HW_DECODE_KEEP: with the hardware path on, the kept cache above is shut (cache is
        // false then), so a texture the game sends again next frame is decoded again in every
        // frame. A texture whose blocks and palette have known numbers (texture_id, palette_id)
        // and whose texels are at most g_hw_dec_keep times the pixels its shapes cover goes into
        // the kept cache instead, and is found there by content on the later submits; the decode
        // is paid once. (The rule and the default of 4 are ps22switch's, measured there on the
        // Switch at up to +8 fps in one game; this is this port's own writing of it.)
        if (!cache && g_dec_on && g_hw_dec_keep && hw::enabled() && !g_plan_card && tw <= 10 && th <= 10 &&
            !(g_scale > 1 && rendered(pages(w[12], w[13], w[14], 0, 0, (1 << tw) - 1, (1 << th) - 1)))) {
            std::uint64_t ident;
            if (texture_id(w, ident)) {
                ++g_dec_count.asked;
                // worth() above filled the batch's box pixels per setup; the keep's coverage rule
                // reads them as they stand (the filter's four taps are worth()'s concern, not the
                // keep's). With forced decodes worth() never ran and the taps are empty: no keep.
                const double covered = g_setup_taps.empty() ? 0.0 : g_setup_taps[i];
                if (static_cast<double>(words) <= covered * static_cast<double>(g_hw_dec_keep)) {
                    std::uint32_t key[8];
                    key_of(w, key);
                    const std::uint64_t pal = palette_id(w);
                    const auto [first, last] = g_kept_index.equal_range(kept_hash(key, pal, ident));
                    Kept *found = nullptr;
                    for (auto it = first; it != last && !found; ++it) {
                        Kept &e = g_kept[it->second];
                        if (e.pal == pal && e.ident == ident && std::equal(key, key + 8, e.key)) found = &e;
                    }
                    if (found) {
                        ++g_dec_count.found;
                        found->used = g_serial;
                        found->batch = g_dec_batch;
                        w[24] = found->offset;
                        g_assigned.push_back({i, found->offset, words});
                        continue;
                    }
                    std::uint32_t offset;
                    if (kept_room(tw + th, offset)) {
                        std::uint32_t at;
                        if (!g_kept_free.empty()) {
                            at = g_kept_free.back();
                            g_kept_free.pop_back();
                        } else {
                            at = static_cast<std::uint32_t>(g_kept.size());
                            g_kept.emplace_back();
                        }
                        Kept &e = g_kept[at];
                        std::copy(key, key + 8, e.key);
                        e.pal = pal, e.ident = ident, e.used = g_serial, e.batch = g_dec_batch, e.offset = offset, e.order = tw + th, e.live = true;
                        g_kept_index.emplace(kept_hash(key, pal, ident), at);
                        ++g_dec_count.decoded;
                        g_dec_count.decoded_words += words;
                        w[24] = offset;
                        g_decodes.push_back({i, offset, words});
                        g_assigned.push_back({i, offset, words});
                        continue;
                    }
                    ++g_dec_count.refused;
                }
            }
        }
        if (g_decoded_used + words > kDecodedWords) continue;
        if (g_scale > 1 && rendered(pages(w[12], w[13], w[14], 0, 0, (1 << tw) - 1, (1 << th) - 1))) continue;
        ++g_dec_count.pictures;
        g_dec_count.picture_words += words;
        w[24] = kCachedWords + g_decoded_used;
        g_decodes.push_back({i, w[24], words});
        g_assigned.push_back({i, w[24], words});
        g_decoded_used += words;
    }
}

std::uint32_t mip_top_of(const std::uint32_t *mip);
Range mip_range(const std::uint32_t *setup, const std::uint32_t *mip, std::uint32_t top);

std::uint32_t snapshot_batch(std::uint32_t prims, std::uint32_t &lo, std::uint32_t &hi) {
    Batch &b = g_batch;
    lo = hi = 0;
    if (g_batch_reads.empty()) return 0;
    const Range fb = pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy);
    const Range z = pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy);
    const auto written = [&](const Range &t) { return t.overlaps(fb.lo, fb.hi) || (b.zwrite && t.overlaps(z.lo, z.hi)); };
    bool any = false;
    for (const Range &t : g_batch_reads) any = any || written(t);
    if (!any) return 0;
    Range shared;
    for (std::uint32_t i = 0; i < prims; ++i) {
        const std::uint32_t *rec = b.prims.data() + i * kPrimWords;
        const std::uint32_t *setup = b.setups.data() + rec[0] * kSetupWords;
        const std::uint32_t *mip = b.any_mip && (rec[0] + 1) * kMipWords <= b.mips.size() ? b.mips.data() + rec[0] * kMipWords : nullptr;
        const std::uint32_t top = mip ? mip_top_of(mip) : 0u;
        if (!(setup[0] & 2u) || (!top && reads_own_word(rec, setup))) continue;
        const int tw = std::max(1 << (setup[15] & 0xFFu), static_cast<int>(setup[18] >> 16) + 1), th = std::max(1 << (setup[15] >> 8), static_cast<int>(setup[19] >> 16) + 1);
        const Range whole = region(setup[12], setup[13], setup[14], 0, 0, tw - 1, th - 1);
        const bool listed = !top && (rec[1] & kKindMask) == 1 && region_repeat(setup) && g_exact.state == 1 && g_exact.reads_ok;  // the word sets know what such sprites read (exact_reads)
        Range t = top ? whole : listed ? g_exact.reads : read_range(rec, setup, whole);
        if (top) {  // a shape that reads mip levels: the whole of every level it can reach (mip_range)
            const Range levels = mip_range(setup, mip, top);
            t.add(levels.lo, levels.hi);
        }
        for (const Range *w : {&fb, b.zwrite ? &z : nullptr})
            if (w && t.overlaps(w->lo, w->hi)) shared.add(std::max(t.lo, w->lo), std::min(t.hi, w->hi));
    }
    if (shared.lo >= shared.hi) return 0;
    lo = static_cast<std::uint32_t>(std::min<std::uint64_t>(shared.lo, kMemorySize) / 4);
    hi = static_cast<std::uint32_t>(std::min<std::uint64_t>(shared.hi, kMemorySize) / 4);
    if (hi <= lo) return 0;
    const std::uint32_t words = (hi - lo) * g_scale * g_scale;
    dispatch_linear(kSnapshot, words, push_params({lo, words}));
    return words;
}

void note_raster(std::uint32_t prims, std::uint32_t tiles, std::uint32_t entries, std::uint32_t snapshot) {
    if (g_bench.capturing) {
        const Batch &b = g_batch;
        BenchInfo info;
        info.index = g_commands.size();
        info.prims = prims;
        info.tiles = tiles;
        info.entries = entries;
        info.snapshot = snapshot;
        info.setups = static_cast<std::uint32_t>(b.setups.size() / kSetupWords);
        info.fpsm = b.setups[3];
        info.tpsm = b.setups[14];
        for (std::uint32_t i = 0; i < prims; ++i) {
            const std::uint32_t *rec = b.prims.data() + i * kPrimWords;
            const std::uint32_t flags = b.setups[rec[0] * kSetupWords];
            ++info.kinds[rec[1] & 3u];
            const double bw = static_cast<double>((rec[3] & 0xFFFFu) - (rec[2] & 0xFFFFu) + 1), bh = static_cast<double>((rec[3] >> 16) - (rec[2] >> 16) + 1);
            info.bbox += bw * bh;
            info.area += (rec[1] & kKindMask) == 0 ? std::fabs(0.5 / static_cast<double>(u2f(rec[10]))) : bw * bh;
            info.textured += (flags & 2u) ? 1u : 0u;
            info.blended += (flags & 8u) ? 1u : 0u;
            info.ztest += (flags & 512u) ? 1u : 0u;
            info.zwrite += ((flags & 512u) && !(flags & 32u)) ? 1u : 0u;
            info.atest += (flags & 64u) ? 1u : 0u;
            info.bilinear += ((flags & 2u) && (flags & 16384u)) ? 1u : 0u;
            info.fog += (flags & 4u) ? 1u : 0u;
            info.date += (flags & 128u) ? 1u : 0u;
        }
        g_bench_info.push_back(info);
    }
    // r100 kind-mix passenger: accumulate the shape-kind mix per raster
    // batch (triangles, sprites, lines, points) and print one summary per
    // 1000 batches, gated on PS2_DEKO_PRESENTLOG. Host-only; the shipped
    // path prints nothing.
    {
        static const bool kinds_on = std::getenv("PS2_DEKO_PRESENTLOG") != nullptr;
        static std::uint32_t kinds[4] = {}, kinds_n = 0;
        if (kinds_on) {
            const Batch &b = g_batch;
            for (std::uint32_t i = 0; i < prims; ++i) ++kinds[b.prims[i * kPrimWords + 1] & 3u];
            if (++kinds_n >= 1000) {
                std::fprintf(stderr, "[gpu-deko] [shapekinds] %u rasters: tri %u spr %u line %u pt %u\n", kinds_n, kinds[0], kinds[1], kinds[2], kinds[3]);
                kinds_n = 0;
                kinds[0] = kinds[1] = kinds[2] = kinds[3] = 0;
            }
        }
    }
    if (!noting_commands()) return;
    const Batch &b = g_batch;
    const std::uint32_t *first = b.setups.data();
    std::uint32_t textured = 0;
    for (std::uint32_t i = 0; i < prims; ++i) textured += (b.setups[b.prims[i * kPrimWords] * kSetupWords] & 2u) ? 1u : 0u;
    g_command_info.push_back({g_commands.size(), {prims, tiles, entries, snapshot, b.prims[1], first[3] | (first[14] << 8) | (first[6] << 16), first[0], textured}});
}

// The open batch's lists, started on the tile helper while the batch is still being drawn (tiles.hpp, kStreamStep); nullptr when there is none.
tiles::Job *g_stream = nullptr;

// The open batch's records are dropped, or move at a submit: its started lists are given up (flush_batch then builds them another way).
void drop_stream() {
    if (!g_stream) return;
    tiles::cancel(g_stream);
    g_stream = nullptr;
}

void reset_batch() {
    drop_stream();
    Batch &b = g_batch;
    exact_reset();
    b.prims.clear();
    b.setups.clear();
    b.mips.clear();
    b.any_mip = false;
    b.setup_serial = 0;
    g_batch_reads.clear();
    b.key = ~0ull;
    b.minx = b.miny = 1 << 30;
    b.maxx = b.maxy = -1;
}

// D4 S0 (D4-RASTER-ANATOMY.md section 4, item S0): the per-batch shape census. The round-46 join priced the park frame's raster at
// ~94 ms of a ~99 ms GPU frame with one ~47.6 ms giant dispatch (raster ordinal 1 of every park submit), but neither log recorded what
// a batch holds, so tiles stayed confounded with shape density. At flush time the host holds everything: the tile table gives, per
// raster command, the tile count (already the grid), the total shape refs (Lists::total, the sum of the per-tile list lengths) and the
// longest single tile list (one pass over the table's offset words: the count of tile t is table[2t+3] - table[2t+1]). One line per
// raster command, tagged with the carrying submit's serial, the command's index in it and its raster ordinal, so the line joins
// exactly with the FLUSHLOG census and the [ts] rows of the same submit. Gated by PS2_DEKO_SHAPECENSUS (read once, here; the deko
// instruments' semantics): with the key off nothing prints and nothing is recorded, so the encoded submit stream is byte-identical
// either way. Host-side fprintf only; no production logic changes.
bool shapecensus_on() {
    static const bool on = [] {
        const std::string v = os::env("PS2_DEKO_SHAPECENSUS");
        return !v.empty() && v != "0";
    }();
    return on;
}

// D4 S7 T-0 (D4-S7-DESIGN.md section 5.3): the per-setup texture facts of a batch, appended to its census line as a suffix: " su" and
// then one token per setup, in setup order, "tpsm,dec,bil,mipsrv" -- the texture format (record word 14), 1 when plan_decodes gave
// the setup a decoded copy (word 24 is not ~0), 1 when it filters bilinearly (flags word 0, F_BILINEAR), 1 when a pixel of it can read
// a mip level above 0 (the batch carries the mipmap table -- `mips` is null when it does not -- and mip_top_of its words is not 0: the
// host twin of the shader's mip_levels). The S0 line named only the batch's frame and depth formats and whether any setup carried
// mipmap words, so which texture path a batch's setups actually pay (in place or decoded, indexed or direct, base level or mip) was
// nowhere recorded, and every S7 texture candidate is live in one of those worlds and void in another. Built where the batch's
// records are final (flush_batch, after plan_decodes has assigned the dec words); with the census off it is never built.
std::string shapecensus_setups(const std::uint32_t *setups, std::uint32_t count, const std::uint32_t *mips) {
    std::string out = " su";
    char tok[48];
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint32_t *w = setups + i * kSetupWords;
        const std::uint32_t srv = (mips && mip_top_of(mips + i * kMipWords) > 0) ? 1u : 0u;
        std::snprintf(tok, sizeof tok, " %u,%u,%u,%u", w[14], w[24] != 0xFFFFFFFFu ? 1u : 0u, (w[0] & 16384u) ? 1u : 0u, srv);
        out += tok;
    }
    return out;
}

void shapecensus_print(std::uint32_t command, const std::uint32_t *table, const tiles::Lists &lists, std::uint32_t prims, std::uint32_t setups,
                       int minx, int miny, int maxx, int maxy, std::uint32_t fpsm, std::uint32_t zpsm, bool mip, const std::string &su) {
    std::uint32_t max_tile = 0;
    if (lists.words >= lists.tiles * 2 + 2)
        for (std::uint32_t t = 0; t < lists.tiles; ++t) {
            const std::uint32_t n = table[2 * t + 3] - table[2 * t + 1];
            if (n > max_tile) max_tile = n;
        }
    std::uint32_t ordinal = 0;
    for (std::uint32_t i = 0; i < command && i < g_commands.size(); ++i)
        if (g_commands[i].pipeline == kRaster) ++ordinal;
    std::fprintf(stderr,
                 "[gpu-deko] [shapecensus] submit %llu cmd %u raster %u: tiles %u grid %ux%u prims %u refs %u max-tile %u setups %u bbox %d %d %d %d fpsm %u zpsm %u mip %u%s\n",
                 static_cast<unsigned long long>(g_submits + 1), command, ordinal, lists.tiles, std::min(lists.tiles, 1024u),
                 (lists.tiles + 1023) / 1024, prims, lists.total, max_tile, setups, minx, miny, maxx, maxy, fpsm, zpsm, mip ? 1u : 0u,
                 su.c_str());
}

// Puts the lists of a job the helper has finished into the arena and fills in the parameter record and the command that flush_batch left open for them.
void place_tiles(tiles::Job *job) {
    const tiles::Lists &lists = job->result;
    if (job->param >= g_param_records.size() || job->command >= g_commands.size()) {  // cannot happen; a started job always has its slots before it is finished
        std::fprintf(stderr, "[tiles] BAD job: parameter record %u of %zu, command %u of %zu\n", job->param, g_param_records.size(), job->command, g_commands.size());
        std::abort();
    }
    const std::uint32_t tile_offset = static_cast<std::uint32_t>(g_arena.size());
    std::memcpy(g_arena.grow(lists.words), job->lists.data(), static_cast<std::size_t>(lists.words) * 4);
    if (tiles::logging()) tiles::note_lists(job->lists.data(), lists);
    g_tsum_tiles += lists.tiles; g_tsum_entries += lists.total; ++g_tsum_batches;  // [gpu-ts] binning totals
    std::array<std::uint32_t, kParamStride / 4> &record = g_param_records[job->param];
    record[0] = tile_offset;
    record[3] = lists.tiles;
    record[4] = tile_offset + lists.tiles * 2 + 2;
    Command &c = g_commands[job->command];
    c.x = std::min(lists.tiles, 1024u);
    c.y = (lists.tiles + 1023) / 1024;
    if (shapecensus_on())  // D4 S0: a helper-built batch's census line lands here, where its numbers are (flush_batch stashed the batch's fields in the job)
        shapecensus_print(job->command, job->lists.data(), lists, job->census_prims, job->census_setups, job->census_minx, job->census_miny,
                          job->census_maxx, job->census_maxy, job->census_fpsm, job->census_zpsm, job->census_mip, job->census_su);
    tiles::release(job);
}

// Places the finished jobs, oldest first; with `all` it waits for the jobs that are not done yet.
void finish_tiles(bool all) {
    if (all) drop_stream();  // a submit while a batch is open: its records move to the front of the array (Shapes::restart)
    if (all) tiles::build_waiting();  // the jobs the helper has not reached: built here rather than waited for
    while (tiles::Job *job = tiles::next_finished(all)) place_tiles(job);
}

// The tile helper may build the lists (tiles.hpp); see flush_batch.
bool tiles_to_helper() { return tiles::threaded() && !g_live && !g_bench.capturing && !noting_commands() && !hw::enabled(); }

void flush_batch() {
    Batch &b = g_batch;
    if (b.prims.empty()) {
        b.key = ~0ull;
        return;
    }
    const std::uint32_t prims = static_cast<std::uint32_t>(b.prims.size() / kPrimWords);
    if (g_live) {  // the card takes the batch, or the painter does and the card's pictures are told what it reads and writes
        static_assert(sizeof(Range) == 16, "the card path reads the texture ranges as pairs of 64-bit numbers");
        hw::live_position(static_cast<std::uint32_t>(g_commands.size()));
        const hw::LiveBatch lb{b.prims.data(), prims, b.setups.data(), static_cast<std::uint32_t>(b.setups.size() / kSetupWords), b.fbp, b.fbw, b.fpsm, b.zbp, b.zpsm, b.zte, b.zwrite,
                               b.minx, b.miny, b.maxx, b.maxy, reinterpret_cast<const std::uint64_t *>(g_batch_reads.data()), static_cast<std::uint32_t>(g_batch_reads.size()), frame_count()};
        hw::pal_write(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy);  // the palette record sees what this batch overwrites
        const Range drawn = pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy), depth = b.zwrite ? pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy) : Range{};
        g_repeats.wrote(drawn.lo, drawn.hi);  // whoever draws the batch
        g_repeats.wrote(depth.lo, depth.hi);
        if (b.zwrite) hw::pal_write(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy);
#ifdef PS2_DEKO
        // A card batch reads the painter's decoded textures (one read a tap instead of the swizzle walk): the decodes are planned and
        // dispatched here, before the card's work of the batch (live_position again after them). A texture the card holds newer data of
        // is not decoded (its write-back comes later): the card reads that one from memory as before. PS2_GPU_HW_DEC=0: none.
        // PS2_GPU_HW_DEC: unset or 1 on; 0 off; "ab": blocks of 300 pictures alternate off (even) / on (odd)
        static const int card_dec_mode = [] { const std::string v = os::env("PS2_GPU_HW_DEC"); return v == "ab" ? 2 : v == "0" ? 0 : 1; }();
        const bool card_dec = card_dec_mode == 1 || (card_dec_mode == 2 && ((g_presentlog_frames_fwd() / 300) & 1));
        if (b.route == 1 && !(card_dec && g_decode))
            for (std::size_t si = 0; si + kSetupWords <= b.setups.size(); si += kSetupWords) b.setups[si + 24] = 0xFFFFFFFFu;
        if (b.route == 1 && card_dec && g_decode) {
            g_plan_card = true;
            plan_decodes(prims);
            g_plan_card = false;
            if (!g_decodes.empty()) {
                const std::uint32_t so = arena_append(b.setups.data(), b.setups.size() * 4);
                for (const Decode &d : g_decodes) dispatch_linear(kDecode, d.words, push_params({so + d.setup * kSetupWords, d.offset, d.words}));
                g_decodes.clear();
            }
            hw::live_position(static_cast<std::uint32_t>(g_commands.size()));
        }
#endif
        if (b.route == 1 && hw::live_batch(lb)) {
#ifdef PS2_DEKO
            // the deko build keeps the painter's decode cache with the card path on: the card's batch is a writer of its pages like the painter's
            // (its picture reaches memory by a write-back that runs before anyone who reads those pages)
            mark_rendered(pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy));
            if (b.zwrite) mark_rendered(pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy));
            if (g_dec_on) {
                stamp_pages(pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy), true);
                if (b.zwrite) stamp_pages(pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy), true);
            }
#else
            if (g_scale > 1) {  // its pictures are drawn at the scale, like the painter's (kUpscaledSource, and no decoded copies of them)
                mark_rendered(pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy));
                if (b.zwrite) mark_rendered(pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy));
            }
#endif
            reset_batch();
            return;
        }
        hw::live_painter(lb);
    }
    // The tile lists (tiles.cpp): which tiles every shape touches, and the table and lists the raster program reads. On a threaded run the helper builds them
    // while this thread goes on with the batch, and finish_tiles fills in what they are for (the numbers in the parameter record and the command) when they are
    // done; else they are built here, as they always were. The card path and the replay capture (PS2_GPU_BENCH) want the numbers at once, so they build here.
    finish_tiles(false);
    // A big batch whose lists the helper started while it was drawn (draw, kStreamStep): it gets the last records now (unless the lists are now wanted at once).
    if (g_stream && !tiles_to_helper()) drop_stream();
    tiles::Job *const streamed = g_stream;
    if (streamed) tiles::close(streamed, b.prims.data(), prims);
    g_stream = nullptr;
    // With kMaxBacklog jobs waiting the helper is behind (mostly on one big batch while many small ones follow): this batch's lists are then built here
    // at once instead of waiting for the oldest job, so neither thread waits for the other. A batch of a few shapes is built here too: handing it
    // over (and waking the helper) costs more than building it (the God of War ship fight ends about 100 batches a frame after one shape).
    tiles::Job *const job = streamed ? streamed
                            : tiles_to_helper() && prims >= tiles::kMinJob && tiles::backlog() < tiles::kMaxBacklog ? tiles::start(b.prims.data(), prims) : nullptr;
    plan_decodes(prims);
    const std::uint32_t prim_offset = static_cast<std::uint32_t>(b.prims.begin);  // the records stay where draw() wrote them (g_shapes, kept by commit() below); place_shapes adds the arena's size at submit
    arena_to_four();
    const std::uint32_t setup_offset = arena_append(b.setups.data(), b.setups.size() * 4);
    // The mipmap table only when a setup of the batch has one (the draw program then reads it for every setup; prm 9 is ~0 otherwise)
    const std::uint32_t mip_offset = b.any_mip && b.mips.size() / kMipWords == b.setups.size() / kSetupWords ? arena_append(b.mips.data(), b.mips.size() * 4) : 0xFFFFFFFFu;
    for (const Decode &d : g_decodes) dispatch_linear(kDecode, d.words, push_params({setup_offset + d.setup * kSetupWords, d.offset, d.words}));
    std::uint32_t tile_offset = 0;
    tiles::Lists lists;
    if (!job) {
        tile_offset = static_cast<std::uint32_t>(g_arena.size());
        lists = tiles::build_now(b.prims.data(), prims, [](void *, std::size_t words) { return g_arena.grow(words); }, nullptr);
        if (tiles::logging()) tiles::note_lists(g_arena.data() + tile_offset, lists);
        g_tsum_tiles += lists.tiles; g_tsum_entries += lists.total; ++g_tsum_batches;  // [gpu-ts] binning totals
    }
    const std::uint32_t list_offset = tile_offset + lists.tiles * 2 + 2;
    std::uint32_t snapshot_lo, snapshot_hi;
    const std::uint32_t snapshot = snapshot_batch(prims, snapshot_lo, snapshot_hi);
    const std::uint32_t param = push_params({tile_offset, prim_offset, setup_offset, lists.tiles, list_offset, snapshot_lo, snapshot_hi, 1u, 0u, mip_offset});
    note_raster(prims, lists.tiles, lists.total, snapshot);
    if (stat::g_on) {
        stat::batch(prims, kWhyName[g_why]);
        if (!g_batch_log) g_why = kWhyFlush;
    }
    if (g_batch_log) {
        if (g_batch_log_frame > 1 && frame_count() == g_batch_log_frame) std::fprintf(stderr, "[break] %s %u\n", kWhyName[g_why], prims);
        ++g_why_runs[g_why];
        g_why_prims[g_why] += prims;
        g_why = kWhyFlush;
    }
    if (g_bench.capturing && hw::enabled()) hw::capture_batch(static_cast<std::uint32_t>(g_bench.subs.size()), static_cast<std::uint32_t>(g_commands.size()), b.prims.data(), prims, b.setups.data(), static_cast<std::uint32_t>(b.setups.size() / kSetupWords));
    {
        // [gpu-feat] (PS2_DEKO_TSSUM): the union of the setup flags (F_* bits, word 0) a raster batch carries, with its frame
        // format and mip, weighted by shapes: which shader specializations would cover how much of the raster work.
        static const bool feat = [] { const std::string v = os::env("PS2_DEKO_TSSUM"); return !v.empty() && v != "0"; }();
        if (feat) {
            std::uint32_t uni = 0;
            const std::size_t ns = b.setups.size() / kSetupWords;
            for (std::size_t si = 0; si < ns; ++si) {
                uni |= b.setups[si * kSetupWords];
                if (b.setups[si * kSetupWords] & 2u) ++g_feat_tpsm[(b.setups[si * kSetupWords + 14] & 0x3Fu) | (b.setups[si * kSetupWords + 16] & 0x3Fu) << 8];  // textured setup: tpsm | cpsm << 8
            }
            const std::uint64_t key = (static_cast<std::uint64_t>(b.fpsm) << 40) | (static_cast<std::uint64_t>(mip_offset != 0xFFFFFFFFu) << 32) | uni;
            g_feat_prims[key] += prims;
            ++g_feat_batches[key];
            g_feat_setups += ns;
        }
    }
    bool lite = b.fpsm == 0u && mip_offset == 0xFFFFFFFFu;
    for (std::size_t si = 0; lite && si < b.setups.size() / kSetupWords; ++si) lite = (b.setups[si * kSetupWords] & 0x95C0u) == 0u;
    bool z_used = false;  // some shape looks at the depth buffer or writes it. 2D work mostly has the test on and set to "always", with no write.
    for (std::size_t si = 0; b.zte && !z_used && si < b.setups.size() / kSetupWords; ++si) {
        const std::uint32_t *w = b.setups.data() + si * kSetupWords;
        z_used = (w[0] & 512u) && (!(w[0] & 32u) || ((w[7] >> 8) & 3u) >= 2u);
    }
    bool once = b.fpsm == 0u && mip_offset == 0xFFFFFFFFu && (!z_used || b.zpsm == 0x30u || b.zpsm == 0x31u);
    if (once && z_used) {  // the frame and the depth buffer lie on one another: one thread's depth is another's colour, so nothing is kept
        const Range c = region(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy), z = region(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy);
        once = !c.overlaps(z.lo, z.hi);
    }
    const bool tc = lite && once;
    g_commands.push_back({kRaster, std::min(lists.tiles, 1024u), (lists.tiles + 1023) / 1024, param, mip_offset != 0xFFFFFFFFu, lite, tc, once});
    g_shape_params.push_back(param);
    // D4 S7 T-0: the per-setup suffix of this batch's census line, built here where the records are final (plan_decodes has run, so
    // the dec words are assigned; the mipmap words are the draw's) and stashed or printed with the line below. Empty with the census
    // off, when it is never built and nothing is recorded.
    const std::string census_su = shapecensus_on() ? shapecensus_setups(b.setups.data(), static_cast<std::uint32_t>(b.setups.size() / kSetupWords),
                                                                        mip_offset != 0xFFFFFFFFu ? b.mips.data() : nullptr)
                                                   : std::string();
    if (job) {  // the helper has the records; the slots wait for its numbers
        job->param = param;
        job->command = static_cast<std::uint32_t>(g_commands.size() - 1);
        // D4 S0: stash the batch's fields for the census line place_tiles prints when the lists land (unconditional: the writes are
        // cheap, and place_tiles then never reads stale fields; the print itself is gated there)
        job->census_prims = prims;
        job->census_setups = static_cast<std::uint32_t>(b.setups.size() / kSetupWords);
        job->census_minx = b.minx;
        job->census_miny = b.miny;
        job->census_maxx = b.maxx;
        job->census_maxy = b.maxy;
        job->census_fpsm = b.fpsm;
        job->census_zpsm = b.zpsm;
        job->census_mip = mip_offset != 0xFFFFFFFFu;
        job->census_su = census_su;
    } else if (shapecensus_on()) {  // D4 S0: built here, so the table sits in the arena at tile_offset and the census line prints now
        shapecensus_print(static_cast<std::uint32_t>(g_commands.size() - 1), g_arena.data() + tile_offset, lists, prims,
                          static_cast<std::uint32_t>(b.setups.size() / kSetupWords), b.minx, b.miny, b.maxx, b.maxy, b.fpsm, b.zpsm,
                          mip_offset != 0xFFFFFFFFu, census_su);
    }
    mark_rendered(pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy));
    if (b.zwrite) mark_rendered(pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy));
    if (g_dec_on) {  // the decode cache: this batch's decodes saw memory as it was, its draws are writers
        stamp_pages(pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy), true);
        if (b.zwrite) stamp_pages(pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy), true);
    }
    if (hwcache::g_on) {  // the texture cache (hwcache.hpp): this batch reads its textures as they are now, then its draws are writers
        if (hwcache::counting()) hwcache::batch_textures(b.setups.data(), static_cast<std::uint32_t>(b.setups.size() / kSetupWords), kSetupWords);
        hwcache::write_region(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy, hwcache::kDraw);
        if (b.zwrite) hwcache::write_region(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy, hwcache::kDraw);
    }
    if (g_bench.capturing && hw::enabled() && hw::match())  // PS2_GPU_HW_MATCH=1: neutralise the shapes the trial does not draw, so both pictures lack them (after
        for (std::uint32_t i = 0; i < prims; ++i) {           // everything above has read the records as they were)
            std::uint32_t *rec = b.prims.data() + i * kPrimWords;
            if (!hw::left_out(rec, b.setups.data() + rec[0] * kSetupWords)) continue;
            rec[2] = 0x7FFF7FFFu;
            rec[3] = 0;
        }
    b.prims.commit();
    reset_batch();
}

[[gnu::noinline]] void batch_ranges_now() {
    Batch &b = g_batch;
    b.rx0 = b.minx;
    b.ry0 = b.miny;
    b.rx1 = b.maxx;
    b.ry1 = b.maxy;
    b.fb_range = region(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy);
    b.z_range = region(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy);
}

// The ranges are made again only when the batch's box grew; the check is inlined, as draw() asks for every textured shape.
[[gnu::always_inline]] inline void batch_ranges() {
    const Batch &b = g_batch;
    if (b.rx0 == b.minx && b.ry0 == b.miny && b.rx1 == b.maxx && b.ry1 == b.maxy) return;
    batch_ranges_now();
}

bool batch_conflict(const Range &r, bool clut) {
    Batch &b = g_batch;
    if (b.prims.empty()) return false;
    batch_ranges();
    if (b.fb_range.overlaps(r.lo, r.hi)) return true;
    if (b.zte && b.z_range.overlaps(r.lo, r.hi)) return true;
    if (!clut)
        for (const Range &t : g_batch_reads)
            if (t.overlaps(r.lo, r.hi)) return true;
    return false;
}

// Uploads and palette loads come in turns (texture, palette, texture, palette), and each turn was a dispatch the chip waits for the one before to
// end: about 100 of a CTTR park refresh's 120. An upload may go before the palette loads ahead of it when it writes nothing they read; the
// palette loads then follow in their own order, which their slots need. (Uploads keep their order among themselves, and emit_pre cuts between
// two that touch the same pixels.)
bool g_gather = true;

// The 256-byte blocks of graphics memory the uploads (or palette loads) gone over so far touch. Their ranges are whole pages of 8 KB, and a game
// packs a texture and its palette into one page: by the ranges nearly every one of them would be in the way of the next.
struct BlockSet {
    std::uint32_t mark[16384] = {}, now = 1;
    void clear() { ++now; }
    static std::uint32_t at(std::uint32_t b) { return b & 16383u; }
};
// Calls fn for each block; false when the rectangle wraps round the 2048 x 2048 space (then the ranges have to do).
template <class F>
bool pre_blocks(const PreOp &p, F &&fn) {
    std::uint32_t f[5];
    std::uint32_t x0 = p.x0, y0 = p.y0, x1 = p.x1, y1 = p.y1;
    if (p.clut) {  // as load_clut: a 16 x 16 square, or a row of 256 (word 4, CSM2)
        const bool row = p.rec[4] != 0;
        x0 = row ? p.rec[8] * 16 : 0, y0 = row ? p.rec[9] : 0;
        x1 = x0 + (row ? 255 : 15), y1 = y0 + (row ? 0 : 15);
        fmt_words(p.rec[3], p.rec[2], row ? p.rec[7] : 1, f);
    } else {
        fmt_words(p.rec[2], p.rec[0], p.rec[1], f);
    }
    if (x1 > 2047 || y1 > 2047) return false;
    for_cells(f, x0, y0, x1, y1, [&](std::uint32_t b, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) { fn(BlockSet::at(b)); });
    return true;
}
bool pre_touches(const BlockSet &set, const PreOp &p) {
    bool hit = false;
    return !pre_blocks(p, [&](std::uint32_t b) { hit = hit || set.mark[b] == set.now; }) || hit;
}
// False when p's blocks cannot be listed.
bool pre_add(BlockSet &set, const PreOp &p) {
    return pre_blocks(p, [&](std::uint32_t b) { set.mark[b] = set.now; });
}

void gather_pre() {
    static std::vector<PreOp> uploads, cluts, out;
    static BlockSet read;  // by the palette loads in `cluts`
    bool unknown = false;  // one of them could not be listed
    read.clear();
    out.clear();
    const auto flush = [&] {
        for (PreOp &p : uploads) out.push_back(std::move(p));
        for (PreOp &p : cluts) out.push_back(std::move(p));
        uploads.clear();
        cluts.clear();
        read.clear();
        unknown = false;
    };
    for (PreOp &p : g_pre) {
        if (!p.clut && !cluts.empty() && (unknown || pre_touches(read, p))) flush();
        if (p.clut && !pre_add(read, p)) unknown = true;
        (p.clut ? cluts : uploads).push_back(std::move(p));
    }
    flush();
    g_pre.swap(out);
}

void emit_pre() {
#ifndef PS2_DEKO
    if (g_gather && g_pre.size() > 2 && !hwcache::g_on && !g_bench.capturing) gather_pre();
#endif
    std::size_t i = 0;
    while (i < g_pre.size()) {
        const bool clut = g_pre[i].clut;
        std::size_t j = i + 1;
        static BlockSet written;  // by the uploads i to j - 1
        written.clear();
        bool listed = !clut && g_gather && pre_add(written, g_pre[i]);
        while (j < g_pre.size() && g_pre[j].clut == clut) {
            bool overlap = false;
            if (!clut && !(listed && !pre_touches(written, g_pre[j])))
                for (std::size_t k = i; k < j && !overlap; ++k) overlap = uploads_overlap(g_pre[k], g_pre[j]);
            if (overlap) break;
            if (listed) listed = pre_add(written, g_pre[j]);
            ++j;
        }
        const std::uint32_t count = static_cast<std::uint32_t>(j - i);
        std::uint64_t texels = 0, narrow = 0;  // the group's texels, and those of its 4- and 8-bit textures (PSMT8, PSMT4)
        if (!clut)
            for (std::size_t k = i; k < j; ++k) {
                texels += g_pre[k].rec[7];
                if (g_pre[k].rec[2] == 0x13u || g_pre[k].rec[2] == 0x14u) narrow += g_pre[k].rec[7];
            }
        const bool packed = g_upload_packed_on && narrow * 2 > texels;
        std::uint32_t *records = g_arena.grow(count * 12u);
        const std::uint32_t offset = static_cast<std::uint32_t>(records - g_arena.data());
        std::uint32_t total = 0;
        for (std::size_t k = i; k < j; ++k) {
            std::memcpy(records + (k - i) * 12, g_pre[k].rec, sizeof g_pre[k].rec);
            if (!clut) {
                records[(k - i) * 12 + 11] = total;
                total += g_pre[k].rec[7];
            }
        }
        if (g_live) {  // the card's pictures are told at the point of the command stream where the upload (a writer) or the palette load (a reader) runs
            hw::live_position(static_cast<std::uint32_t>(g_commands.size()));
            for (std::size_t k = i; k < j; ++k) clut ? hw::live_reader(g_pre[k].range.lo, g_pre[k].range.hi) : hw::live_writer(g_pre[k].range.lo, g_pre[k].range.hi);
        }
        const std::size_t before = g_commands.size();
        if (clut) g_commands.push_back({kLoadClut, (count + 15) / 16, 1, push_params({offset, count})});  // one workgroup per 16 palette loads (CLUT_CHUNK in gs.wgsl)
        else dispatch_linear(kUpload, total, push_params({offset, count, total}));
        if (packed && g_commands.size() > before) g_commands.back().packed = true;  // pipeline_of runs this command on upload_packed instead
        if (g_bench.capturing && hw::enabled() && g_commands.size() > before) {
            Range both;
            for (std::size_t k = i; k < j; ++k) both.add(g_pre[k].range.lo, g_pre[k].range.hi);
            hw::capture_pre(static_cast<std::uint32_t>(g_bench.subs.size()), static_cast<std::uint32_t>(before), clut, both.lo, both.hi);
            if (hwcache::g_on) hwcache::capture_pre(static_cast<std::uint32_t>(g_bench.subs.size()), static_cast<std::uint32_t>(before), i, j);
        }
        i = j;
    }
    g_pre.clear();
    if (hwcache::g_on) hwcache::pending_clear();
}

void emit_all() {
    emit_pre();
    flush_batch();
}

void queue_pre(const PreOp &op) {
    g_why = op.clut ? kWhyClut : kWhyUpload;
    if (batch_conflict(op.range, op.clut)) emit_all();
    g_why = kWhyFlush;
    if (!op.clut) g_repeats.wrote(op.range.lo, op.range.hi);
    g_pre.push_back(op);
}

void submit(WGPUTextureView present_view);

std::uint64_t queue_upload(const std::uint8_t *bytes, std::size_t size, std::uint32_t lead_bits) {
    Image &im = g_image;
    const std::uint64_t bits = static_cast<std::uint64_t>(size) * 8;
    if (bits <= lead_bits) return 0;
    const std::uint32_t pixels = static_cast<std::uint32_t>(std::min<std::uint64_t>((bits - lead_bits) / im.bpp, im.total - im.done));
    if (!pixels) return 0;
    const std::uint64_t used = lead_bits + static_cast<std::uint64_t>(pixels) * im.bpp;
    PreOp op;
    const auto n = static_cast<std::size_t>((used + 7) / 8);
    std::uint32_t offset = 0, source = 0;
    if (n >= kCacheMinBytes) {
        const std::uint64_t key = content_key(bytes, n);
        bool cached = cache_find(key, bytes, n, offset);
        if (!cached && ++g_cache_seen[key] >= 2) {
            cached = cache_insert(key, bytes, n, offset);
            // The ring cannot evict its oldest entry while the pending submit reads it. A texture drawn every frame
            // is read again before the next insert, so without a submit here the cache would take nothing new
            // once it wraps, and every upload from then on goes through the per-submit buffer.
            if (!cached && !g_cache_ring.empty() && g_cache_ring.front().used == g_serial) {
                emit_all();
                submit(nullptr);
                cached = cache_insert(key, bytes, n, offset);
            }
        }
        if (cached) source = 0x80000000u;
        if (g_cache_seen.size() > 65536) g_cache_seen.clear();
    }
    if (!source) offset = arena_append(bytes, n);
    const std::uint32_t rec[11] = {im.dbp, im.dbw, im.dpsm, im.dsax, im.dsay, im.rrw, im.done, pixels, offset, lead_bits, im.bpp | source};
    std::memcpy(op.rec, rec, sizeof rec);
    const std::uint32_t first = im.done / im.rrw, last = (im.done + pixels - 1) / im.rrw;
    op.range = region(im.dbp, im.dbw, im.dpsm, static_cast<int>(im.dsax), static_cast<int>(im.dsay + first), static_cast<int>(im.dsax + im.rrw - 1),
                      static_cast<int>(im.dsay + last));
    op.x0 = im.dsax;
    op.x1 = im.dsax + im.rrw - 1;
    op.y0 = im.dsay + first;
    op.y1 = im.dsay + last;
    op.image = im.id;
    const Range pal_range_of_upload = op.range;
    std::uint64_t content = 0;
    bool have_content = false, skip = false;
    if (g_dec_on && g_mirror_skip_on && !g_live && !hwcache::g_on) {  // the skip's gate: no live routing and no hardware texture cache observing this upload
        content = source ? mix64(g_cache_uid, 0xCAC4Eull) : n < kCacheMinBytes ? bytes_id(bytes, n) : fresh_id();  // the number id_upload gives below, taken once, here
        have_content = true;
        // queue_pre would flush a batch this upload touches before queueing it; keep that flush (the batch's
        // writes are stamped by it), then judge the upload against the numbers as they stand after it.
        if (batch_conflict(op.range, op.clut)) {
            g_why = op.clut ? kWhyClut : kWhyUpload;
            emit_all();
            g_why = kWhyFlush;
        }
        skip = upload_redundant(op.rec, content);
        if (skip) {
            g_mirror_skip_count.uploads += 1;
            g_mirror_skip_count.bytes += n;
        }
    }
    if (!skip) queue_pre(op);
    if (g_dec_on) id_upload(op.rec, have_content ? content : source ? mix64(g_cache_uid, 0xCAC4Eull) : n < kCacheMinBytes ? bytes_id(bytes, n) : fresh_id());  // after queue_pre, as hwcache below; a skipped upload's stamp gives the numbers its blocks already have
    if (g_live) hw::pal_upload(im.dbp, im.dbw, im.dpsm, im.dsax, im.dsay, im.rrw, im.done, pixels, static_cast<std::uint32_t>(lead_bits), im.bpp, bytes, size, pal_range_of_upload.lo, pal_range_of_upload.hi);
    if (hwcache::g_on)  // after queue_pre: a batch that reads this memory was flushed by it and saw the old numbers
        hwcache::write_upload(im.dbp, im.dbw, im.dpsm, static_cast<int>(im.dsax), static_cast<int>(im.dsay + first), static_cast<int>(im.dsax + im.rrw - 1), static_cast<int>(im.dsay + last),
                               lead_bits == 0 && im.done % im.rrw == 0 && (pixels % im.rrw == 0 || im.done + pixels >= im.total), bytes, size);
    im.done += pixels;
    return used;
}

void finish_image_if_done() {
    Image &im = g_image;
    if (im.done < im.total) return;
    im.active = false;
    im.pending.clear();
    const std::uint32_t psm = im.dpsm;
    if (psm != PSMCT32 && psm != PSMCT16 && psm != PSMCT16S && psm != PSMT8 && psm != PSMT4 && psm != PSMZ32 && psm != PSMZ16 && psm != PSMZ16S) return;
    std::uint32_t pw, ph;
    page_size(psm, pw, ph);
    // every page the upload touches, even in part: a texture sheet smaller than a page (Urban Reign's 128 x 64 4-bit button icons, put
    // where the fights draw their glow) must not be read as an upscaled picture (kUpscaledSource)
    const std::uint32_t per_row = std::max<std::uint32_t>(1, im.dbw * 64 / pw), rows = im.rrw ? im.total / im.rrw : 0;
    if (!rows) return;
    for (std::uint32_t py = im.dsay / ph; py <= (im.dsay + rows - 1) / ph; ++py)
        for (std::uint32_t px = im.dsax / pw; px <= (im.dsax + im.rrw - 1) / pw; ++px)
            g_rendered[((im.dbp * 256 + (px + py * per_row) * 8192) >> 13) & 511u] = false;
}

void flush_image() {
    Image &im = g_image;
    if (!im.active || im.pending.empty()) return;
    const std::uint64_t used = queue_upload(im.pending.data(), im.pending.size(), im.lead_bits);
    if (!used) return;
    im.pending.erase(im.pending.begin(), im.pending.begin() + static_cast<std::ptrdiff_t>(used / 8));
    im.lead_bits = static_cast<std::uint32_t>(used % 8);
    finish_image_if_done();
}

void flush_all() {
    flush_image();
    emit_all();
}

void on_error(WGPUDevice const *, WGPUErrorType type, WGPUStringView message, void *, void *) {
    g_errors.fetch_add(1, std::memory_order_relaxed);
    std::fprintf(stderr, "[gpu] error %d: %.*s\n", static_cast<int>(type), static_cast<int>(message.length == WGPU_STRLEN ? std::strlen(message.data) : message.length), message.data);
}

void pump() {
#ifdef PS2_DEKO
    std::this_thread::yield();
#elif defined(__EMSCRIPTEN__)
    browser_yield();
    wgpuInstanceProcessEvents(g_instance);
#else
    if (g_device) wgpuDevicePoll(g_device, true, nullptr);
    else wgpuInstanceProcessEvents(g_instance);
#endif
}

void wait_until(const bool &flag) {
    while (!flag) pump();
}

void query_mapped(WGPUMapAsyncStatus status, WGPUStringView, void *slot, void *) {
    *static_cast<Timed *>(slot) = status == WGPUMapAsyncStatus_Success ? Timed::kReady : Timed::kFailed;
}
void map_query(std::uint32_t slot) {
    WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = query_mapped;
    cb.userdata1 = &g_timed[slot];
    wgpuBufferMapAsync(g_query_read[slot], WGPUMapMode_Read, 0, 16, cb);
}
// The finished measurements, oldest first (ChipTime wants them in the order of the submits).
void read_queries() {
    while (g_timed_oldest != g_timed_next) {
        const std::uint32_t slot = g_timed_oldest % kTimed;
        if (g_timed[slot] == Timed::kWaiting) return;
        if (g_timed[slot] == Timed::kReady) {
            if (const void *mapped = wgpuBufferGetConstMappedRange(g_query_read[slot], 0, 16)) {
                std::uint64_t t[2];
                std::memcpy(t, mapped, sizeof t);
                g_chip_time.result(t[0], t[1]);
            }
            wgpuBufferUnmap(g_query_read[slot]);
        } else {
            g_chip_time.missed();
        }
        g_timed[slot] = Timed::kFree;
        ++g_timed_oldest;
    }
}

namespace post {
// The calls submit() makes after recording, in the same order (upload_data, the parameter records, finish, submit, the timestamps' map,
// the poll; then present()'s present and releases).
#ifdef PS2_DEKO
void run(Job &) {}

#else
void run(Job &j) {
    const auto from = std::chrono::steady_clock::now();
    if (j.blit) wgpuQueueWriteBuffer(g_queue, g_blit_params, 0, j.blit_words, sizeof j.blit_words);
    j.blit = false;
    if (j.writes) {
        wgpuQueueWriteBuffer(g_queue, j.data, 0, j.arena.data(), j.arena.size() * 4);
        if (j.shape_words) wgpuQueueWriteBuffer(g_queue, j.data, j.arena.size() * 4, j.shapes.data(), j.shape_words * 4);
        wgpuQueueWriteBuffer(g_queue, j.params, 0, j.records.data(), j.records.size() * kParamStride);
    }
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(j.enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(j.enc);
    if (j.measure) {
        map_query(j.timed);
    }
    wgpuDevicePoll(g_device, false, nullptr);
    if (j.view) {
        wgpuSurfacePresent(g_surface);
        wgpuTextureViewRelease(j.view);
        wgpuTextureRelease(j.texture);
    }
    j.enc = nullptr;
    j.view = nullptr;
    j.texture = nullptr;
    j.arena.clear();
    j.shapes.used = 0;
    j.shape_words = 0;
    j.records.clear();
    g_state->ns += static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - from).count());
    ++g_state->jobs;
}

#ifdef _WIN32
extern "C" __declspec(dllimport) void *__stdcall GetModuleHandleW(const wchar_t *name);
extern "C" __declspec(dllimport) void *__stdcall GetCurrentThread();
extern "C" __declspec(dllimport) void *__stdcall GetProcAddress(void *module, const char *name);
#endif
#endif  // PS2_DEKO
#ifdef PS2_DEKO
void loop() {}

#else
void loop() {
#ifdef _WIN32  // the name shows in profilers and speedcheck (SetThreadDescription, Windows 10 1607 on, looked up so older systems still start)
    using SetDescription = long(__stdcall *)(void *, const wchar_t *);
    if (void *kernel = GetModuleHandleW(L"kernel32.dll"))
        if (const auto set = reinterpret_cast<SetDescription>(GetProcAddress(kernel, "SetThreadDescription"))) set(GetCurrentThread(), L"ps2 submit");
#elif defined(__linux__)
    pthread_setname_np(pthread_self(), "ps2 submit");
#endif
    std::unique_lock<std::mutex> lock(g_state->mutex);
    for (;;) {
        g_state->cv.wait(lock, [] { return g_state->busy; });
        lock.unlock();
        run(g_state->job);
        lock.lock();
        g_state->busy = false;
        g_state->cv.notify_all();
    }
}

#endif  // PS2_DEKO
void drain() {
    if (!g_state) return;
    std::unique_lock<std::mutex> lock(g_state->mutex);
    if (!g_state->busy) return;
    wt::Scope s(wt::kDrain);
    g_state->cv.wait(lock, [] { return !g_state->busy; });
}

// The job to fill: the last one is done, the thread exists.
#ifdef PS2_DEKO
Job &slot() {
    static Job dummy;
    return dummy;
}

#else
Job &slot() {
    if (!g_state) {
        g_state = new State;
        std::thread(loop).detach();
        std::atexit([] { drain(); });  // the last picture is submitted before the library is torn down
    }
    drain();
    return g_state->job;
}

#endif  // PS2_DEKO
#ifdef PS2_DEKO
void go() {}

#else
void go() {
    std::lock_guard<std::mutex> lock(g_state->mutex);
    g_state->busy = true;
    g_state->cv.notify_all();
}
#endif  // PS2_DEKO
}  // namespace post

#ifdef PS2_DEKO
// ---------------------------------------------------------------------------
// The deko3d backend. gpu.cpp's portable logic (batching, tiles, the decode
// cache, the command queue) is backend-agnostic; only the mechanics below
// this line and the guarded bodies further down know the painter runs on
// deko3d instead of wgpu. The correspondence with the wgpu build:
//
//   wgpu buffer            -> DkBuf (a DkMemBlock plus its CPU/GPU addresses)
//   wgpu bind group        -> the same eight storage buffers bound per submit
//   params dynamic offset  -> the params block bound whole, plus the record
//                             index pushed as a uniform per dispatch (D0 J1)
//   wgpu's implicit        -> an explicit full barrier between every pair of
//   inter-dispatch barrier    commands (DEKO-PLAN Decision 4)
//   wgpu queue submit      -> one command list on a ring of fence-guarded
//                             command-memory slots
//   wgpu buffer mapping    -> the blocks are CPU-uncached, so reads and
//                             writes go through the CPU pointer directly;
//                             a flush fence at each submit tail makes GPU
//                             writes visible before any CPU readback
//
// Everything here fails soft: any failure logs to stderr and init() returns
// false, and gs.cpp falls back to the software renderer.

namespace deko {

constexpr std::uint32_t kSlots = 8;
constexpr std::uint32_t kSlotBytes = 512 * 1024;
// Round 42 (D2-ROUND41-DESK.md section 4): submit chunking.
// An oversized submit is encoded in chunks of at most
// kChunkMaxCmds dispatches, one chunk per kChunkBytes
// sub-segment of the slot's command carve (kChunksPerSlot
// sub-segments per carve), so no single submission ever
// presents the channel more volume than the proven-clean
// envelope. The chunk fences live in the slot fences'
// block, right after them (see deko_device_init).
constexpr std::uint32_t kChunkBytes = 32 * 1024;
constexpr std::uint32_t kChunkMaxCmds = 256;
constexpr std::uint32_t kChunksPerSlot = kSlotBytes / kChunkBytes;
constexpr std::uint32_t kCodeBytes = 512 * 1024;  // D4: room for raster_lite and later specializations (256 KiB overflowed into the probe shaders)

DkMemBlock g_cmd_mem = nullptr;
DkMemBlock g_fence_mem = nullptr;
DkFence *g_fences = nullptr;
DkFence *g_chunk_fences = nullptr;  // round 42: the 4-fence chunk ring, at g_fences + kSlots in the same block
std::uint32_t g_next_slot = 0;
// Round 36 (D2-ROUND35-DESK.md section 4): the data and params
// blocks are ring-owned -- one block per command slot, so a
// submit rewrites only its own slot's pair, and only after
// submit() has waited that slot's fence. The blocks are grown
// uniformly (deko_replace_ring, from ensure_capacity); the
// globals g_data / g_params point at the current slot's pair.
DkBuf *g_data_ring[kSlots] = {};
DkBuf *g_params_ring[kSlots] = {};
std::uint32_t g_submit_slot = 0;  // the slot the submit being built owns
DkMemBlock g_code_mem = nullptr;
DkMemBlock g_ubo_mem = nullptr;
DkGpuAddr g_ubo_addr = 0;
std::uint32_t g_ubo_records = 0;  // record-index slots the dispatch UBO block holds
// D4 timestamp instrument (D4-PERF-PLAN.md section 6.2): a query
// block of counter pairs bracketing every dispatch, one region per
// command slot, read back when the slot is next taken (its fence
// has passed by then). CpuUncached|GpuUncached per the ecosystem
// query row. Only allocated when PS2_DEKO_TIMESTAMPS is on; with
// the key off nothing records anything and the submit stream is
// unchanged.
constexpr std::uint32_t kTsMax = 1024;                   // dispatches stamped per submit (cap; overflow is logged, never wrapped) -- raised 64 -> 256 by the D4 tail settler (D4-TAILSETTLE-BUILD.md): a park submit carries 154-157 dispatches, so the 64 cap stamped only its first 4 rasters
constexpr std::uint32_t kTsSlotBytes = kTsMax * 2 * 16;  // counter pairs per slot: one 16 B report structure per counter (round 44 fix -- see deko_ts_readback)
DkMemBlock g_query_mem = nullptr;
DkGpuAddr g_query_addr = 0;
const std::uint64_t *g_query_cpu = nullptr;
struct TsSlot {
    std::uint32_t count = 0;          // dispatches stamped by the submit that last used this slot
    bool overflow = false;            // that submit had more dispatches than kTsMax
    std::uint64_t serial = 0;         // g_submits of that submit
    double cpu_ms = 0.0;              // its CPU encode time
    std::uint8_t kinds[kTsMax] = {};  // Pipeline of each stamped dispatch (split stages: the parent command's)
};
TsSlot g_ts_slots[kSlots];
bool g_ts_pending[kSlots] = {};  // slot holds a stamped submit not yet read back

void log_error(void *, const char *context, DkResult result, const char *message) {
    std::fprintf(stderr, "[gpu-deko] %s: %s (result %d)\n", context ? context : "deko3d", message ? message : "", static_cast<int>(result));
}

DkMemBlock make_mem(std::uint64_t size, std::uint32_t flags) {
    DkMemBlockMaker maker;
    dkMemBlockMakerDefaults(&maker, g_device, static_cast<std::uint32_t>((size + DK_MEMBLOCK_ALIGNMENT - 1) & ~(DK_MEMBLOCK_ALIGNMENT - 1)));
    maker.flags = flags;
    return dkMemBlockCreate(&maker);
}

// Cross-submit in-flight window (D4, the async-present fault): round 42 found the channel refuses a kickoff ("gpu channel
// kickoff failed, but no error was reported") once ~2,860 GPFIFO entries / ~953 dispatches are queued undrained, and bounded it
// inside one submit (chunks, window of 2). The per-present drain bounded it across submits. Without that drain (PS2_ASYNC_PRESENT,
// PS2_DEKO_PRESENT) work piles up across the vblank submits and frames, so this window bounds the dispatches queued and not
// known finished across submits as well: before a submit is encoded, the oldest submits are waited until it fits.
struct Inflight {
    std::uint32_t slot, cmds;
};
std::deque<Inflight> g_inflight;
std::uint32_t g_inflight_cmds = 0;
constexpr std::uint32_t kInflightMax = 512;
std::uint64_t g_window_waits = 0;
bool window_on() {
    static const bool on = std::getenv("PS2_ASYNC_PRESENT") != nullptr || std::getenv("PS2_DEKO_PRESENT") != nullptr;
    return on;
}
void inflight_drop_slot(std::uint32_t slot) {  // the slot is about to be reused: its list is waited by the taker
    for (auto it = g_inflight.begin(); it != g_inflight.end();)
        if (it->slot == slot) {
            g_inflight_cmds -= it->cmds;
            it = g_inflight.erase(it);
        } else {
            ++it;
        }
}
void inflight_clear() {
    g_inflight.clear();
    g_inflight_cmds = 0;
}
void inflight_note(std::uint32_t slot, std::uint32_t cmds) {
    if (!window_on()) return;
    g_inflight.push_back({slot, cmds});
    g_inflight_cmds += cmds;
}
void inflight_reserve(std::uint32_t cmds) {
    if (!window_on()) return;
    while (!g_inflight.empty() && dkFenceWait(&g_fences[g_inflight.front().slot], 0) == DkResult_Success) {
        g_inflight_cmds -= g_inflight.front().cmds;
        g_inflight.pop_front();
    }
    const std::uint32_t want = std::min(cmds, 2 * kChunkMaxCmds);  // a big submit keeps up to two chunks of its own in flight
    while (!g_inflight.empty() && g_inflight_cmds + want > kInflightMax) {
        dkFenceWait(&g_fences[g_inflight.front().slot], -1);
        g_inflight_cmds -= g_inflight.front().cmds;
        g_inflight.pop_front();
        if (++g_window_waits <= 5 || g_window_waits % 1000 == 0)
            std::fprintf(stderr, "[gpu-deko] [window] wait %llu: %u dispatches still queued before a submit of %u\n",
                         static_cast<unsigned long long>(g_window_waits), g_inflight_cmds, cmds);
    }
}

std::uint32_t take_slot() {
    const std::uint32_t slot = g_next_slot;
    g_next_slot = (g_next_slot + 1) % kSlots;
    inflight_drop_slot(slot);
    return slot;
}

}  // namespace deko

DkBuf *deko_new_buffer(std::uint64_t size) {
    auto *b = new DkBuf();
    b->mem = deko::make_mem(size, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    if (!b->mem) {
        delete b;
        return nullptr;
    }
    b->addr = dkMemBlockGetGpuAddr(b->mem);
    b->cpu = static_cast<std::uint8_t *>(dkMemBlockGetCpuAddr(b->mem));
    b->size = size;
    return b;
}

// A grown buffer's old block must not be freed while the GPU may still be
// reading it; growth is rare and submits are the only GPU work, so wait for
// the queue to drain first.
void deko_replace_buffer(DkBuf *&slot, std::uint64_t size) {
    if (g_queue) dkQueueWaitIdle(g_queue);
    DkBuf *fresh = deko_new_buffer(size);
    if (slot) {
        dkMemBlockDestroy(slot->mem);
        delete slot;
    }
    slot = fresh;
}

// Round 36 (D2-ROUND35-DESK.md section 4): growth of a ring-owned
// block set replaces the whole ring at the new uniform size.
// deko_replace_buffer waits the queue idle before destroying each
// old block (the first call drains it; the rest find it idle), so
// no in-flight list can be reading a destroyed block. The
// current-slot pointer is re-pointed at the fresh block of the
// slot the submit being built owns.
void deko_replace_ring(DkBuf **ring, DkBuf *&current, std::uint64_t size) {
    for (std::uint32_t s = 0; s < deko::kSlots; ++s) deko_replace_buffer(ring[s], size);
    current = ring[deko::g_submit_slot];
}

// The Dispatch uniform (D0 J1) carries one value: the params record index
// of the dispatch about to run. dkCmdBufPushConstants cannot deliver it to
// a compute dispatch: it records 3D-engine constbuf methods
// (ConstbufSelector + LoadConstbufData on the 3D subchannel), while the
// compute engine's uniform buffers are bound by address through the queue's
// control commands and read from memory (queue_compute.cpp). The first D2
// gate boot proved the consequence: every dispatch ran with the zero-filled
// block's index 0, so in any multi-command submit every dispatch after the
// first read another command's params record and the painter faulted on a
// garbage offset. The index therefore lives in memory, one 256 B slot per
// record index, slot k prefilled with k (the contents never change), and
// deko_submit_commands binds each command's own slot before dispatching it
// -- the SPM deko backend's pattern (per-dispatch dkCmdBufBindUniformBuffer;
// it uses PushConstants nowhere). Grows with the params records, from
// ensure_capacity, which every submit runs before encoding.
void deko_ensure_ubo() {
    const std::uint32_t want = static_cast<std::uint32_t>(g_param_records.size());
    if (want <= deko::g_ubo_records && deko::g_ubo_records > 0) return;
    std::uint32_t cap = deko::g_ubo_records ? deko::g_ubo_records : 256;
    while (cap < want) cap *= 2;
    if (g_queue) dkQueueWaitIdle(g_queue);  // a queued list may still bind the old block
    DkMemBlock fresh = deko::make_mem(static_cast<std::uint64_t>(cap) * 256, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    if (!fresh) return;  // keep the old block; the alternative is no backend at all
    auto *slots = static_cast<std::uint32_t *>(dkMemBlockGetCpuAddr(fresh));
    std::memset(slots, 0, static_cast<std::uint64_t>(cap) * 256);
    for (std::uint32_t k = 0; k < cap; ++k) slots[k * 64] = k;
    if (deko::g_ubo_mem) dkMemBlockDestroy(deko::g_ubo_mem);
    deko::g_ubo_mem = fresh;
    deko::g_ubo_addr = dkMemBlockGetGpuAddr(fresh);
    deko::g_ubo_records = cap;
}

// Queue a barrier and a flushing fence behind everything submitted so far
// and wait for it: after this returns, all GPU writes are visible to the
// CPU and no command list is still running.
void deko_wait_idle() {
    if (!g_queue || !g_cmdbuf) return;
    const std::uint32_t slot = deko::take_slot();
    dkFenceWait(&deko::g_fences[slot], -1);
    dkCmdBufClear(g_cmdbuf);
    dkCmdBufAddMemory(g_cmdbuf, deko::g_cmd_mem, slot * deko::kSlotBytes, deko::kSlotBytes - 256);
    dkCmdBufBarrier(g_cmdbuf, DkBarrier_Full, DkInvalidateFlags_L2Cache);
    dkCmdBufSignalFence(g_cmdbuf, &deko::g_fences[slot], true);
    // Round 40 (D2-ROUND39-DESK.md section 5): the flush-log
    // pair around wait_idle's own submit+flush, tagged
    // wait_idle and carrying the last submit's serial, so
    // the read_back drains are covered by the same serial
    // discipline as the submit tail. FLUSHLOG-gated:
    // printing and one state query only, nothing is
    // recorded.
    if (g_flushlog_enabled)
        std::fprintf(stderr, "[gpu-deko] [flushlog] wait_idle pre: after submit %llu, slot %u, queue errstate %d\n",
                     static_cast<unsigned long long>(g_submits), slot, dkQueueIsInErrorState(g_queue) ? 1 : 0);
    dkQueueSubmitCommands(g_queue, dkCmdBufFinishList(g_cmdbuf));
    dkQueueFlush(g_queue);  // push the fence's semaphore commands out before waiting on it
    if (g_flushlog_enabled)
        std::fprintf(stderr, "[gpu-deko] [flushlog] wait_idle post: after submit %llu, slot %u, queue errstate %d\n",
                     static_cast<unsigned long long>(g_submits), slot, dkQueueIsInErrorState(g_queue) ? 1 : 0);
    dkFenceWait(&deko::g_fences[slot], -1);
    g_gpu_done_serial = g_serial;  // everything submitted so far has finished (cache hazard guard)
    deko::inflight_clear();
}

// D4 timestamp readback (D4-PERF-PLAN.md section 6.2): the slot's
// fence has passed (submit() waited on it), so the
// counters its last submit wrote are final. Prints per-dispatch
// durations and the inter-dispatch gaps between them -- the gap
// is the barrier price, D4's primary metric -- plus the submit's
// GPU span and CPU encode time, and feeds busy_ms()'s accumulators
// with the sum of durations. Timestamp ticks x 1.6276 = ns
// (DEKO-STRAND-ECOSYSTEM.md section 4). A list that errored
// mid-submit leaves stale counter pairs behind; a non-monotonic
// read is discarded loudly instead of poisoning the record.
extern std::uint64_t g_presentlog_frames;  // defined with the present-path instrument below
void deko_ts_readback(std::uint32_t slot) {
    const deko::TsSlot &ts = deko::g_ts_slots[slot];
    const std::uint64_t *t = deko::g_query_cpu + slot * (deko::kTsSlotBytes / 8);
    // Round 44 fix: a dkCmdBufReportCounter report is a 16 B
    // structure -- counter value at +0, timestamp at +8 -- and
    // its address must be 16 B aligned (dk_variable.cpp:
    // DK_DEBUG_DATA_ALIGN(addr, 16)). The instrument's first
    // layout packed bare uint64s at an 8 B stride, so every
    // post-dispatch report sat at ts_base + 8 (mod 16) and the
    // first timestamped submit FATALed in the alignment check
    // (stderr-r43.log). Reports now sit one per 16 B cell (pair
    // stride 32 B; kTsSlotBytes counts 16 B per counter), and a
    // report's timestamp is the second uint64 of its cell --
    // the ecosystem query row's layout (SwitchWakerHD
    // backend.cpp: "16 bytes per report: counter value,
    // timestamp", read back at +8).
    auto stamp = [&](std::uint32_t j) { return t[j * 2 + 1]; };
    const std::uint32_t n = ts.count;
    bool sane = n > 0;
    for (std::uint32_t j = 1; j < 2 * n && sane; ++j) sane = stamp(j) >= stamp(j - 1);
    if (!sane) {
        std::fprintf(stderr, "[gpu-deko] ts submit %llu slot %u: counters not monotonic (list errored?); discarded\n",
                     static_cast<unsigned long long>(ts.serial), slot);
        return;
    }
    std::uint64_t busy_ticks = 0, gap_ticks = 0;
    for (std::uint32_t i = 0; i < n; ++i) busy_ticks += stamp(2 * i + 1) - stamp(2 * i);
    for (std::uint32_t i = 1; i < n; ++i) gap_ticks += stamp(2 * i) - stamp(2 * i - 1);
    const std::uint64_t span_ticks = stamp(2 * n - 1) - stamp(0);
    const double tick_ms = 1.6276 / 1e6;
    // PS2_DEKO_TSSUM=1 (D4 GPU floor): no per-submit / per-dispatch lines; GPU time per pipeline summed and printed once per
    // 300 presented pictures ([gpu-ts], ms per present), so a whole drive can carry the timestamps.
    static const bool tssum = [] { const std::string v = os::env("PS2_DEKO_TSSUM"); return !v.empty() && v != "0"; }();
    if (tssum) {
        static double kind_ms[kPipelines + 9] = {}, busy_ms = 0, gap_ms = 0, span_ms = 0;
        static std::uint64_t kind_n[kPipelines + 9] = {}, submits = 0, last_frames = 0;
        for (std::uint32_t i = 0; i < n; ++i) {
            kind_ms[ts.kinds[i]] += (stamp(2 * i + 1) - stamp(2 * i)) * tick_ms;
            ++kind_n[ts.kinds[i]];
        }
        busy_ms += busy_ticks * tick_ms;
        gap_ms += gap_ticks * tick_ms;
        span_ms += span_ticks * tick_ms;
        ++submits;
        const std::uint64_t frames = g_presentlog_frames;
        if (frames >= last_frames + 300) {
            const double p = static_cast<double>(frames - last_frames);
            std::fprintf(stderr, "[gpu-ts] %.0f presents, %llu submits, ms per present: busy %.2f gaps %.2f span %.2f |", p,
                         static_cast<unsigned long long>(submits), busy_ms / p, gap_ms / p, span_ms / p);
            static const char *const card_ops[8] = {"card-store", "card-storez", "card-display", "card-load", "card-loadz", "card-copy", "card-draw", "card-fed-draw"};
            for (int k = 0; k <= kPipelines + 8; ++k)  // kPipelines: the card path's sections (hwdraw_deko); past it: its ops (PS2_GPU_HW_TSOP=1)
                if (kind_n[k]) std::fprintf(stderr, " %s %.2f (%.1f/p)", k < kPipelines ? kEntryPoints[k] : k == kPipelines ? "card" : card_ops[k - kPipelines - 1], kind_ms[k] / p, kind_n[k] / p);
            std::fprintf(stderr, " | bins %.1f/p tiles %.0f/p entries %.0f/p (%.1f per tile)\n", g_tsum_batches / p, g_tsum_tiles / p, g_tsum_entries / p,
                         g_tsum_tiles ? static_cast<double>(g_tsum_entries) / g_tsum_tiles : 0.0);
            g_tsum_tiles = g_tsum_entries = g_tsum_batches = 0;
            {
                std::vector<std::pair<std::uint64_t, std::uint64_t>> v(g_feat_prims.begin(), g_feat_prims.end());
                std::sort(v.begin(), v.end(), [](const auto &a, const auto &c) { return a.second > c.second; });
                std::uint64_t all = 0;
                for (const auto &e : v) all += e.second;
                std::fprintf(stderr, "[gpu-feat] %.0f presents: %zu combos, %llu shapes, %llu setups | top (fpsm:mip:flags shapes%% batches):", p, v.size(),
                             static_cast<unsigned long long>(all), static_cast<unsigned long long>(g_feat_setups));
                for (std::size_t i = 0; i < v.size() && i < 10; ++i)
                    std::fprintf(stderr, " %llx:%llu:%04llx %.1f%% %llu", static_cast<unsigned long long>(v[i].first >> 40), static_cast<unsigned long long>((v[i].first >> 32) & 1u),
                                 static_cast<unsigned long long>(v[i].first & 0xFFFFFFFFu), all ? 100.0 * v[i].second / all : 0.0,
                                 static_cast<unsigned long long>(g_feat_batches[v[i].first]));
                std::fprintf(stderr, " | textured setups by tpsm:cpsm:");
                std::vector<std::pair<std::uint32_t, std::uint64_t>> tv(g_feat_tpsm.begin(), g_feat_tpsm.end());
                std::sort(tv.begin(), tv.end(), [](const auto &a, const auto &c) { return a.second > c.second; });
                for (std::size_t i = 0; i < tv.size() && i < 8; ++i) std::fprintf(stderr, " %02x:%02x %llu", tv[i].first & 0x3Fu, tv[i].first >> 8, static_cast<unsigned long long>(tv[i].second));
                g_feat_tpsm.clear();
                std::fprintf(stderr, "\n");
                g_feat_prims.clear();
                g_feat_batches.clear();
                g_feat_setups = 0;
            }
            for (int k = 0; k <= kPipelines + 8; ++k) kind_ms[k] = 0, kind_n[k] = 0;
            busy_ms = gap_ms = span_ms = 0;
            submits = 0;
            last_frames = frames;
        }
        g_measured_ns += static_cast<std::uint64_t>(busy_ticks * 1.6276 + 0.5);
        ++g_measured;
        return;
    }
    std::fprintf(stderr, "[gpu-deko] ts submit %llu slot %u: %u dispatches%s, span %.3f ms, busy %.3f ms, gaps %.3f ms, cpu %.3f ms\n",
                 static_cast<unsigned long long>(ts.serial), slot, n, ts.overflow ? " (overflow)" : "",
                 span_ticks * tick_ms, busy_ticks * tick_ms, gap_ticks * tick_ms, ts.cpu_ms);
    for (std::uint32_t i = 0; i < n; ++i) {
        const double dur = (stamp(2 * i + 1) - stamp(2 * i)) * tick_ms;
        if (i)
            std::fprintf(stderr, "[gpu-deko] ts   [%u] %s dur %.3f ms gap %.3f ms\n", i, ts.kinds[i] < kPipelines ? kEntryPoints[ts.kinds[i]] : "card", dur,
                         (stamp(2 * i) - stamp(2 * i - 1)) * tick_ms);
        else
            std::fprintf(stderr, "[gpu-deko] ts   [%u] %s dur %.3f ms gap -\n", i, ts.kinds[i] < kPipelines ? kEntryPoints[ts.kinds[i]] : "card", dur);
    }
    g_measured_ns += static_cast<std::uint64_t>(busy_ticks * 1.6276 + 0.5);
    ++g_measured;
}

void deko_submit_commands(unsigned skip, std::uint32_t slot) {
    // Round 36 (D2-ROUND35-DESK.md section 4): the slot was
    // taken and its fence waited by submit(), before the
    // rewrites of the slot's data/params blocks; the round-32
    // [wait] slot-reuse marker prints there now, ahead of the
    // wait it names. This list binds the slot's blocks through
    // g_data / g_params, which submit() re-pointed.
    // D4 timestamps (D4-PERF-PLAN.md section 6.2): this slot's
    // previous list has finished, so read back the counters it was
    // stamped with before the slot is reused -- one submit later,
    // never waited on in the frame path. With the key off nothing
    // was stamped and nothing is read.
    if (g_ts_enabled && deko::g_ts_pending[slot]) {
        deko_ts_readback(slot);
        deko::g_ts_pending[slot] = false;
    }
    const auto ts_cpu_start = std::chrono::steady_clock::now();
    std::uint32_t ts_n = 0;   // dispatches stamped so far in this submit
    bool ts_over = false;     // this submit passed the stamp cap
    const DkGpuAddr ts_base = deko::g_query_addr + static_cast<DkGpuAddr>(slot) * deko::kTsSlotBytes;
    // Bracket one dispatch with its counter pair (immediately
    // before / immediately after the dispatch call, so the barrier
    // and bind work between two dispatches lands in the gap). Both
    // lambdas are no-ops with the key off, so the encoded stream is
    // unchanged.
    auto ts_pre = [&](Pipeline kind) {
        if (!g_ts_enabled) return;
        if (ts_n < deko::kTsMax) {
            dkCmdBufReportCounter(g_cmdbuf, DkCounter_Timestamp, ts_base + ts_n * 32);
            deko::g_ts_slots[slot].kinds[ts_n] = static_cast<std::uint8_t>(kind);
        } else {
            ts_over = true;
        }
    };
    auto ts_post = [&]() {
        if (!g_ts_enabled) return;
        if (ts_n < deko::kTsMax) {
            dkCmdBufReportCounter(g_cmdbuf, DkCounter_Timestamp, ts_base + ts_n * 32 + 16);
            ++ts_n;
        }
    };
    dkCmdBufClear(g_cmdbuf);
    dkCmdBufAddMemory(g_cmdbuf, deko::g_cmd_mem, slot * deko::kSlotBytes, deko::kChunkBytes - 256);
    // Round 14 (D2-ROUND13-DIAGNOSIS.md §4.3): the two-dispatch
    // gather/scatter split's submit setup. For every upload /
    // copy_write command the wiring will split, build the chunk
    // plan and push its extra params records now: one gather
    // record per chunk (the command's own record cloned, with the
    // chunk item offset at word 3 -- copy_write's word 3 is its
    // dsax, so its offset rides word 8, the first word past its
    // 8-word record) and one scatter record per chunk
    // ({GS_PAIR_BASE, 0, chunk lanes}). Chunks hold at most
    // 65,536 lanes, the pair arena's capacity; pair slots are
    // chunk-local. The records are pushed after submit()'s params
    // upload, so the block is re-grown and re-uploaded before
    // anything is encoded (nothing is recorded yet at this point,
    // and the buffer replacement waits the queue idle first).
    struct SplitChunk {
        std::uint32_t gather_param, scatter_param, x, y;
    };
    const bool split_live = g_split_armed && g_split_shaders_ok;
    std::vector<std::vector<SplitChunk>> split_plan(g_commands.size());
    if (split_live) {
        bool any = false;
        for (std::size_t ci = 0; ci < g_commands.size(); ++ci) {
            const Command &c = g_commands[ci];
            if (skip & (1u << c.pipeline)) continue;
            if (c.pipeline != kUpload && c.pipeline != kCopyWrite) continue;
            const std::uint32_t padded = c.x * c.y * 64u;
            if (!padded || c.param >= g_param_records.size()) continue;
            any = true;
            for (std::uint32_t off = 0; off < padded; off += 65536u) {
                const std::uint32_t lanes = std::min(65536u, padded - off);
                std::array<std::uint32_t, kParamStride / 4> grec = g_param_records[c.param];
                grec[c.pipeline == kUpload ? 3u : 8u] = off;
                g_param_records.push_back(grec);
                SplitChunk ch;
                ch.gather_param = static_cast<std::uint32_t>(g_param_records.size() - 1);
                ch.scatter_param = push_params({GS_PAIR_BASE, 0u, lanes});
                const std::uint32_t groups = lanes / 64u;
                ch.x = std::min(groups, 1024u);
                ch.y = (groups + 1023u) / 1024u;
                split_plan[ci].push_back(ch);
            }
        }
        if (any) {
            ensure_capacity();
            std::memcpy(g_params->cpu, g_param_records.data(), g_param_records.size() * kParamStride);
        }
    }
    // Round 16 (D2-ROUND16-PLAN.md §3.3): the L3 kernel split's
    // submit setup. For every upload / copy_write command the
    // staged wiring will split, build the chunk plan and push its
    // extra params records now: one EXPAND record per chunk (the
    // command's own record cloned, with the chunk item offset at
    // word 3 -- copy_write's word 3 is its dsax, so its offset
    // rides word 8, as the gathers') and one stage record per
    // chunk ({GS_PAIR_BASE, 0, chunk items}, the scatter's form).
    // Chunks hold at most 32,768 padded lanes, the descriptor
    // arena's capacity (8 words per texel at GS_PAIR_BASE);
    // descriptor slots are chunk-local. LOCATE, FETCH and STORE
    // run over the chunk's padded grid with the chunk's item
    // count in their record, so their head guards keep the grid's
    // padded lanes -- and EXPAND's zero descriptors for
    // past-total lanes, which sit only at slots past the item
    // count -- inert. As with round 14, the records are pushed
    // after submit()'s params upload, so the block is re-grown
    // and re-uploaded before anything is encoded.
    struct Split3Chunk {
        std::uint32_t expand_param, stage_param, x, y;
    };
    const bool split3_live = g_split3_armed && g_split3_shaders_ok;
    std::vector<std::vector<Split3Chunk>> split3_plan(g_commands.size());
    if (split3_live) {
        bool any = false;
        for (std::size_t ci = 0; ci < g_commands.size(); ++ci) {
            const Command &c = g_commands[ci];
            if (skip & (1u << c.pipeline)) continue;
            if (c.pipeline != kUpload && c.pipeline != kCopyWrite) continue;
            const std::uint32_t padded = c.x * c.y * 64u;
            if (!padded || c.param >= g_param_records.size()) continue;
            const std::uint32_t total = c.pipeline == kUpload ? g_param_records[c.param][2]
                                                              : g_param_records[c.param][5] * g_param_records[c.param][6];
            if (!total) continue;
            any = true;
            for (std::uint32_t off = 0; off < padded && off < total; off += 32768u) {
                const std::uint32_t chunk_padded = std::min(32768u, padded - off);
                const std::uint32_t items = std::min(chunk_padded, total - off);
                std::array<std::uint32_t, kParamStride / 4> grec = g_param_records[c.param];
                grec[c.pipeline == kUpload ? 3u : 8u] = off;
                g_param_records.push_back(grec);
                Split3Chunk ch;
                ch.expand_param = static_cast<std::uint32_t>(g_param_records.size() - 1);
                ch.stage_param = push_params({GS_PAIR_BASE, 0u, items});
                const std::uint32_t groups = chunk_padded / 64u;
                ch.x = std::min(groups, 1024u);
                ch.y = (groups + 1023u) / 1024u;
                split3_plan[ci].push_back(ch);
            }
        }
        if (any) {
            ensure_capacity();
            std::memcpy(g_params->cpu, g_param_records.data(), g_param_records.size() * kParamStride);
        }
    }
    // The CPU filled the storage buffers through uncached pointers; flush
    // and invalidate so the dispatches see those writes, then a full
    // barrier between every pair of commands (Decision 4).
    dkCmdBufBarrier(g_cmdbuf, DkBarrier_Full, DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader);
    const DkBufExtents ssbo[8] = {{g_vram->addr, static_cast<std::uint32_t>(g_vram->size)},
                                  {g_tables->addr, static_cast<std::uint32_t>(g_tables->size)},
                                  {g_params->addr, static_cast<std::uint32_t>(g_params->size)},
                                  {g_data->addr, static_cast<std::uint32_t>(g_data->size)},
                                  {g_clut->addr, static_cast<std::uint32_t>(g_clut->size)},
                                  {g_scratch->addr, static_cast<std::uint32_t>(g_scratch->size)},
                                  {g_cache->addr, static_cast<std::uint32_t>(g_cache->size)},
                                  {g_decoded->addr, static_cast<std::uint32_t>(g_decoded->size)}};
    // Round 32 (D2-ROUND31-DESK.md section 5): the buffer
    // base map, printed once at the first submit (all eight
    // buffers are live by then), so a fault VA decomposes
    // to (buffer, word index) by subtraction alone. Six of
    // the buffers are fixed for the process's life; data
    // and params are ring-owned since round 36 (one block
    // per command slot, grown uniformly), so the eight
    // lines print slot 0's pair -- the first submit takes
    // slot 0, so those are the blocks it binds -- the two
    // ring lines after them list every slot's bases, and
    // the ENCLOG submit header below repeats the current
    // slot's two bases on every submit.
    static bool ssbo_map_logged = false;
    if (!ssbo_map_logged) {
        ssbo_map_logged = true;
        static const char *const ssbo_names[8] = {"vram", "tables", "params", "data", "clut", "scratch", "cache", "decoded"};
        for (int i = 0; i < 8; ++i)
            std::fprintf(stderr, "[gpu-deko] [ssbo] %s base %#llx size %u\n", ssbo_names[i],
                         static_cast<unsigned long long>(ssbo[i].addr), ssbo[i].size);
        for (int r = 0; r < 2; ++r) {
            DkBuf **ring = r == 0 ? deko::g_params_ring : deko::g_data_ring;
            std::fprintf(stderr, "[gpu-deko] [ssbo] %s ring bases:", r == 0 ? "params" : "data");
            for (std::uint32_t s = 0; s < deko::kSlots; ++s)
                std::fprintf(stderr, " %#llx", static_cast<unsigned long long>(ring[s] ? ring[s]->addr : 0));
            std::fprintf(stderr, "\n");
        }
    }
    if (g_enclog_enabled)
        std::fprintf(stderr, "[gpu-deko] [enclog] submit %llu: %zu commands, data base %#llx, params base %#llx\n",
                     static_cast<unsigned long long>(g_submits), g_commands.size(),
                     static_cast<unsigned long long>(g_data->addr), static_cast<unsigned long long>(g_params->addr));
    dkCmdBufBindStorageBuffers(g_cmdbuf, DkStage_Compute, 0, ssbo, 8);
    const DkShader *bound = nullptr;
    bool first = true;
    // Round 42 (D2-ROUND41-DESK.md section 4): submit
    // chunking. Round 40's flushlog window convicted a
    // kickoff-level refusal driven by total submission
    // volume: the attract -> title transition submit
    // presented 953 commands (~2,860 GPFIFO entries,
    // ~835 KB of queue command words) in one guest frame,
    // 2.5x the largest submit that ever flushed clean
    // (381 commands), and a Queue::flush() kickoff during
    // its processing was refused with an empty error
    // notification. A submit is therefore encoded in
    // chunks of at most deko::kChunkMaxCmds dispatches.
    // Chunk 0 is the prologue above -- the head barrier
    // and the storage binds just recorded, on sub-segment
    // 0 of the slot's carve (the AddMemory above now spans
    // one sub-segment). Each later chunk re-opens the
    // cmdbuf on the next sub-segment of the same carve --
    // never a segment an in-flight chunk is still reading,
    // so no host encode can land in a live list (the
    // round-35 shape, held per chunk) -- and re-records
    // the head barrier and the binds, control state not
    // carrying across lists, with the shader and
    // first-dispatch tracking reset to match. A non-final
    // chunk signals a fence from the 4-fence chunk ring;
    // the final chunk signals the slot fence exactly as
    // before, so submit(), read_back and deko_wait_idle
    // keep their contract and g_submits still counts
    // guest submits, not chunks. A sliding window bounds
    // the chunks in flight to 2: opening chunk k >= 2
    // first waits chunk k-2's fence, so at most ~512
    // dispatches are ever undrained, and the wait
    // precedes chunk k's encode, overlapped with chunk
    // k-1's execution; only submits of 513+ dispatches
    // ever pay it. A submit of at most kChunkMaxCmds
    // dispatches never leaves chunk 0: no chunk close
    // runs mid-encode, the tail's close_chunk(true) emits
    // exactly the pre-round-42 tail sequence, and the
    // encoded stream is byte-identical to the
    // pre-chunking stream -- zero added flushes, fences
    // or waits. A boundary never falls inside a dispatch
    // or inside a split group: the plain path breaks in
    // whole commands, the split path in whole
    // gather/scatter pairs, the split3 path in whole
    // 4-stage groups, and the D4 timestamp counter pairs
    // ride inside their chunk (the breaks sit between
    // dispatches), so the timestamp accounting is
    // unchanged. The FLUSHLOG pre-marker prints once per
    // submit, inside chunk 0's close, ahead of its submit
    // (the round-40 position); the post-marker prints
    // after the final chunk's flush; a gated per-chunk
    // line ahead of each chunk's submit names the chunk a
    // future death dies in.
    std::uint32_t chunk_index = 0;  // chunk of this submit being encoded
    std::uint32_t chunk_cmds = 0;   // dispatches encoded into the current chunk
    std::uint32_t chunk_disp = 0, chunk_disp_hist[4] = {};  // painter dispatches only (the card path's draws add command words, not queue entries): the in-flight window counts these
    auto open_chunk = [&](std::uint32_t k) {
        // Sliding window of 2: chunk k-2 has completed
        // before chunk k is encoded. For k >=
        // kChunksPerSlot this also covers the sub-segment
        // guard below (chunk k-kChunksPerSlot <= k-2 was
        // waited when chunk k-kChunksPerSlot+2 opened).
        // Window: chunk k-2 must have finished when the two chunks before k carry more than one chunk's worth of painter dispatches (the
        // round-42 limit is about queued dispatches); a chunk of mostly card draws only needs k-4 done, the ring of four chunk fences.
        if (k >= 1) chunk_disp_hist[(k - 1) % 4] = chunk_disp;
        chunk_disp = 0;
        if (k >= 2 && chunk_disp_hist[(k - 1) % 4] + chunk_disp_hist[(k - 2) % 4] > deko::kChunkMaxCmds) dkFenceWait(&deko::g_chunk_fences[(k - 2) % 4], -1);
        if (k >= 4) dkFenceWait(&deko::g_chunk_fences[(k - 4) % 4], -1);
        // Sub-segment guard: sub-segment k % kChunksPerSlot
        // was last written by chunk k-kChunksPerSlot; wait
        // its fence before the segment is rewritten.
        // Already complete under the window (see above);
        // kept as the desk's belt-and-braces, returns at
        // once.
        if (k >= deko::kChunksPerSlot) dkFenceWait(&deko::g_chunk_fences[k % 4], -1);
        dkCmdBufClear(g_cmdbuf);
        dkCmdBufAddMemory(g_cmdbuf, deko::g_cmd_mem,
                          slot * deko::kSlotBytes + (k % deko::kChunksPerSlot) * deko::kChunkBytes,
                          deko::kChunkBytes - 256);
        dkCmdBufBarrier(g_cmdbuf, DkBarrier_Full, DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader);
        dkCmdBufBindStorageBuffers(g_cmdbuf, DkStage_Compute, 0, ssbo, 8);
        bound = nullptr;
        first = true;
        chunk_cmds = 0;
    };
    auto close_chunk = [&](bool final) {
        if (final)
            dkCmdBufSignalFence(g_cmdbuf, &deko::g_fences[slot], true);
        else
            dkCmdBufSignalFence(g_cmdbuf, &deko::g_chunk_fences[chunk_index % 4], true);
    // Round 40 (D2-ROUND39-DESK.md section 5): the flush-log
    // pre-marker, printed immediately before the submit+flush
    // tail. It names this submit's serial and slot, the
    // command census of the list about to be handed to the
    // queue (per-pipeline counts and grids over the commands
    // the encode loop did not skip -- the entry set as
    // submitted; a '*' after a grid means the kind's commands
    // did not all share it), the kDisplay command's source
    // words when one is present (its params record's
    // geometry head: fbp, fbw, psm, dbx, dby, width, height,
    // halved), and the queue's error state read at this
    // point. FLUSHLOG-gated: host-side printing and one state
    // query only, nothing is recorded, so the encoded stream
    // is unchanged with the key on or off.
        if (g_flushlog_enabled && !chunk_index) {
        char census[512];
        int cn = 0;
        census[0] = '\0';
        std::uint32_t enc_n = 0;
        for (int k = 0; k < kPipelines; ++k) {
            const Pipeline kind = static_cast<Pipeline>(k);
            std::uint32_t count = 0, gx = 0, gy = 0;
            bool mixed = false;
            for (const Command &c : g_commands) {
                if (skip & (1u << c.pipeline)) continue;
                if (c.pipeline != kind) continue;
                if (count && (c.x != gx || c.y != gy)) mixed = true;
                if (!count) { gx = c.x; gy = c.y; }
                ++count;
            }
            enc_n += count;
            if (count && cn < static_cast<int>(sizeof census) - 64)
                cn += std::snprintf(census + cn, sizeof census - static_cast<std::size_t>(cn),
                                    "%s%s:%u@%ux%u%s", cn ? " " : "", kEntryPoints[kind], count, gx, gy, mixed ? "*" : "");
        }
        char disp[192];
        disp[0] = '\0';
        for (const Command &c : g_commands) {
            if (skip & (1u << c.pipeline)) continue;
            if (c.pipeline != kDisplay) continue;
            std::uint32_t w[8] = {};
            if (c.param < g_param_records.size())
                for (int j = 0; j < 8; ++j) w[j] = g_param_records[c.param][j];
            std::snprintf(disp, sizeof disp, ", disp src {%u, %u, %u, %u, %u, %u, %u, %u}",
                          w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
            break;
        }
        std::fprintf(stderr, "[gpu-deko] [flushlog] submit %llu slot %u pre: %u cmds [%s]%s, queue errstate %d\n",
                     static_cast<unsigned long long>(g_submits), slot, enc_n, census, disp,
                     dkQueueIsInErrorState(g_queue) ? 1 : 0);
        }
        if (g_flushlog_enabled)
            std::fprintf(stderr, "[gpu-deko] [flushlog] submit %llu chunk %u: %u cmds\n",
                         static_cast<unsigned long long>(g_submits), chunk_index, chunk_cmds);
        dkQueueSubmitCommands(g_queue, dkCmdBufFinishList(g_cmdbuf));
        dkQueueFlush(g_queue);  // the signaled fence's semaphore commands pend in the queue's cmdbuf until flushed
        if (final && g_flushlog_enabled)
            std::fprintf(stderr, "[gpu-deko] [flushlog] submit %llu slot %u post: flush returned, queue errstate %d\n",
                         static_cast<unsigned long long>(g_submits), slot, dkQueueIsInErrorState(g_queue) ? 1 : 0);
    };
    auto chunk_break = [&](std::uint32_t unit) {
        if (chunk_cmds && chunk_cmds + unit > deko::kChunkMaxCmds) {
            close_chunk(false);
            open_chunk(++chunk_index);
        }
    };
    // The card path (PS2_GPU_HW=1, hwdraw_deko.cpp): its draws and its load / write-back work run in order with the compute commands,
    // recorded into the same lists. Its work counts against the chunk budget in the same units (room); after it the painter's compute
    // state is recorded again.
    const bool card_work = g_live && hw::live_pending();
    struct CardRoom {
        std::function<bool(std::uint32_t)> fn;
    } card_room{[&](std::uint32_t units) {
        const std::uint32_t before = chunk_index;
        chunk_break(std::min(units, deko::kChunkMaxCmds));
        chunk_cmds += units;
        return chunk_index != before;
    }};
    const auto card_room_fn = [](void *u, std::uint32_t units) { return static_cast<CardRoom *>(u)->fn(units); };
    if (card_work) hw::live_prepare_deko(slot);
    // PS2_GPU_HW_TSOP=1 (with the timestamps): each card op stamped in its own bucket instead of one stamp pair around the card's work
    static const bool tsop = os::env("PS2_GPU_HW_TSOP") == "1";
    struct CardTs {
        std::function<void(int)> fn;
    } card_ts{[&](int sub) {
        if (sub >= 0) ts_pre(static_cast<Pipeline>(kPipelines + 1 + sub));
        else ts_post();
    }};
    hw::g_card_ts = tsop && g_ts_enabled ? [](void *u, int sub) { static_cast<CardTs *>(u)->fn(sub); } : nullptr;
    hw::g_card_ts_user = &card_ts;
    const auto card_before = [&](std::uint32_t upto) {
        if (!hw::g_card_ts) ts_pre(static_cast<Pipeline>(kPipelines));
        hw::live_encode_deko(g_cmdbuf, upto, card_room_fn, &card_room);
        if (!hw::g_card_ts) ts_post();
        dkCmdBufBarrier(g_cmdbuf, DkBarrier_Full, DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader | DkInvalidateFlags_Image);
        dkCmdBufBindStorageBuffers(g_cmdbuf, DkStage_Compute, 0, ssbo, 8);
        bound = nullptr;
        first = true;
    };
    for (std::size_t ci = 0; ci < g_commands.size(); ++ci) {
        if (card_work && hw::live_before(static_cast<std::uint32_t>(ci))) card_before(static_cast<std::uint32_t>(ci));
        const Command &c = g_commands[ci];
        if (skip & (1u << c.pipeline)) continue;
        ++g_dispatches[c.pipeline];
        // Round 32 (D2-ROUND31-DESK.md section 5): the encode
        // log, one line per command as it is encoded -- ahead
        // of the submit that runs it, so a faulting submit's
        // full command list is already in the log when a
        // fence reports the error. For the pipelines whose
        // shader index is assembled from arena-resident data,
        // the feeding words are read back from the arena CPU
        // pointer (g_data->cpu, which upload_data filled for
        // this submit) at encode time: load_clut's first
        // records' slot words (rec[1], the word the shader
        // multiplies by CLUT_ENTRIES), decode's offsets,
        // upload's first record (words 0-8). A command the
        // wiring splits logs its own param/grid; the derived
        // chunk dispatches are not logged separately.
        // ENCLOG-gated; with the key off nothing prints and
        // the encoded stream is unchanged.
        if (g_enclog_enabled) {
            char eline[640];
            const bool have_rec = c.param < g_param_records.size();
            const std::uint32_t pw0 = have_rec ? g_param_records[c.param][0] : 0u;
            const std::uint32_t pw1 = have_rec ? g_param_records[c.param][1] : 0u;
            const std::uint32_t pw2 = have_rec ? g_param_records[c.param][2] : 0u;
            // Round 34 (D2-ROUND33-DESK.md section 5): the UBO
            // slot address the encode loop binds for this
            // command's param_index (the Dispatch-uniform slot
            // block; the plain-path bind further down uses the
            // same expression), printed with every command --
            // the indicted delivery step's own value.
            int en = std::snprintf(eline, sizeof eline,
                                   "[gpu-deko] [enclog] submit %llu cmd %zu: %s (%u) param %u grid %u x %u, params {%u, %u, %u}, ubo %#llx",
                                   static_cast<unsigned long long>(g_submits), ci, kEntryPoints[c.pipeline],
                                   static_cast<unsigned>(c.pipeline), c.param, c.x, c.y, pw0, pw1, pw2,
                                   static_cast<unsigned long long>(deko::g_ubo_addr + static_cast<DkGpuAddr>(c.param) * 256));
            if (en > 0) {
                if (static_cast<std::size_t>(en) >= sizeof eline) en = static_cast<int>(sizeof eline) - 1;
                const std::uint32_t *arena = g_data && g_data->cpu ? reinterpret_cast<const std::uint32_t *>(g_data->cpu) : nullptr;
                const std::uint64_t arena_words = arena ? g_data->size / 4 : 0;
                if (c.pipeline == kLoadClut && arena) {
                    const std::uint32_t shown = pw1 < 4u ? pw1 : 4u;
                    std::uint32_t slots[4] = {0u, 0u, 0u, 0u};
                    std::uint32_t firsts[4] = {0u, 0u, 0u, 0u};
                    for (std::uint32_t k = 0; k < shown; ++k) {
                        const std::uint64_t at = static_cast<std::uint64_t>(pw0) + k * 12u + 1u;
                        if (at < arena_words) slots[k] = arena[at];
                        // Round 34 (D2-ROUND33-DESK.md section 5):
                        // rec[0] of the same records -- the word
                        // load_clut's before-read multiplies by
                        // CLUT_ENTRIES (data[first]).
                        const std::uint64_t at0 = static_cast<std::uint64_t>(pw0) + k * 12u;
                        if (at0 < arena_words) firsts[k] = arena[at0];
                    }
                    en += std::snprintf(eline + en, sizeof eline - static_cast<std::size_t>(en),
                                        ", clut arena offset %u count %u, slot words (rec[1] of the first %u) {%u, %u, %u, %u}, first words (rec[0] of the first %u) {%u, %u, %u, %u}",
                                        pw0, pw1, shown, slots[0], slots[1], slots[2], slots[3], shown, firsts[0], firsts[1], firsts[2], firsts[3]);
                } else if (c.pipeline == kRaster && arena) {
                    // Round 34 (D2-ROUND33-DESK.md section 5):
                    // setup word 22 of the first setup -- the
                    // s.clut word raster's convert() multiplies
                    // by CLUT_ENTRIES. Params word 2 is the
                    // setups' arena offset (draw()'s record:
                    // {tiles, prims, setups, ...}); setups are
                    // kSetupWords (40) wide, so the first setup's
                    // word 22 sits at pw2 + 22.
                    const std::uint64_t at = static_cast<std::uint64_t>(pw2) + 22u;
                    const std::uint32_t clut_word = at < arena_words ? arena[at] : 0u;
                    en += std::snprintf(eline + en, sizeof eline - static_cast<std::size_t>(en),
                                        ", raster setups at %u, first setup word 22 (s.clut) %u", pw2, clut_word);
                } else if (c.pipeline == kDecode) {
                    en += std::snprintf(eline + en, sizeof eline - static_cast<std::size_t>(en),
                                        ", decode setup word %u, offset %u, words %u", pw0, pw1, pw2);
                } else if (c.pipeline == kUpload && arena) {
                    std::uint32_t w[9] = {};
                    for (std::uint32_t k = 0; k < 9u; ++k) {
                        const std::uint64_t at = static_cast<std::uint64_t>(pw0) + k;
                        if (at < arena_words) w[k] = arena[at];
                    }
                    en += std::snprintf(eline + en, sizeof eline - static_cast<std::size_t>(en),
                                        ", upload first record words 0-8 {%u, %u, %u, %u, %u, %u, %u, %u, %u}",
                                        w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7], w[8]);
                }
                std::fprintf(stderr, "%s\n", eline);
            }
        }
        if (split3_live && !split3_plan[ci].empty()) {
            // Round 16: this command runs as EXPAND -> LOCATE ->
            // FETCH -> STORE per chunk (plan built above). Each
            // stage is its own dispatch; the barrier before every
            // stage after the submit's first is the loop's own
            // inter-command barrier, the ordering the backend
            // gives any pair of commands (Decision 4), now between
            // stages instead of halves. STORE's is the only vram
            // store. SPLIT3 takes precedence over the round-14
            // split when both are on.
            DkShader *expand = c.pipeline == kUpload ? &g_upload_expand_shader : &g_copywrite_expand_shader;
            DkShader *stage_shaders[4] = {expand, &g_texel_locate_shader, &g_texel_fetch_shader, &g_texel_store_shader};
            for (const Split3Chunk &ch : split3_plan[ci]) {
                chunk_break(4);  // round 42: a 4-stage group never straddles a submit-chunk boundary
                const std::uint32_t stage_params[4] = {ch.expand_param, ch.stage_param, ch.stage_param, ch.stage_param};
                for (int s = 0; s < 4; ++s) {
                    if (!first) dkCmdBufBarrier(g_cmdbuf, DkBarrier_Full, DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader);
                    first = false;
                    if (stage_shaders[s] != bound) {
                        const DkShader *one[1] = {stage_shaders[s]};
                        dkCmdBufBindShaders(g_cmdbuf, DkStageFlag_Compute, one, 1);
                        bound = stage_shaders[s];
                    }
                    dkCmdBufBindUniformBuffer(g_cmdbuf, DkStage_Compute, 0, deko::g_ubo_addr + static_cast<DkGpuAddr>(stage_params[s]) * 256, 256);
                    ts_pre(c.pipeline);
                    dkCmdBufDispatchCompute(g_cmdbuf, ch.x, ch.y, 1);
                    ts_post();
                    ++chunk_cmds, ++chunk_disp;
                }
            }
            continue;
        }
        if (split_live && !split_plan[ci].empty()) {
            // Round 14: this command runs as gather -> barrier ->
            // scatter per chunk (plan built above). The barrier
            // between the halves is the loop's own inter-command
            // barrier, which is exactly the ordering the split
            // needs; the scatter's store is the only vram store.
            DkShader *gather = c.pipeline == kUpload ? &g_upload_gather_shader : &g_copywrite_gather_shader;
            for (const SplitChunk &ch : split_plan[ci]) {
                chunk_break(2);  // round 42: a gather/scatter pair never straddles a submit-chunk boundary
                if (!first) dkCmdBufBarrier(g_cmdbuf, DkBarrier_Full, DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader);
                first = false;
                if (gather != bound) {
                    const DkShader *one[1] = {gather};
                    dkCmdBufBindShaders(g_cmdbuf, DkStageFlag_Compute, one, 1);
                    bound = gather;
                }
                dkCmdBufBindUniformBuffer(g_cmdbuf, DkStage_Compute, 0, deko::g_ubo_addr + static_cast<DkGpuAddr>(ch.gather_param) * 256, 256);
                ts_pre(c.pipeline);
                dkCmdBufDispatchCompute(g_cmdbuf, ch.x, ch.y, 1);
                ts_post();
                ++chunk_cmds, ++chunk_disp;
                dkCmdBufBarrier(g_cmdbuf, DkBarrier_Full, DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader);
                if (&g_upload_scatter_shader != bound) {
                    const DkShader *one[1] = {&g_upload_scatter_shader};
                    dkCmdBufBindShaders(g_cmdbuf, DkStageFlag_Compute, one, 1);
                    bound = &g_upload_scatter_shader;
                }
                dkCmdBufBindUniformBuffer(g_cmdbuf, DkStage_Compute, 0, deko::g_ubo_addr + static_cast<DkGpuAddr>(ch.scatter_param) * 256, 256);
                ts_pre(c.pipeline);
                dkCmdBufDispatchCompute(g_cmdbuf, ch.x, ch.y, 1);
                ts_post();
                ++chunk_cmds, ++chunk_disp;
            }
            continue;
        }
        chunk_break(1);  // round 42: close the chunk at kChunkMaxCmds dispatches (a no-op inside it)
        if (!first) dkCmdBufBarrier(g_cmdbuf, DkBarrier_Full, DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader);
        first = false;
        DkShader *shader = pipeline_of(c);
        if (shader != bound) {
            const DkShader *one[1] = {shader};
            dkCmdBufBindShaders(g_cmdbuf, DkStageFlag_Compute, one, 1);
            bound = shader;
        }
        // Bind the command's dispatch-UBO slot before every dispatch,
        // unconditionally (D2 round 2: the index-changed shortcut assumed
        // QMD constbuf state persists across dispatches; the library's
        // job struct says it does, but the first-light boot faulted
        // identically to the unfixed build, so the state tracking is
        // removed as a variable -- and SPM's encoder rebinds per
        // dispatch as a matter of course). One control command.
        dkCmdBufBindUniformBuffer(g_cmdbuf, DkStage_Compute, 0, deko::g_ubo_addr + static_cast<DkGpuAddr>(c.param) * 256, 256);
        ts_pre(c.pipeline);
        dkCmdBufDispatchCompute(g_cmdbuf, c.x, c.y, 1);
        ts_post();
        ++chunk_cmds, ++chunk_disp;
    }
    if (card_work && hw::live_pending()) {
        if (!hw::g_card_ts) ts_pre(static_cast<Pipeline>(kPipelines));
        hw::live_encode_deko(g_cmdbuf, ~0u, card_room_fn, &card_room);  // the card's work after the last command
        if (!hw::g_card_ts) ts_post();
    }  // the card's work after the last command
    close_chunk(true);  // round 42: the final chunk's close -- the slot-fence signal, the markers, the submit and the flush live in close_chunk (the only close for submits inside kChunkMaxCmds)
    // D4 timestamps: hand this submit's stamp record to the slot;
    // it is read back when the slot is next taken. The CPU encode
    // time covers the encode above, from just after the fence wait
    // to this flush.
    if (g_ts_enabled && ts_n) {
        deko::TsSlot &ts = deko::g_ts_slots[slot];
        ts.count = ts_n;
        ts.overflow = ts_over;
        ts.serial = g_submits;
        ts.cpu_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ts_cpu_start).count();
        deko::g_ts_pending[slot] = true;
        if (ts_over)
            std::fprintf(stderr, "[gpu-deko] ts submit %llu: more than %u dispatches; stamping stopped at the cap\n",
                         static_cast<unsigned long long>(g_submits), deko::kTsMax);
    }
}

bool deko_device_init() {
    DkDeviceMaker device_maker;
    dkDeviceMakerDefaults(&device_maker);
    device_maker.cbDebug = &deko::log_error;
    g_device = dkDeviceCreate(&device_maker);
    if (!g_device) {
        std::fprintf(stderr, "[gpu-deko] dkDeviceCreate failed; using the software renderer\n");
        return false;
    }
    DkQueueMaker queue_maker;
    dkQueueMakerDefaults(&queue_maker, g_device);
    queue_maker.flags = DkQueueFlags_Graphics | DkQueueFlags_Compute;
    queue_maker.commandMemorySize = 1024 * 1024;
    g_queue = dkQueueCreate(&queue_maker);
    if (!g_queue) {
        std::fprintf(stderr, "[gpu-deko] dkQueueCreate failed; using the software renderer\n");
        return false;
    }
    DkCmdBufMaker cmd_maker;
    dkCmdBufMakerDefaults(&cmd_maker, g_device);
    g_cmdbuf = dkCmdBufCreate(&cmd_maker);
    if (!g_cmdbuf) {
        std::fprintf(stderr, "[gpu-deko] dkCmdBufCreate failed; using the software renderer\n");
        return false;
    }
    deko::g_cmd_mem = deko::make_mem(deko::kSlots * deko::kSlotBytes, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    deko::g_fence_mem = deko::make_mem(DK_MEMBLOCK_ALIGNMENT, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_ZeroFillInit);
    deko::g_ubo_mem = deko::make_mem(DK_MEMBLOCK_ALIGNMENT, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_ZeroFillInit);
    if (!deko::g_cmd_mem || !deko::g_fence_mem || !deko::g_ubo_mem) {
        std::fprintf(stderr, "[gpu-deko] command/fence/uniform memory allocation failed; using the software renderer\n");
        return false;
    }
    deko::g_fences = static_cast<DkFence *>(dkMemBlockGetCpuAddr(deko::g_fence_mem));
    // Round 42: the chunk fence ring shares the slot fences'
    // block (DK_MEMBLOCK_ALIGNMENT / sizeof(DkFence) = 64
    // fences; kSlots + 4 are used), zero-filled at creation
    // like the slot fences.
    deko::g_chunk_fences = deko::g_fences + deko::kSlots;
    deko::g_ubo_addr = dkMemBlockGetGpuAddr(deko::g_ubo_mem);
    std::fprintf(stderr, "[gpu-deko] device, queue (graphics|compute) and %u command slots up\n", deko::kSlots);
    return true;
}

bool deko_load_shaders() {
    const std::string env_dir = os::env("PS2_DEKO_SHADERS");
    const std::string dir = env_dir.empty() ? "/switch/cttr-ps2/shaders" : env_dir;
    // The quick menu's texture-decode and decode-cache-stat rows write PS2_DECODE / PS2_DECODE_CACHE_STAT to
    // config.txt; the wgpu start reads its copies in init(), so the deko start reads them here and the rows mean
    // the same on both painters (plan_decodes and the cache's stat prints are shared code). Unset, both keep
    // their defaults, exactly as before.
    if (const char *decode = std::getenv("PS2_DECODE")) g_decode = std::atoi(decode) != 0;
    g_dec_stat = !os::env("PS2_DECODE_CACHE_STAT").empty();
    read_hw_decode_keep();
    read_upload_packed();
    read_mirror_skip();
    deko::g_code_mem = deko::make_mem(deko::kCodeBytes, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code);
    if (!deko::g_code_mem) {
        std::fprintf(stderr, "[gpu-deko] shader code memory allocation failed; using the software renderer\n");
        return false;
    }
    auto *code = static_cast<std::uint8_t *>(dkMemBlockGetCpuAddr(deko::g_code_mem));
    std::uint32_t offset = 0;
    const auto load = [&](const char *name, DkShader *out) {
        const std::string path = dir + "/" + name + ".dksh";
        std::FILE *f = std::fopen(path.c_str(), "rb");
        if (!f) {
            std::fprintf(stderr, "[gpu-deko] cannot open %s; using the software renderer\n", path.c_str());
            return false;
        }
        std::fseek(f, 0, SEEK_END);
        const long size = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        offset = (offset + DK_SHADER_CODE_ALIGNMENT - 1) & ~(DK_SHADER_CODE_ALIGNMENT - 1);
        if (size <= 0 || offset + static_cast<std::uint32_t>(size) + DK_SHADER_CODE_UNUSABLE_SIZE > deko::kCodeBytes ||
            std::fread(code + offset, 1, static_cast<std::size_t>(size), f) != static_cast<std::size_t>(size)) {
            std::fprintf(stderr, "[gpu-deko] cannot load %s; using the software renderer\n", path.c_str());
            std::fclose(f);
            return false;
        }
        std::fclose(f);
        DkShaderMaker maker;
        dkShaderMakerDefaults(&maker, deko::g_code_mem, offset);
        dkShaderInitialize(out, &maker);
        std::fprintf(stderr, "[gpu-deko] shader %s: %ld bytes at %#x\n", name, size, offset);
        offset += static_cast<std::uint32_t>(size);
        return true;
    };
    for (int i = 0; i < kPipelines; ++i)
        if (!load(kEntryPoints[i], &g_pipelines[i])) return false;
    if (!load("raster_mip", &g_raster_mip_shader)) return false;
    g_raster_mip_ok = true;
    {
        // optional: a card without raster_lite.dksh keeps the plain program for every batch
        const std::string lp = std::string(dir) + "/raster_lite.dksh";
        if (std::FILE *probe = std::fopen(lp.c_str(), "rb")) {
            std::fclose(probe);
            g_raster_lite_ok = load("raster_lite", &g_raster_lite_shader);
        }
        std::fprintf(stderr, "[gpu-deko] raster_lite %s\n", g_raster_lite_ok ? "loaded" : "absent (plain raster for every batch)");
        const std::string tp = std::string(dir) + "/raster_tc.dksh";
        if (std::FILE *probe = std::fopen(tp.c_str(), "rb")) {
            std::fclose(probe);
            g_raster_tc_ok = load("raster_tc", &g_raster_tc_shader);
        }
        std::fprintf(stderr, "[gpu-deko] raster_tc %s\n", g_raster_tc_ok ? "loaded" : "absent");
    }
    // Round 10 (instrument only): the two echo programs the bind
    // probes read record delivery back through. Loaded fail-soft:
    // a missing echo file must not cost the painter its backend;
    // the probes fail loudly in that case instead.
    g_echo_ok = load("echo", &g_echo_shader);
    g_echo1_ok = load("echo1", &g_echo1_shader);
    if (!g_echo_ok || !g_echo1_ok)
        std::fprintf(stderr, "[gpu-deko] echo shaders unavailable; round-10 probes will fail loudly\n");
    // Round 11 (instrument only): the one-variable ladder arms --
    // the round-10 echo with its target buffer (echov), its store
    // opcode (echoas), both (echoav), or its register pressure
    // (echop) changed. Same fail-soft rule as round 10.
    g_echov_ok = load("echov", &g_echov_shader);
    g_echoas_ok = load("echoas", &g_echoas_shader);
    g_echoav_ok = load("echoav", &g_echoav_shader);
    g_echop_ok = load("echop", &g_echop_shader);
    if (!g_echov_ok || !g_echoas_ok || !g_echoav_ok || !g_echop_ok)
        std::fprintf(stderr, "[gpu-deko] ladder shaders unavailable; round-11 probes will fail loudly\n");
    // Round 14: the two-dispatch gather/scatter split programs
    // (D2-ROUND13-DIAGNOSIS.md §4.3). Same fail-soft rule as the
    // instruments above: missing files log here and fail the r13
    // probe phases as r13/split-load, never the backend.
    g_split_shaders_ok = load("upload_gather", &g_upload_gather_shader) &&
                         load("upload_scatter", &g_upload_scatter_shader) &&
                         load("copywrite_gather", &g_copywrite_gather_shader);
    if (!g_split_shaders_ok)
        std::fprintf(stderr, "[gpu-deko] split shaders unavailable; round-13 probes will fail loudly\n");
    // Round 15 (instrument only): the edge echo -- the round-10
    // echo with its output slot at the pair arena's first word
    // (D2-ROUND15-DIAGNOSIS.md §9). Same fail-soft rule as the
    // instruments above: a missing file logs here and fails the
    // r15/edge phase as r15/edge-load, never the backend.
    g_echoedge_ok = load("echo_edge", &g_echoedge_shader);
    if (!g_echoedge_ok)
        std::fprintf(stderr, "[gpu-deko] edge echo shader unavailable; round-15 probe will fail loudly\n");
    // Round 16: the L3 kernel-split stage programs
    // (D2-ROUND16-PLAN.md §3.3). Same fail-soft rule as the
    // instruments above: missing files log here and fail the
    // r16 probe phases as r16/split3-load, never the backend.
    g_split3_shaders_ok = load("upload_expand", &g_upload_expand_shader) &&
                          load("copywrite_expand", &g_copywrite_expand_shader) &&
                          load("texel_locate", &g_texel_locate_shader) &&
                          load("texel_fetch", &g_texel_fetch_shader) &&
                          load("texel_store", &g_texel_store_shader);
    if (!g_split3_shaders_ok)
        std::fprintf(stderr, "[gpu-deko] split3 shaders unavailable; round-16 probes will fail loudly\n");
    // Micro-probe (instrument only): the per-lane constant store
    // pair (D2-UPLOAD-SASS-TRACE.md section 4 S1). Same fail-soft
    // rule as the instruments above: missing files log here and
    // fail the mp probe phases as mp/load, never the backend.
    g_mp_ok = load("mp_vram", &g_mp_vram_shader) &&
              load("mp_scratch", &g_mp_scratch_shader);
    if (!g_mp_ok)
        std::fprintf(stderr, "[gpu-deko] micro-probe shaders unavailable; mp probe phases will fail loudly\n");
    // Round 19: the feed-path bisection ladder programs
    // (D2-ROUND19-PLAN.md). Same fail-soft rule as the
    // instruments above: missing files log here and fail
    // the mp2 probe phases as mp2/load, never the backend.
    // V4 needs no file of its own: it dispatches the
    // round-16 STORE stage (g_texel_store_shader, gated by
    // g_split3_shaders_ok in the probe phase).
    g_mp2_ok = load("mp2_v1", &g_mp2_v1_shader) &&
               load("mp2_v2", &g_mp2_v2_shader) &&
               load("mp2_v3w", &g_mp2_v3w_shader) &&
               load("mp2_v3", &g_mp2_v3_shader);
    if (!g_mp2_ok)
        std::fprintf(stderr, "[gpu-deko] mp2 ladder shaders unavailable; mp2 probe phases will fail loudly\n");
    // Round 24: the arena-truth provenance pair
    // (D2-ROUND24-PLAN.md). Same fail-soft rule as the
    // instruments above: missing files log here and
    // fail the mp7 provenance phases as mp7/sa-load /
    // mp7/sb-load, never the backend. The DUMP phase
    // needs no file of its own: it dispatches the
    // round-16 stage programs (gated by
    // g_split3_shaders_ok in the probe phase).
    g_mp7_ok = load("mp7_touch", &g_mp7_touch_shader) &&
               load("mp7_copy", &g_mp7_copy_shader);
    if (!g_mp7_ok)
        std::fprintf(stderr, "[gpu-deko] mp7 provenance shaders unavailable; mp7 provenance phases will fail loudly\n");
    // PS2_DEKO_SPLIT: the production wiring's gate, read once,
    // through the config layer. Default off; when on, the wiring
    // arms after the init self-test (see submit / deko_submit_commands).
    const std::string split_env = os::env("PS2_DEKO_SPLIT");
    g_split_enabled = !split_env.empty() && split_env != "0";
    if (g_split_enabled)
        std::fprintf(stderr, "[gpu-deko] PS2_DEKO_SPLIT on: upload/copy_write commands run as gather+scatter once the self-test has passed\n");
    // PS2_DEKO_SPLIT3: the L3 staged wiring's gate, read once,
    // through the config layer. Default off; when on, the wiring
    // arms after the init self-test (see submit /
    // deko_submit_commands) and takes precedence over
    // PS2_DEKO_SPLIT there.
    const std::string split3_env = os::env("PS2_DEKO_SPLIT3");
    g_split3_enabled = !split3_env.empty() && split3_env != "0";
    if (g_split3_enabled)
        std::fprintf(stderr, "[gpu-deko] PS2_DEKO_SPLIT3 on: upload/copy_write commands run as EXPAND->LOCATE->FETCH->STORE once the self-test has passed\n");
    // PS2_DEKO_TIMESTAMPS: the D4 per-dispatch GPU timestamp
    // instrument (D4-PERF-PLAN.md section 6.2), read once, through
    // the config layer. Default off; when off, nothing is
    // allocated, nothing is stamped and the submit stream is
    // unchanged.
    const std::string ts_env = os::env("PS2_DEKO_TIMESTAMPS");
    g_ts_enabled = !ts_env.empty() && ts_env != "0";
    if (g_ts_enabled) {
        deko::g_query_mem = deko::make_mem(deko::kSlots * deko::kTsSlotBytes, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuUncached);
        if (deko::g_query_mem) {
            deko::g_query_addr = dkMemBlockGetGpuAddr(deko::g_query_mem);
            deko::g_query_cpu = static_cast<const std::uint64_t *>(dkMemBlockGetCpuAddr(deko::g_query_mem));
            std::fprintf(stderr, "[gpu-deko] PS2_DEKO_TIMESTAMPS on: per-dispatch GPU timestamps, read back one submit later\n");
        } else {
            g_ts_enabled = false;
            std::fprintf(stderr, "[gpu-deko] PS2_DEKO_TIMESTAMPS: query block allocation failed; timestamps off\n");
        }
    }
    // PS2_DEKO_ENCLOG: the round-32 encode-log instrument
    // (D2-ROUND31-DESK.md section 5), read once, through the
    // config layer. Default off; when off, nothing is logged
    // at encode or wait sites and the submit stream is
    // unchanged.
    const std::string enclog_env = os::env("PS2_DEKO_ENCLOG");
    g_enclog_enabled = !enclog_env.empty() && enclog_env != "0";
    if (g_enclog_enabled)
        std::fprintf(stderr, "[gpu-deko] PS2_DEKO_ENCLOG on: per-command encode log and wait-site markers\n");
    // PS2_DEKO_FLUSHLOG: the round-40 flush-log instrument
    // (D2-ROUND39-DESK.md section 5), read once, through the
    // config layer. Default off; when off, nothing is logged
    // at the submit/flush sites and the submit stream is
    // unchanged.
    const std::string flushlog_env = os::env("PS2_DEKO_FLUSHLOG");
    g_flushlog_enabled = !flushlog_env.empty() && flushlog_env != "0";
    if (g_flushlog_enabled)
        std::fprintf(stderr, "[gpu-deko] PS2_DEKO_FLUSHLOG on: pre/post markers around submit+flush and the wait_idle flush\n");
    // PS2_DEKO_PRESENTLOG: the D4 present-path instrument
    // (D4-PRESENT-BUILD.md), read once, through the config
    // layer. Default off; when off, nothing is armed, timed or
    // logged at the present sites and the present path is
    // unchanged.
    const std::string presentlog_env = os::env("PS2_DEKO_PRESENTLOG");
    g_presentlog_enabled = !presentlog_env.empty() && presentlog_env != "0";
    if (g_presentlog_enabled)
        std::fprintf(stderr, "[gpu-deko] PS2_DEKO_PRESENTLOG on: per-frame present timing (wait / copy / total) at the display readback, summary every 300 frames\n");
    // PS2_DEKO_FORCEDEC: the D4 T-B probe (D4-TB-PROBE-PREP.md),
    // read once, through the config layer. Default off; when on,
    // plan_decodes bypasses its worth() profitability gate at both
    // call sites, so every setup that passes the containment gate
    // is given a decoded copy -- the registered forced form of the
    // decoded-coverage extension. When off, the worth() gates stand
    // exactly as production and nothing is logged.
    const std::string forcedec_env = os::env("PS2_DEKO_FORCEDEC");
    g_forcedec_enabled = !forcedec_env.empty() && forcedec_env != "0";
    if (g_forcedec_enabled)
        std::fprintf(stderr, "[gpu-deko] PS2_DEKO_FORCEDEC on: plan_decodes worth() gate bypassed; in-place setups forced to decoded copies where containment allows\n");
    return true;
}


// Phase 3 of the self-test (D2 round 3): every storage bind through a
// production kernel. The snapshot phases above exercise three of the
// eight storage buffers (params, vram, scratch); the first drawn frame
// faulted deterministically in traffic that also reads tables, data,
// clut, cache and decoded, none of which any verified GPU work had ever
// touched. Each probe below is a separate production submit
// (push_params, the production command queue, submit, deko_wait_idle)
// over host-known inputs with exact expected outputs, so a broken slot
// fails init loudly and names its phase instead of faulting anonymously
// in the frame. The probes scribble only where the game rewrites before
// it reads (graphics memory, palette slots, the first words of the
// decoded kept region, one cache slot), before the first frame.
bool deko_bind_probes() {
    auto *vram = reinterpret_cast<std::uint32_t *>(g_vram->cpu);
    auto *clut = reinterpret_cast<std::uint32_t *>(g_clut->cpu);
    auto *cache = reinterpret_cast<std::uint32_t *>(g_cache->cpu);
    auto *decoded = reinterpret_cast<std::uint32_t *>(g_decoded->cpu);
    // Round 4: a failed phase no longer ends the suite. Every phase
    // runs and every phase's first wrong word is reported, so one
    // boot prices all the binds (the upload-from-arena verdict was
    // still owed when the cache phase stopped the round-3 suite).
    // If a phase's own submit faults the queue, later phases read
    // back garbage and report too; the queue's error lines in the
    // log separate that case from a phase that merely read wrong
    // data. The return value is the AND of all phases.
    bool ok = true;
    const char *reported = nullptr;
    const auto fail = [&ok, &reported](const char *phase, std::uint32_t i, std::uint32_t got, std::uint32_t want) {
        ok = false;
        if (!reported || std::strcmp(reported, phase) != 0) {
            reported = phase;
            std::fprintf(stderr, "[gpu-deko] self-test FAILED (bind probe %s): word %u is %#x, expected %#x; using the software renderer\n",
                         phase, i, got, want);
        }
    };
    // The word of the 32-bit texel (x, y) of a texture at base pointer 0
    // with buffer width 1, as the shader's addr() computes it (table 0,
    // pws 6, phs 5, page offset 0), from the processor's own tables.
    const auto word32 = [](std::uint32_t x, std::uint32_t y) { return (g_swizzle[((y & 31u) << 6u) + (x & 63u)] & 0x3FFFFFu) >> 2u; };

    // decode of a 32-bit texture: the setup read (data), the address
    // tables (tables), the texels (vram), the output (decoded).
    std::uint32_t setup[kSetupWords] = {};
    setup[13] = 1;               // tbw
    setup[15] = 3u | (3u << 8);  // tw = th = 3: 8 x 8 texels
    fmt_words(setup[14], setup[12], setup[13], setup + 25);
    fmt_words(setup[3], setup[1], setup[2], setup + 30);
    fmt_words(setup[6], setup[5], setup[2], setup + 35);
    for (std::uint32_t i = 0; i < 4096; ++i) vram[i] = 0xD1000000u + i;
    for (std::uint32_t i = 0; i < 64; ++i) decoded[i] = 0xDEAD0000u + i;
    const std::uint32_t setup_at = arena_append(setup, sizeof setup);
    dispatch_linear(kDecode, 64, push_params({setup_at, 0, 64}));
    submit(nullptr);
    deko_wait_idle();
    for (std::uint32_t y = 0; y < 8; ++y)
        for (std::uint32_t x = 0; x < 8; ++x) {
            const std::uint32_t i = y * 8 + x, want = 0xD1000000u + word32(x, y);
            if (decoded[i] != want) fail("decode/ct32", i, decoded[i], want);
        }

    // One palette load, slot 5 into slot 6: 16 entries read from the
    // pattern above, the other 496 copied from the source slot (the
    // record read (data), the palette source (vram), the palette
    // destination (clut)).
    std::uint32_t crec[12] = {};
    crec[0] = 5;           // from slot (the load's "before" slot)
    crec[1] = 6;           // to slot
    crec[4] = 1;           // csm: direct read at (cou * 16 + k, cov)
    crec[7] = 1;           // cbw
    crec[10] = 16u << 16;  // entries word: first 0, count 16
    for (std::uint32_t j = 0; j < 512; ++j) {
        clut[5 * 512 + j] = 0x5A000000u + j;
        clut[6 * 512 + j] = 0xDEAD0000u + j;
    }
    const std::uint32_t crec_at = arena_append(crec, sizeof crec);
    g_commands.push_back({kLoadClut, 1, 1, push_params({crec_at, 1})});
    submit(nullptr);
    deko_wait_idle();
    for (std::uint32_t j = 0; j < 512; ++j) {
        const std::uint32_t want = j < 16 ? 0xD1000000u + word32(j, 0) : 0x5A000000u + j;
        if (clut[6 * 512 + j] != want) fail("load_clut", j, clut[6 * 512 + j], want);
    }

    // decode of an 8-bit texture: convert() reads the palette (clut).
    std::uint32_t setup8[kSetupWords] = {};
    setup8[13] = 1;
    setup8[14] = 0x13;  // PSMT8
    setup8[15] = 3u | (3u << 8);
    setup8[22] = 3;  // palette slot
    fmt_words(setup8[14], setup8[12], setup8[13], setup8 + 25);
    fmt_words(setup8[3], setup8[1], setup8[2], setup8 + 30);
    fmt_words(setup8[6], setup8[5], setup8[2], setup8 + 35);
    for (std::uint32_t j = 0; j < 256; ++j) clut[3 * 512 + j] = 0xC4000000u + j;
    for (std::uint32_t i = 0; i < 4096; ++i) {
        const std::uint32_t b = 4 * i;
        vram[i] = (b & 0xFFu) | (((b + 1) & 0xFFu) << 8) | (((b + 2) & 0xFFu) << 16) | (((b + 3) & 0xFFu) << 24);
    }
    for (std::uint32_t i = 0; i < 64; ++i) decoded[64 + i] = 0xDEAD0000u + i;
    const std::uint32_t setup8_at = arena_append(setup8, sizeof setup8);
    dispatch_linear(kDecode, 64, push_params({setup8_at, 64, 64}));
    submit(nullptr);
    deko_wait_idle();
    for (std::uint32_t y = 0; y < 8; ++y)
        for (std::uint32_t x = 0; x < 8; ++x) {
            const std::uint32_t i = y * 8 + x;
            const std::uint32_t a = g_swizzle[20480u + ((y & 63u) << 7u) + (x & 127u)];
            const std::uint32_t want = 0xC4000000u + (a & 0xFFu);
            if (decoded[64 + i] != want) fail("decode/psmt8", i, decoded[64 + i], want);
        }

    // An upload whose payload sits in the texture cache (the record
    // read (data), the payload read (cache), the texels out (vram)).
    std::uint32_t urec[12] = {};
    urec[1] = 1;                   // dbw
    urec[5] = 8;                   // rrw
    urec[7] = 64;                  // pixels
    urec[8] = 128;                 // payload word offset in the cache
    urec[10] = 32u | 0x80000000u;  // 32 bpp, cache source
    for (std::uint32_t i = 0; i < 64; ++i) cache[128 + i] = 0xE5000000u + i;
    const std::uint32_t urec_at = arena_append(urec, sizeof urec);
    dispatch_linear(kUpload, 64, push_params({urec_at, 1, 64}));
    submit(nullptr);
    deko_wait_idle();
    for (std::uint32_t i = 0; i < 64; ++i) {
        const std::uint32_t w = word32(i & 7u, i >> 3u), want = 0xE5000000u + i;
        if (vram[w] != want) fail("upload/cache", i, vram[w], want);
    }

    // An upload whose payload sits in the arena (bits_at over data).
    std::uint32_t payload[64];
    for (std::uint32_t i = 0; i < 64; ++i) payload[i] = 0xDA000000u + i;
    const std::uint32_t payload_at = arena_append(payload, sizeof payload);
    std::uint32_t urec2[12] = {};
    urec2[1] = 1;
    urec2[3] = 32;  // dsax: a different 8 x 8 block than the cache probe's
    urec2[5] = 8;
    urec2[7] = 64;
    urec2[8] = payload_at;
    urec2[10] = 32u;
    const std::uint32_t urec2_at = arena_append(urec2, sizeof urec2);
    dispatch_linear(kUpload, 64, push_params({urec2_at, 1, 64}));
    submit(nullptr);
    deko_wait_idle();
    for (std::uint32_t i = 0; i < 64; ++i) {
        const std::uint32_t w = word32(32u + (i & 7u), i >> 3u), want = 0xDA000000u + i;
        if (vram[w] != want) fail("upload/data", i, vram[w], want);
    }

    // Round 5: permutation-map instrument for the two failing upload
    // shapes. The desk audit (D2-ROUND5-DIAGNOSIS.md) exonerates the
    // GLSL, its TGSI translation, and the arithmetic of every
    // candidate lowering at the probed values; what remains is in
    // the production dispatch's execution, and only the full map
    // separates a constant bit offset from a lane crossing from
    // submit-carried state. No shader or backend behaviour changes.
    const auto dump_block = [&](const char *tag, const char *phase, std::uint32_t bx, std::uint32_t by,
                                std::uint32_t baseA, char labA, std::uint32_t baseB, char labB,
                                std::uint32_t wantBase, std::uint32_t cover = 64) {
        for (std::uint32_t i = 0; i < 64; ++i) {
            const std::uint32_t w = word32(bx + (i & 7u), by + (i >> 3u));
            const std::uint32_t got = vram[w];
            if (got == 0xDEAD0000u + i)
                std::fprintf(stderr, "[gpu-deko] r5map %s texel %u -> STALE\n", tag, i);
            else if (got >= baseA && got - baseA < 512u)
                std::fprintf(stderr, "[gpu-deko] r5map %s texel %u -> %c%u\n", tag, i, labA, got - baseA);
            else if (baseB != 0u && got >= baseB && got - baseB < 512u)
                std::fprintf(stderr, "[gpu-deko] r5map %s texel %u -> %c%u\n", tag, i, labB, got - baseB);
            else
                std::fprintf(stderr, "[gpu-deko] r5map %s texel %u -> word %#x\n", tag, i, got);
            const std::uint32_t want = i < cover ? wantBase + i : 0xDEAD0000u + i;
            if (got != want) fail(phase, i, got, want);
        }
    };
    const auto seed_block = [&](std::uint32_t bx, std::uint32_t by) {
        for (std::uint32_t i = 0; i < 64; ++i) vram[word32(bx + (i & 7u), by + (i >> 3u))] = 0xDEAD0000u + i;
    };

    // The exact failing cache shape, mapped: one record, 64 pixels,
    // rrw 8, a 128-word index-encoded plant (so a +7-word shift of
    // every lane stays inside the plant and reads as texel+7).
    for (std::uint32_t i = 0; i < 128; ++i) cache[128 + i] = 0xE5000000u + i;
    seed_block(0, 0);
    {
        std::uint32_t mrec[12] = {};
        mrec[1] = 1;
        mrec[5] = 8;
        mrec[7] = 64;
        mrec[8] = 128;
        mrec[10] = 32u | 0x80000000u;
        const std::uint32_t mrec_at = arena_append(mrec, sizeof mrec);
        dispatch_linear(kUpload, 64, push_params({mrec_at, 1, 64}));
        submit(nullptr);
        deko_wait_idle();
    }
    dump_block("cache64", "r5/cache64", 0, 0, 0xE5000000u, 'P', 0u, ' ', 0xE5000000u);

    // The exact failing data shape, mapped the same way.
    {
        std::uint32_t payload5[128];
        for (std::uint32_t i = 0; i < 128; ++i) payload5[i] = 0xDA000000u + i;
        const std::uint32_t payload5_at = arena_append(payload5, sizeof payload5);
        std::uint32_t mrec[12] = {};
        mrec[1] = 1;
        mrec[3] = 32;
        mrec[5] = 8;
        mrec[7] = 64;
        mrec[8] = payload5_at;
        mrec[10] = 32u;
        const std::uint32_t mrec_at = arena_append(mrec, sizeof mrec);
        seed_block(32, 0);
        dispatch_linear(kUpload, 64, push_params({mrec_at, 1, 64}));
        submit(nullptr);
        deko_wait_idle();
        dump_block("data64", "r5/data64", 32, 0, 0xDA000000u, 'P', 0u, ' ', 0xDA000000u);
    }

    // The same 64 lanes at rrw 1: a vertical strip at x = 48, so the
    // destination is (48, k) and the row math degenerates (p % 1 = 0,
    // p / 1 = p) while the value path is unchanged.
    for (std::uint32_t k = 0; k < 64; ++k) vram[word32(48u, k) + (k >> 5u) * 2048u] = 0xDEAD0000u + k;
    {
        std::uint32_t mrec[12] = {};
        mrec[1] = 1;
        mrec[3] = 48;
        mrec[5] = 1;
        mrec[7] = 64;
        mrec[8] = 128;
        mrec[10] = 32u | 0x80000000u;
        const std::uint32_t mrec_at = arena_append(mrec, sizeof mrec);
        dispatch_linear(kUpload, 64, push_params({mrec_at, 1, 64}));
        submit(nullptr);
        deko_wait_idle();
    }
    for (std::uint32_t k = 0; k < 64; ++k) {
        const std::uint32_t got = vram[word32(48u, k) + (k >> 5u) * 2048u];
        if (got == 0xDEAD0000u + k)
            std::fprintf(stderr, "[gpu-deko] r5map strip64 lane %u -> STALE\n", k);
        else if (got >= 0xE5000000u && got - 0xE5000000u < 512u)
            std::fprintf(stderr, "[gpu-deko] r5map strip64 lane %u -> P%u\n", k, got - 0xE5000000u);
        else
            std::fprintf(stderr, "[gpu-deko] r5map strip64 lane %u -> word %#x\n", k, got);
        if (got != 0xE5000000u + k) fail("r5/strip64", k, got, 0xE5000000u + k);
    }

    // One submit, two 32-pixel records with distinct plant bases into
    // disjoint blocks: A (cache 128, base 0xE5000000) into (0, 16),
    // B (cache 512, base 0xE6000000) into (32, 16). Cross-base words
    // separate value-domain from destination-domain crossing.
    for (std::uint32_t i = 0; i < 64; ++i) cache[512 + i] = 0xE6000000u + i;
    seed_block(0, 16);
    seed_block(32, 16);
    {
        std::uint32_t drec[24] = {};
        drec[1] = 1;
        drec[4] = 16;
        drec[5] = 8;
        drec[7] = 32;
        drec[8] = 128;
        drec[10] = 32u | 0x80000000u;
        drec[11] = 0;  // cumulative pixels before record A
        drec[12 + 1] = 1;
        drec[12 + 3] = 32;
        drec[12 + 4] = 16;
        drec[12 + 5] = 8;
        drec[12 + 7] = 32;
        drec[12 + 8] = 512;
        drec[12 + 10] = 32u | 0x80000000u;
        drec[12 + 11] = 32;  // cumulative pixels before record B
        const std::uint32_t drec_at = arena_append(drec, sizeof drec);
        dispatch_linear(kUpload, 64, push_params({drec_at, 2, 64}));
        submit(nullptr);
        deko_wait_idle();
    }
    dump_block("dualA", "r5/dual32a", 0, 16, 0xE5000000u, 'A', 0xE6000000u, 'B', 0xE5000000u, 32u);
    dump_block("dualB", "r5/dual32b", 32, 16, 0xE6000000u, 'B', 0xE5000000u, 'A', 0xE6000000u, 32u);

    // The failing cache dispatch twice back to back, word 0 read
    // after each submit: submit-carried state shows as a difference
    // between the two reads. Round 37 re-expression: the second
    // dispatch is staged fresh (the same record body appended
    // again -- the arena was cleared by the first submit, so it
    // lands at the same offset -- and the same record pushed
    // again, a new index). The original form dispatched ONE
    // params index from two submits, which measured the single
    // shared params block's persistence across submits, a
    // backend behaviour the round-36 ring removes by design;
    // what the phase measures (two identical dispatches, word 0
    // read after each) is unchanged.
    {
        std::uint32_t mrec[12] = {};
        mrec[1] = 1;
        mrec[5] = 8;
        mrec[7] = 64;
        mrec[8] = 128;
        mrec[10] = 32u | 0x80000000u;
        const std::uint32_t mrec_at = arena_append(mrec, sizeof mrec);
        const std::uint32_t param = push_params({mrec_at, 1, 64});
        seed_block(0, 0);
        dispatch_linear(kUpload, 64, param);
        submit(nullptr);
        deko_wait_idle();
        const std::uint32_t first = vram[word32(0, 0)];
        seed_block(0, 0);
        const std::uint32_t mrec_at2 = arena_append(mrec, sizeof mrec);
        if (mrec_at2 != mrec_at) fail("r5/twice-restage", 0, mrec_at2, mrec_at);
        const std::uint32_t param2 = push_params({mrec_at2, 1, 64});
        dispatch_linear(kUpload, 64, param2);
        submit(nullptr);
        deko_wait_idle();
        const std::uint32_t second = vram[word32(0, 0)];
        std::fprintf(stderr, "[gpu-deko] r5twice: first word 0 is %#x, second is %#x (expected %#x)\n",
                     first, second, 0xE5000000u);
        if (first != 0xE5000000u) fail("r5/twice-first", 0, first, 0xE5000000u);
        if (second != 0xE5000000u) fail("r5/twice-second", 0, second, 0xE5000000u);
    }

    // Round 6: full-vram store census + position triangulation. The
    // round-5 maps read only the destination block, so a store that
    // lands elsewhere in vram is indistinguishable from one that
    // never happened; the census below snapshots the whole vram
    // block through its CPU pointer before a submit and diffs it
    // after, printing every changed word. The sacrifice phases then
    // split "first command of the submit" from "first use of the
    // upload pipeline" from "intrinsic to the dispatch shape", and
    // offset12 splits the record's arena offset from its position
    // in the kernel's binary search. No shader or backend change.
    std::vector<std::uint32_t> r6_snap;
    const auto r6_take = [&]() { r6_snap.assign(vram, vram + g_vram->size / 4); };
    const auto r6_diff = [&](const char *tag) {
        std::uint32_t total = 0;
        const std::uint32_t words = static_cast<std::uint32_t>(g_vram->size / 4);
        for (std::uint32_t w = 0; w < words; ++w) {
            if (vram[w] == r6_snap[w]) continue;
            if (total < 300u)
                std::fprintf(stderr, "[gpu-deko] r6diff %s word %u: %#x -> %#x\n", tag, w, r6_snap[w], vram[w]);
            ++total;
        }
        std::fprintf(stderr, "[gpu-deko] r6diff %s: %u words changed in vram\n", tag, total);
    };
    const auto r6_cache_rec = [&](std::uint32_t dsax, std::uint32_t offset) {
        std::uint32_t mrec[12] = {};
        mrec[1] = 1;
        mrec[3] = dsax;
        mrec[5] = 8;
        mrec[7] = 64;
        mrec[8] = offset;
        mrec[10] = 32u | 0x80000000u;
        return arena_append(mrec, sizeof mrec);
    };

    // The exact failing cache shape, censused: every store the
    // dispatch makes anywhere in vram is printed.
    for (std::uint32_t i = 0; i < 128; ++i) cache[128 + i] = 0xE5000000u + i;
    seed_block(0, 0);
    {
        const std::uint32_t mrec_at = r6_cache_rec(0, 128);
        dispatch_linear(kUpload, 64, push_params({mrec_at, 1, 64}));
        r6_take();
        submit(nullptr);
        deko_wait_idle();
    }
    r6_diff("diff64");
    dump_block("diff64", "r6/diff64", 0, 0, 0xE5000000u, 'P', 0u, ' ', 0xE5000000u);

    // The rrw=1 strip shape, censused the same way: lane 0's correct
    // store was the only in-strip change in round 5; the census sees
    // where the other 63 lanes' stores went, if anywhere.
    for (std::uint32_t k = 0; k < 64; ++k) vram[word32(48u, k) + (k >> 5u) * 2048u] = 0xDEAD0000u + k;
    {
        std::uint32_t mrec[12] = {};
        mrec[1] = 1;
        mrec[3] = 48;
        mrec[5] = 1;
        mrec[7] = 64;
        mrec[8] = 128;
        mrec[10] = 32u | 0x80000000u;
        const std::uint32_t mrec_at = arena_append(mrec, sizeof mrec);
        dispatch_linear(kUpload, 64, push_params({mrec_at, 1, 64}));
        r6_take();
        submit(nullptr);
        deko_wait_idle();
    }
    r6_diff("diffstrip");
    for (std::uint32_t k = 0; k < 64; ++k) {
        const std::uint32_t got = vram[word32(48u, k) + (k >> 5u) * 2048u];
        if (got != 0xE5000000u + k) fail("r6/diffstrip", k, got, 0xE5000000u + k);
    }

    // The failing dispatch as the SECOND command of a submit, behind
    // a sacrificial 64-lane snapshot dispatch (vram[0..64) copied to
    // scratch; a kernel proven clean in every position since D1).
    seed_block(0, 0);
    {
        const std::uint32_t mrec_at = r6_cache_rec(0, 128);
        dispatch_linear(kSnapshot, 64, push_params({0, 64}));
        dispatch_linear(kUpload, 64, push_params({mrec_at, 1, 64}));
        submit(nullptr);
        deko_wait_idle();
    }
    dump_block("sacsnap", "r6/sacsnap", 0, 0, 0xE5000000u, 'P', 0u, ' ', 0xE5000000u);

    // The failing dispatch behind a sacrificial 1-lane upload (the
    // cachemap shape, proven clean alone): one texel at (63, 31)
    // from cache word 200, then the failing 64-lane dispatch in the
    // same submit.
    cache[200] = 0xE7000000u;
    seed_block(0, 0);
    {
        std::uint32_t srec[12] = {};
        srec[1] = 1;
        srec[3] = 63;
        srec[4] = 31;
        srec[5] = 1;
        srec[7] = 1;
        srec[8] = 200;
        srec[10] = 32u | 0x80000000u;
        const std::uint32_t srec_at = arena_append(srec, sizeof srec);
        const std::uint32_t mrec_at = r6_cache_rec(0, 128);
        dispatch_linear(kUpload, 1, push_params({srec_at, 1, 1}));
        dispatch_linear(kUpload, 64, push_params({mrec_at, 1, 64}));
        submit(nullptr);
        deko_wait_idle();
    }
    if (vram[word32(63u, 31u)] != 0xE7000000u) fail("r6/sacupl-sac", 0, vram[word32(63u, 31u)], 0xE7000000u);
    dump_block("sacupl", "r6/sacupl", 0, 0, 0xE5000000u, 'P', 0u, ' ', 0xE5000000u);

    // Two failing-shape upload dispatches in ONE submit, distinct
    // plants and blocks: the second dispatch's verdict triangulates
    // position against the two sacrifice phases.
    for (std::uint32_t i = 0; i < 128; ++i) cache[1024 + i] = 0xE6000000u + i;
    seed_block(0, 0);
    seed_block(32, 0);
    {
        const std::uint32_t arec_at = r6_cache_rec(0, 128);
        const std::uint32_t brec_at = r6_cache_rec(32, 1024);
        dispatch_linear(kUpload, 64, push_params({arec_at, 1, 64}));
        dispatch_linear(kUpload, 64, push_params({brec_at, 1, 64}));
        submit(nullptr);
        deko_wait_idle();
    }
    dump_block("twoupA", "r6/twoupA", 0, 0, 0xE5000000u, 'P', 0xE6000000u, 'Q', 0xE5000000u);
    dump_block("twoupB", "r6/twoupB", 32, 0, 0xE6000000u, 'Q', 0xE5000000u, 'P', 0xE6000000u);

    // The failing record at arena offset 12 -- the second record's
    // offset in dual32, whose lanes were perfect -- instead of 0.
    seed_block(0, 0);
    {
        std::uint32_t dummy[12] = {};
        arena_append(dummy, sizeof dummy);
        const std::uint32_t mrec_at = r6_cache_rec(0, 128);
        dispatch_linear(kUpload, 64, push_params({mrec_at, 1, 64}));
        submit(nullptr);
        deko_wait_idle();
    }
    dump_block("offset12", "r6/offset12", 0, 0, 0xE5000000u, 'P', 0u, ' ', 0xE5000000u);

    // Round 7: execution-level discriminator. The census proved
    // suppression in the first record of each upload dispatch, and
    // the strip's one stray store landed at texel (32,16) -- an
    // address no lane of the strip record can compute (rrw=1 forces
    // x = dsax = 48; 1536 is dualB texel 0's destination, a foreign
    // record's geometry). No source-level mechanism fits; these
    // phases split what survives: the atomic store path
    // (copywrite), record 0's lane count (rec32), record 0's
    // workgroup count (rec128), and record A's strays (dual32c).
    // Host-side only; the production shaders are untouched. A
    // search-free upload variant (upload_flat.dksh) is staged
    // beside upload.dksh for a same-NRO A/B boot -- see
    // D2-ROUND7-DIAGNOSIS.md for the reading key.
    {
        // copy_write: same locate() + atomicExchange vram store as
        // upload, values planted in scratch, no records, no
        // bit-stream helpers, no search. Params mirror the
        // production local_copy call site exactly.
        auto *r7_scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        for (std::uint32_t i = 0; i < 64; ++i) r7_scratch[i] = 0xC7000000u + i;
        seed_block(0, 0);
        dispatch_linear(kCopyWrite, 64, push_params({0, 1, 0, 0, 0, 8, 8, 0}));
        r6_take();
        submit(nullptr);
        deko_wait_idle();
    }
    r6_diff("copywrite");
    dump_block("copywrite", "r7/copywrite", 0, 0, 0xC7000000u, 'C', 0u, ' ', 0xC7000000u);

    // The failing record shape at 32 pixels: one workgroup, 32
    // active lanes. Texels 32..63 of the block have no lane and
    // must keep their seeds.
    for (std::uint32_t i = 0; i < 128; ++i) cache[128 + i] = 0xE5000000u + i;
    seed_block(0, 0);
    {
        std::uint32_t mrec[12] = {};
        mrec[1] = 1;
        mrec[5] = 8;
        mrec[7] = 32;
        mrec[8] = 128;
        mrec[10] = 32u | 0x80000000u;
        const std::uint32_t mrec_at = arena_append(mrec, sizeof mrec);
        dispatch_linear(kUpload, 32, push_params({mrec_at, 1, 32}));
        r6_take();
        submit(nullptr);
        deko_wait_idle();
    }
    r6_diff("rec32");
    for (std::uint32_t t = 0; t < 64; ++t) {
        const std::uint32_t got = vram[word32(t & 7u, t >> 3u)];
        const std::uint32_t want = t < 32u ? 0xE5000000u + t : 0xDEAD0000u + t;
        if (got != want) fail("r7/rec32", t, got, want);
    }

    // One record of 128 pixels, grid (2,1): are lanes 64..127 of
    // record 0 as broken as lanes 0..63?
    for (std::uint32_t i = 0; i < 192; ++i) cache[128 + i] = 0xE5000000u + i;
    seed_block(0, 0);
    seed_block(0, 8);
    {
        std::uint32_t mrec[12] = {};
        mrec[1] = 1;
        mrec[5] = 8;
        mrec[7] = 128;
        mrec[8] = 128;
        mrec[10] = 32u | 0x80000000u;
        const std::uint32_t mrec_at = arena_append(mrec, sizeof mrec);
        dispatch_linear(kUpload, 128, push_params({mrec_at, 1, 128}));
        r6_take();
        submit(nullptr);
        deko_wait_idle();
    }
    r6_diff("rec128");
    dump_block("rec128a", "r7/rec128a", 0, 0, 0xE5000000u, 'P', 0u, ' ', 0xE5000000u);
    dump_block("rec128b", "r7/rec128b", 0, 8, 0xE5000000u, 'P', 0u, ' ', 0xE5000000u + 64u);

    // The dual32 shape with the census on: record A's stores,
    // wherever they land (round 5 mapped only the two blocks).
    for (std::uint32_t i = 0; i < 128; ++i) cache[128 + i] = 0xE5000000u + i;
    for (std::uint32_t i = 0; i < 128; ++i) cache[512 + i] = 0xE6000000u + i;
    seed_block(0, 16);
    seed_block(32, 16);
    {
        // Round 28 (D2-ROUND27-DESK.md section 6): both records in
        // ONE 24-word append, as r5/dual32 does -- arena_append pads
        // each call by a word, so the old two-call form put record B
        // at arec_at + 13 while the shader reads record 1 at +12 and
        // record B never executed in any boot.
        std::uint32_t drec[24] = {};
        drec[1] = 1;
        drec[4] = 16;
        drec[5] = 8;
        drec[7] = 32;
        drec[8] = 128;
        drec[10] = 32u | 0x80000000u;
        drec[12 + 1] = 1;
        drec[12 + 3] = 32;
        drec[12 + 4] = 16;
        drec[12 + 5] = 8;
        drec[12 + 7] = 32;
        drec[12 + 8] = 512;
        drec[12 + 10] = 32u | 0x80000000u;
        drec[12 + 11] = 32;  // cumulative pixels before record B
        const std::uint32_t arec_at = arena_append(drec, sizeof drec);
        dispatch_linear(kUpload, 64, push_params({arec_at, 2, 64}));
        r6_take();
        submit(nullptr);
        deko_wait_idle();
    }
    r6_diff("dual32c");
    dump_block("dual32cA", "r7/dual32cA", 0, 16, 0xE5000000u, 'P', 0xE6000000u, 'Q', 0xE5000000u, 32u);
    dump_block("dual32cB", "r7/dual32cB", 32, 16, 0xE6000000u, 'Q', 0xE5000000u, 'P', 0xE6000000u, 32u);

    // Round 8: copy_write population gradient. cachemap's 27
    // single-lane upload stores all landed (round 4 on); copy_write
    // at 64 lanes stored nothing anywhere (round 7 boot A). These
    // two phases are the missing rungs: copy_write with one active
    // lane and with 32. Same kernel, same locate() + atomicExchange
    // store, same params shape as r7/copywrite except w/h.
    {
        auto *r8_scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        r8_scratch[0] = 0xC8000000u;
        seed_block(0, 0);
        dispatch_linear(kCopyWrite, 1, push_params({0, 1, 0, 0, 0, 1, 1, 0}));
        r6_take();
        submit(nullptr);
        deko_wait_idle();
    }
    r6_diff("copywrite1");
    for (std::uint32_t t = 0; t < 64; ++t) {
        const std::uint32_t got = vram[word32(t & 7u, t >> 3u)];
        const std::uint32_t want = t == 0u ? 0xC8000000u : 0xDEAD0000u + t;
        if (got != want) fail("r8/copywrite1", t, got, want);
    }
    {
        auto *r8_scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        for (std::uint32_t i = 0; i < 32; ++i) r8_scratch[i] = 0xC9000000u + i;
        seed_block(0, 0);
        dispatch_linear(kCopyWrite, 32, push_params({0, 1, 0, 0, 0, 8, 4, 0}));
        r6_take();
        submit(nullptr);
        deko_wait_idle();
    }
    r6_diff("copywrite32");
    for (std::uint32_t t = 0; t < 64; ++t) {
        const std::uint32_t got = vram[word32(t & 7u, t >> 3u)];
        const std::uint32_t want = t < 32u ? 0xC9000000u + t : 0xDEAD0000u + t;
        if (got != want) fail("r8/copywrite32", t, got, want);
    }





    // Round 4: map the cache read path's index transformation
    // exactly. The upload/cache phase above read the payload's word
    // 7 for its word 0 (got 0xe5000007, expected 0xe5000000): the
    // read path delivers a different word than the one addressed, or
    // corrupts the value, and one wrong word cannot say which (an
    // index shift of +7 words and a within-8-word reversal both map
    // 128 to 135). Plant an index-encoded pattern -- cache word K
    // holds 0xC5000000 + K -- and read single words back through the
    // production upload kernel at offsets on both sides of every
    // low-bit boundary, plus three high offsets in case the block's
    // mapping is only wrong in its first pages. Every offset prints
    // its own line, so the boot log carries the whole map.
    for (std::uint32_t k = 0; k < 1024; ++k) cache[k] = 0xC5000000u + k;
    cache[65536] = 0xC5000000u + 65536u;
    cache[1000003] = 0xC5000000u + 1000003u;
    cache[4194303] = 0xC5000000u + 4194303u;
    {
        const std::uint32_t offs[] = {0, 1, 2, 3, 7, 8, 9, 15, 16, 31, 32, 63, 64, 65,
                                      127, 128, 129, 135, 136, 255, 256, 300, 511, 1023,
                                      65536, 1000003, 4194303};
        for (std::uint32_t n = 0; n < sizeof(offs) / sizeof(offs[0]); ++n) {
            const std::uint32_t k = offs[n];
            const std::uint32_t tx = n & 7u, ty = (n >> 3u) & 7u;
            vram[word32(tx, ty)] = 0xDEAD0000u + n;
            std::uint32_t mrec[12] = {};
            mrec[1] = 1;                   // dbw
            mrec[3] = tx;                  // dsax
            mrec[4] = ty;                  // dsay
            mrec[5] = 1;                   // rrw: one texel per row
            mrec[7] = 1;                   // pixels
            mrec[8] = k;                   // payload word offset in the cache
            mrec[10] = 32u | 0x80000000u;  // 32 bpp, cache source
            const std::uint32_t mrec_at = arena_append(mrec, sizeof mrec);
            dispatch_linear(kUpload, 1, push_params({mrec_at, 1, 1}));
            submit(nullptr);
            deko_wait_idle();
            const std::uint32_t got = vram[word32(tx, ty)], want = 0xC5000000u + k;
            if (got == want)
                std::fprintf(stderr, "[gpu-deko] cachemap: offset %u -> word %#x (as planted)\n", k, got);
            else if (got >= 0xC5000000u && got < 0xC5000000u + 4194304u)
                std::fprintf(stderr, "[gpu-deko] cachemap: offset %u -> word %#x (plant index %u)\n", k, got, got - 0xC5000000u);
            else
                std::fprintf(stderr, "[gpu-deko] cachemap: offset %u -> word %#x (no plant match)\n", k, got);
            if (got != want) fail("upload/cachemap", k, got, want);
        }
    }


    // Round 10: params echo. Every earlier round inferred what the
    // failing kernels receive; this one reads it back. The echo
    // programs (loaded beside the production ten, bound here through
    // the snapshot pipeline's slot and restored before the verdict)
    // store the params words and the arena record body they receive
    // into scratch through plain stores, at baked addresses: words
    // 0..15 of the params record (lane j reads prm(j); lanes 40..63
    // all read prm(3) at a constant index), then the 24 arena words
    // at prm(0) (two record bodies; 0xEEEEEEEE when prm(0) is out of
    // range, as it is for the copy_write-shaped records). echo1 is
    // the same readback by lane 0 alone at constant indices,
    // dispatched with one item -- the copywrite1 shape. Plants are
    // word-distinct: params word j of a record is 0xEC000000 |
    // tag << 8 | j; arena record r word j is 0xAD000000 (or
    // 0xBD000000 for the second submit's array) | r << 8 | j.
    {
        constexpr std::uint32_t kEchoBase = 1044480u;   // scratch words; keep in step with echo.glsl
        constexpr std::uint32_t kEcho1Base = 1044992u;  // keep in step with echo1.glsl
        auto *scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        const auto epat = [](std::uint32_t tag, std::uint32_t j) { return 0xEC000000u | (tag << 8) | j; };
        const auto echo_seed = [&](std::uint32_t at, std::uint32_t n) {
            for (std::uint32_t k = 0; k < n; ++k) scratch[at + k] = 0xDEAD0000u + k;
        };
        const auto echo_dump = [&](const char *tag, std::uint32_t at, std::uint32_t n) {
            for (std::uint32_t b = 0; b < n; b += 8) {
                std::fprintf(stderr, "[gpu-deko] echo %s +%u:", tag, b);
                for (std::uint32_t k = 0; k < 8 && b + k < n; ++k)
                    std::fprintf(stderr, " %#010x", scratch[at + b + k]);
                std::fprintf(stderr, "\n");
            }
        };
        const auto check_vec = [&](const char *phase, std::uint32_t at, const std::uint32_t *want, std::uint32_t n) {
            for (std::uint32_t j = 0; j < n; ++j)
                if (scratch[at + j] != want[j]) fail(phase, j, scratch[at + j], want[j]);
        };
        if (!g_echo_ok || !g_echo1_ok) {
            fail("r10/echo-load", 0, 0, 1);
        } else {
            const DkShader saved_snapshot = g_pipelines[kSnapshot];
            // Two arena record bodies with word-distinct plants.
            std::uint32_t abuf[24], bbuf[24];
            for (std::uint32_t r = 0; r < 2; ++r)
                for (std::uint32_t j = 0; j < 12; ++j) {
                    abuf[r * 12 + j] = 0xAD000000u | (r << 8) | j;
                    bbuf[r * 12 + j] = 0xBD000000u | (r << 8) | j;
                }
            // Round 37: the arena bodies are staged per submit
            // window. submit() clears the arena staging after
            // every submit and the round-36 ring gives each
            // submit its own data block, so bodies appended once
            // exist only in the first run's image -- in round 36
            // pechoR and pecho2 read a previous slot image's
            // stale words instead (and pecho1 passed only
            // because the slot rotation returned to the first
            // run's slot). stage_bodies() appends both bodies;
            // the arena is empty at every call (the previous
            // submit cleared it), so the offsets reproduce
            // exactly. The first call stages pecho's window and
            // fixes the offsets the params records below bake.
            std::uint32_t a_at = 0, b_at = 0;
            bool bodies_staged = false;
            const auto stage_bodies = [&]() {
                const std::uint32_t a = arena_append(abuf, sizeof abuf);
                const std::uint32_t b = arena_append(bbuf, sizeof bbuf);
                if (bodies_staged && (a != a_at || b != b_at)) fail("r10/restage", 0, a, a_at);
                a_at = a;
                b_at = b;
                bodies_staged = true;
            };
            stage_bodies();
            // Params records: upload-shaped (real header in words
            // 0..2, patterns above) and copy_write-shaped (patterns
            // in every word, at copy_write's layout positions).
            std::uint32_t pv_up[16], pv_cw[16], pv_a2[16], pv_b2[16];
            pv_up[0] = a_at; pv_up[1] = 2; pv_up[2] = 128;
            pv_a2[0] = a_at; pv_a2[1] = 2; pv_a2[2] = 128;
            pv_b2[0] = b_at; pv_b2[1] = 1; pv_b2[2] = 64;
            for (std::uint32_t j = 0; j < 16; ++j) pv_cw[j] = epat(0xC0u, j);
            for (std::uint32_t j = 3; j < 16; ++j) {
                pv_up[j] = epat(0xA1u, j);
                pv_a2[j] = epat(0xA2u, j);
                pv_b2[j] = epat(0xB2u, j);
            }
            // One echo dispatch (own submit) read back at slot 0.
            const auto run_one = [&](const char *tag, const std::uint32_t *pv, const std::uint32_t *ab, bool ab_sentinel,
                                     const char *ph_params, const char *ph_arena, const char *ph_cons,
                                     std::uint32_t *capture) {
                std::uint32_t want[64];
                for (std::uint32_t j = 0; j < 16; ++j) want[j] = pv[j];
                for (std::uint32_t j = 0; j < 24; ++j) want[16 + j] = ab_sentinel ? 0xEEEEEEEEu : ab[j];
                for (std::uint32_t j = 0; j < 24; ++j) want[40 + j] = pv[3];
                echo_seed(kEchoBase, 64);
                const std::uint32_t param = push_params({pv[0], pv[1], pv[2], pv[3], pv[4], pv[5], pv[6], pv[7],
                                                         pv[8], pv[9], pv[10], pv[11], pv[12], pv[13], pv[14], pv[15]});
                dispatch_linear(kSnapshot, 64, param);
                submit(nullptr);
                deko_wait_idle();
                echo_dump(tag, kEchoBase, 64);
                if (capture) std::memcpy(capture, scratch + kEchoBase, 64 * 4);
                check_vec(ph_params, kEchoBase, want, 16);
                check_vec(ph_arena, kEchoBase + 16, want + 16, 24);
                check_vec(ph_cons, kEchoBase + 40, want + 40, 24);
            };
            // One echo1 dispatch (own submit, one item).
            const auto run_one1 = [&](const char *tag, const std::uint32_t *pv, const std::uint32_t *ab, bool ab_sentinel,
                                      const char *ph_params, const char *ph_arena) {
                std::uint32_t want[40];
                for (std::uint32_t j = 0; j < 16; ++j) want[j] = pv[j];
                for (std::uint32_t j = 0; j < 24; ++j) want[16 + j] = ab_sentinel ? 0xEEEEEEEEu : ab[j];
                echo_seed(kEcho1Base, 40);
                const std::uint32_t param = push_params({pv[0], pv[1], pv[2], pv[3], pv[4], pv[5], pv[6], pv[7],
                                                         pv[8], pv[9], pv[10], pv[11], pv[12], pv[13], pv[14], pv[15]});
                dispatch_linear(kSnapshot, 1, param);
                submit(nullptr);
                deko_wait_idle();
                echo_dump(tag, kEcho1Base, 40);
                check_vec(ph_params, kEcho1Base, want, 16);
                check_vec(ph_arena, kEcho1Base + 16, want + 16, 24);
            };

            g_pipelines[kSnapshot] = g_echo_shader;
            std::uint32_t first[64];
            run_one("pecho", pv_up, abuf, false, "r10/pecho-params", "r10/pecho-arena", "r10/pecho-cons", first);
            stage_bodies();
            run_one("pechoR", pv_up, abuf, false, "r10/pechoR-params", "r10/pechoR-arena", "r10/pechoR-cons", nullptr);
            for (std::uint32_t j = 0; j < 64; ++j)
                if (scratch[kEchoBase + j] != first[j]) fail("r10/pecho-stable", j, scratch[kEchoBase + j], first[j]);
            stage_bodies();
            run_one("cecho", pv_cw, nullptr, true, "r10/cecho-params", "r10/cecho-arena", "r10/cecho-cons", nullptr);
            {
                stage_bodies();  // round 37: this window stages the bodies its two records read
                // Two records in ONE submit: slot per param_index.
                std::uint32_t want_a[64], want_b[64];
                for (std::uint32_t j = 0; j < 16; ++j) { want_a[j] = pv_a2[j]; want_b[j] = pv_b2[j]; }
                for (std::uint32_t j = 0; j < 24; ++j) { want_a[16 + j] = abuf[j]; want_b[16 + j] = bbuf[j]; }
                for (std::uint32_t j = 0; j < 24; ++j) { want_a[40 + j] = pv_a2[3]; want_b[40 + j] = pv_b2[3]; }
                echo_seed(kEchoBase, 64);
                echo_seed(kEchoBase + 256, 64);
                const std::uint32_t pa = push_params({pv_a2[0], pv_a2[1], pv_a2[2], pv_a2[3], pv_a2[4], pv_a2[5], pv_a2[6], pv_a2[7],
                                                      pv_a2[8], pv_a2[9], pv_a2[10], pv_a2[11], pv_a2[12], pv_a2[13], pv_a2[14], pv_a2[15]});
                const std::uint32_t pb = push_params({pv_b2[0], pv_b2[1], pv_b2[2], pv_b2[3], pv_b2[4], pv_b2[5], pv_b2[6], pv_b2[7],
                                                      pv_b2[8], pv_b2[9], pv_b2[10], pv_b2[11], pv_b2[12], pv_b2[13], pv_b2[14], pv_b2[15]});
                dispatch_linear(kSnapshot, 64, pa);
                dispatch_linear(kSnapshot, 64, pb);
                submit(nullptr);
                deko_wait_idle();
                echo_dump("pecho2a", kEchoBase, 64);
                echo_dump("pecho2b", kEchoBase + 256, 64);
                check_vec("r10/pecho2a-params", kEchoBase, want_a, 16);
                check_vec("r10/pecho2a-arena", kEchoBase + 16, want_a + 16, 24);
                check_vec("r10/pecho2a-cons", kEchoBase + 40, want_a + 40, 24);
                check_vec("r10/pecho2b-params", kEchoBase + 256, want_b, 16);
                check_vec("r10/pecho2b-arena", kEchoBase + 256 + 16, want_b + 16, 24);
                check_vec("r10/pecho2b-cons", kEchoBase + 256 + 40, want_b + 40, 24);
            }
            g_pipelines[kSnapshot] = g_echo1_shader;
            stage_bodies();
            run_one1("pecho1", pv_up, abuf, false, "r10/pecho1-params", "r10/pecho1-arena");
            stage_bodies();
            run_one1("cecho1", pv_cw, nullptr, true, "r10/cecho1-params", "r10/cecho1-arena");
            g_pipelines[kSnapshot] = saved_snapshot;
        }
    }


    // Round 11: one-variable ladder off the round-10 echo. The echo
    // read back clean at every shape (params delivery exact) and
    // Boot C proved per-lane values are computed correctly, so the
    // crossing lives in the failing programs' compiled execution.
    // Each arm below is the echo program with ONE variable changed
    // toward upload: A1 echov stores plainly into vram (target
    // buffer), A2 echoas stores through atomicExchange into scratch
    // (store opcode), A3 echoav stores through vram_store --
    // atomicExchange into vram (the production combination), A4
    // echop adds 22 dummy scalars live across plain stores into
    // scratch (register pressure: 338 TGSI temps vs upload's 342).
    // Every arm echoes the round-10 plants (the upload-shaped
    // record, then the copy_write-shaped record) at the echo slot
    // -- 1044480 + param_index * 256, in the arm's target buffer --
    // and is scored by the same 16 params / 24 arena / 24 cons
    // sections. A crossed arm shows destination 0 holding lane 7's
    // pattern (0xEC00..07 in the params section) or seed words
    // surviving where stores were suppressed; a clean arm clears
    // its variable. Boot S (snapshot_atomic swapped over the card's
    // snapshot.dksh) needs no code here: the self-test's snapshot
    // phases would run it unchanged.
    {
        constexpr std::uint32_t kEchoBase = 1044480u;  // words; keep in step with the echo family's slot formula
        auto *r11_scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        const auto epat = [](std::uint32_t tag, std::uint32_t j) { return 0xEC000000u | (tag << 8) | j; };
        if (!g_echov_ok || !g_echoas_ok || !g_echoav_ok || !g_echop_ok) {
            fail("r11/echo-load", 0, 0, 1);
        } else {
            const DkShader saved_snapshot = g_pipelines[kSnapshot];
            std::uint32_t abuf[24];
            for (std::uint32_t r = 0; r < 2; ++r)
                for (std::uint32_t j = 0; j < 12; ++j)
                    abuf[r * 12 + j] = 0xAD000000u | (r << 8) | j;
            // Round 37: staged per submit window, exactly as in
            // round 10 (see the stage_bodies note there): the
            // first call stages a1pecho's window and fixes a_at;
            // every later arm re-stages before its submit. (In
            // round 36 the arms passed only because the slots
            // they landed on still held round-10/11 images with
            // byte-identical plants at the same offsets.)
            std::uint32_t a_at = 0;
            bool abuf_staged = false;
            const auto stage_abuf = [&]() {
                const std::uint32_t a = arena_append(abuf, sizeof abuf);
                if (abuf_staged && a != a_at) fail("r11/restage", 0, a, a_at);
                a_at = a;
                abuf_staged = true;
            };
            stage_abuf();
            std::uint32_t pv_up[16], pv_cw[16];
            pv_up[0] = a_at; pv_up[1] = 2; pv_up[2] = 128;
            for (std::uint32_t j = 0; j < 16; ++j) pv_cw[j] = epat(0xC0u, j);
            for (std::uint32_t j = 3; j < 16; ++j) pv_up[j] = epat(0xA1u, j);
            // One ladder dispatch (own submit, record at index 0)
            // read back from the arm's target buffer at the slot.
            const auto run_arm = [&](const char *tag, const std::uint32_t *pv, const std::uint32_t *ab, bool ab_sentinel,
                                     std::uint32_t *target, std::uint32_t seed_words,
                                     const char *ph_params, const char *ph_arena, const char *ph_cons) {
                std::uint32_t want[64];
                for (std::uint32_t j = 0; j < 16; ++j) want[j] = pv[j];
                for (std::uint32_t j = 0; j < 24; ++j) want[16 + j] = ab_sentinel ? 0xEEEEEEEEu : ab[j];
                for (std::uint32_t j = 0; j < 24; ++j) want[40 + j] = pv[3];
                for (std::uint32_t k = 0; k < seed_words; ++k) target[kEchoBase + k] = 0xDEAD0000u + k;
                const std::uint32_t param = push_params({pv[0], pv[1], pv[2], pv[3], pv[4], pv[5], pv[6], pv[7],
                                                         pv[8], pv[9], pv[10], pv[11], pv[12], pv[13], pv[14], pv[15]});
                dispatch_linear(kSnapshot, 64, param);
                submit(nullptr);
                deko_wait_idle();
                for (std::uint32_t b = 0; b < 64; b += 8) {
                    std::fprintf(stderr, "[gpu-deko] echo %s +%u:", tag, b);
                    for (std::uint32_t k = 0; k < 8; ++k)
                        std::fprintf(stderr, " %#010x", target[kEchoBase + b + k]);
                    std::fprintf(stderr, "\n");
                }
                for (std::uint32_t j = 0; j < 16; ++j)
                    if (target[kEchoBase + j] != want[j]) fail(ph_params, j, target[kEchoBase + j], want[j]);
                for (std::uint32_t j = 0; j < 24; ++j)
                    if (target[kEchoBase + 16 + j] != want[16 + j]) fail(ph_arena, j, target[kEchoBase + 16 + j], want[16 + j]);
                for (std::uint32_t j = 0; j < 24; ++j)
                    if (target[kEchoBase + 40 + j] != want[40 + j]) fail(ph_cons, j, target[kEchoBase + 40 + j], want[40 + j]);
            };
            g_pipelines[kSnapshot] = g_echov_shader;
            run_arm("a1pecho", pv_up, abuf, false, vram, 64, "r11/a1-pecho-params", "r11/a1-pecho-arena", "r11/a1-pecho-cons");
            stage_abuf();
            run_arm("a1cecho", pv_cw, nullptr, true, vram, 64, "r11/a1-cecho-params", "r11/a1-cecho-arena", "r11/a1-cecho-cons");
            g_pipelines[kSnapshot] = g_echoas_shader;
            stage_abuf();
            run_arm("a2pecho", pv_up, abuf, false, r11_scratch, 64, "r11/a2-pecho-params", "r11/a2-pecho-arena", "r11/a2-pecho-cons");
            stage_abuf();
            run_arm("a2cecho", pv_cw, nullptr, true, r11_scratch, 64, "r11/a2-cecho-params", "r11/a2-cecho-arena", "r11/a2-cecho-cons");
            g_pipelines[kSnapshot] = g_echoav_shader;
            stage_abuf();
            run_arm("a3pecho", pv_up, abuf, false, vram, 64, "r11/a3-pecho-params", "r11/a3-pecho-arena", "r11/a3-pecho-cons");
            stage_abuf();
            run_arm("a3cecho", pv_cw, nullptr, true, vram, 64, "r11/a3-cecho-params", "r11/a3-cecho-arena", "r11/a3-cecho-cons");
            g_pipelines[kSnapshot] = g_echop_shader;
            stage_abuf();
            run_arm("a4pecho", pv_up, abuf, false, r11_scratch, 72, "r11/a4-pecho-params", "r11/a4-pecho-arena", "r11/a4-pecho-cons");
            stage_abuf();
            run_arm("a4cecho", pv_cw, nullptr, true, r11_scratch, 72, "r11/a4-cecho-params", "r11/a4-cecho-arena", "r11/a4-cecho-cons");
            g_pipelines[kSnapshot] = saved_snapshot;
        }
    }


    // Round 15: the edge echo (D2-ROUND15-DIAGNOSIS.md §9). The
    // split's gather faulted on its first pair store at scratch
    // byte 0x800000 -- the first byte past the pre-round-14 scratch
    // size, in the tail the round-14 growth appended. This phase
    // runs the proven round-10 echo kernel with its output slot
    // moved to the pair arena's first word (GS_PAIR_BASE): the same
    // short program, the same plain scratch stores, at the arena's
    // address, through the snapshot pipeline slot in its own
    // submit. The params record is the round-10 upload-shaped plant
    // with word 0 = GS_PAIR_BASE; the destination is seeded through
    // the CPU pointer exactly as the echo phases seed. Decisive
    // lines:
    //   - a GPU page fault at scratch base + 0x800000 in this
    //     phase's fence wait (the dkFenceWait block) convicts the
    //     grown tail's mapping extent; the readback then reports
    //     the seed against r15/edge-*, and §10's relocation follows.
    //   - no fault and no r15/edge FAILED line: the arena address
    //     is writable by a short kernel, and the gather kernel
    //     itself stands convicted instead (the L3/L4 line of
    //     D2-ROUND14-PLAN.md).
    {
        auto *edge_scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        if (!g_echoedge_ok) {
            fail("r15/edge-load", 0, 0, 1);
        } else {
            const DkShader saved_snapshot = g_pipelines[kSnapshot];
            const auto epat = [](std::uint32_t tag, std::uint32_t j) { return 0xEC000000u | (tag << 8) | j; };
            std::uint32_t pv[16];
            pv[0] = GS_PAIR_BASE; pv[1] = 2; pv[2] = 128;
            for (std::uint32_t j = 3; j < 16; ++j) pv[j] = epat(0xE15u, j);
            std::uint32_t want[64];
            for (std::uint32_t j = 0; j < 16; ++j) want[j] = pv[j];
            for (std::uint32_t j = 0; j < 24; ++j) want[40 + j] = pv[3];
            // want[16..40) (the arena section) is sampled after
            // the submit, below: round 37 moved the sample to
            // the block this phase's list actually binds.
            for (std::uint32_t k = 0; k < 64; ++k) edge_scratch[GS_PAIR_BASE + k] = 0xDEAD0000u + k;
            g_pipelines[kSnapshot] = g_echoedge_shader;
            const std::uint32_t param = push_params({pv[0], pv[1], pv[2], pv[3], pv[4], pv[5], pv[6], pv[7],
                                                     pv[8], pv[9], pv[10], pv[11], pv[12], pv[13], pv[14], pv[15]});
            dispatch_linear(kSnapshot, 64, param);
            submit(nullptr);
            deko_wait_idle();
            // Round 37: the arena expectation is sampled HERE,
            // after the submit, from g_data as submit() left it
            // -- the executing slot's block, the one this phase's
            // list bound. (The pre-round-37 code sampled before
            // the submit, when the globals still named the
            // previous submit's block; under the single shared
            // block that was the same memory.) The arena section
            // reads data[prm(0) + j] behind the shader's own
            // length guard; evaluate the same guard against the
            // live data size so the expectation is exact either
            // way (out of range at probe time: the 0xEEEEEEEE
            // sentinel, as the copy_write-shaped echo records
            // produce). The guard is false at every block size
            // the ladder produces, so the sentinel path is the
            // live one today; the sample is slot-correct if a
            // data block ever grows past the pair base.
            {
                auto *data = reinterpret_cast<std::uint32_t *>(g_data->cpu);
                const bool ab_live = static_cast<std::uint64_t>(GS_PAIR_BASE) + 24u < g_data->size / 4u;
                for (std::uint32_t j = 0; j < 24; ++j) want[16 + j] = ab_live ? data[GS_PAIR_BASE + j] : 0xEEEEEEEEu;
            }
            for (std::uint32_t b = 0; b < 64; b += 8) {
                std::fprintf(stderr, "[gpu-deko] echo edge +%u:", b);
                for (std::uint32_t k = 0; k < 8; ++k)
                    std::fprintf(stderr, " %#010x", edge_scratch[GS_PAIR_BASE + b + k]);
                std::fprintf(stderr, "\n");
            }
            const auto check_edge = [&](const char *phase, std::uint32_t at, const std::uint32_t *w, std::uint32_t n) {
                for (std::uint32_t j = 0; j < n; ++j)
                    if (edge_scratch[at + j] != w[j]) fail(phase, j, edge_scratch[at + j], w[j]);
            };
            check_edge("r15/edge-params", GS_PAIR_BASE, want, 16);
            check_edge("r15/edge-arena", GS_PAIR_BASE + 16, want + 16, 24);
            check_edge("r15/edge-cons", GS_PAIR_BASE + 40, want + 40, 24);
            g_pipelines[kSnapshot] = saved_snapshot;
        }
    }


    // Round 21 P2: the mp2-v4 phase verbatim, transplanted
    // to the r16 block's doorstep (D2-ROUND21-PLAN.md
    // section 3). Construction is V4's exactly -- host
    // descriptors at scratch 1574400 ([4] = 8192 + lane,
    // consecutive targets, [5] = 0, [6] = 0xFFFFFFFF,
    // [7] = 0xE5000000 + lane), the target block seeded
    // with stale markers, texel_store dispatched alone --
    // but the position is the r16 block's own: everything
    // that precedes the r16 STORE in this suite precedes
    // this store too (the self-test, decode, load_clut,
    // the upload shapes, the r5/r6/r7/r8 blocks, cachemap,
    // the echo families, the edge probe). If position /
    // history is the trigger, this store crosses here
    // while its late twin (mp2-v4) stays clean; if it is
    // clean here too, the early suite is exonerated and
    // the trigger is in the r16 phase's construction.
    // Scored by 64 classified [probe] mp4-p2 lines over
    // vram 8192..8255; mismatches also fail() as mp4/p2.
    // A missing texel_store fails the phase as
    // mp4/p2-load, never the backend.
    {
        auto *mp4_scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        constexpr std::uint32_t kMp4VramBase = 8192u;     // words; the mp target block
        constexpr std::uint32_t kMp4P2Arena = 1574400u;   // words; the V4 host-descriptor arena
        if (!g_split3_shaders_ok) {
            fail("mp4/p2-load", 0, 0, 1);
        } else {
            const DkShader saved_snapshot = g_pipelines[kSnapshot];
            for (std::uint32_t j = 0; j < 64; ++j) {
                std::uint32_t *desc = mp4_scratch + kMp4P2Arena + j * 8u;
                desc[0] = 0u;
                desc[1] = 0u;
                desc[2] = 0u;
                desc[3] = 0u;
                desc[4] = kMp4VramBase + j;
                desc[5] = 0u;
                desc[6] = 0xFFFFFFFFu;
                desc[7] = 0xE5000000u + j;
            }
            for (std::uint32_t j = 0; j < 64; ++j) vram[kMp4VramBase + j] = 0xDEAD0000u + j;
            g_pipelines[kSnapshot] = g_texel_store_shader;
            dispatch_linear(kSnapshot, 64, push_params({kMp4P2Arena, 0, 64}));
            submit(nullptr);
            deko_wait_idle();
            for (std::uint32_t j = 0; j < 64; ++j) {
                const std::uint32_t got = vram[kMp4VramBase + j], want = 0xE5000000u + j;
                if (got == want) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp4-p2 word %u: got %#x want %#x OK\n", j, got, want);
                } else if (got >= 0xE5000000u && got - 0xE5000000u < 64u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp4-p2 word %u: got %#x want %#x CROSSED from lane %u\n", j, got, want, got - 0xE5000000u);
                } else if (got == 0xDEAD0000u + j) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp4-p2 word %u: got %#x want %#x STALE\n", j, got, want);
                } else if (got == 0u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp4-p2 word %u: got %#x want %#x ZERO\n", j, got, want);
                } else {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp4-p2 word %u: got %#x want %#x OTHER\n", j, got, want);
                }
                if (got != want) fail("mp4/p2", j, got, want);
            }
            g_pipelines[kSnapshot] = saved_snapshot;
        }
    }

    // Round 16: the L3 kernel-split phases (D2-ROUND16-PLAN.md
    // §3.4). Each of the three standing shapes runs through the
    // four stages with ONE SUBMIT PER STAGE, so a fault names its
    // stage in its own fence wait, and each stage's output is
    // read back before the next stage runs: EXPAND's descriptor
    // words [0..3] against host-computed values (words [4..7]
    // must read zero), LOCATE's [4..6] against the host
    // word32/shift/mask, FETCH's [7] against the shape's plant,
    // STORE against the vram block (the standing expectations).
    // Twelve independent verdicts: r16/<stage>-<shape>. The
    // descriptor arena is the pair arena (GS_PAIR_BASE), poisoned
    // before each shape: a stage that writes nothing must read as
    // wrong, never as stale-correct. If the stage shaders are
    // missing, the phases fail as r16/split3-load and init falls
    // back.
    {
        auto *r16_scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        if (!g_split3_shaders_ok) {
            fail("r16/split3-load", 0, 0, 1);
        } else {
            const DkShader saved_snapshot = g_pipelines[kSnapshot];
            const auto poison_desc = [&] {
                for (std::uint32_t i = 0; i < 512; ++i) r16_scratch[GS_PAIR_BASE + i] = 0x51515151u;
            };
            const auto run_stage = [&](DkShader *shader, std::uint32_t param) {
                g_pipelines[kSnapshot] = *shader;
                dispatch_linear(kSnapshot, 64, param);
                submit(nullptr);
                deko_wait_idle();
            };
            const auto check_words = [&](const char *phase, std::uint32_t first, const std::uint32_t *want, std::uint32_t n) {
                for (std::uint32_t j = 0; j < n; ++j) {
                    const std::uint32_t got = r16_scratch[GS_PAIR_BASE + first + j];
                    if (got != want[j]) fail(phase, first + j, got, want[j]);
                }
            };
            const auto run_shape = [&](const char *expand_phase, const char *locate_phase, const char *fetch_phase, const char *store_phase,
                                       DkShader *expand, std::uint32_t expand_param,
                                       std::uint32_t bx, std::uint32_t by, std::uint32_t value_base,
                                       const std::uint32_t *exp, const auto &restage) {
                poison_desc();
                run_stage(expand, expand_param);
                {
                    std::uint32_t want[512];
                    for (std::uint32_t i = 0; i < 64; ++i) {
                        for (std::uint32_t j = 0; j < 4; ++j) want[i * 8u + j] = exp[i * 4u + j];
                        for (std::uint32_t j = 4; j < 8; ++j) want[i * 8u + j] = 0u;
                    }
                    check_words(expand_phase, 0, want, 512);
                }
                run_stage(&g_texel_locate_shader, push_params({GS_PAIR_BASE, 0, 64}));
                for (std::uint32_t i = 0; i < 64; ++i) {
                    const std::uint32_t want[3] = {word32(bx + (i & 7u), by + (i >> 3u)), 0u, 0xFFFFFFFFu};
                    check_words(locate_phase, i * 8u + 4u, want, 3);
                }
                restage();  // round 37: stage this window's arena inputs, if the shape has any (the data64 payload)
                run_stage(&g_texel_fetch_shader, push_params({GS_PAIR_BASE, 0, 64}));
                for (std::uint32_t i = 0; i < 64; ++i) {
                    const std::uint32_t want = value_base + i;
                    check_words(fetch_phase, i * 8u + 7u, &want, 1);
                }
                run_stage(&g_texel_store_shader, push_params({GS_PAIR_BASE, 0, 64}));
                for (std::uint32_t i = 0; i < 64; ++i) {
                    const std::uint32_t w = word32(bx + (i & 7u), by + (i >> 3u)), want = value_base + i;
                    if (vram[w] != want) fail(store_phase, i, vram[w], want);
                }
            };

            // The cache64 shape through the stages (cache source,
            // the r13 record).
            for (std::uint32_t i = 0; i < 128; ++i) cache[128 + i] = 0xE5000000u + i;
            seed_block(0, 0);
            {
                std::uint32_t mrec[12] = {};
                mrec[1] = 1;
                mrec[5] = 8;
                mrec[7] = 64;
                mrec[8] = 128;
                mrec[10] = 32u | 0x80000000u;
                const std::uint32_t mrec_at = arena_append(mrec, sizeof mrec);
                std::uint32_t exp[256];
                for (std::uint32_t i = 0; i < 64; ++i) {
                    exp[i * 4u + 0u] = (i & 7u) | ((i >> 3u) << 16u);
                    exp[i * 4u + 1u] = 128u + i;
                    exp[i * 4u + 2u] = 0x01200000u;  // src_bit 0, bpp 32, kind 1 (cache)
                    exp[i * 4u + 3u] = 0x00010000u;  // bp 0, bw 1, psm 0
                }
                run_shape("r16/expand-cache", "r16/locate-cache", "r16/fetch-cache", "r16/store-cache",
                          &g_upload_expand_shader, push_params({mrec_at, 1, 64}), 0, 0, 0xE5000000u, exp, [] {});
            }

            // The data64 shape through the stages (arena source,
            // the r13 record).
            {
                std::uint32_t payload16[128];
                for (std::uint32_t i = 0; i < 128; ++i) payload16[i] = 0xDA000000u + i;
                const std::uint32_t payload16_at = arena_append(payload16, sizeof payload16);
                std::uint32_t mrec[12] = {};
                mrec[1] = 1;
                mrec[3] = 32;
                mrec[5] = 8;
                mrec[7] = 64;
                mrec[8] = payload16_at;
                mrec[10] = 32u;
                const std::uint32_t mrec_at = arena_append(mrec, sizeof mrec);
                seed_block(32, 0);
                std::uint32_t exp[256];
                for (std::uint32_t i = 0; i < 64; ++i) {
                    exp[i * 4u + 0u] = (32u + (i & 7u)) | ((i >> 3u) << 16u);
                    exp[i * 4u + 1u] = payload16_at + i;
                    exp[i * 4u + 2u] = 0x00200000u;  // src_bit 0, bpp 32, kind 0 (data)
                    exp[i * 4u + 3u] = 0x00010000u;  // bp 0, bw 1, psm 0
                }
                run_shape("r16/expand-data", "r16/locate-data", "r16/fetch-data", "r16/store-data",
                          &g_upload_expand_shader, push_params({mrec_at, 1, 64}), 32, 0, 0xDA000000u, exp,
                          [&] {
                              // Round 37: FETCH reads the payload
                              // from the data block in its OWN
                              // submit window, three submits after
                              // the append above; re-stage the
                              // payload there (the arena is empty
                              // in that window, so it lands at
                              // payload16_at again). LOCATE and
                              // STORE read only the scratch
                              // descriptor arena and need nothing.
                              const std::uint32_t at = arena_append(payload16, sizeof payload16);
                              if (at != payload16_at) fail("r16/restage-data", 0, at, payload16_at);
                          });
            }

            // The r7 copywrite shape through the stages: values
            // planted in scratch, the record the production
            // local_copy call site builds.
            for (std::uint32_t i = 0; i < 64; ++i) r16_scratch[i] = 0xC7000000u + i;
            seed_block(0, 0);
            {
                std::uint32_t exp[256];
                for (std::uint32_t i = 0; i < 64; ++i) {
                    exp[i * 4u + 0u] = (i & 7u) | ((i >> 3u) << 16u);
                    exp[i * 4u + 1u] = i;            // src_word: the lane's own scratch word (dir 0)
                    exp[i * 4u + 2u] = 0x02200000u;  // src_bit 0, bpp 32, kind 2 (scratch)
                    exp[i * 4u + 3u] = 0x00010000u;  // bp 0, bw 1, psm 0
                }
                run_shape("r16/expand-copywrite", "r16/locate-copywrite", "r16/fetch-copywrite", "r16/store-copywrite",
                          &g_copywrite_expand_shader, push_params({0, 1, 0, 0, 0, 8, 8, 0}), 0, 0, 0xC7000000u, exp, [] {});
            }

            g_pipelines[kSnapshot] = saved_snapshot;
        }
    }

    // Micro-probe (D2-UPLOAD-SASS-TRACE.md section 4 S1): the
    // smallest possible store-bearing programs, built to convict
    // or clear the (address, data) pairing inside the memory
    // pipeline -- the sole surviving address now that both SASS
    // reads (round 18, the upload trace) prove the compiled
    // programs faithful. Each of 64 lanes stores the per-lane
    // constant 0xE5000000 + lane, computed from the lane index
    // in-kernel (no descriptor, no texture fetch, no host-fed
    // array, no params word consumed), to consecutive words:
    // mp_vram through the production store form (vram_store) at
    // vram word 8192, mp_scratch as a plain store at scratch
    // word 1048576 (the field-0 base; the probes run before the
    // first frame and the painter rewrites the region every
    // frame). The targets are seeded with stale markers, each
    // phase is its own submit read back after the wait, and
    // every word is printed with its classification (OK /
    // CROSSED from lane k / STALE / ZERO / OTHER), so the boot
    // log carries the full map. Placed before the round-14
    // phases on purpose (the round-16b lesson: anything after
    // the gather phase may never run). If the shaders are
    // missing, the phases fail as mp/load.
    {
        auto *mp_scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        constexpr std::uint32_t kMpVramBase = 8192u;        // words; keep in step with mp_vram.glsl
        constexpr std::uint32_t kMpScratchBase = 1048576u;  // words; keep in step with mp_scratch.glsl
        if (!g_mp_ok) {
            fail("mp/load", 0, 0, 1);
        } else {
            const DkShader saved_snapshot = g_pipelines[kSnapshot];
            const auto mp_check = [&](const char *tag, const char *phase, const std::uint32_t *words) {
                for (std::uint32_t j = 0; j < 64; ++j) {
                    const std::uint32_t got = words[j], want = 0xE5000000u + j;
                    if (got == want) {
                        std::fprintf(stderr, "[gpu-deko] [probe] mp-%s word %u: got %#x want %#x OK\n", tag, j, got, want);
                    } else if (got >= 0xE5000000u && got - 0xE5000000u < 64u) {
                        std::fprintf(stderr, "[gpu-deko] [probe] mp-%s word %u: got %#x want %#x CROSSED from lane %u\n", tag, j, got, want, got - 0xE5000000u);
                    } else if (got == 0xDEAD0000u + j) {
                        std::fprintf(stderr, "[gpu-deko] [probe] mp-%s word %u: got %#x want %#x STALE\n", tag, j, got, want);
                    } else if (got == 0u) {
                        std::fprintf(stderr, "[gpu-deko] [probe] mp-%s word %u: got %#x want %#x ZERO\n", tag, j, got, want);
                    } else {
                        std::fprintf(stderr, "[gpu-deko] [probe] mp-%s word %u: got %#x want %#x OTHER\n", tag, j, got, want);
                    }
                    if (got != want) fail(phase, j, got, want);
                }
            };
            for (std::uint32_t j = 0; j < 64; ++j) vram[kMpVramBase + j] = 0xDEAD0000u + j;
            g_pipelines[kSnapshot] = g_mp_vram_shader;
            dispatch_linear(kSnapshot, 64, push_params({0, 64}));
            submit(nullptr);
            deko_wait_idle();
            mp_check("vram", "mp/vram", vram + kMpVramBase);
            for (std::uint32_t j = 0; j < 64; ++j) mp_scratch[kMpScratchBase + j] = 0xDEAD0000u + j;
            g_pipelines[kSnapshot] = g_mp_scratch_shader;
            dispatch_linear(kSnapshot, 64, push_params({0, 64}));
            submit(nullptr);
            deko_wait_idle();
            mp_check("scratch", "mp/scratch", mp_scratch + kMpScratchBase);
            g_pipelines[kSnapshot] = saved_snapshot;
        }
    }

    // Round 19: the feed-path bisection ladder
    // (D2-ROUND19-PLAN.md). The micro-probe above proved
    // per-lane constants computed in-kernel store perfectly to
    // vram through the production store form, in the same boot
    // where texel_store -- descriptor-fed value,
    // locate()-computed address, chained after the EXPAND/
    // LOCATE/FETCH submits -- crossed +7. So the crossing needs
    // the feed, and this ladder rebuilds it one element at a
    // time off the mp kernel's exact shape: same 64-word vram
    // target (word 8192), same stale-marker seeding, same
    // readback classification, printed as [probe] mp2-<v>
    // lines.
    //   V1: value LOADED from a host-written scratch buffer,
    //       address linear in-kernel.
    //   V2: address LOADED from a host-written scratch buffer
    //       (the consecutive word indices), value computed
    //       in-kernel. The value is a pure function of the
    //       executing lane, so a foreign constant on a word
    //       convicts the address feed.
    //   V3: value loaded from a GPU-WRITTEN scratch buffer
    //       (mp2_v3w fills it in a prior submit; the phases
    //       are separate submits read back after the wait, so
    //       the backend's inter-command barrier orders them),
    //       address linear. The feed is poisoned before the
    //       writer runs, so a writer that stores nothing
    //       reads as OTHER, never stale-correct.
    //   V4: the production STORE stage itself (texel_store)
    //       on host-written full-mask descriptors ([4] = the
    //       linear word, [5] = 0, [6] = 0xFFFFFFFF, [7] = the
    //       per-lane constant), dispatched alone: no EXPAND/
    //       LOCATE/FETCH submits precede it in this phase.
    // A variant that crosses convicts its feed element as
    // necessary for the defect; a clean variant exonerates it
    // (the full decision table is D2-ROUND19-PLAN.md §3).
    // Placed before the round-14 phases on purpose (the
    // round-16b lesson). Missing ladder shaders fail as
    // mp2/load; a missing texel_store fails V4 as mp2/v4-load.
    {
        auto *mp2_scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        constexpr std::uint32_t kMp2VramBase = 8192u;     // words; the mp target block
        constexpr std::uint32_t kMp2V1Feed = 1572864u;    // words; keep in step with mp2_v1.glsl
        constexpr std::uint32_t kMp2V2Feed = 1573376u;    // words; keep in step with mp2_v2.glsl
        constexpr std::uint32_t kMp2V3Feed = 1573888u;    // words; keep in step with mp2_v3w/mp2_v3.glsl
        constexpr std::uint32_t kMp2V4Arena = 1574400u;   // words; V4 descriptor arena (64 x 8)
        const auto mp2_check = [&](const char *tag, const char *phase) {
            for (std::uint32_t j = 0; j < 64; ++j) {
                const std::uint32_t got = vram[kMp2VramBase + j], want = 0xE5000000u + j;
                if (got == want) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp2-%s word %u: got %#x want %#x OK\n", tag, j, got, want);
                } else if (got >= 0xE5000000u && got - 0xE5000000u < 64u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp2-%s word %u: got %#x want %#x CROSSED from lane %u\n", tag, j, got, want, got - 0xE5000000u);
                } else if (got == 0xDEAD0000u + j) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp2-%s word %u: got %#x want %#x STALE\n", tag, j, got, want);
                } else if (got == 0u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp2-%s word %u: got %#x want %#x ZERO\n", tag, j, got, want);
                } else {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp2-%s word %u: got %#x want %#x OTHER\n", tag, j, got, want);
                }
                if (got != want) fail(phase, j, got, want);
            }
        };
        const auto mp2_seed = [&] {
            for (std::uint32_t j = 0; j < 64; ++j) vram[kMp2VramBase + j] = 0xDEAD0000u + j;
        };
        const auto mp2_run = [&](DkShader *shader) {
            g_pipelines[kSnapshot] = *shader;
            dispatch_linear(kSnapshot, 64, push_params({0, 64}));
            submit(nullptr);
            deko_wait_idle();
        };
        if (!g_mp2_ok) {
            fail("mp2/load", 0, 0, 1);
        } else {
            const DkShader saved_snapshot = g_pipelines[kSnapshot];
            for (std::uint32_t j = 0; j < 64; ++j) mp2_scratch[kMp2V1Feed + j] = 0xE5000000u + j;
            mp2_seed();
            mp2_run(&g_mp2_v1_shader);
            mp2_check("v1", "mp2/v1");
            for (std::uint32_t j = 0; j < 64; ++j) mp2_scratch[kMp2V2Feed + j] = kMp2VramBase + j;
            mp2_seed();
            mp2_run(&g_mp2_v2_shader);
            mp2_check("v2", "mp2/v2");
            for (std::uint32_t j = 0; j < 64; ++j) mp2_scratch[kMp2V3Feed + j] = 0x51515151u;
            mp2_seed();
            mp2_run(&g_mp2_v3w_shader);
            mp2_run(&g_mp2_v3_shader);
            mp2_check("v3", "mp2/v3");
            g_pipelines[kSnapshot] = saved_snapshot;
        }
        if (!g_split3_shaders_ok) {
            fail("mp2/v4-load", 0, 0, 1);
        } else {
            const DkShader saved_snapshot = g_pipelines[kSnapshot];
            for (std::uint32_t j = 0; j < 64; ++j) {
                std::uint32_t *desc = mp2_scratch + kMp2V4Arena + j * 8u;
                desc[0] = 0u;
                desc[1] = 0u;
                desc[2] = 0u;
                desc[3] = 0u;
                desc[4] = kMp2VramBase + j;
                desc[5] = 0u;
                desc[6] = 0xFFFFFFFFu;
                desc[7] = 0xE5000000u + j;
            }
            mp2_seed();
            g_pipelines[kSnapshot] = g_texel_store_shader;
            dispatch_linear(kSnapshot, 64, push_params({kMp2V4Arena, 0, 64}));
            submit(nullptr);
            deko_wait_idle();
            mp2_check("v4", "mp2/v4");
            g_pipelines[kSnapshot] = saved_snapshot;
        }
    }

    // Round 20: the chain bisection (D2-ROUND20-PLAN.md).
    // Round 19's ladder exonerated every single feed element:
    // value via load (V1), address via load (V2), GPU-written
    // value (V3), and the production STORE stage alone on
    // host-written descriptors (V4) all read back 64/64 clean,
    // while the r16 STORE phases -- the same texel_store
    // chained after EXPAND, LOCATE and FETCH over the
    // pair-arena descriptors -- crossed +7 in the same boot.
    // V4 ran after a full boot of GPU work, so long-range
    // queue history is already dead; what the chain has and
    // V4 does not is LOCAL: the scored store's immediately
    // preceding submits and the arena those submits wrote.
    // This block adds ONE chain element at a time to the
    // clean V4 baseline, each phase scored by the same
    // 64-word readback of the vram target block (word 8192)
    // as the mp/mp2 phases, printed as [probe] mp3-<c>
    // lines:
    //   C1: EXPAND (upload_expand on the r16 cache shape's
    //       record) writes the descriptor arena at
    //       GS_PAIR_BASE; the host verifies its output,
    //       completes [4..7] with the V4 values, and STORE
    //       consumes the GPU-written arena. (texel_store
    //       reads only [4..7]; what is tested is the
    //       arena's GPU authorship, not the unread fields'
    //       content.)
    //   C2: the exact V4 phase preceded by one unrelated
    //       GPU dispatch (mp2_v3w, a plain scratch store to
    //       a disjoint region) in its own submit.
    //   C3: the exact V4 phase preceded by LOCATE + FETCH
    //       dispatches over a disjoint descriptor arena
    //       (the r16 cache shape's descriptor format, cache
    //       planted); their output is never read and feeds
    //       nothing.
    //   C4: the V4 store run twice back to back (the first
    //       store scored as mp3-c4a): the only preceding GPU
    //       work for the second store is the first store
    //       itself.
    // A crossed phase convicts its added element as
    // sufficient for the defect; a clean phase exonerates
    // it (the decision table is D2-ROUND20-PLAN.md §3).
    // Placed before the round-14 phases on purpose (the
    // round-16b lesson). Missing stage shaders fail the
    // block as mp3/load; a missing mp2 writer fails C2 as
    // mp3/c2-load.
    {
        auto *mp3_scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        constexpr std::uint32_t kMp3VramBase = 8192u;     // words; the mp target block
        constexpr std::uint32_t kMp3Arena = 1574400u;     // words; the V4 host-descriptor arena
        constexpr std::uint32_t kMp3LfArena = 1574912u;   // words; C3's LOCATE/FETCH arena (64 x 8)
        const auto mp3_check = [&](const char *tag, const char *phase) {
            for (std::uint32_t j = 0; j < 64; ++j) {
                const std::uint32_t got = vram[kMp3VramBase + j], want = 0xE5000000u + j;
                if (got == want) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp3-%s word %u: got %#x want %#x OK\n", tag, j, got, want);
                } else if (got >= 0xE5000000u && got - 0xE5000000u < 64u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp3-%s word %u: got %#x want %#x CROSSED from lane %u\n", tag, j, got, want, got - 0xE5000000u);
                } else if (got == 0xDEAD0000u + j) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp3-%s word %u: got %#x want %#x STALE\n", tag, j, got, want);
                } else if (got == 0u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp3-%s word %u: got %#x want %#x ZERO\n", tag, j, got, want);
                } else {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp3-%s word %u: got %#x want %#x OTHER\n", tag, j, got, want);
                }
                if (got != want) fail(phase, j, got, want);
            }
        };
        const auto mp3_seed = [&] {
            for (std::uint32_t j = 0; j < 64; ++j) vram[kMp3VramBase + j] = 0xDEAD0000u + j;
        };
        const auto mp3_run = [&](DkShader *shader, std::uint32_t param) {
            g_pipelines[kSnapshot] = *shader;
            dispatch_linear(kSnapshot, 64, param);
            submit(nullptr);
            deko_wait_idle();
        };
        const auto mp3_host_desc = [&] {
            for (std::uint32_t j = 0; j < 64; ++j) {
                std::uint32_t *desc = mp3_scratch + kMp3Arena + j * 8u;
                desc[0] = 0u;
                desc[1] = 0u;
                desc[2] = 0u;
                desc[3] = 0u;
                desc[4] = kMp3VramBase + j;
                desc[5] = 0u;
                desc[6] = 0xFFFFFFFFu;
                desc[7] = 0xE5000000u + j;
            }
        };
        const auto mp3_store_v4 = [&] {
            mp3_run(&g_texel_store_shader, push_params({kMp3Arena, 0, 64}));
        };
        if (!g_split3_shaders_ok) {
            fail("mp3/load", 0, 0, 1);
        } else {
            const DkShader saved_snapshot = g_pipelines[kSnapshot];

            // C1: EXPAND authors the descriptor arena; the
            // host completes the store fields; STORE consumes
            // the GPU-written arena.
            {
                for (std::uint32_t i = 0; i < 512; ++i) mp3_scratch[GS_PAIR_BASE + i] = 0x51515151u;
                std::uint32_t mrec[12] = {};
                mrec[1] = 1;
                mrec[5] = 8;
                mrec[7] = 64;
                mrec[8] = 128;
                mrec[10] = 32u | 0x80000000u;
                const std::uint32_t mrec_at = arena_append(mrec, sizeof mrec);
                mp3_run(&g_upload_expand_shader, push_params({mrec_at, 1, 64}));
                for (std::uint32_t i = 0; i < 64; ++i) {
                    const std::uint32_t want[8] = {(i & 7u) | ((i >> 3u) << 16u), 128u + i, 0x01200000u, 0x00010000u, 0u, 0u, 0u, 0u};
                    for (std::uint32_t j = 0; j < 8; ++j) {
                        const std::uint32_t got = mp3_scratch[GS_PAIR_BASE + i * 8u + j];
                        if (got != want[j]) fail("mp3/c1-expand", i * 8u + j, got, want[j]);
                    }
                }
                for (std::uint32_t j = 0; j < 64; ++j) {
                    std::uint32_t *desc = mp3_scratch + GS_PAIR_BASE + j * 8u;
                    desc[4] = kMp3VramBase + j;
                    desc[5] = 0u;
                    desc[6] = 0xFFFFFFFFu;
                    desc[7] = 0xE5000000u + j;
                }
                mp3_seed();
                mp3_run(&g_texel_store_shader, push_params({GS_PAIR_BASE, 0, 64}));
                mp3_check("c1", "mp3/c1");
            }

            // C2: one unrelated GPU dispatch immediately
            // before the exact V4 phase.
            if (!g_mp2_ok) {
                fail("mp3/c2-load", 0, 0, 1);
            } else {
                mp3_run(&g_mp2_v3w_shader, push_params({0, 64}));
                mp3_host_desc();
                mp3_seed();
                mp3_store_v4();
                mp3_check("c2", "mp3/c2");
            }

            // C3: LOCATE + FETCH execute over a disjoint
            // arena immediately before the exact V4 phase;
            // their output is never read.
            {
                for (std::uint32_t i = 0; i < 128; ++i) cache[128 + i] = 0xE5000000u + i;
                for (std::uint32_t j = 0; j < 64; ++j) {
                    std::uint32_t *desc = mp3_scratch + kMp3LfArena + j * 8u;
                    desc[0] = (j & 7u) | ((j >> 3u) << 16u);
                    desc[1] = 128u + j;
                    desc[2] = 0x01200000u;
                    desc[3] = 0x00010000u;
                    desc[4] = 0u;
                    desc[5] = 0u;
                    desc[6] = 0u;
                    desc[7] = 0u;
                }
                mp3_run(&g_texel_locate_shader, push_params({kMp3LfArena, 0, 64}));
                mp3_run(&g_texel_fetch_shader, push_params({kMp3LfArena, 0, 64}));
                mp3_host_desc();
                mp3_seed();
                mp3_store_v4();
                mp3_check("c3", "mp3/c3");
            }

            // C4: the V4 store twice back to back; the
            // second store's only preceding GPU work is the
            // first store itself.
            {
                mp3_host_desc();
                mp3_seed();
                mp3_store_v4();
                mp3_check("c4a", "mp3/c4-first");
                mp3_seed();
                mp3_store_v4();
                mp3_check("c4", "mp3/c4");
            }

            g_pipelines[kSnapshot] = saved_snapshot;
        }
    }

    // Round 21 P1: the r16 cache shape replicated stage
    // for stage, transplanted late (D2-ROUND21-PLAN.md
    // section 3). Construction is the r16 phase's exactly
    // -- the descriptor arena at GS_PAIR_BASE poisoned
    // with 0x51515151, the cache plant (0xE5000000 + i at
    // cache words 128..255), seed_block(0, 0), the r16
    // record (dbw 1, rrw 8, pixels 64, payload at cache
    // word 128, 32 bpp | cache source) appended to the
    // data arena, then EXPAND -> LOCATE -> FETCH -> STORE
    // as four submits (EXPAND on push_params({mrec_at, 1,
    // 64}); the stages on push_params({GS_PAIR_BASE, 0,
    // 64})) with the r16 host verifications and their
    // expected values between stages -- but the position
    // is the mp block's: the whole suite, the r16 block
    // included, has already run. If construction is the
    // trigger, this store crosses here exactly as its
    // early twin (r16/store-cache) does; if it is clean
    // here, the r16 phase's construction is exonerated
    // and the trigger is positional. Stage mismatches
    // fail() as mp4/p1-expand / -locate / -fetch in the
    // standing form (provenance, not the verdict); the
    // STORE verdict is fail()ed as mp4/p1-store and also
    // printed as 64 classified [probe] mp4-p1 lines over
    // the swizzled targets (want 0xE5000000 + i at
    // word32(i & 7, i >> 3)). Missing stage shaders fail
    // the phase as mp4/p1-load, never the backend.
    // Placed before the round-14 phases on purpose (the
    // round-16b lesson).
    {
        auto *mp4_scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        if (!g_split3_shaders_ok) {
            fail("mp4/p1-load", 0, 0, 1);
        } else {
            const DkShader saved_snapshot = g_pipelines[kSnapshot];
            const auto mp4_run_stage = [&](DkShader *shader, std::uint32_t param) {
                g_pipelines[kSnapshot] = *shader;
                dispatch_linear(kSnapshot, 64, param);
                submit(nullptr);
                deko_wait_idle();
            };
            const auto mp4_check_words = [&](const char *phase, std::uint32_t first, const std::uint32_t *want, std::uint32_t n) {
                for (std::uint32_t j = 0; j < n; ++j) {
                    const std::uint32_t got = mp4_scratch[GS_PAIR_BASE + first + j];
                    if (got != want[j]) fail(phase, first + j, got, want[j]);
                }
            };
            for (std::uint32_t i = 0; i < 512; ++i) mp4_scratch[GS_PAIR_BASE + i] = 0x51515151u;
            for (std::uint32_t i = 0; i < 128; ++i) cache[128 + i] = 0xE5000000u + i;
            seed_block(0, 0);
            std::uint32_t mrec[12] = {};
            mrec[1] = 1;
            mrec[5] = 8;
            mrec[7] = 64;
            mrec[8] = 128;
            mrec[10] = 32u | 0x80000000u;
            const std::uint32_t mrec_at = arena_append(mrec, sizeof mrec);
            std::uint32_t exp[256];
            for (std::uint32_t i = 0; i < 64; ++i) {
                exp[i * 4u + 0u] = (i & 7u) | ((i >> 3u) << 16u);
                exp[i * 4u + 1u] = 128u + i;
                exp[i * 4u + 2u] = 0x01200000u;  // src_bit 0, bpp 32, kind 1 (cache)
                exp[i * 4u + 3u] = 0x00010000u;  // bp 0, bw 1, psm 0
            }
            mp4_run_stage(&g_upload_expand_shader, push_params({mrec_at, 1, 64}));
            {
                std::uint32_t want[512];
                for (std::uint32_t i = 0; i < 64; ++i) {
                    for (std::uint32_t j = 0; j < 4; ++j) want[i * 8u + j] = exp[i * 4u + j];
                    for (std::uint32_t j = 4; j < 8; ++j) want[i * 8u + j] = 0u;
                }
                mp4_check_words("mp4/p1-expand", 0, want, 512);
            }
            mp4_run_stage(&g_texel_locate_shader, push_params({GS_PAIR_BASE, 0, 64}));
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t want[3] = {word32(i & 7u, i >> 3u), 0u, 0xFFFFFFFFu};
                mp4_check_words("mp4/p1-locate", i * 8u + 4u, want, 3);
            }
            mp4_run_stage(&g_texel_fetch_shader, push_params({GS_PAIR_BASE, 0, 64}));
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t want = 0xE5000000u + i;
                mp4_check_words("mp4/p1-fetch", i * 8u + 7u, &want, 1);
            }
            mp4_run_stage(&g_texel_store_shader, push_params({GS_PAIR_BASE, 0, 64}));
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t w = word32(i & 7u, i >> 3u), want = 0xE5000000u + i;
                const std::uint32_t got = vram[w];
                if (got == want) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp4-p1 word %u: got %#x want %#x OK\n", i, got, want);
                } else if (got >= 0xE5000000u && got - 0xE5000000u < 64u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp4-p1 word %u: got %#x want %#x CROSSED from lane %u\n", i, got, want, got - 0xE5000000u);
                } else if (got == 0xDEAD0000u + i) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp4-p1 word %u: got %#x want %#x STALE\n", i, got, want);
                } else if (got == 0u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp4-p1 word %u: got %#x want %#x ZERO\n", i, got, want);
                } else {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp4-p1 word %u: got %#x want %#x OTHER\n", i, got, want);
                }
                if (got != want) fail("mp4/p1-store", i, got, want);
            }
            g_pipelines[kSnapshot] = saved_snapshot;
        }
    }

    // Round 22 Q1: mp4-p1's full lineage with the store
    // targets remapped to consecutive vram words in lane
    // order (D2-ROUND22-PLAN.md section 2.1). The stage
    // sequence, the params forms, the per-lane descriptor
    // content, and the host verifications are P1's
    // exactly; what changes is what the lineage is fed.
    // EXPAND's rectangle raster over a single record
    // always assigns a block's 64 targets in swizzle
    // order, so the lineage here runs on 64 records of
    // one texel each: record j's dsx/dsy are the unique
    // texel whose word32 is j (the block-0 inverse
    // swizzle, found below by scanning the processor's
    // own tables through the suite's word32 lambda), its
    // src base is cache word 128 + j, its cumulative is
    // j. The records go into the data arena in ONE
    // arena_append: arena_append pads each call by a
    // word, so per-record appends would put the records
    // at a 13-word stride and EXPAND's 12-word record
    // arithmetic would read garbage. LOCATE's output for
    // lane j is then the consecutive word j itself, and
    // the STORE verdict is scored over vram 0..63 (want
    // 0xE5000000 + j at word j), seeded per target word
    // as V4 seeds its block. Stage mismatches fail() as
    // mp5/q1-expand / -locate / -fetch (provenance, not
    // the verdict); the STORE verdict also fails as
    // mp5/q1-store. Missing stage shaders fail the phase
    // as mp5/q1-load, never the backend.
    {
        auto *mp5_scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        if (!g_split3_shaders_ok) {
            fail("mp5/q1-load", 0, 0, 1);
        } else {
            const DkShader saved_snapshot = g_pipelines[kSnapshot];
            const auto q1_run_stage = [&](DkShader *shader, std::uint32_t param) {
                g_pipelines[kSnapshot] = *shader;
                dispatch_linear(kSnapshot, 64, param);
                submit(nullptr);
                deko_wait_idle();
            };
            const auto q1_check_words = [&](const char *phase, std::uint32_t first, const std::uint32_t *want, std::uint32_t n) {
                for (std::uint32_t j = 0; j < n; ++j) {
                    const std::uint32_t got = mp5_scratch[GS_PAIR_BASE + first + j];
                    if (got != want[j]) fail(phase, first + j, got, want[j]);
                }
            };
            std::uint32_t q1_xy[64];
            for (std::uint32_t j = 0; j < 64; ++j) {
                q1_xy[j] = 0u;
                bool found = false;
                for (std::uint32_t y = 0; y < 32 && !found; ++y) {
                    for (std::uint32_t x = 0; x < 64 && !found; ++x) {
                        if (word32(x, y) == j) {
                            q1_xy[j] = x | (y << 16u);
                            found = true;
                        }
                    }
                }
            }
            for (std::uint32_t i = 0; i < 512; ++i) mp5_scratch[GS_PAIR_BASE + i] = 0x51515151u;
            for (std::uint32_t i = 0; i < 128; ++i) cache[128 + i] = 0xE5000000u + i;
            for (std::uint32_t j = 0; j < 64; ++j) vram[j] = 0xDEAD0000u + j;
            std::uint32_t mrecs[64 * 12] = {};
            for (std::uint32_t j = 0; j < 64; ++j) {
                std::uint32_t *r = mrecs + j * 12u;
                r[1] = 1u;                    // dbw 1
                r[3] = q1_xy[j] & 0xFFFFu;    // dsx
                r[4] = q1_xy[j] >> 16u;       // dsy
                r[5] = 1u;                    // rrw (never 0; the lane index within the record is always 0)
                r[7] = 1u;                    // one texel in this record
                r[8] = 128u + j;              // payload at cache word 128 + j
                r[10] = 32u | 0x80000000u;    // 32 bpp | cache source
                r[11] = j;                    // cumulative texels before this record
            }
            const std::uint32_t mrec_at = arena_append(mrecs, sizeof mrecs);
            std::uint32_t exp[256];
            for (std::uint32_t j = 0; j < 64; ++j) {
                exp[j * 4u + 0u] = q1_xy[j];
                exp[j * 4u + 1u] = 128u + j;
                exp[j * 4u + 2u] = 0x01200000u;  // src_bit 0, bpp 32, kind 1 (cache)
                exp[j * 4u + 3u] = 0x00010000u;  // bp 0, bw 1, psm 0
            }
            q1_run_stage(&g_upload_expand_shader, push_params({mrec_at, 64, 64}));
            {
                std::uint32_t want[512];
                for (std::uint32_t i = 0; i < 64; ++i) {
                    for (std::uint32_t j = 0; j < 4; ++j) want[i * 8u + j] = exp[i * 4u + j];
                    for (std::uint32_t j = 4; j < 8; ++j) want[i * 8u + j] = 0u;
                }
                q1_check_words("mp5/q1-expand", 0, want, 512);
            }
            q1_run_stage(&g_texel_locate_shader, push_params({GS_PAIR_BASE, 0, 64}));
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t want[3] = {i, 0u, 0xFFFFFFFFu};
                q1_check_words("mp5/q1-locate", i * 8u + 4u, want, 3);
            }
            q1_run_stage(&g_texel_fetch_shader, push_params({GS_PAIR_BASE, 0, 64}));
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t want = 0xE5000000u + i;
                q1_check_words("mp5/q1-fetch", i * 8u + 7u, &want, 1);
            }
            q1_run_stage(&g_texel_store_shader, push_params({GS_PAIR_BASE, 0, 64}));
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t want = 0xE5000000u + i;
                const std::uint32_t got = vram[i];
                if (got == want) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp5-q1 word %u: got %#x want %#x OK\n", i, got, want);
                } else if (got >= 0xE5000000u && got - 0xE5000000u < 64u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp5-q1 word %u: got %#x want %#x CROSSED from lane %u\n", i, got, want, got - 0xE5000000u);
                } else if (got == 0xDEAD0000u + i) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp5-q1 word %u: got %#x want %#x STALE\n", i, got, want);
                } else if (got == 0u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp5-q1 word %u: got %#x want %#x ZERO\n", i, got, want);
                } else {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp5-q1 word %u: got %#x want %#x OTHER\n", i, got, want);
                }
                if (got != want) fail("mp5/q1-store", i, got, want);
            }
            g_pipelines[kSnapshot] = saved_snapshot;
        }
    }

    // Round 22 Q2: mp2-v4's construction with the store
    // targets set to the PS2 page-swizzled addresses
    // mp4-p1 used (D2-ROUND22-PLAN.md section 2.2). The
    // phase is V4 verbatim -- host-written descriptors at
    // scratch 1574400, texel_store dispatched alone, no
    // EXPAND / LOCATE / FETCH submits precede it -- with
    // the single change the round exists for: desc[4] =
    // word32(j & 7, j >> 3) instead of the linear word.
    // desc[5] = 0, desc[6] = 0xFFFFFFFF, desc[7] =
    // 0xE5000000 + j, so the [4..6] triple is exactly
    // what P1's LOCATE stage is programmed to produce;
    // texel_store reads only [4..7], so V4's zeros in
    // [0..3] are not a variable. Seeding is P1's own
    // seed_block(0, 0): lane j's target carries lane j's
    // stale marker, as in P1. If swizzled target
    // addressing alone is the trigger, this store
    // crosses here while its linear twin (mp2-v4) stays
    // clean; if it is clean here, the swizzle assignment
    // is exonerated and the trigger is the lineage.
    // Scored by 64 classified [probe] mp5-q2 lines over
    // the swizzled targets; mismatches also fail() as
    // mp5/q2. A missing texel_store fails the phase as
    // mp5/q2-load, never the backend.
    {
        auto *mp5_scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        constexpr std::uint32_t kMp5Q2Arena = 1574400u;   // words; the V4 host-descriptor arena
        if (!g_split3_shaders_ok) {
            fail("mp5/q2-load", 0, 0, 1);
        } else {
            const DkShader saved_snapshot = g_pipelines[kSnapshot];
            for (std::uint32_t j = 0; j < 64; ++j) {
                std::uint32_t *desc = mp5_scratch + kMp5Q2Arena + j * 8u;
                desc[0] = 0u;
                desc[1] = 0u;
                desc[2] = 0u;
                desc[3] = 0u;
                desc[4] = word32(j & 7u, j >> 3u);
                desc[5] = 0u;
                desc[6] = 0xFFFFFFFFu;
                desc[7] = 0xE5000000u + j;
            }
            seed_block(0, 0);
            g_pipelines[kSnapshot] = g_texel_store_shader;
            dispatch_linear(kSnapshot, 64, push_params({kMp5Q2Arena, 0, 64}));
            submit(nullptr);
            deko_wait_idle();
            for (std::uint32_t j = 0; j < 64; ++j) {
                const std::uint32_t got = vram[word32(j & 7u, j >> 3u)], want = 0xE5000000u + j;
                if (got == want) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp5-q2 word %u: got %#x want %#x OK\n", j, got, want);
                } else if (got >= 0xE5000000u && got - 0xE5000000u < 64u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp5-q2 word %u: got %#x want %#x CROSSED from lane %u\n", j, got, want, got - 0xE5000000u);
                } else if (got == 0xDEAD0000u + j) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp5-q2 word %u: got %#x want %#x STALE\n", j, got, want);
                } else if (got == 0u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp5-q2 word %u: got %#x want %#x ZERO\n", j, got, want);
                } else {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp5-q2 word %u: got %#x want %#x OTHER\n", j, got, want);
                }
                if (got != want) fail("mp5/q2", j, got, want);
            }
            g_pipelines[kSnapshot] = saved_snapshot;
        }
    }

    // Round 22 Q3 (control): mp4-p1 rebuilt through Q1's
    // record form (D2-ROUND22-PLAN.md section 2.3). The
    // construction is Q1's -- 64 one-texel records in a
    // single arena_append, EXPAND on push_params
    // ({mrec_at, 64, 64}), the same stage sequence and
    // host verifications -- but record j's dsx/dsy are
    // P1's own coordinates (j & 7, j >> 3), so LOCATE
    // yields P1's own swizzled targets and the readback
    // is P1's. Q3 differs from P1 only in EXPAND's
    // record count (64 vs 1) and search depth: if it
    // reproduces P1's crossing, the record form is
    // exonerated and the Q1/Q2 readings are a pure
    // lineage-vs-assignment split; if it is clean while
    // P1 crosses in the same boot, the record form is
    // itself a variable and the pair's readings pause.
    // Stage mismatches fail() as mp5/q3-expand / -locate
    // / -fetch (provenance); the STORE verdict also
    // fails as mp5/q3-store and is printed as 64
    // classified [probe] mp5-q3 lines over the swizzled
    // targets. Missing stage shaders fail the phase as
    // mp5/q3-load, never the backend.
    {
        auto *mp5_scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        if (!g_split3_shaders_ok) {
            fail("mp5/q3-load", 0, 0, 1);
        } else {
            const DkShader saved_snapshot = g_pipelines[kSnapshot];
            const auto q3_run_stage = [&](DkShader *shader, std::uint32_t param) {
                g_pipelines[kSnapshot] = *shader;
                dispatch_linear(kSnapshot, 64, param);
                submit(nullptr);
                deko_wait_idle();
            };
            const auto q3_check_words = [&](const char *phase, std::uint32_t first, const std::uint32_t *want, std::uint32_t n) {
                for (std::uint32_t j = 0; j < n; ++j) {
                    const std::uint32_t got = mp5_scratch[GS_PAIR_BASE + first + j];
                    if (got != want[j]) fail(phase, first + j, got, want[j]);
                }
            };
            for (std::uint32_t i = 0; i < 512; ++i) mp5_scratch[GS_PAIR_BASE + i] = 0x51515151u;
            for (std::uint32_t i = 0; i < 128; ++i) cache[128 + i] = 0xE5000000u + i;
            seed_block(0, 0);
            std::uint32_t mrecs[64 * 12] = {};
            for (std::uint32_t j = 0; j < 64; ++j) {
                std::uint32_t *r = mrecs + j * 12u;
                r[1] = 1u;                    // dbw 1
                r[3] = j & 7u;                // dsx: P1's coordinate
                r[4] = j >> 3u;               // dsy: P1's coordinate
                r[5] = 1u;                    // rrw (never 0; the lane index within the record is always 0)
                r[7] = 1u;                    // one texel in this record
                r[8] = 128u + j;              // payload at cache word 128 + j
                r[10] = 32u | 0x80000000u;    // 32 bpp | cache source
                r[11] = j;                    // cumulative texels before this record
            }
            const std::uint32_t mrec_at = arena_append(mrecs, sizeof mrecs);
            std::uint32_t exp[256];
            for (std::uint32_t j = 0; j < 64; ++j) {
                exp[j * 4u + 0u] = (j & 7u) | ((j >> 3u) << 16u);
                exp[j * 4u + 1u] = 128u + j;
                exp[j * 4u + 2u] = 0x01200000u;  // src_bit 0, bpp 32, kind 1 (cache)
                exp[j * 4u + 3u] = 0x00010000u;  // bp 0, bw 1, psm 0
            }
            q3_run_stage(&g_upload_expand_shader, push_params({mrec_at, 64, 64}));
            {
                std::uint32_t want[512];
                for (std::uint32_t i = 0; i < 64; ++i) {
                    for (std::uint32_t j = 0; j < 4; ++j) want[i * 8u + j] = exp[i * 4u + j];
                    for (std::uint32_t j = 4; j < 8; ++j) want[i * 8u + j] = 0u;
                }
                q3_check_words("mp5/q3-expand", 0, want, 512);
            }
            q3_run_stage(&g_texel_locate_shader, push_params({GS_PAIR_BASE, 0, 64}));
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t want[3] = {word32(i & 7u, i >> 3u), 0u, 0xFFFFFFFFu};
                q3_check_words("mp5/q3-locate", i * 8u + 4u, want, 3);
            }
            q3_run_stage(&g_texel_fetch_shader, push_params({GS_PAIR_BASE, 0, 64}));
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t want = 0xE5000000u + i;
                q3_check_words("mp5/q3-fetch", i * 8u + 7u, &want, 1);
            }
            q3_run_stage(&g_texel_store_shader, push_params({GS_PAIR_BASE, 0, 64}));
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t w = word32(i & 7u, i >> 3u), want = 0xE5000000u + i;
                const std::uint32_t got = vram[w];
                if (got == want) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp5-q3 word %u: got %#x want %#x OK\n", i, got, want);
                } else if (got >= 0xE5000000u && got - 0xE5000000u < 64u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp5-q3 word %u: got %#x want %#x CROSSED from lane %u\n", i, got, want, got - 0xE5000000u);
                } else if (got == 0xDEAD0000u + i) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp5-q3 word %u: got %#x want %#x STALE\n", i, got, want);
                } else if (got == 0u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp5-q3 word %u: got %#x want %#x ZERO\n", i, got, want);
                } else {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp5-q3 word %u: got %#x want %#x OTHER\n", i, got, want);
                }
                if (got != want) fail("mp5/q3-store", i, got, want);
            }
            g_pipelines[kSnapshot] = saved_snapshot;
        }
    }

    // Round 23 R-A: P1's descriptor end-state, host-authored
    // (D2-ROUND23-PLAN.md section 2.1). P1's phase
    // environment verbatim -- the arena at GS_PAIR_BASE
    // poisoned with 0x51515151, the cache plant
    // (0xE5000000 + i at cache words 128..255),
    // seed_block(0, 0) -- then the HOST writes all 512
    // descriptor words with P1's post-FETCH end-state
    // values, and texel_store is dispatched alone on
    // push_params({GS_PAIR_BASE, 0, 64}), P1's STORE
    // dispatch verbatim. The one variable vs P1 is
    // authorship of the descriptor arena: host writes of
    // the final bytes replace the EXPAND -> LOCATE ->
    // FETCH submits, while everything STORE can see --
    // the arena base, all 512 bytes, the target set and
    // its swizzle-order assignment, the value set, the
    // dispatch form, the seeding -- is held constant.
    // If the arena layout STORE consumes is sufficient,
    // this store crosses with P1's signature and GPU
    // authorship is irrelevant; if it is clean,
    // authorship (the lineage's writes or its submits)
    // is necessary. Scored by 64 classified [probe]
    // mp6-ra lines over the swizzled targets (want
    // 0xE5000000 + i at word32(i & 7, i >> 3));
    // mismatches fail() as mp6/ra-store. A missing
    // texel_store fails the phase as mp6/ra-load, never
    // the backend.
    {
        auto *mp6_scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        if (!g_split3_shaders_ok) {
            fail("mp6/ra-load", 0, 0, 1);
        } else {
            const DkShader saved_snapshot = g_pipelines[kSnapshot];
            for (std::uint32_t i = 0; i < 512; ++i) mp6_scratch[GS_PAIR_BASE + i] = 0x51515151u;
            for (std::uint32_t i = 0; i < 128; ++i) cache[128 + i] = 0xE5000000u + i;
            seed_block(0, 0);
            for (std::uint32_t j = 0; j < 64; ++j) {
                std::uint32_t *desc = mp6_scratch + GS_PAIR_BASE + j * 8u;
                desc[0] = (j & 7u) | ((j >> 3u) << 16u);
                desc[1] = 128u + j;
                desc[2] = 0x01200000u;  // src_bit 0, bpp 32, kind 1 (cache)
                desc[3] = 0x00010000u;  // bp 0, bw 1, psm 0
                desc[4] = word32(j & 7u, j >> 3u);
                desc[5] = 0u;
                desc[6] = 0xFFFFFFFFu;
                desc[7] = 0xE5000000u + j;
            }
            g_pipelines[kSnapshot] = g_texel_store_shader;
            dispatch_linear(kSnapshot, 64, push_params({GS_PAIR_BASE, 0, 64}));
            submit(nullptr);
            deko_wait_idle();
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t w = word32(i & 7u, i >> 3u), want = 0xE5000000u + i;
                const std::uint32_t got = vram[w];
                if (got == want) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp6-ra word %u: got %#x want %#x OK\n", i, got, want);
                } else if (got >= 0xE5000000u && got - 0xE5000000u < 64u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp6-ra word %u: got %#x want %#x CROSSED from lane %u\n", i, got, want, got - 0xE5000000u);
                } else if (got == 0xDEAD0000u + i) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp6-ra word %u: got %#x want %#x STALE\n", i, got, want);
                } else if (got == 0u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp6-ra word %u: got %#x want %#x ZERO\n", i, got, want);
                } else {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp6-ra word %u: got %#x want %#x OTHER\n", i, got, want);
                }
                if (got != want) fail("mp6/ra-store", i, got, want);
            }
            g_pipelines[kSnapshot] = saved_snapshot;
        }
    }

    // Round 23 R-A2: the deviation control (D2-ROUND23-
    // PLAN.md section 2.2). R-A verbatim except the two
    // words the r21/r22 logs read as 0 in P1's lineage:
    // desc[1][0] = 0 (read as 0 after EXPAND in both
    // boots; STORE never reads [0..3], carried for
    // completeness) and desc[1][4] = 0 (read as 0 after
    // LOCATE in both boots; lane 1's target becomes word
    // 0). Pre-registered expectation: dirty in its OWN
    // pattern, not P1's -- word 0 ends holding lane 0's
    // or lane 1's value (the two stores race), word 1
    // (word32(1, 0)) stays STALE, and no other lane's
    // value can move. If this phase instead reproduces
    // the exact +7-at-word-0 signature, the deviation
    // account is wrong somewhere and every authorship
    // reading stops until that is understood. Scored by
    // 64 classified [probe] mp6-ra2 lines over the
    // swizzled targets. Round 30 (D2-ROUND30-BUILD.md):
    // the gate scores the REGISTERED pattern above --
    // word 0 holding lane 0's or lane 1's value, word 1
    // STALE, every other word exact -- not the clean
    // values: through round 29 the clean-value fail()
    // made this control poison the AND-of-phases gate on
    // every boot and force the software fallback even
    // with every real phase passing. An outcome outside
    // the registered pattern (the +7 stop signature
    // included) still fail()s as mp6/ra2-store; a
    // registered run logs the control OK line instead.
    // A missing texel_store fails the phase as
    // mp6/ra2-load, never the backend.
    {
        auto *mp6_scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        if (!g_split3_shaders_ok) {
            fail("mp6/ra2-load", 0, 0, 1);
        } else {
            const DkShader saved_snapshot = g_pipelines[kSnapshot];
            for (std::uint32_t i = 0; i < 512; ++i) mp6_scratch[GS_PAIR_BASE + i] = 0x51515151u;
            for (std::uint32_t i = 0; i < 128; ++i) cache[128 + i] = 0xE5000000u + i;
            seed_block(0, 0);
            for (std::uint32_t j = 0; j < 64; ++j) {
                std::uint32_t *desc = mp6_scratch + GS_PAIR_BASE + j * 8u;
                desc[0] = (j & 7u) | ((j >> 3u) << 16u);
                desc[1] = 128u + j;
                desc[2] = 0x01200000u;  // src_bit 0, bpp 32, kind 1 (cache)
                desc[3] = 0x00010000u;  // bp 0, bw 1, psm 0
                desc[4] = word32(j & 7u, j >> 3u);
                desc[5] = 0u;
                desc[6] = 0xFFFFFFFFu;
                desc[7] = 0xE5000000u + j;
            }
            mp6_scratch[GS_PAIR_BASE + 1u * 8u + 0u] = 0u;  // desc[1][0]: as read after EXPAND in r21/r22
            mp6_scratch[GS_PAIR_BASE + 1u * 8u + 4u] = 0u;  // desc[1][4]: as read after LOCATE in r21/r22
            g_pipelines[kSnapshot] = g_texel_store_shader;
            dispatch_linear(kSnapshot, 64, push_params({GS_PAIR_BASE, 0, 64}));
            submit(nullptr);
            deko_wait_idle();
            bool ra2_registered = true;  // round 30: registered-pattern accounting (see the header comment)
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t w = word32(i & 7u, i >> 3u), want = 0xE5000000u + i;
                const std::uint32_t got = vram[w];
                if (got == want) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp6-ra2 word %u: got %#x want %#x OK\n", i, got, want);
                } else if (got >= 0xE5000000u && got - 0xE5000000u < 64u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp6-ra2 word %u: got %#x want %#x CROSSED from lane %u\n", i, got, want, got - 0xE5000000u);
                } else if (got == 0xDEAD0000u + i) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp6-ra2 word %u: got %#x want %#x STALE\n", i, got, want);
                } else if (got == 0u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp6-ra2 word %u: got %#x want %#x ZERO\n", i, got, want);
                } else {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp6-ra2 word %u: got %#x want %#x OTHER\n", i, got, want);
                }
                // Round 30: only an outcome OUTSIDE the registered
                // pattern fail()s -- word 0 must hold lane 0's or
                // lane 1's value, word 1 must stay STALE (its
                // registered expectation, 0xDEAD0001, is the want
                // reported if it moves), every other word exact.
                const bool registered = i == 0u ? (got == 0xE5000000u || got == 0xE5000001u)
                                        : i == 1u ? (got == 0xDEAD0001u)
                                                  : (got == want);
                if (!registered) {
                    ra2_registered = false;
                    fail("mp6/ra2-store", i, got, i == 1u ? 0xDEAD0001u : want);
                }
            }
            if (ra2_registered)
                std::fprintf(stderr, "[gpu-deko] [probe] mp6-ra2 control OK (deviation as registered)\n");
            g_pipelines[kSnapshot] = saved_snapshot;
        }
    }

    // Round 23 R-B rung 4: P1 under full lineage with the
    // 64 texels split across 4 rectangle records
    // (D2-ROUND23-PLAN.md section 2.3). Everything is
    // P1 verbatim -- poison, cache plant, seed_block(0,
    // 0), EXPAND -> LOCATE -> FETCH -> STORE, the
    // params forms, the host verifications with P1's
    // expected values -- except the record array, four
    // 8x2 strips tiling the block in raster order,
    // appended in ONE arena_append: record k has dsy
    // 2k, rrw 8, span 16, payload at cache word 128 +
    // 16k, cumulative 16k. Lane gi lands on record gi /
    // 16 with in-record index t = gi % 16, so x = t % 8
    // = gi & 7, y = 2k + t / 8 = gi >> 3, desc[1] = 128
    // + gi: the expected descriptor content is P1's
    // exactly and P1's verification arrays apply
    // unchanged. The one variable vs P1 is the record
    // count (and with it EXPAND's search depth and each
    // record's span). Stage mismatches fail() as
    // mp6/rb4-expand / -locate / -fetch (provenance);
    // the STORE verdict also fails as mp6/rb4-store and
    // is printed as 64 classified [probe] mp6-rb4 lines
    // over the swizzled targets. Missing stage shaders
    // fail the phase as mp6/rb4-load, never the backend.
    {
        auto *mp6_scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        if (!g_split3_shaders_ok) {
            fail("mp6/rb4-load", 0, 0, 1);
        } else {
            const DkShader saved_snapshot = g_pipelines[kSnapshot];
            const auto rb4_run_stage = [&](DkShader *shader, std::uint32_t param) {
                g_pipelines[kSnapshot] = *shader;
                dispatch_linear(kSnapshot, 64, param);
                submit(nullptr);
                deko_wait_idle();
            };
            const auto rb4_check_words = [&](const char *phase, std::uint32_t first, const std::uint32_t *want, std::uint32_t n) {
                for (std::uint32_t j = 0; j < n; ++j) {
                    const std::uint32_t got = mp6_scratch[GS_PAIR_BASE + first + j];
                    if (got != want[j]) fail(phase, first + j, got, want[j]);
                }
            };
            for (std::uint32_t i = 0; i < 512; ++i) mp6_scratch[GS_PAIR_BASE + i] = 0x51515151u;
            for (std::uint32_t i = 0; i < 128; ++i) cache[128 + i] = 0xE5000000u + i;
            seed_block(0, 0);
            std::uint32_t mrecs[4 * 12] = {};
            for (std::uint32_t k = 0; k < 4; ++k) {
                std::uint32_t *r = mrecs + k * 12u;
                r[1] = 1u;                    // dbw 1
                r[4] = 2u * k;                // dsy: strip k covers rows 2k, 2k + 1 (dsx 0)
                r[5] = 8u;                    // rrw 8: full-width strips
                r[7] = 16u;                   // 16 texels in this record (span; EXPAND derives it from the cumulatives)
                r[8] = 128u + 16u * k;        // payload at cache word 128 + 16k
                r[10] = 32u | 0x80000000u;    // 32 bpp | cache source
                r[11] = 16u * k;              // cumulative texels before this record
            }
            const std::uint32_t mrec_at = arena_append(mrecs, sizeof mrecs);
            std::uint32_t exp[256];
            for (std::uint32_t i = 0; i < 64; ++i) {
                exp[i * 4u + 0u] = (i & 7u) | ((i >> 3u) << 16u);
                exp[i * 4u + 1u] = 128u + i;
                exp[i * 4u + 2u] = 0x01200000u;  // src_bit 0, bpp 32, kind 1 (cache)
                exp[i * 4u + 3u] = 0x00010000u;  // bp 0, bw 1, psm 0
            }
            rb4_run_stage(&g_upload_expand_shader, push_params({mrec_at, 4, 64}));
            {
                std::uint32_t want[512];
                for (std::uint32_t i = 0; i < 64; ++i) {
                    for (std::uint32_t j = 0; j < 4; ++j) want[i * 8u + j] = exp[i * 4u + j];
                    for (std::uint32_t j = 4; j < 8; ++j) want[i * 8u + j] = 0u;
                }
                rb4_check_words("mp6/rb4-expand", 0, want, 512);
            }
            rb4_run_stage(&g_texel_locate_shader, push_params({GS_PAIR_BASE, 0, 64}));
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t want[3] = {word32(i & 7u, i >> 3u), 0u, 0xFFFFFFFFu};
                rb4_check_words("mp6/rb4-locate", i * 8u + 4u, want, 3);
            }
            rb4_run_stage(&g_texel_fetch_shader, push_params({GS_PAIR_BASE, 0, 64}));
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t want = 0xE5000000u + i;
                rb4_check_words("mp6/rb4-fetch", i * 8u + 7u, &want, 1);
            }
            rb4_run_stage(&g_texel_store_shader, push_params({GS_PAIR_BASE, 0, 64}));
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t w = word32(i & 7u, i >> 3u), want = 0xE5000000u + i;
                const std::uint32_t got = vram[w];
                if (got == want) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp6-rb4 word %u: got %#x want %#x OK\n", i, got, want);
                } else if (got >= 0xE5000000u && got - 0xE5000000u < 64u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp6-rb4 word %u: got %#x want %#x CROSSED from lane %u\n", i, got, want, got - 0xE5000000u);
                } else if (got == 0xDEAD0000u + i) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp6-rb4 word %u: got %#x want %#x STALE\n", i, got, want);
                } else if (got == 0u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp6-rb4 word %u: got %#x want %#x ZERO\n", i, got, want);
                } else {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp6-rb4 word %u: got %#x want %#x OTHER\n", i, got, want);
                }
                if (got != want) fail("mp6/rb4-store", i, got, want);
            }
            g_pipelines[kSnapshot] = saved_snapshot;
        }
    }

    // Round 23 R-B rung 16: P1 under full lineage with
    // the 64 texels split across 16 rectangle records
    // (D2-ROUND23-PLAN.md section 2.3). Everything is
    // P1 verbatim except the record array, sixteen 4x1
    // strips, two per row in raster order, appended in
    // ONE arena_append: record k has dsx 4 * (k & 1),
    // dsy k >> 1, rrw 4, span 4, payload at cache word
    // 128 + 4k, cumulative 4k. Lane gi lands on record
    // gi / 4 with in-record index t = gi % 4, so x =
    // 4 * (k & 1) + t = gi & 7, y = k >> 1 = gi >> 3,
    // desc[1] = 128 + gi: the expected descriptor
    // content is P1's exactly and P1's verification
    // arrays apply unchanged. The one variable vs P1 is
    // the record count. Stage mismatches fail() as
    // mp6/rb16-expand / -locate / -fetch (provenance);
    // the STORE verdict also fails as mp6/rb16-store
    // and is printed as 64 classified [probe] mp6-rb16
    // lines over the swizzled targets. Missing stage
    // shaders fail the phase as mp6/rb16-load, never
    // the backend.
    {
        auto *mp6_scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        if (!g_split3_shaders_ok) {
            fail("mp6/rb16-load", 0, 0, 1);
        } else {
            const DkShader saved_snapshot = g_pipelines[kSnapshot];
            const auto rb16_run_stage = [&](DkShader *shader, std::uint32_t param) {
                g_pipelines[kSnapshot] = *shader;
                dispatch_linear(kSnapshot, 64, param);
                submit(nullptr);
                deko_wait_idle();
            };
            const auto rb16_check_words = [&](const char *phase, std::uint32_t first, const std::uint32_t *want, std::uint32_t n) {
                for (std::uint32_t j = 0; j < n; ++j) {
                    const std::uint32_t got = mp6_scratch[GS_PAIR_BASE + first + j];
                    if (got != want[j]) fail(phase, first + j, got, want[j]);
                }
            };
            for (std::uint32_t i = 0; i < 512; ++i) mp6_scratch[GS_PAIR_BASE + i] = 0x51515151u;
            for (std::uint32_t i = 0; i < 128; ++i) cache[128 + i] = 0xE5000000u + i;
            seed_block(0, 0);
            std::uint32_t mrecs[16 * 12] = {};
            for (std::uint32_t k = 0; k < 16; ++k) {
                std::uint32_t *r = mrecs + k * 12u;
                r[1] = 1u;                    // dbw 1
                r[3] = 4u * (k & 1u);         // dsx: left / right half-row
                r[4] = k >> 1u;               // dsy: row
                r[5] = 4u;                    // rrw 4: half-width strips
                r[7] = 4u;                    // 4 texels in this record (span; EXPAND derives it from the cumulatives)
                r[8] = 128u + 4u * k;         // payload at cache word 128 + 4k
                r[10] = 32u | 0x80000000u;    // 32 bpp | cache source
                r[11] = 4u * k;               // cumulative texels before this record
            }
            const std::uint32_t mrec_at = arena_append(mrecs, sizeof mrecs);
            std::uint32_t exp[256];
            for (std::uint32_t i = 0; i < 64; ++i) {
                exp[i * 4u + 0u] = (i & 7u) | ((i >> 3u) << 16u);
                exp[i * 4u + 1u] = 128u + i;
                exp[i * 4u + 2u] = 0x01200000u;  // src_bit 0, bpp 32, kind 1 (cache)
                exp[i * 4u + 3u] = 0x00010000u;  // bp 0, bw 1, psm 0
            }
            rb16_run_stage(&g_upload_expand_shader, push_params({mrec_at, 16, 64}));
            {
                std::uint32_t want[512];
                for (std::uint32_t i = 0; i < 64; ++i) {
                    for (std::uint32_t j = 0; j < 4; ++j) want[i * 8u + j] = exp[i * 4u + j];
                    for (std::uint32_t j = 4; j < 8; ++j) want[i * 8u + j] = 0u;
                }
                rb16_check_words("mp6/rb16-expand", 0, want, 512);
            }
            rb16_run_stage(&g_texel_locate_shader, push_params({GS_PAIR_BASE, 0, 64}));
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t want[3] = {word32(i & 7u, i >> 3u), 0u, 0xFFFFFFFFu};
                rb16_check_words("mp6/rb16-locate", i * 8u + 4u, want, 3);
            }
            rb16_run_stage(&g_texel_fetch_shader, push_params({GS_PAIR_BASE, 0, 64}));
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t want = 0xE5000000u + i;
                rb16_check_words("mp6/rb16-fetch", i * 8u + 7u, &want, 1);
            }
            rb16_run_stage(&g_texel_store_shader, push_params({GS_PAIR_BASE, 0, 64}));
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t w = word32(i & 7u, i >> 3u), want = 0xE5000000u + i;
                const std::uint32_t got = vram[w];
                if (got == want) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp6-rb16 word %u: got %#x want %#x OK\n", i, got, want);
                } else if (got >= 0xE5000000u && got - 0xE5000000u < 64u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp6-rb16 word %u: got %#x want %#x CROSSED from lane %u\n", i, got, want, got - 0xE5000000u);
                } else if (got == 0xDEAD0000u + i) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp6-rb16 word %u: got %#x want %#x STALE\n", i, got, want);
                } else if (got == 0u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp6-rb16 word %u: got %#x want %#x ZERO\n", i, got, want);
                } else {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp6-rb16 word %u: got %#x want %#x OTHER\n", i, got, want);
                }
                if (got != want) fail("mp6/rb16-store", i, got, want);
            }
            g_pipelines[kSnapshot] = saved_snapshot;
        }
    }

    // Round 24 DUMP: P1's lineage, then the arena truth
    // (D2-ROUND24-PLAN.md section 2). Construction is
    // mp4-p1 verbatim -- the descriptor arena at
    // GS_PAIR_BASE poisoned with 0x51515151, the cache
    // plant (0xE5000000 + i at cache words 128..255),
    // seed_block(0, 0), the one-record append (dbw 1,
    // rrw 8, pixels 64, payload at cache word 128, 32
    // bpp | cache source), EXPAND -> LOCATE -> FETCH as
    // four submits with P1's host verifications and
    // their expected values between stages -- then,
    // after FETCH and BEFORE the STORE stage runs, a
    // full dump of the arena STORE consumes: all 512
    // words at GS_PAIR_BASE (64 descriptors x 8
    // fields), printed as 64 [probe] mp7-dump lines of
    // 8 words, read host-side off g_scratch exactly as
    // the stage verifications read it. STORE then runs
    // and is scored by 64 classified [probe] mp7-ds
    // lines over the swizzled targets, so the boot
    // proves the dumped arena is the one that crossed.
    // STORE reads only desc[4..7] (texel_store.glsl);
    // the consumed range is exactly these 512 words --
    // the count travels in the params (prm(2)), so the
    // arena holds no header or count words. The desk
    // diff against R-A's host-written list is
    // mp7-dump-diff.py (D2-ROUND24-PLAN.md section 2).
    // Stage mismatches fail() as mp7/dump-expand /
    // -locate / -fetch in the standing form
    // (provenance, not the verdict); the STORE verdict
    // also fail()s as mp7/dump-store. Missing stage
    // shaders fail the phase as mp7/dump-load, never
    // the backend. Placed before the round-14 phases
    // on purpose (the round-16b lesson).
    {
        auto *mp7_scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        if (!g_split3_shaders_ok) {
            fail("mp7/dump-load", 0, 0, 1);
        } else {
            const DkShader saved_snapshot = g_pipelines[kSnapshot];
            const auto mp7_run_stage = [&](DkShader *shader, std::uint32_t param) {
                g_pipelines[kSnapshot] = *shader;
                dispatch_linear(kSnapshot, 64, param);
                submit(nullptr);
                deko_wait_idle();
            };
            const auto mp7_check_words = [&](const char *phase, std::uint32_t first, const std::uint32_t *want, std::uint32_t n) {
                for (std::uint32_t j = 0; j < n; ++j) {
                    const std::uint32_t got = mp7_scratch[GS_PAIR_BASE + first + j];
                    if (got != want[j]) fail(phase, first + j, got, want[j]);
                }
            };
            for (std::uint32_t i = 0; i < 512; ++i) mp7_scratch[GS_PAIR_BASE + i] = 0x51515151u;
            for (std::uint32_t i = 0; i < 128; ++i) cache[128 + i] = 0xE5000000u + i;
            seed_block(0, 0);
            std::uint32_t mrec[12] = {};
            mrec[1] = 1;
            mrec[5] = 8;
            mrec[7] = 64;
            mrec[8] = 128;
            mrec[10] = 32u | 0x80000000u;
            const std::uint32_t mrec_at = arena_append(mrec, sizeof mrec);
            std::uint32_t exp[256];
            for (std::uint32_t i = 0; i < 64; ++i) {
                exp[i * 4u + 0u] = (i & 7u) | ((i >> 3u) << 16u);
                exp[i * 4u + 1u] = 128u + i;
                exp[i * 4u + 2u] = 0x01200000u;  // src_bit 0, bpp 32, kind 1 (cache)
                exp[i * 4u + 3u] = 0x00010000u;  // bp 0, bw 1, psm 0
            }
            mp7_run_stage(&g_upload_expand_shader, push_params({mrec_at, 1, 64}));
            {
                std::uint32_t want[512];
                for (std::uint32_t i = 0; i < 64; ++i) {
                    for (std::uint32_t j = 0; j < 4; ++j) want[i * 8u + j] = exp[i * 4u + j];
                    for (std::uint32_t j = 4; j < 8; ++j) want[i * 8u + j] = 0u;
                }
                mp7_check_words("mp7/dump-expand", 0, want, 512);
            }
            mp7_run_stage(&g_texel_locate_shader, push_params({GS_PAIR_BASE, 0, 64}));
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t want[3] = {word32(i & 7u, i >> 3u), 0u, 0xFFFFFFFFu};
                mp7_check_words("mp7/dump-locate", i * 8u + 4u, want, 3);
            }
            mp7_run_stage(&g_texel_fetch_shader, push_params({GS_PAIR_BASE, 0, 64}));
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t want = 0xE5000000u + i;
                mp7_check_words("mp7/dump-fetch", i * 8u + 7u, &want, 1);
            }
            for (std::uint32_t base = 0; base < 512; base += 8) {
                std::fprintf(stderr, "[gpu-deko] [probe] mp7-dump %03u: %08x %08x %08x %08x %08x %08x %08x %08x\n",
                             base,
                             mp7_scratch[GS_PAIR_BASE + base + 0u], mp7_scratch[GS_PAIR_BASE + base + 1u],
                             mp7_scratch[GS_PAIR_BASE + base + 2u], mp7_scratch[GS_PAIR_BASE + base + 3u],
                             mp7_scratch[GS_PAIR_BASE + base + 4u], mp7_scratch[GS_PAIR_BASE + base + 5u],
                             mp7_scratch[GS_PAIR_BASE + base + 6u], mp7_scratch[GS_PAIR_BASE + base + 7u]);
            }
            mp7_run_stage(&g_texel_store_shader, push_params({GS_PAIR_BASE, 0, 64}));
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t w = word32(i & 7u, i >> 3u), want = 0xE5000000u + i;
                const std::uint32_t got = vram[w];
                if (got == want) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp7-ds word %u: got %#x want %#x OK\n", i, got, want);
                } else if (got >= 0xE5000000u && got - 0xE5000000u < 64u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp7-ds word %u: got %#x want %#x CROSSED from lane %u\n", i, got, want, got - 0xE5000000u);
                } else if (got == 0xDEAD0000u + i) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp7-ds word %u: got %#x want %#x STALE\n", i, got, want);
                } else if (got == 0u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp7-ds word %u: got %#x want %#x ZERO\n", i, got, want);
                } else {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp7-ds word %u: got %#x want %#x OTHER\n", i, got, want);
                }
                if (got != want) fail("mp7/dump-store", i, got, want);
            }
            g_pipelines[kSnapshot] = saved_snapshot;
        }
    }

    // Round 24 S-A: provenance, minimal touch
    // (D2-ROUND24-PLAN.md section 3). R-A verbatim --
    // P1's phase environment (poison, cache plant,
    // seed_block(0, 0)) and the HOST writes all 512
    // descriptor words with P1's post-FETCH end-state
    // values -- then ONE dummy GPU write: mp7_touch's
    // lane 0 rewrites arena word 7 (desc[0][7], a word
    // STORE reads) with its own current value, which
    // the host read just before and passes in prm(2).
    // Content is unchanged by construction (the host
    // re-reads the word after the wait and fail()s
    // mp7/sa-touch if it moved); only the word's
    // authorship flips from host to GPU. The touch is
    // its own submit under the suite's standard
    // discipline (submit + deko_wait_idle, the fence /
    // barrier path every probe dispatch uses), then
    // texel_store runs on push_params({GS_PAIR_BASE, 0,
    // 64}), P1's STORE dispatch verbatim. Crossed =>
    // a single GPU-authored word in the consumed arena
    // flips the store dirty: provenance/coherency, not
    // content. Clean => one touched word is not enough
    // (read with S-B). Scored by 64 classified [probe]
    // mp7-sa lines over the swizzled targets;
    // mismatches fail() as mp7/sa-store. Missing
    // shaders fail the phase as mp7/sa-load, never the
    // backend.
    {
        auto *mp7_scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        if (!g_split3_shaders_ok || !g_mp7_ok) {
            fail("mp7/sa-load", 0, 0, 1);
        } else {
            const DkShader saved_snapshot = g_pipelines[kSnapshot];
            for (std::uint32_t i = 0; i < 512; ++i) mp7_scratch[GS_PAIR_BASE + i] = 0x51515151u;
            for (std::uint32_t i = 0; i < 128; ++i) cache[128 + i] = 0xE5000000u + i;
            seed_block(0, 0);
            for (std::uint32_t j = 0; j < 64; ++j) {
                std::uint32_t *desc = mp7_scratch + GS_PAIR_BASE + j * 8u;
                desc[0] = (j & 7u) | ((j >> 3u) << 16u);
                desc[1] = 128u + j;
                desc[2] = 0x01200000u;  // src_bit 0, bpp 32, kind 1 (cache)
                desc[3] = 0x00010000u;  // bp 0, bw 1, psm 0
                desc[4] = word32(j & 7u, j >> 3u);
                desc[5] = 0u;
                desc[6] = 0xFFFFFFFFu;
                desc[7] = 0xE5000000u + j;
            }
            const std::uint32_t mp7_cur = mp7_scratch[GS_PAIR_BASE + 7u];
            g_pipelines[kSnapshot] = g_mp7_touch_shader;
            dispatch_linear(kSnapshot, 64, push_params({GS_PAIR_BASE, 7u, mp7_cur}));
            submit(nullptr);
            deko_wait_idle();
            if (mp7_scratch[GS_PAIR_BASE + 7u] != mp7_cur) fail("mp7/sa-touch", 7, mp7_scratch[GS_PAIR_BASE + 7u], mp7_cur);
            g_pipelines[kSnapshot] = g_texel_store_shader;
            dispatch_linear(kSnapshot, 64, push_params({GS_PAIR_BASE, 0, 64}));
            submit(nullptr);
            deko_wait_idle();
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t w = word32(i & 7u, i >> 3u), want = 0xE5000000u + i;
                const std::uint32_t got = vram[w];
                if (got == want) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp7-sa word %u: got %#x want %#x OK\n", i, got, want);
                } else if (got >= 0xE5000000u && got - 0xE5000000u < 64u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp7-sa word %u: got %#x want %#x CROSSED from lane %u\n", i, got, want, got - 0xE5000000u);
                } else if (got == 0xDEAD0000u + i) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp7-sa word %u: got %#x want %#x STALE\n", i, got, want);
                } else if (got == 0u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp7-sa word %u: got %#x want %#x ZERO\n", i, got, want);
                } else {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp7-sa word %u: got %#x want %#x OTHER\n", i, got, want);
                }
                if (got != want) fail("mp7/sa-store", i, got, want);
            }
            g_pipelines[kSnapshot] = saved_snapshot;
        }
    }

    // Round 24 S-B: provenance, full copy
    // (D2-ROUND24-PLAN.md section 3). R-A verbatim --
    // the host writes P1's end-state at GS_PAIR_BASE --
    // then mp7_copy copies the arena word-for-word to
    // a second arena at GS_PAIR_BASE + 4096 (poisoned
    // with 0x51515151 first, so a partial copy shows),
    // the host verifies all 512 copied words against
    // the source (fail()s mp7/sb-copy), and
    // texel_store runs on the COPY with
    // push_params({GS_PAIR_BASE + 4096, 0, 64}). STORE
    // consumes bytes that are GPU-authored copies of
    // host-authored bytes, host-verified identical to
    // the source R-A ran clean on. Crossed => GPU
    // authorship of the consumed bytes is sufficient,
    // at an arena base no lineage phase has used: the
    // provenance/coherency branch. Clean => authorship
    // by copy is not enough either; with S-A the
    // trigger narrows to the lineage's own write
    // pattern. Scored by 64 classified [probe] mp7-sb
    // lines over the swizzled targets; mismatches
    // fail() as mp7/sb-store. Missing shaders fail the
    // phase as mp7/sb-load, never the backend.
    {
        auto *mp7_scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        constexpr std::uint32_t kMp7Arena2 = GS_PAIR_BASE + 4096u;
        if (!g_split3_shaders_ok || !g_mp7_ok) {
            fail("mp7/sb-load", 0, 0, 1);
        } else {
            const DkShader saved_snapshot = g_pipelines[kSnapshot];
            for (std::uint32_t i = 0; i < 512; ++i) mp7_scratch[GS_PAIR_BASE + i] = 0x51515151u;
            for (std::uint32_t i = 0; i < 512; ++i) mp7_scratch[kMp7Arena2 + i] = 0x51515151u;
            for (std::uint32_t i = 0; i < 128; ++i) cache[128 + i] = 0xE5000000u + i;
            seed_block(0, 0);
            for (std::uint32_t j = 0; j < 64; ++j) {
                std::uint32_t *desc = mp7_scratch + GS_PAIR_BASE + j * 8u;
                desc[0] = (j & 7u) | ((j >> 3u) << 16u);
                desc[1] = 128u + j;
                desc[2] = 0x01200000u;  // src_bit 0, bpp 32, kind 1 (cache)
                desc[3] = 0x00010000u;  // bp 0, bw 1, psm 0
                desc[4] = word32(j & 7u, j >> 3u);
                desc[5] = 0u;
                desc[6] = 0xFFFFFFFFu;
                desc[7] = 0xE5000000u + j;
            }
            g_pipelines[kSnapshot] = g_mp7_copy_shader;
            dispatch_linear(kSnapshot, 64, push_params({GS_PAIR_BASE, kMp7Arena2, 64}));
            submit(nullptr);
            deko_wait_idle();
            for (std::uint32_t i = 0; i < 512; ++i) {
                const std::uint32_t got = mp7_scratch[kMp7Arena2 + i];
                const std::uint32_t want = mp7_scratch[GS_PAIR_BASE + i];
                if (got != want) fail("mp7/sb-copy", i, got, want);
            }
            g_pipelines[kSnapshot] = g_texel_store_shader;
            dispatch_linear(kSnapshot, 64, push_params({kMp7Arena2, 0, 64}));
            submit(nullptr);
            deko_wait_idle();
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t w = word32(i & 7u, i >> 3u), want = 0xE5000000u + i;
                const std::uint32_t got = vram[w];
                if (got == want) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp7-sb word %u: got %#x want %#x OK\n", i, got, want);
                } else if (got >= 0xE5000000u && got - 0xE5000000u < 64u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp7-sb word %u: got %#x want %#x CROSSED from lane %u\n", i, got, want, got - 0xE5000000u);
                } else if (got == 0xDEAD0000u + i) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp7-sb word %u: got %#x want %#x STALE\n", i, got, want);
                } else if (got == 0u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp7-sb word %u: got %#x want %#x ZERO\n", i, got, want);
                } else {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp7-sb word %u: got %#x want %#x OTHER\n", i, got, want);
                }
                if (got != want) fail("mp7/sb-store", i, got, want);
            }
            g_pipelines[kSnapshot] = saved_snapshot;
        }
    }

    // Round 28: scatter/gather isolation instruments
    // (D2-ROUND27-DESK.md sections 4-5). The r13 phases share one
    // submit, so the scatter has never run on known pairs and the
    // gather's pair output has only ever been read through fail()'s
    // first-mismatch check. mp8-sc runs upload_scatter ALONE on
    // host-written known pairs; mp8-gd runs upload_gather ALONE on
    // the r13 cache plant and dumps all 256 pair words. Both run
    // BEFORE the r13 block, while the queue is alive: mp8-gd's
    // submit is expected to fault the queue exactly as the
    // r13-cache submit does, after which the r13 block's first
    // submit dies the way gather-data's used to -- the dump is
    // printed before that, and the r13 verdicts are already on
    // record from rounds 14-26.
    {
        auto *mp8_scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        if (!g_split_shaders_ok) {
            fail("mp8/sc-load", 0, 0, 1);
            fail("mp8/gd-load", 0, 0, 1);
        } else {
            const DkShader saved_snapshot = g_pipelines[kSnapshot];

            // mp8-sc: host-written known pairs, scatter alone.
            seed_block(0, 0);
            for (std::uint32_t i = 0; i < 64; ++i) {
                std::uint32_t *pair = mp8_scratch + GS_PAIR_BASE + i * 4u;
                pair[0] = word32(i & 7u, i >> 3u);
                pair[1] = 0u;
                pair[2] = 0xFFFFFFFFu;
                pair[3] = 0xE5000000u + i;
            }
            g_pipelines[kSnapshot] = g_upload_scatter_shader;
            dispatch_linear(kSnapshot, 64, push_params({GS_PAIR_BASE, 0, 64}));
            submit(nullptr);
            deko_wait_idle();
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t w = word32(i & 7u, i >> 3u), want = 0xE5000000u + i;
                const std::uint32_t got = vram[w];
                if (got == want) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp8-sc word %u: got %#x want %#x OK\n", i, got, want);
                } else if (got >= 0xE5000000u && got - 0xE5000000u < 64u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp8-sc word %u: got %#x want %#x CROSSED from lane %u\n", i, got, want, got - 0xE5000000u);
                } else if (got == 0xDEAD0000u + i) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp8-sc word %u: got %#x want %#x STALE\n", i, got, want);
                } else if (got == 0u) {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp8-sc word %u: got %#x want %#x ZERO\n", i, got, want);
                } else {
                    std::fprintf(stderr, "[gpu-deko] [probe] mp8-sc word %u: got %#x want %#x OTHER\n", i, got, want);
                }
                if (got != want) fail("mp8/sc-store", i, got, want);
            }

            // mp8-gd: gather alone on the r13 cache plant, then the
            // full 256-word pairs dump (8 words per line, bare hex,
            // the mp7-dump form), scored against the truth pairs.
            for (std::uint32_t i = 0; i < 128; ++i) cache[128 + i] = 0xE5000000u + i;
            for (std::uint32_t i = 0; i < 256; ++i) mp8_scratch[GS_PAIR_BASE + i] = 0x51515151u;
            {
                std::uint32_t mrec[12] = {};
                mrec[1] = 1;
                mrec[5] = 8;
                mrec[7] = 64;
                mrec[8] = 128;
                mrec[10] = 32u | 0x80000000u;
                const std::uint32_t mrec_at = arena_append(mrec, sizeof mrec);
                g_pipelines[kSnapshot] = g_upload_gather_shader;
                dispatch_linear(kSnapshot, 64, push_params({mrec_at, 1, 64}));
                submit(nullptr);
                deko_wait_idle();
            }
            for (std::uint32_t base = 0; base < 256; base += 8) {
                std::fprintf(stderr, "[gpu-deko] [probe] mp8-gd %03u:", base);
                for (std::uint32_t j = 0; j < 8; ++j)
                    std::fprintf(stderr, " %08x", mp8_scratch[GS_PAIR_BASE + base + j]);
                std::fprintf(stderr, "\n");
            }
            for (std::uint32_t i = 0; i < 64; ++i) {
                const std::uint32_t want[4] = {word32(i & 7u, i >> 3u), 0u, 0xFFFFFFFFu, 0xE5000000u + i};
                for (std::uint32_t j = 0; j < 4; ++j) {
                    const std::uint32_t got = mp8_scratch[GS_PAIR_BASE + i * 4u + j];
                    if (got != want[j]) fail("mp8/gd-pairs", i * 4u + j, got, want[j]);
                }
            }

            g_pipelines[kSnapshot] = saved_snapshot;
        }
    }

    // Round 14: the two-dispatch gather/scatter phases
    // (D2-ROUND13-DIAGNOSIS.md §4.3). Each phase runs the split form
    // of a standing failing shape through the snapshot pipeline
    // slot, exactly like the echo family. Round 29
    // (D2-ROUND29-BUILD.md): the two dispatches go in SEPARATE
    // submits, the mp8 form. A Command carries only the pipeline
    // enum and deko_submit_commands resolves the shader from
    // g_pipelines[slot] at ENCODE time, so the old combined
    // submit encoded BOTH commands as whichever shader the slot
    // held last (the scatter): the gather never ran in any boot
    // (the pairs stayed poison), and the first dispatch ran the
    // scatter on the gather's params (pair base = the record
    // offset, 0), faulting on stale low-scratch words read as
    // pairs. The checker reads the pairs back from the appended
    // pair arena directly,
    // so the gather verdict (the pairs) and the scatter verdict
    // (the vram block) are independent measurements of the two
    // halves. The pair arena is poisoned before each phase: a
    // gather that writes nothing must read as wrong, never as
    // stale-correct. If the split shaders are missing, the phases
    // fail as r13/split-load and init falls back.
    {
        auto *r13_scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
        if (!g_split_shaders_ok) {
            fail("r13/split-load", 0, 0, 1);
        } else {
            const DkShader saved_snapshot = g_pipelines[kSnapshot];
            const auto poison_pairs = [&] {
                for (std::uint32_t i = 0; i < 256; ++i) r13_scratch[GS_PAIR_BASE + i] = 0x51515151u;
            };
            const auto check_pairs = [&](const char *phase, std::uint32_t bx, std::uint32_t by, std::uint32_t value_base) {
                for (std::uint32_t i = 0; i < 64; ++i) {
                    const std::uint32_t want[4] = {word32(bx + (i & 7u), by + (i >> 3u)), 0u, 0xFFFFFFFFu, value_base + i};
                    for (std::uint32_t j = 0; j < 4; ++j) {
                        const std::uint32_t got = r13_scratch[GS_PAIR_BASE + i * 4u + j];
                        if (got != want[j]) fail(phase, i * 4u + j, got, want[j]);
                    }
                }
            };
            const auto check_vram = [&](const char *phase, std::uint32_t bx, std::uint32_t by, std::uint32_t value_base) {
                for (std::uint32_t i = 0; i < 64; ++i) {
                    const std::uint32_t w = word32(bx + (i & 7u), by + (i >> 3u)), want = value_base + i;
                    if (vram[w] != want) fail(phase, i, vram[w], want);
                }
            };
            const auto run_scatter = [&] {
                g_pipelines[kSnapshot] = g_upload_scatter_shader;
                dispatch_linear(kSnapshot, 64, push_params({GS_PAIR_BASE, 0, 64}));
            };

            // The cache64 shape through the split (cache source).
            for (std::uint32_t i = 0; i < 128; ++i) cache[128 + i] = 0xE5000000u + i;
            seed_block(0, 0);
            poison_pairs();
            {
                std::uint32_t mrec[12] = {};
                mrec[1] = 1;
                mrec[5] = 8;
                mrec[7] = 64;
                mrec[8] = 128;
                mrec[10] = 32u | 0x80000000u;
                const std::uint32_t mrec_at = arena_append(mrec, sizeof mrec);
                g_pipelines[kSnapshot] = g_upload_gather_shader;
                dispatch_linear(kSnapshot, 64, push_params({mrec_at, 1, 64}));
                submit(nullptr);
                deko_wait_idle();
                run_scatter();
                submit(nullptr);
                deko_wait_idle();
            }
            check_pairs("r13/gather-cache", 0, 0, 0xE5000000u);
            check_vram("r13/scatter-cache", 0, 0, 0xE5000000u);

            // The data64 shape through the split (arena source).
            {
                std::uint32_t payload13[128];
                for (std::uint32_t i = 0; i < 128; ++i) payload13[i] = 0xDA000000u + i;
                const std::uint32_t payload13_at = arena_append(payload13, sizeof payload13);
                std::uint32_t mrec[12] = {};
                mrec[1] = 1;
                mrec[3] = 32;
                mrec[5] = 8;
                mrec[7] = 64;
                mrec[8] = payload13_at;
                mrec[10] = 32u;
                const std::uint32_t mrec_at = arena_append(mrec, sizeof mrec);
                seed_block(32, 0);
                poison_pairs();
                g_pipelines[kSnapshot] = g_upload_gather_shader;
                dispatch_linear(kSnapshot, 64, push_params({mrec_at, 1, 64}));
                submit(nullptr);
                deko_wait_idle();
                run_scatter();
                submit(nullptr);
                deko_wait_idle();
            }
            check_pairs("r13/gather-data", 32, 0, 0xDA000000u);
            check_vram("r13/scatter-data", 32, 0, 0xDA000000u);

            // The r7 copywrite shape through the split: values
            // planted in scratch, the record the production
            // local_copy call site builds.
            for (std::uint32_t i = 0; i < 64; ++i) r13_scratch[i] = 0xC7000000u + i;
            seed_block(0, 0);
            poison_pairs();
            {
                g_pipelines[kSnapshot] = g_copywrite_gather_shader;
                dispatch_linear(kSnapshot, 64, push_params({0, 1, 0, 0, 0, 8, 8, 0}));
                submit(nullptr);
                deko_wait_idle();
                run_scatter();
                submit(nullptr);
                deko_wait_idle();
            }
            check_pairs("r13/gather-copywrite", 0, 0, 0xC7000000u);
            check_vram("r13/scatter-copywrite", 0, 0, 0xC7000000u);

            g_pipelines[kSnapshot] = saved_snapshot;
        }
    }

    if (ok)
        std::fprintf(stderr, "[gpu-deko] bind probes OK: decode, load_clut and upload verified the data, tables, clut, cache and decoded binds through the production kernels\n");
    return ok;
}

// Prove the seam end to end before the first frame: seed a pattern in
// graphics memory through the CPU pointer, run the painter's own snapshot
// command through the production command queue, and check the copy landed
// in scratch. A failure here fails init, and init failing is the software
// renderer, never a broken boot.
bool deko_self_test() {
    constexpr std::uint32_t words = 64;
    auto *vram = reinterpret_cast<std::uint32_t *>(g_vram->cpu);
    auto *scratch = reinterpret_cast<std::uint32_t *>(g_scratch->cpu);
    for (std::uint32_t i = 0; i < words; ++i) {
        vram[i] = 0xC7A00000u + i;
        scratch[i] = 0;
    }
    const std::uint32_t param = push_params({0, words});
    dispatch_linear(kSnapshot, words, param);
    submit(nullptr);
    deko_wait_idle();
    for (std::uint32_t i = 0; i < words; ++i) {
        if (scratch[i] != 0xC7A00000u + i) {
            std::fprintf(stderr, "[gpu-deko] self-test FAILED: scratch[%u] is %#x, expected %#x; using the software renderer\n", i, scratch[i],
                         0xC7A00000u + i);
            return false;
        }
    }
    // Phase 2 (D2 round 2): per-dispatch params record index delivery. The
    // test above cannot distinguish "the dispatch UBO delivered index 0"
    // from "the index read as 0 anyway" -- and the first multi-command
    // submit of both D2 gate boots faulted because every dispatch ran on
    // record 0 while this test passed. Three disjoint vram regions hold
    // patterns A (words 0..191), B (256..383) and C (512..575), each word
    // holding its pattern base plus its offset in the region. Snapshot
    // commands at record indices 0, 1, 2 copy A over 192 words, B over
    // 128 and C over 64, all onto the same sentinel-filled scratch range;
    // the barriers between commands order them, so the composite
    // [0,64)=C, [64,128)=B, [128,192)=A results only if each dispatch
    // read its own record. An index stuck at 0, stuck at 1, or shifted
    // by one all produce a different composite. A second submit
    // (commands at indices 0 and 2, a filler record at 1) pins the
    // sparse case the same way: [0,64)=C, [64,128)=A, rest sentinel.
    constexpr std::uint32_t pat[3] = {0xA1000000u, 0xB2000000u, 0xC3000000u};
    constexpr std::uint32_t sentinel = 0xFF5A0000u;
    for (std::uint32_t i = 0; i < 3 * words; ++i) vram[i] = pat[0] + i;
    for (std::uint32_t i = 0; i < 2 * words; ++i) vram[256 + i] = pat[1] + i;
    for (std::uint32_t i = 0; i < words; ++i) vram[512 + i] = pat[2] + i;
    const auto check = [&](const char *which, const std::uint32_t expect[3]) {
        for (std::uint32_t i = 0; i < 3 * words; ++i) {
            const std::uint32_t want = expect[i / words] == sentinel ? sentinel : expect[i / words] + i;
            if (scratch[i] != want) {
                std::fprintf(stderr,
                             "[gpu-deko] self-test FAILED (%s): scratch[%u] is %#x, expected %#x -- per-dispatch params record index "
                             "delivery is broken; using the software renderer\n",
                             which, i, scratch[i], want);
                return false;
            }
        }
        return true;
    };
    for (std::uint32_t i = 0; i < 3 * words; ++i) scratch[i] = sentinel;
    dispatch_linear(kSnapshot, 3 * words, push_params({0, 3 * words}));
    dispatch_linear(kSnapshot, 2 * words, push_params({256, 2 * words}));
    dispatch_linear(kSnapshot, words, push_params({512, words}));
    submit(nullptr);
    deko_wait_idle();
    {
        const std::uint32_t expect[3] = {pat[2], pat[1], pat[0]};
        if (!check("indices 0,1,2", expect)) return false;
    }
    for (std::uint32_t i = 0; i < 3 * words; ++i) scratch[i] = sentinel;
    dispatch_linear(kSnapshot, 2 * words, push_params({0, 2 * words}));
    push_params({0, 0});  // filler record at index 1, never dispatched
    dispatch_linear(kSnapshot, words, push_params({512, words}));
    submit(nullptr);
    deko_wait_idle();
    {
        const std::uint32_t expect[3] = {pat[2], pat[0], sentinel};
        if (!check("indices 0,2", expect)) return false;
    }
    if (!deko_bind_probes()) return false;
    std::fprintf(stderr,
                 "[gpu-deko] self-test OK: snapshot copied %u words vram -> scratch through the command queue; record indices 0, 1 "
                 "and 2 verified\n",
                 words);
    return true;
}
#endif  // PS2_DEKO

bool wt::post_totals(std::uint64_t &ns, std::uint64_t &jobs) {
    if (!post::g_state) return false;
    ns = post::g_state->ns;
    jobs = post::g_state->jobs;
    return true;
}

#ifdef PS2_DEKO
DkBuf *make_buffer(std::uint64_t size, WGPUBufferUsage) { return deko_new_buffer(size); }

#else
WGPUBuffer make_buffer(std::uint64_t size, WGPUBufferUsage usage) {
    WGPUBufferDescriptor d = WGPU_BUFFER_DESCRIPTOR_INIT;
    d.size = size;
    d.usage = usage;
    return wgpuDeviceCreateBuffer(g_device, &d);
}
#endif

#ifndef PS2_DEKO
WGPUBindGroup make_group(WGPUBuffer params, WGPUBuffer data, WGPUBindGroupLayout layout = nullptr) {
    WGPUBindGroupEntry e[9] = {};
    WGPUBuffer buffers[9] = {g_vram, g_tables, params, data, g_clut, g_scratch, g_cache, g_decoded, data};  // the last only in the second layout: `fours`
    for (int i = 0; i < 9; ++i) {
        e[i] = WGPU_BIND_GROUP_ENTRY_INIT;
        e[i].binding = static_cast<std::uint32_t>(i);
        e[i].buffer = buffers[i];
        e[i].size = i == 2 ? kParamStride : WGPU_WHOLE_SIZE;
    }
    WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    d.layout = layout ? layout : g_layout;
    d.entryCount = layout ? 9 : 8;
    d.entries = e;
    return wgpuDeviceCreateBindGroup(g_device, &d);
}

void rebuild_group() {
    if (g_group) wgpuBindGroupRelease(g_group);
    g_group = make_group(g_params, g_data);
    if (g_two_group) wgpuBindGroupRelease(g_two_group);
    g_two_group = g_two_layout ? make_group(g_params, g_data, g_two_layout) : nullptr;
}

#endif  // !PS2_DEKO
// The data buffer holds the arena and then the frame's shape records (g_shapes): the raster commands' parameter word 1 (where their records start)
// gets the arena's size added. Called once per submit, after the tile jobs are placed (they add to the arena).
void place_shapes() {
    arena_to_four();
    const std::uint32_t base = static_cast<std::uint32_t>(g_arena.size());
    for (const std::uint32_t p : g_shape_params) g_param_records[p][1] += base;
    g_shape_params.clear();
}

// One write each: the arena, and the shape records right after it, from where draw() put them.
void upload_data() {
    wt::write(g_queue, g_data, 0, g_arena.data(), g_arena.size() * 4);
    if (g_shapes.begin) wt::write(g_queue, g_data, g_arena.size() * 4, g_shapes.words.data(), g_shapes.begin * 4);
}

#ifdef PS2_DEKO
void ensure_capacity() {
    const std::uint64_t data_bytes = std::max<std::uint64_t>((g_arena.size() + g_shapes.begin) * 4, 16);
    if (data_bytes > g_data_size) {
        // Round 36 (D2-ROUND35-DESK.md section 4): the per-slot
        // arenas grow by doubling from a 1 MiB rounding -- the
        // shared block's 4 MiB rounding would cost 32 MiB
        // across the ring, and the campaign's largest arena
        // image is ~0.79 MiB -- and the whole ring is replaced
        // at the new uniform size.
        g_data_size = std::max<std::uint64_t>(g_data_size * 2, (data_bytes + (1u << 20) - 1) & ~((1ull << 20) - 1));
        deko_replace_ring(deko::g_data_ring, g_data, g_data_size);
    }
    const std::uint64_t param_bytes = std::max<std::uint64_t>(g_param_records.size(), 1) * kParamStride;
    if (param_bytes > g_params_size) {
        g_params_size = std::max<std::uint64_t>(g_params_size * 2, std::max<std::uint64_t>(param_bytes, 64 * 1024));
        deko_replace_ring(deko::g_params_ring, g_params, g_params_size);
    }
    deko_ensure_ubo();
}

#else
void ensure_capacity() {
    bool changed = false;
    const std::uint64_t data_bytes = std::max<std::uint64_t>((g_arena.size() + g_shapes.begin) * 4, 16);
    if (data_bytes > g_data_size) {
        if (g_data) wgpuBufferRelease(g_data);
        g_data_size = std::max<std::uint64_t>(g_data_size * 2, (data_bytes + (4u << 20) - 1) & ~((4ull << 20) - 1));
        g_data = make_buffer(g_data_size, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        changed = true;
    }
    const std::uint64_t param_bytes = std::max<std::uint64_t>(g_param_records.size(), 1) * kParamStride;
    if (param_bytes > g_params_size) {
        if (g_params) wgpuBufferRelease(g_params);
        g_params_size = std::max<std::uint64_t>(g_params_size * 2, std::max<std::uint64_t>(param_bytes, 64 * 1024));
        g_params = make_buffer(g_params_size, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
        changed = true;
    }
    if (changed || !g_group) rebuild_group();
}

#endif  // PS2_DEKO
#ifdef PS2_DEKO
void bench_capture() {}

#else
void note_stage(const Command &c, std::uint64_t ns, const CommandInfo *info) {
    const auto add = [&](StageCost &s) {
        s.ns += ns;
        ++s.count;
        if (info) s.shapes += info->values[0], s.tiles += info->values[1];
    };
    add(g_stage_kind[c.pipeline]);
    if (c.pipeline != kRaster || !info) return;
    static const char *const kShape[4] = {"triangles", "sprites", "lines", "points"};
    const std::uint32_t *v = info->values, flags = v[6];  // note_raster's: the first shape and the first setup stand for the batch
    char name[160];
    std::snprintf(name, sizeof name, "%s, %s%s%s, frame %02x%s, %s", kShape[v[4] & 3u], v[7] ? "textured" : "plain", flags & 8u ? ", blended" : "",
                  flags & 512u ? flags & 32u ? ", depth test" : ", depth test and write" : "", v[5] & 0xFFu, v[3] ? ", reads a copy" : "",
                  c.mip ? "mipmap program" : is_two(c, pipeline_of(c)) ? c.once ? kTwoNames[g_two_now] : "whole program, short reads" : c.once || c.lite ? "cut-down" : "whole program");
    add(g_stage_raster[name]);
}

// ---- the steps of a submit with card work in it (hwdraw.cpp): every command and every pass of the card is a pass of its own with two timestamps
constexpr std::uint32_t kProfileSteps = 2048;
struct Step {
    std::int32_t command;  // of g_commands, or -1: the card's, `what`
    const char *what;
};
std::vector<Step> g_steps;
bool g_steps_on = false;

void profile_buffers() {
    if (g_profile_queries) return;
    WGPUQuerySetDescriptor qd = WGPU_QUERY_SET_DESCRIPTOR_INIT;
    qd.type = WGPUQueryType_Timestamp;
    qd.count = kProfileSteps * 2;
    g_profile_queries = wgpuDeviceCreateQuerySet(g_device, &qd);
    g_profile_resolve = make_buffer(kProfileSteps * 16, WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc);
    g_profile_read = make_buffer(kProfileSteps * 16, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
}

// Where the next pass writes its start and end; null when this submit is not timed (or is out of room).
const WGPUPassTimestampWrites *step_writes(std::int32_t command, const char *what) {
    static WGPUPassTimestampWrites w;
    if (!g_steps_on || g_steps.size() >= kProfileSteps) return nullptr;
    w = WGPU_PASS_TIMESTAMP_WRITES_INIT;
    w.querySet = g_profile_queries;
    w.beginningOfPassWriteIndex = static_cast<std::uint32_t>(g_steps.size()) * 2;
    w.endOfPassWriteIndex = w.beginningOfPassWriteIndex + 1;
    g_steps.push_back({command, what});
    return &w;
}

// After the submit: waits for the chip and adds the steps up.
void steps_read() {
    const std::uint32_t n = static_cast<std::uint32_t>(g_steps.size());
    bool done = false;
    WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUMapAsyncStatus, WGPUStringView, void *flag, void *) { *static_cast<bool *>(flag) = true; };
    cb.userdata1 = &done;
    wgpuBufferMapAsync(g_profile_read, WGPUMapMode_Read, 0, n * 16, cb);
    wait_until(done);
    const auto *t = static_cast<const std::uint64_t *>(wgpuBufferGetConstMappedRange(g_profile_read, 0, n * 16));
    std::size_t info = 0;
    for (std::uint32_t i = 0; t && i < n; ++i) {
        const std::uint64_t ns = t[i * 2 + 1] > t[i * 2] ? t[i * 2 + 1] - t[i * 2] : 0;
        if (g_steps[i].command < 0) {
            StageCost &c = g_stage_raster[g_steps[i].what];
            c.ns += ns, ++c.count;
            g_stage_card.ns += ns, ++g_stage_card.count;
            continue;
        }
        const std::uint32_t at = static_cast<std::uint32_t>(g_steps[i].command);
        while (info < g_command_info.size() && g_command_info[info].index < at) ++info;
        note_stage(g_commands[at], ns, info < g_command_info.size() && g_command_info[info].index == at ? &g_command_info[info] : nullptr);
    }
    wgpuBufferUnmap(g_profile_read);
    g_steps.clear();
}

// The end of a submit: whether the next one's steps are timed, and the lines once two refreshes were.
void stages_turn() {
    if (!g_stages_every || !g_timestamps) return;
    const std::uint64_t now = frame_count();
    if (!g_stages_now) {
        // Where the chip can't keep up for a second (a clash, a big effect) the steps are taken there and then: the regular turn would mostly miss it.
        static std::uint64_t look = 0, seen = 0, last = 0;
        static double seen_ms = 0;
        static int slow = 0;
        if (now >= look) {
            const double ms = g_chip_time.ms(), each = now > seen ? (ms - seen_ms) / static_cast<double>(now - seen) : 0.0;
            slow = seen && each > 17.5 ? slow + 1 : 0;
            if (slow >= 2 && now >= last + 240 && g_stages_next > now) {
                std::fprintf(stderr, "[chip] frame %llu: the chip is busy %.1f ms a refresh here, so its steps are timed now\n", static_cast<unsigned long long>(now), each);
                g_stages_next = last = now, slow = 0;
            }
            look = now + 30, seen = now, seen_ms = ms;
        }
        if (now < g_stages_next) return;
        g_stages_from = now;
        g_stages_now = true;
        return;
    }
    if (now < g_stages_from + 2) return;
    g_stages_now = false;
    g_stages_next = now + g_stages_every;
    // Divided by the pictures shown in that time and not by the refreshes: a picture can take two or three, and its work is in one of them.
    const std::uint64_t pictures = g_stage_kind[kDisplay].count + g_stage_raster["card: display"].count;
    const double n = static_cast<double>(pictures ? pictures : now - g_stages_from) * 1e6;
    std::uint64_t all = 0;
    std::string line;
    char part[256];
    if (g_stage_card.count) {
        all += g_stage_card.ns;
        std::snprintf(part, sizeof part, " the card's own %.2f (%.1f)", static_cast<double>(g_stage_card.ns) / n, static_cast<double>(g_stage_card.count) * 1e6 / n);
        line = part;
        g_stage_card = {};
    }
    std::vector<int> kinds;
    for (int k = 0; k < kPipelines; ++k)
        if (g_stage_kind[k].count) all += g_stage_kind[k].ns, kinds.push_back(k);
    std::sort(kinds.begin(), kinds.end(), [](int a, int b) { return g_stage_kind[a].ns > g_stage_kind[b].ns; });
    for (int k : kinds) {
        std::snprintf(part, sizeof part, "%s %s %.2f (%.1f)", line.empty() ? "" : ",", kEntryPoints[k], static_cast<double>(g_stage_kind[k].ns) / n, static_cast<double>(g_stage_kind[k].count) * 1e6 / n);
        line += part;
    }
    std::fprintf(stderr, "[chip] frame %llu: %.2f ms per %s, step by step, ms and how many:%s\n", static_cast<unsigned long long>(now), static_cast<double>(all) / n, pictures ? "picture" : "refresh", line.c_str());
    std::vector<std::pair<std::string, StageCost>> rows(g_stage_raster.begin(), g_stage_raster.end());
    std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return a.second.ns > b.second.ns; });
    for (std::size_t i = 0; i < rows.size() && i < 14 && rows[i].second.count; ++i) {
        const StageCost &s = rows[i].second;
        std::fprintf(stderr, "[chip]   %.2f ms, %.1f batches, %.0f shapes, %.0f tiles: %s\n", static_cast<double>(s.ns) / n, static_cast<double>(s.count) * 1e6 / n, static_cast<double>(s.shapes) * 1e6 / n,
                     static_cast<double>(s.tiles) * 1e6 / n, rows[i].first.c_str());
    }
    for (StageCost &s : g_stage_kind) s = {};
    g_stage_raster.clear();
    if (g_live) {
        static std::uint64_t shown = 0, last = 0;
        const std::uint64_t more = g_dispatches[kDisplay] - shown;
        hw::live_report(more, now - last);  // it adds the pictures that came from the card's own display step
        shown = g_dispatches[kDisplay], last = now;
    }
}

void profile_submit(bool in_file) {
    constexpr std::uint32_t kMax = kProfileSteps;
    profile_buffers();
    ensure_capacity();
    upload_data();
    wt::write(g_queue, g_params, 0, g_param_records.data(), g_param_records.size() * kParamStride);
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    const std::uint32_t n = static_cast<std::uint32_t>(std::min<std::size_t>(g_commands.size(), kMax));
    for (std::uint32_t i = 0; i < g_commands.size(); ++i) {
        const Command &c = g_commands[i];
        WGPUPassTimestampWrites writes = WGPU_PASS_TIMESTAMP_WRITES_INIT;
        writes.querySet = g_profile_queries;
        writes.beginningOfPassWriteIndex = i * 2;
        writes.endOfPassWriteIndex = i * 2 + 1;
        WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
        if (i < n) cd.timestampWrites = &writes;
        WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, &cd);
        const WGPUComputePipeline program = pipeline_of(c);
        wgpuComputePassEncoderSetPipeline(pass, program);
        const std::uint32_t offset = c.param * kParamStride;
        wgpuComputePassEncoderSetBindGroup(pass, 0, is_two(c, program) ? g_two_group : g_group, 1, &offset);
        wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
    }
    if (n) {
        wgpuCommandEncoderResolveQuerySet(enc, g_profile_queries, 0, n * 2, g_profile_resolve, 0);
        wgpuCommandEncoderCopyBufferToBuffer(enc, g_profile_resolve, 0, g_profile_read, 0, n * 16);
    }
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    if (n) {
        bool done = false;
        WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = [](WGPUMapAsyncStatus, WGPUStringView, void *flag, void *) { *static_cast<bool *>(flag) = true; };
        cb.userdata1 = &done;
        wgpuBufferMapAsync(g_profile_read, WGPUMapMode_Read, 0, n * 16, cb);
        wait_until(done);
        const auto *t = static_cast<const std::uint64_t *>(wgpuBufferGetConstMappedRange(g_profile_read, 0, n * 16));
        std::size_t info = 0;
        for (std::uint32_t i = 0; t && i < n; ++i) {
            while (info < g_command_info.size() && g_command_info[info].index < i) ++info;
            const std::uint64_t ns = t[i * 2 + 1] > t[i * 2] ? t[i * 2 + 1] - t[i * 2] : 0;
            if (g_stages_now) note_stage(g_commands[i], ns, info < g_command_info.size() && g_command_info[info].index == i ? &g_command_info[info] : nullptr);
            if (!in_file) continue;
            std::fprintf(g_profile_out, "%llu %u %s %llu %u %u", static_cast<unsigned long long>(frame_count()), i, kEntryPoints[g_commands[i].pipeline],
                         static_cast<unsigned long long>(ns), g_commands[i].x, g_commands[i].y);
            if (info < g_command_info.size() && g_command_info[info].index == i)
                for (std::uint32_t v : g_command_info[info].values) std::fprintf(g_profile_out, " %u", v);
            std::fprintf(g_profile_out, "\n");
        }
        wgpuBufferUnmap(g_profile_read);
    }
    g_commands.clear();
    g_command_info.clear();
    ++g_serial;
    g_param_records.clear();
    g_arena.clear();
    g_shapes.restart();
    g_decoded_used = 0;
    g_clut_loads = 0;
}

void bench_capture() {
    BenchSubmit &sub = g_bench.subs.emplace_back();
    sub.commands = g_commands;
    sub.params.resize(g_param_records.size() * (kParamStride / 4));
    if (!g_param_records.empty()) std::memcpy(sub.params.data(), g_param_records.data(), g_param_records.size() * kParamStride);
    sub.arena.assign(g_arena.data(), g_arena.data() + g_arena.size());
    sub.arena.insert(sub.arena.end(), g_shapes.words.data(), g_shapes.words.data() + g_shapes.begin);  // as the chip gets them (place_shapes)
    sub.info = std::move(g_bench_info);
    g_bench_info.clear();
}

// Browsers copy writes above about 1 MiB through a slower path, so large uploads go in pieces.
#endif  // PS2_DEKO
#ifdef PS2_DEKO
void submit(WGPUTextureView present_view = nullptr) {
    (void)present_view;  // v1 has no surface: present is the SDL readback path (DEKO-PLAN Decision 6)
    if (g_commands.empty() && !(g_live && hw::live_pending())) return;
    post::drain();
    finish_tiles(true);
    place_shapes();
    // Round 36 (D2-ROUND35-DESK.md section 4): take this
    // submit's command slot and wait its fence BEFORE
    // ensure_capacity() / upload_data() / the params memcpy
    // rewrite the slot's data/params blocks -- the wait
    // deko_submit_commands used to pay at its head,
    // relocated to before the rewrites, so no list still
    // executing can observe another submit's arena or
    // params state. The round-32 [wait] slot-reuse marker
    // moves with the wait (it prints g_submits + 1, the
    // serial this submit is about to take). g_data /
    // g_params are re-pointed at the slot's ring blocks;
    // every consumer below already reads them through
    // those pointers.
    const std::uint32_t slot = deko::take_slot();
    deko::g_submit_slot = slot;
    if (g_enclog_enabled)
        std::fprintf(stderr, "[gpu-deko] [wait] submit %llu slot-reuse (slot %u)\n",
                     static_cast<unsigned long long>(g_submits + 1), slot);
    dkFenceWait(&deko::g_fences[slot], -1);  // this slot's previous list has finished
    const std::uint32_t window_cmds = static_cast<std::uint32_t>(g_commands.size()) + (g_live ? hw::live_units() : 0u);
    deko::inflight_reserve(window_cmds);  // without the per-present drain: the queue must not run past the kickoff limit
    g_data = deko::g_data_ring[slot];
    g_params = deko::g_params_ring[slot];
    ensure_capacity();
    if (ps2::hitch::on()) {
        for (const Command &c : g_commands) {
            ++g_hitch_now.commands[c.pipeline];
            g_hitch_now.groups[c.pipeline] += static_cast<std::uint64_t>(c.x) * c.y;
        }
        g_hitch_now.arena_bytes += (g_arena.size() + g_shapes.begin) * 4;
        ++g_hitch_now.submits;
    }
    upload_data();
    std::memcpy(g_params->cpu, g_param_records.data(), g_param_records.size() * kParamStride);
    ++g_submits;
    ++g_total_passes;
    static const unsigned skip = [] {  // PS2_GPU_SKIP=raster,snapshot: leave these kinds of work out (the picture is wrong; only to see what they cost)
        unsigned mask = 0;
        const std::string list = os::env("PS2_GPU_SKIP");
        for (int k = 0; k < kPipelines && !list.empty(); ++k)
            if (list.find(kEntryPoints[k]) != std::string::npos) mask |= 1u << k;
        return mask;
    }();
    deko_submit_commands(skip, slot);
    deko::inflight_note(slot, window_cmds);
    if (g_live) hw::live_submitted();
    g_commands.clear();
    g_command_info.clear();
    ++g_serial;
    g_param_records.clear();
    g_arena.clear();
    g_shapes.restart();
    g_decoded_used = 0;
    g_clut_loads = 0;
}

#else
void submit(WGPUTextureView present_view = nullptr) {
    const auto write_blit = [] {  // present()'s parameters, when this submit does not hand them to the job
        if (!post::g_blit_pending) return;
        post::drain();
        wt::write(g_queue, g_blit_params, 0, post::g_blit, sizeof post::g_blit);
        post::g_blit_pending = false;
    };
    if (g_commands.empty() && !present_view
        && !(g_live && hw::live_pending())
        ) {
        write_blit();
        return;
    }
    post::drain();  // the last hand-over is submitted (and its picture presented) before anything of this one reaches the queue
    finish_tiles(true);  // the helper's lists go into the arena before it is measured, copied or uploaded
    place_shapes();
    if (g_bench.capturing) bench_capture();
    // Dawn answers a program that does not compile with one that draws nothing, and says so through on_error alone. So after any complaint the
    // second set is not used again: the first one is known to draw.
    if (g_two_group && g_errors.load(std::memory_order_relaxed) != g_two_errors && g_raster_cut_ready.load(std::memory_order_acquire) && (g_two.load() || g_two_turns)) {
        g_two_turns = false;
        g_two = 0;
        std::fprintf(stderr, "[gpu] the graphics library complained: the second set of draw programs is not used (PS2_RASTER_TWO=0)\n");
    }
    g_two_now = g_two_group ? g_two.load(std::memory_order_relaxed) : 0;
    const bool to_file = g_profile_out && !present_view && g_timestamps && frame_count() >= g_profile_from && frame_count() < g_profile_to;
    if ((to_file || g_stages_now) && !(g_live && hw::live_pending()) && !g_commands.empty()) {
        write_blit();
        profile_submit(to_file);
        g_chip_time.missed();  // the gauge takes the next submit for this one too
        if (!present_view) {
            stages_turn();
            return;
        }
    }
    ensure_capacity();
    const bool card_work = g_live && hw::live_pending();
    if (card_work) hw::live_prepare();
    if (ps2::hitch::on()) {
        for (const Command &c : g_commands) {
            ++g_hitch_now.commands[c.pipeline];
            g_hitch_now.groups[c.pipeline] += static_cast<std::uint64_t>(c.x) * c.y;
        }
        g_hitch_now.arena_bytes += (g_arena.size() + g_shapes.begin) * 4;
        ++g_hitch_now.submits;
    }
    // the submit thread takes the writes, finish, submit and present (post above); a present only with its surface texture (present())
    const bool async = post::enabled() && !g_live && !hwcache::g_on && !ps2::hitch::on() && !g_bench.configured && !hw::g_memlog
        && (!present_view || post::g_present_texture);
    post::g_presented_async = false;
    const bool post_writes = async && post::mode() == 1;
    const bool post_blit = post::g_blit_pending && post_writes && present_view;
    if (!post_blit) write_blit();  // first, as present() did before
    if (!post_writes) {
        upload_data();
        wt::write(g_queue, g_params, 0, g_param_records.data(), g_param_records.size() * kParamStride);
    }
    if (g_timestamps) {
        wt::Scope s(wt::kCopy);
        read_queries();
    }
    const std::uint32_t timed = g_timed_next % kTimed;
    g_steps_on = g_stages_now && card_work && g_timestamps;
    if (g_steps_on) profile_buffers();
    const bool measure = !g_steps_on && g_timestamps && g_timed[timed] == Timed::kFree && g_timed_next - g_timed_oldest < kTimed
#ifdef PS2_WGPU_DAWN
        && ps2::frame_timer::g_on  // Dawn turns the chip's ticks into time with a pass of its own in every submit that asks: only for the log that shows it
#endif
        ;
    if (wt::g_on) ++wt::g_submits;
    if (!measure && g_timestamps) g_chip_time.missed();
    WGPUCommandEncoder enc;
    {
        wt::Scope s(wt::kEncoder);
        enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    }
    WGPUPassTimestampWrites writes = WGPU_PASS_TIMESTAMP_WRITES_INIT;
    writes.querySet = g_queries;
    writes.beginningOfPassWriteIndex = timed * 2;
    writes.endOfPassWriteIndex = timed * 2 + 1;
    WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
    if (measure) cd.timestampWrites = &writes;
    // With the card's work in between the submit is several passes: the first notes the start, and an empty one after the last the end.
    if (measure && card_work) writes.endOfPassWriteIndex = WGPU_QUERY_SET_INDEX_UNDEFINED;
    const WGPUComputePassDescriptor plain = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
    WGPUComputePassEncoder pass;
    {
        wt::Scope s(wt::kBeginPass);
        pass = wgpuCommandEncoderBeginComputePass(enc, &cd);
    }
    WGPUComputePipeline current = nullptr;  // the program itself, not its kind: a kind can have several (pipeline_of)
    ++g_submits;
    ++g_total_passes;
    static const unsigned skip = [] {  // PS2_GPU_SKIP=raster,snapshot: leave these kinds of work out (the picture is wrong; only to see what they cost)
        unsigned mask = 0;
        const std::string list = os::env("PS2_GPU_SKIP");
        for (int k = 0; k < kPipelines && !list.empty(); ++k)
            if (list.find(kEntryPoints[k]) != std::string::npos) mask |= 1u << k;
        return mask;
    }();
    std::uint32_t command_index = 0;
    for (const Command &c : g_commands) {
        if (card_work && hw::live_before(command_index)) {  // the card's work that goes before this command (the order of the command stream)
            pass = hw::live_encode(enc, command_index, pass);  // may go on in this compute pass or end it
            if (!pass) pass = wgpuCommandEncoderBeginComputePass(enc, &plain);
            current = nullptr;
        }
        ++command_index;
        ++g_dispatches[c.pipeline];
        if (skip & (1u << c.pipeline)) continue;
        if (const WGPUPassTimestampWrites *t = g_steps_on ? step_writes(static_cast<std::int32_t>(command_index - 1), nullptr) : nullptr) {
            wgpuComputePassEncoderEnd(pass);
            wgpuComputePassEncoderRelease(pass);
            WGPUComputePassDescriptor own = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
            own.timestampWrites = t;
            pass = wgpuCommandEncoderBeginComputePass(enc, &own);
            current = nullptr;
        }
        if (WGPUComputePipeline program = pipeline_of(c); program != current) {
            wt::Scope s(wt::kSetPipeline);
            wgpuComputePassEncoderSetPipeline(pass, program);
            current = program;
        }
        const std::uint32_t offset = c.param * kParamStride;
        {
            wt::Scope s(wt::kSetGroup);
            wgpuComputePassEncoderSetBindGroup(pass, 0, is_two(c, current) ? g_two_group : g_group, 1, &offset);
        }
        wt::Scope s(wt::kDispatch);
        wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
    }
    if (card_work) pass = hw::live_encode(enc, ~0u, pass);
    if (pass) {
        wt::Scope s(wt::kEndPass);
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
    }
    if (!g_steps.empty()) {
        const std::uint32_t n = static_cast<std::uint32_t>(g_steps.size());
        wgpuCommandEncoderResolveQuerySet(enc, g_profile_queries, 0, n * 2, g_profile_resolve, 0);
        wgpuCommandEncoderCopyBufferToBuffer(enc, g_profile_resolve, 0, g_profile_read, 0, n * 16);
    }
    if (measure && card_work) {
        writes.beginningOfPassWriteIndex = WGPU_QUERY_SET_INDEX_UNDEFINED;
        writes.endOfPassWriteIndex = timed * 2 + 1;
        WGPUComputePassEncoder last = wgpuCommandEncoderBeginComputePass(enc, &cd);
        wgpuComputePassEncoderEnd(last);
        wgpuComputePassEncoderRelease(last);
    }
    if (measure) {
        wgpuCommandEncoderResolveQuerySet(enc, g_queries, timed * 2, 2, g_query_resolve, 0);
        wgpuCommandEncoderCopyBufferToBuffer(enc, g_query_resolve, 0, g_query_read[timed], 0, 16);
        g_timed[timed] = Timed::kWaiting;
        ++g_timed_next;
    }
    if (present_view) {
        wt::Scope s(wt::kRenderPass);
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = present_view;
        color.loadOp = WGPULoadOp_Clear;
        color.storeOp = WGPUStoreOp_Store;
        color.clearValue = WGPUColor{0.0, 0.0, 0.0, 1.0};
        WGPURenderPassDescriptor rd = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        rd.colorAttachmentCount = 1;
        rd.colorAttachments = &color;
        WGPURenderPassEncoder rp = wgpuCommandEncoderBeginRenderPass(enc, &rd);
        const float w = static_cast<float>(g_surface_width), h = static_cast<float>(g_surface_height);
        const PictureFit fit = fit_picture(w, h);
        wgpuRenderPassEncoderSetViewport(rp, fit.x, fit.y, fit.w, fit.h, 0.0f, 1.0f);
        wgpuRenderPassEncoderSetPipeline(rp, g_blit);
        wgpuRenderPassEncoderSetBindGroup(rp, 0, g_blit_group, 0, nullptr);
        wgpuRenderPassEncoderDraw(rp, 3, 1, 0, 0);
        if (g_overlay.on && g_overlay.group && g_surface_width && g_surface_height) {
            // the panel's own rectangle, cut to the window (a window made smaller than the panel shows its top left part)
            const std::uint32_t ox = std::min(g_overlay.x, g_surface_width - 1), oy = std::min(g_overlay.y, g_surface_height - 1);
            const std::uint32_t ow = std::min(g_overlay.width, g_surface_width - ox), oh = std::min(g_overlay.height, g_surface_height - oy);
            wgpuRenderPassEncoderSetViewport(rp, static_cast<float>(ox), static_cast<float>(oy), static_cast<float>(ow), static_cast<float>(oh), 0.0f, 1.0f);
            wgpuRenderPassEncoderSetPipeline(rp, g_overlay.pipeline);
            wgpuRenderPassEncoderSetBindGroup(rp, 0, g_overlay.group, 0, nullptr);
            wgpuRenderPassEncoderDraw(rp, 3, 1, 0, 0);
        }
        wgpuRenderPassEncoderEnd(rp);
        wgpuRenderPassEncoderRelease(rp);
    }
    if (async) {
        post::Job &j = post::slot();
        j.enc = enc;
        j.measure = measure;
        j.timed = timed;
        j.data = g_data;
        j.params = g_params;
        if (present_view) j.view = present_view, j.texture = post::g_present_texture;
        j.writes = post_writes;
        j.blit = post_blit;
        if (post_blit) std::memcpy(j.blit_words, post::g_blit, sizeof post::g_blit), post::g_blit_pending = false;
        if (post_writes) {
        if (wt::g_on) wt::g_bytes += (g_arena.size() + g_shapes.begin) * 4 + g_param_records.size() * kParamStride;
        // the frame's words go with the job and the drawing thread goes on with the job's emptied ones from last time
        std::swap(j.arena, g_arena);
        std::swap(j.records, g_param_records);
        j.shape_words = g_shapes.begin;
        if (g_shapes.begin) {
            const std::size_t open = g_shapes.size();  // the open batch's records stay here, at the front (as Shapes::restart)
            std::swap(j.shapes, g_shapes.words);
            g_shapes.words.used = 0;
            if (open) g_shapes.words.append(j.shapes.data() + j.shape_words, open);
            g_shapes.begin = 0;
        }
        }
        post::go();
        post::g_presented_async = present_view != nullptr;
    } else {
    const std::uint64_t t_finish = g_live ? hw::live_clock() : 0;  // PS2_GPU_HW_TIME=1 times wgpu's finish and submit
    WGPUCommandBuffer cmd;
    {
        wt::Scope s(wt::kFinish);
        cmd = wgpuCommandEncoderFinish(enc, nullptr);
    }
    const std::uint64_t t_submit = g_live ? hw::live_clock() : 0;
    {
        wt::Scope s(wt::kSubmit);
        wgpuQueueSubmit(g_queue, 1, &cmd);
    }
    if (g_live) hw::live_wgpu_time(card_work, t_finish, t_submit, hw::live_clock());
    {
        wt::Scope s(wt::kSubmit);  // the releases belong to the submit's cost (wgpu frees the recorded commands here)
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(enc);
    }
    if (wt::g_on) --wt::g_calls[wt::kSubmit];
    if (g_live) hw::live_submitted();
    hw::memlog_tick(g_instance, g_queue, frame_count());  // PS2_GPU_HW_MEMLOG=<n>
    if (measure) {
        wt::Scope s(wt::kCopy);
        map_query(timed);
    }
    {
        wt::Scope s(wt::kPoll);
#ifdef __EMSCRIPTEN__
        wgpuInstanceProcessEvents(g_instance);
#else
        wgpuDevicePoll(g_device, false, nullptr);
#endif
    }
    }
    if (!g_steps.empty()) steps_read();
    g_commands.clear();
    g_command_info.clear();
    ++g_serial;
    g_param_records.clear();
    g_arena.clear();
    g_shapes.restart();
    g_decoded_used = 0;
    g_clut_loads = 0;
    stages_turn();
}

bool readback_log_enabled() {
    static const bool enabled = std::getenv("PS2_READBACK_LOG") != nullptr;
    return enabled;
}

bool log_slow_readback(double ms) {
    if (ms < 10.0) return false;
    static std::uint64_t slow_reads = 0;
    ++slow_reads;
    return slow_reads <= 20 || slow_reads % 100 == 0;
}

#endif  // PS2_DEKO
#ifdef PS2_DEKO
// D4 present-path instrument (PS2_DEKO_PRESENTLOG,
// D4-PRESENT-BUILD.md): every presented picture pays a full
// GPU drain (deko_wait_idle in read_back below) and an
// uncached frame copy, both on the render thread's CPU,
// between submits -- no GPU-side instrument can see either:
// the D4 timestamps price dispatches inside submits, and the
// drain and the copy happen after the submit, outside every
// stamped pair. When the key is on, display_async / display
// arm this state around their read_back and read_back fills
// the wait and copy timings; the caller logs one line per
// presented frame and a median/p90 summary every 300 frames.
// When the key is off nothing is armed or timed and the
// present path is the production one, apart from the checks
// themselves.
bool g_presentlog_armed = false;  // a present read_back is in flight (set by display_async / display)
std::uint64_t g_presentlog_wait_us = 0, g_presentlog_copy_us = 0;  // the armed read_back's deko_wait_idle / memcpy durations
std::uint64_t g_presentlog_frames = 0;  // armed read_backs completed
std::uint64_t g_presentlog_frames_fwd() { return g_presentlog_frames; }
std::uint32_t g_presentlog_wait_samples[300] = {}, g_presentlog_copy_samples[300] = {}, g_presentlog_total_samples[300] = {};  // the last 300 frames, ring by frame count
std::uint32_t g_presentlog_period_samples[300] = {};  // present-to-present wall period (D4 guest-side period probe)
std::chrono::steady_clock::time_point g_presentlog_last{};  // the previous presentlog_frame call's instant
bool g_presentlog_have_last = false;

std::uint64_t presentlog_us(std::chrono::steady_clock::time_point from, std::chrono::steady_clock::time_point to) {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(to - from).count());
}

std::uint32_t presentlog_percentile(std::uint32_t *samples, std::uint32_t n, std::uint32_t pct) {
    std::sort(samples, samples + n);
    const std::uint64_t at = static_cast<std::uint64_t>(pct) * n / 100;
    return samples[at < n ? static_cast<std::uint32_t>(at) : n - 1];
}

// Logs one presented frame (called by display_async / display
// after their read_back) and, every 300 frames, the rolling
// summary over the last 300.
void presentlog_frame(std::uint64_t total_us, std::uint64_t bytes) {
    // D4 guest-side period probe: the wall delta since the previous
    // presented frame -- the realised frame period at the present
    // point (guest production + GPU + present serial combined).
    const auto presentlog_now = std::chrono::steady_clock::now();
    const std::uint64_t period_us = g_presentlog_have_last ? presentlog_us(g_presentlog_last, presentlog_now) : 0;
    g_presentlog_last = presentlog_now;
    g_presentlog_have_last = true;
    const std::uint32_t i = static_cast<std::uint32_t>(g_presentlog_frames % 300);
    g_presentlog_wait_samples[i] = static_cast<std::uint32_t>(g_presentlog_wait_us);
    g_presentlog_copy_samples[i] = static_cast<std::uint32_t>(g_presentlog_copy_us);
    g_presentlog_total_samples[i] = static_cast<std::uint32_t>(total_us);
    g_presentlog_period_samples[i] = static_cast<std::uint32_t>(period_us);
    ++g_presentlog_frames;
    std::fprintf(stderr, "[gpu-deko] [present] frame %llu: total %llu us, wait %llu us, copy %llu us (%llu bytes), period %llu us\n",
                 static_cast<unsigned long long>(g_presentlog_frames), static_cast<unsigned long long>(total_us),
                 static_cast<unsigned long long>(g_presentlog_wait_us), static_cast<unsigned long long>(g_presentlog_copy_us),
                 static_cast<unsigned long long>(bytes), static_cast<unsigned long long>(period_us));
    if (g_presentlog_frames % 300 == 0) {
        std::uint32_t w[300], c[300], t[300], p[300];
        std::memcpy(w, g_presentlog_wait_samples, sizeof w);
        std::memcpy(c, g_presentlog_copy_samples, sizeof c);
        std::memcpy(t, g_presentlog_total_samples, sizeof t);
        std::memcpy(p, g_presentlog_period_samples, sizeof p);
        std::fprintf(stderr, "[gpu-deko] [present] summary at frame %llu (last 300): total median %u us p90 %u us; wait median %u us p90 %u us; copy median %u us p90 %u us; period median %u us p90 %u us\n",
                     static_cast<unsigned long long>(g_presentlog_frames),
                     presentlog_percentile(t, 300, 50), presentlog_percentile(t, 300, 90),
                     presentlog_percentile(w, 300, 50), presentlog_percentile(w, 300, 90),
                     presentlog_percentile(c, 300, 50), presentlog_percentile(c, 300, 90),
                     presentlog_percentile(p, 300, 50), presentlog_percentile(p, 300, 90));
    }
}

// W4 (D4 present-path hygiene, wave 2026-11-18): large read_backs
// stage through a CPU-cached block. Every DkBuf mapping is
// CpuUncached, so the direct memcpy in read_back reads DRAM
// uncached (~0.6 GB/s; the present's 1,144,320 B frame copy cost
// 1.915 ms at r65 with the GPU idle). For transfers of 256 KiB or
// more the GPU copies source -> staging (a CpuCached block), the
// CPU cache is flushed for the range, and the memcpy runs at
// cached speed. Small transfers keep the direct path: a submit
// plus fence would swamp them. Any failure along the staged path
// falls back to the direct memcpy, so the bytes delivered are
// identical, only faster.
DkBuf *g_readback_stage = nullptr;  // CpuCached staging block (grow-only)

bool deko_stage_readback(DkBuf *source, std::uint64_t bytes, std::uint64_t offset, void *out) {
    if (!g_queue || !g_cmdbuf || bytes > 0xFFFFFFFFull) return false;
    if (!g_readback_stage || g_readback_stage->size < bytes) {
        dkQueueWaitIdle(g_queue);  // a queued list may still bind the old block (deko_replace_buffer's rule)
        auto *fresh = new DkBuf();
        fresh->mem = deko::make_mem(bytes, DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached);
        if (!fresh->mem) {
            delete fresh;
            return false;
        }
        fresh->addr = dkMemBlockGetGpuAddr(fresh->mem);
        fresh->cpu = static_cast<std::uint8_t *>(dkMemBlockGetCpuAddr(fresh->mem));
        fresh->size = bytes;
        if (g_readback_stage) {
            dkMemBlockDestroy(g_readback_stage->mem);
            delete g_readback_stage;
        }
        g_readback_stage = fresh;
    }
    // deko_wait_idle's slot pattern, recording a buffer copy
    // instead of a barrier: the copy is queued behind everything
    // already submitted, and the fence orders the CPU read.
    const std::uint32_t slot = deko::take_slot();
    dkFenceWait(&deko::g_fences[slot], -1);
    dkCmdBufClear(g_cmdbuf);
    dkCmdBufAddMemory(g_cmdbuf, deko::g_cmd_mem, slot * deko::kSlotBytes, deko::kSlotBytes - 256);
    dkCmdBufCopyBuffer(g_cmdbuf, source->addr + offset, g_readback_stage->addr, static_cast<std::uint32_t>(bytes));
    dkCmdBufSignalFence(g_cmdbuf, &deko::g_fences[slot], true);
    dkQueueSubmitCommands(g_queue, dkCmdBufFinishList(g_cmdbuf));
    dkQueueFlush(g_queue);  // push the fence's semaphore commands out before waiting on it
    dkFenceWait(&deko::g_fences[slot], -1);
    dkMemBlockFlushCpuCache(g_readback_stage->mem, 0, static_cast<std::uint32_t>(bytes));
    std::memcpy(out, g_readback_stage->cpu, bytes);
    return true;
}

void read_back(WGPUBuffer source, std::uint64_t bytes, void *out, std::uint64_t offset = 0) {
    post::drain();
    if (!source || !bytes) return;
    // Round 32: wait-site marker (D2-ROUND31-DESK.md section 5).
    if (g_enclog_enabled)
        std::fprintf(stderr, "[gpu-deko] [wait] read_back (%llu bytes)\n", static_cast<unsigned long long>(bytes));
    // PS2_DEKO_PRESENTLOG: an armed read_back (a present) times
    // the drain and the copy into the instrument state above;
    // unarmed read_backs (VRAM snapshots and guest reads) are
    // never timed, and an unarmed call reads no clock at all.
    const bool presentlog_timed = g_presentlog_armed;
    const auto presentlog_wait_from = presentlog_timed ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    deko_wait_idle();  // queue drained and GPU writes flushed to memory: the CPU pointer is the mapping
    const auto presentlog_copy_from = presentlog_timed ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    // W4: large transfers stage through the cached block (the
    // present's frame copy is the registered case); the helper
    // falls back to this direct memcpy on any failure.
    if (bytes < 256 * 1024 || !deko_stage_readback(static_cast<DkBuf *>(source), bytes, offset, out))
        std::memcpy(out, static_cast<DkBuf *>(source)->cpu + offset, bytes);
    if (presentlog_timed) {
        const auto presentlog_done = std::chrono::steady_clock::now();
        g_presentlog_wait_us = presentlog_us(presentlog_wait_from, presentlog_copy_from);
        g_presentlog_copy_us = presentlog_us(presentlog_copy_from, presentlog_done);
    }
}

#else
void read_back(WGPUBuffer source, std::uint64_t bytes, void *out, std::uint64_t offset = 0) {
    post::drain();
    const bool diagnose = readback_log_enabled();
    const auto started = diagnose ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    wgpuCommandEncoderCopyBufferToBuffer(enc, source, offset, g_readback, 0, bytes);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    bool done = false;
    WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *flag, void *) {
        if (status != WGPUMapAsyncStatus_Success) std::fprintf(stderr, "[gpu] map failed %d\n", static_cast<int>(status));
        *static_cast<bool *>(flag) = true;
    };
    const auto submitted = diagnose ? std::chrono::steady_clock::now() : started;
    cb.userdata1 = &done;
    wt::Scope s(wt::kWait);
    wgpuBufferMapAsync(g_readback, WGPUMapMode_Read, 0, bytes, cb);
    wait_until(done);
    const auto ready = diagnose ? std::chrono::steady_clock::now() : started;
    const void *mapped = wgpuBufferGetConstMappedRange(g_readback, 0, bytes);
    if (mapped) std::memcpy(out, mapped, bytes);
    wgpuBufferUnmap(g_readback);
    if (diagnose && log_slow_readback(std::chrono::duration<double, std::milli>(ready - started).count())) std::fprintf(stderr, "[readback] sync frame %llu bytes %llu: encode/submit %.3f ms, map-wait %.3f ms, copy %.3f ms\n",
        static_cast<unsigned long long>(frame_count()), static_cast<unsigned long long>(bytes),
        std::chrono::duration<double, std::milli>(submitted - started).count(),
        std::chrono::duration<double, std::milli>(ready - submitted).count(),
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ready).count());
}

#endif  // PS2_DEKO
#ifdef PS2_DEKO
void wait_gpu() { deko_wait_idle(); }

#else
void wait_gpu() {
    post::drain();
    bool done = false;
    WGPUQueueWorkDoneCallbackInfo cb = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUQueueWorkDoneStatus, WGPUStringView, void *flag, void *) { *static_cast<bool *>(flag) = true; };
    cb.userdata1 = &done;
    wgpuQueueOnSubmittedWorkDone(g_queue, cb);
    wait_until(done);
}

#endif  // PS2_DEKO
#ifdef PS2_DEKO
void bench_start() {}
void bench_run() {}

#else
void bench_start() {
    const std::uint64_t bytes = static_cast<std::uint64_t>(kMemorySize) * g_scale * g_scale;
    g_bench.vram_copy = make_buffer(bytes, WGPUBufferUsage_CopyDst | WGPUBufferUsage_CopySrc);
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    wgpuCommandEncoderCopyBufferToBuffer(enc, g_vram, 0, g_bench.vram_copy, 0, bytes);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    g_bench.capturing = true;
    if (hw::enabled()) hw::capture_begin();
    g_bench.subs.clear();
    g_bench_info.clear();
    std::fprintf(stderr, "[bench] capturing the chip work of vblank %llu (game frame %llu)\n", static_cast<unsigned long long>(g_bench.vblank),
                 static_cast<unsigned long long>(frame_count()));
}

struct BenchBuffers {
    WGPUBuffer params = nullptr, data = nullptr;
    WGPUBindGroup group = nullptr;
};

// Per submit and command: 1 for a drawing run of sprites only that spans a good part of the screen (the glow, blur and copy passes of lane glow), else 0.
std::vector<std::vector<char>> g_bench_glow;

// Encodes `reps` copies of the frame (restore memory, then every captured submit as one compute pass) minus the kinds of work in `skip`, submits them all at once and
// returns the milliseconds per copy.
double bench_time(const std::vector<BenchBuffers> &bufs, unsigned skip, unsigned reps, bool restore, int size_filter = 0) {
    const std::uint64_t bytes = static_cast<std::uint64_t>(kMemorySize) * g_scale * g_scale;
    std::vector<WGPUCommandBuffer> cmds;
    for (unsigned r = 0; r < reps; ++r) {
        WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
        if (restore) wgpuCommandEncoderCopyBufferToBuffer(enc, g_bench.vram_copy, 0, g_vram, 0, bytes);
        for (std::size_t i = 0; i < g_bench.subs.size(); ++i) {
            WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, nullptr);
            WGPUComputePipeline current = nullptr;
            for (std::size_t n = 0; n < g_bench.subs[i].commands.size(); ++n) {
                const Command &c = g_bench.subs[i].commands[n];
                if (skip & (1u << c.pipeline)) continue;
                if (size_filter && size_filter <= 2 && c.pipeline == kRaster && ((c.x * c.y <= 8u) == (size_filter == 1))) continue;  // 1: leave out the small runs (8 tiles or fewer), 2: leave out the big ones
                if (size_filter >= 3 && c.pipeline == kRaster && (g_bench_glow[i][n] != 0) == (size_filter == 3)) continue;  // 3: leave out the full-screen sprite passes (lane glow), 4: leave out all the others
                if (WGPUComputePipeline program = pipeline_of(c); program != current) {
                    wgpuComputePassEncoderSetPipeline(pass, program);
                    current = program;
                }
                const std::uint32_t offset = c.param * kParamStride;
                wgpuComputePassEncoderSetBindGroup(pass, 0, bufs[i].group, 1, &offset);
                wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
            }
            wgpuComputePassEncoderEnd(pass);
            wgpuComputePassEncoderRelease(pass);
        }
        cmds.push_back(wgpuCommandEncoderFinish(enc, nullptr));
        wgpuCommandEncoderRelease(enc);
    }
    wait_gpu();
    const auto t0 = std::chrono::steady_clock::now();
    wgpuQueueSubmit(g_queue, cmds.size(), cmds.data());
    wait_gpu();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    for (WGPUCommandBuffer c : cmds) wgpuCommandBufferRelease(c);
    return ms / reps;
}

// `count` copies of one command, alone in a pass, in one submit: milliseconds for the lot.
double bench_one(const BenchBuffers &buf, const Command &c, unsigned count) {
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, nullptr);
    wgpuComputePassEncoderSetPipeline(pass, pipeline_of(c));
    const std::uint32_t offset = c.param * kParamStride;
    for (unsigned i = 0; i < count; ++i) {
        wgpuComputePassEncoderSetBindGroup(pass, 0, buf.group, 1, &offset);
        wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
    }
    wgpuComputePassEncoderEnd(pass);
    wgpuComputePassEncoderRelease(pass);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuCommandEncoderRelease(enc);
    wait_gpu();
    const auto t0 = std::chrono::steady_clock::now();
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wait_gpu();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    wgpuCommandBufferRelease(cmd);
    return ms;
}

std::uint64_t fnv_hash(const std::vector<std::uint32_t> &words, std::size_t first, std::size_t count) {
    std::uint64_t h = 1469598103934665603ull;
    for (std::size_t i = first; i < first + count && i < words.size(); ++i) {
        h ^= words[i];
        h *= 1099511628211ull;
    }
    return h;
}

// PS2_GPU_BENCH_SHOT=<prefix> (with PS2_GPU_HW=1): writes the picture in the frame buffer after a replay to <prefix>-<tag>.ppm. PS2_GPU_BENCH_SHOT_FB=fbp,fbw,width,height picks the buffer (256,8,512,448).
void bench_shot(const char *tag) {
    const std::string prefix = os::env("PS2_GPU_BENCH_SHOT");
    if (prefix.empty()) return;
    unsigned fbp = 256, fbw = 8, w = 512, h = 448;
    if (const std::string spec = os::env("PS2_GPU_BENCH_SHOT_FB"); !spec.empty()) std::sscanf(spec.c_str(), "%u,%u,%u,%u", &fbp, &fbw, &w, &h);
    std::vector<std::uint32_t> rgba;
    std::uint32_t pw = 0, ph = 0;
    display(DisplaySource{fbp, fbw, PSMCT32, 0, 0, w, h, false}, rgba, pw, ph);
    if (std::FILE *f = os::open((prefix + "-" + tag + ".ppm").c_str(), "wb")) {
        std::fprintf(f, "P6\n%u %u\n255\n", pw, ph);
        for (std::uint32_t c : rgba) {
            const unsigned char px[3] = {static_cast<unsigned char>(c), static_cast<unsigned char>(c >> 8), static_cast<unsigned char>(c >> 16)};
            std::fwrite(px, 1, 3, f);
        }
        std::fclose(f);
    }
}

std::uint64_t bytes_of_vram() { return static_cast<std::uint64_t>(kMemorySize) * g_scale * g_scale; }

// PS2_GPU_HW_CLASS=1 (with PS2_GPU_BENCH): sorts every shape of the captured frame into the classes of hw::shape_class
// (what a render pipeline could draw, and why not), counts shapes, covered pixels and drawing runs per class, and measures what the compute path
// spends on each class: the replay is timed again with that class's shapes made invisible (their screen box is emptied, so the drawing program
// skips them at the first test; the walk through the tile lists stays). The difference to the unchanged replay is the class's chip time.
void bench_classes(const std::vector<BenchBuffers> &bufs, unsigned reps) {
    const int kinds = hw::class_count();
    struct Total {
        std::uint64_t shapes = 0, runs = 0, only = 0;
        double area = 0, ms = 0, ms_median = 0;
    };
    std::vector<Total> tot(kinds);
    std::vector<std::vector<std::vector<std::uint32_t>>> where(g_bench.subs.size(), std::vector<std::vector<std::uint32_t>>(kinds));  // [submit][class] -> word offset of each shape's record
    std::uint64_t runs = 0, hw_runs = 0, shapes = 0;
    double area_all = 0;
    for (std::size_t i = 0; i < g_bench.subs.size(); ++i) {
        const BenchSubmit &sub = g_bench.subs[i];
        std::size_t info = 0;
        for (std::size_t n = 0; n < sub.commands.size(); ++n) {
            const Command &c = sub.commands[n];
            if (c.pipeline != kRaster) continue;
            while (info < sub.info.size() && sub.info[info].index < n) ++info;
            if (info >= sub.info.size() || sub.info[info].index != n) continue;
            const BenchInfo &bi = sub.info[info];
            const std::uint32_t *param = sub.params.data() + static_cast<std::size_t>(c.param) * (kParamStride / 4);
            const std::uint32_t prim_offset = param[1], setup_offset = param[2];
            std::vector<bool> seen(kinds, false);
            int classes_in_run = 0;
            for (std::uint32_t j = 0; j < bi.prims; ++j) {
                const std::uint32_t at = prim_offset + j * kPrimWords;
                const std::uint32_t *rec = sub.arena.data() + at;
                const int k = hw::shape_class(rec, sub.arena.data() + setup_offset + rec[0] * kSetupWords);
                const double bw = static_cast<double>((rec[3] & 0xFFFFu) - (rec[2] & 0xFFFFu) + 1), bh = static_cast<double>((rec[3] >> 16) - (rec[2] >> 16) + 1);
                const double area = (rec[1] & kKindMask) == 0 ? std::fabs(0.5 / static_cast<double>(u2f(rec[10]))) : bw * bh;
                ++tot[k].shapes;
                tot[k].area += area;
                area_all += area;
                ++shapes;
                where[i][k].push_back(at);
                if (!seen[k]) {
                    seen[k] = true;
                    ++tot[k].runs;
                    ++classes_in_run;
                }
            }
            ++runs;
            bool all_hw = true;
            for (int k = 0; k < kinds; ++k) all_hw = all_hw && (!seen[k] || hw::class_is_hardware(k));
            if (all_hw) ++hw_runs;
            if (classes_in_run == 1)
                for (int k = 0; k < kinds; ++k)
                    if (seen[k]) ++tot[k].only;
        }
    }
    const auto timed = [&](double &median) {
        std::vector<double> t;
        for (int trial = 0; trial < 5; ++trial) t.push_back(bench_time(bufs, 0, reps, true));
        std::sort(t.begin(), t.end());
        median = t[t.size() / 2];
        return t.front();
    };
    const auto upload = [&](std::size_t i, const std::vector<std::uint32_t> &arena) {
        if (!arena.empty()) wgpuQueueWriteBuffer(g_queue, bufs[i].data, 0, arena.data(), arena.size() * 4);
    };
    const auto hide = [&](std::vector<std::vector<std::uint32_t>> &copies, std::size_t i, const std::vector<std::uint32_t> &offsets) {
        for (std::uint32_t at : offsets) copies[i][at + 2] = 0x7FFF7FFFu, copies[i][at + 3] = 0;  // the box test of the drawing program fails everywhere
    };
    double base_median = 0;
    bench_time(bufs, 0, 3, true);
    const double base = timed(base_median);
    std::fprintf(stderr, "[class] the unchanged frame: best %.3f ms, median %.3f ms per frame (5 trials of %u replays)\n", base, base_median, reps);
    std::vector<std::vector<std::uint32_t>> copies;
    for (const BenchSubmit &sub : g_bench.subs) copies.push_back(sub.arena);
    const auto run_without = [&](const std::vector<int> &which, double &median) {
        for (std::size_t i = 0; i < copies.size(); ++i) {
            copies[i] = g_bench.subs[i].arena;
            for (int k : which) hide(copies, i, where[i][k]);
            upload(i, copies[i]);
        }
        wait_gpu();
        const double best = timed(median);
        for (std::size_t i = 0; i < copies.size(); ++i) upload(i, g_bench.subs[i].arena);
        wait_gpu();
        return best;
    };
    {  // control: the arena uploaded again with nothing hidden must time like the unchanged frame, or the differences below are an artefact of the upload
        double median = 0;
        const double control = run_without({}, median);
        std::fprintf(stderr, "[class] control (arena uploaded again, nothing hidden): best %.3f / median %.3f ms\n", control, median);
    }
    for (int k = 0; k < kinds; ++k) {
        if (!tot[k].shapes) continue;
        double median = 0;
        const double without = run_without({k}, median);
        tot[k].ms = base - without;
        tot[k].ms_median = base_median - median;
    }
    std::vector<int> tricky, friendly;
    for (int k = 0; k < kinds; ++k)
        if (tot[k].shapes) (hw::class_is_hardware(k) ? friendly : tricky).push_back(k);
    double only_hw = 0, only_hw_median = 0, only_tricky = 0, only_tricky_median = 0;
    if (!tricky.empty()) only_hw = run_without(tricky, only_hw_median);
    if (!friendly.empty()) only_tricky = run_without(friendly, only_tricky_median);
    std::fprintf(stderr, "[class] %zu drawing runs, %llu shapes, %.0f covered pixels (before the depth test); runs with only card-friendly shapes: %llu (%.1f%%)\n", static_cast<std::size_t>(runs), static_cast<unsigned long long>(shapes), area_all, static_cast<unsigned long long>(hw_runs),
                 100.0 * static_cast<double>(hw_runs) / static_cast<double>(std::max<std::uint64_t>(1, runs)));
    for (int k = 0; k < kinds; ++k) {
        if (!tot[k].shapes) continue;
        std::fprintf(stderr, "[class] %-62s runs %4llu (only this: %4llu) shapes %6llu (%5.1f%%) pixels %10.0f (%5.1f%%) chip ms %6.3f best / %6.3f median\n", hw::class_name(k), static_cast<unsigned long long>(tot[k].runs), static_cast<unsigned long long>(tot[k].only),
                     static_cast<unsigned long long>(tot[k].shapes), 100.0 * static_cast<double>(tot[k].shapes) / static_cast<double>(std::max<std::uint64_t>(1, shapes)), tot[k].area, 100.0 * tot[k].area / std::max(1.0, area_all), tot[k].ms, tot[k].ms_median);
    }
    std::fprintf(stderr, "[class] compute path, only the card-friendly shapes (the rest hidden): best %.3f / median %.3f ms; only the other shapes: best %.3f / median %.3f ms; the frame: best %.3f / median %.3f ms\n", only_hw, only_hw_median, only_tricky, only_tricky_median, base, base_median);
}

// The card path's replay of the captured frame; `vram` is the memory after the painter's replay of the same frame.
void bench_card(const std::vector<std::uint32_t> &vram, std::vector<BenchBuffers> &bufs, unsigned reps, void (*shot)(const char *)) {
    hw::Context ctx{g_device, g_queue, g_vram, g_tables, g_clut, g_scratch, g_cache, g_layout, {}, kUpload, kLoadClut, kRaster, kDecode, kSnapshot, g_scale, g_bench.vram_copy, bytes_of_vram(), kGsShader};
    ctx.pipelines.assign(g_pipelines, g_pipelines + kPipelines);
    ctx.read_vram = [](std::vector<std::uint32_t> &out) {
        out.resize(static_cast<std::size_t>(kMemorySize / 4) * g_scale * g_scale);
        read_back(g_vram, out.size() * 4, out.data());
    };
    ctx.read_before = [](std::vector<std::uint32_t> &out) {
        out.resize(static_cast<std::size_t>(kMemorySize / 4) * g_scale * g_scale);
        read_back(g_bench.vram_copy, out.size() * 4, out.data());
    };
    ctx.painter_vram = &vram;
    std::vector<hw::Sub> subs;
    for (std::size_t i = 0; i < g_bench.subs.size(); ++i) {
        hw::Sub sub;
        for (const Command &c : g_bench.subs[i].commands) sub.commands.push_back({static_cast<std::uint32_t>(c.pipeline), c.x, c.y, c.param});
        sub.group = bufs[i].group;
        subs.push_back(std::move(sub));
    }
    hw::run(ctx, subs, reps, [] { wait_gpu(); }, shot);
}

void bench_run() {
    g_bench.capturing = false;
    g_bench.done = true;
    g_two_now = 0;  // the replays bind the first layout's groups
    if (g_bench.subs.empty()) {
        std::fprintf(stderr, "[bench] no chip work in that frame\n");
        if (hw::enabled() && hw::diff_enabled()) {  // arm for the next frame
            if (g_bench.vram_copy) wgpuBufferRelease(g_bench.vram_copy);
            g_bench.vram_copy = nullptr;
            g_bench.done = false;
            g_bench.vblank = g_vblanks + 2;
        }
        return;
    }
    wait_gpu();
    std::vector<BenchBuffers> bufs;
    std::size_t total_commands = 0;
    std::uint64_t kind_count[kPipelines] = {};
    for (const BenchSubmit &sub : g_bench.subs) {
        BenchBuffers b;
        b.params = make_buffer(std::max<std::uint64_t>(sub.params.size() * 4, kParamStride), WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
        b.data = make_buffer(std::max<std::uint64_t>(sub.arena.size() * 4, 16), WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        if (!sub.params.empty()) wgpuQueueWriteBuffer(g_queue, b.params, 0, sub.params.data(), sub.params.size() * 4);
        if (!sub.arena.empty()) wgpuQueueWriteBuffer(g_queue, b.data, 0, sub.arena.data(), sub.arena.size() * 4);
        b.group = make_group(b.params, b.data);
        bufs.push_back(b);
        total_commands += sub.commands.size();
        for (const Command &c : sub.commands) ++kind_count[c.pipeline];
    }
    wait_gpu();
    if (hw::enabled() && hw::diff_enabled()) {  // tests/hwalpha.cpp: the painter once, the card path once, then arm the bench for the next frame
        bench_time(bufs, 0, 1, true);
        std::vector<std::uint32_t> painter(static_cast<std::size_t>(kMemorySize / 4) * g_scale * g_scale);
        read_back(g_vram, painter.size() * 4, painter.data());
        bench_card(painter, bufs, 1, nullptr);
        for (BenchBuffers &b : bufs) {
            wgpuBindGroupRelease(b.group);
            wgpuBufferRelease(b.params);
            wgpuBufferRelease(b.data);
        }
        wgpuBufferRelease(g_bench.vram_copy);
        g_bench.vram_copy = nullptr;
        g_bench.done = false;
        g_bench.vblank = g_vblanks + 2;
        return;
    }
    std::fprintf(stderr, "[bench] %zu submits, %zu commands:", g_bench.subs.size(), total_commands);
    for (int k = 0; k < kPipelines; ++k) std::fprintf(stderr, " %s %llu", kEntryPoints[k], static_cast<unsigned long long>(kind_count[k]));
    std::fprintf(stderr, "\n");
    const unsigned reps = static_cast<unsigned>(g_bench.reps);
    const unsigned all = (1u << kPipelines) - 1;
    struct Variant {
        const char *name;
        unsigned skip;
        bool restore;
        int size_filter = 0;
    };
    g_bench_glow.assign(g_bench.subs.size(), {});
    for (std::size_t i = 0; i < g_bench.subs.size(); ++i) {
        g_bench_glow[i].assign(g_bench.subs[i].commands.size(), 0);
        for (const BenchInfo &b : g_bench.subs[i].info)
            if (b.index < g_bench_glow[i].size() && b.prims && b.kinds[1] == b.prims && b.tiles >= 400) g_bench_glow[i][b.index] = 1;
    }
    const Variant variants[] = {{"restore only", all, true},
                                {"everything", 0, true},
                                {"without raster", 1u << kRaster, true},
                                {"without decode", 1u << kDecode, true},
                                {"without snapshot", 1u << kSnapshot, true},
                                {"without decode and snapshot", (1u << kDecode) | (1u << kSnapshot), true},
                                {"without raster and snapshot", (1u << kRaster) | (1u << kSnapshot), true},
                                {"raster only", all & ~(1u << kRaster), true},
                                {"snapshot only", all & ~(1u << kSnapshot), true},
                                {"decode only", all & ~(1u << kDecode), true},
                                {"upload and clut only", all & ~((1u << kUpload) | (1u << kLoadClut)), true},
                                {"upload only", all & ~(1u << kUpload), true},
                                {"clut only", all & ~(1u << kLoadClut), true},
                                {"copy and display only", all & ~((1u << kCopyRead) | (1u << kCopyWrite) | (1u << kDisplay)), true},
                                {"raster, big runs only (over 8 tiles)", all & ~(1u << kRaster), true, 1},
                                {"raster, small runs only (8 tiles or fewer)", all & ~(1u << kRaster), true, 2},
                                {"everything but the sprite-only runs", 0, true, 3},
                                {"everything but the sprite-only runs, raster only", all & ~(1u << kRaster), true, 3},
                                {"raster, sprite-only runs (glow) only", all & ~(1u << kRaster), true, 4}};
    bench_time(bufs, 0, 3, true);  // warm up
    for (const Variant &v : variants) {
        double best = 1e30;
        for (int trial = 0; trial < 3; ++trial) best = std::min(best, bench_time(bufs, v.skip, reps, v.restore, v.size_filter));
        std::fprintf(stderr, "[bench] %-32s %8.3f ms per frame\n", v.name, best);
    }
    if (hw::class_enabled()) bench_classes(bufs, reps);
    // what one dispatch costs when it does next to nothing: 64 words copied by a snapshot
    {
        BenchBuffers micro;
        micro.params = make_buffer(kParamStride, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
        micro.data = make_buffer(16, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        const std::uint32_t record[kParamStride / 4] = {0, 64};
        wgpuQueueWriteBuffer(g_queue, micro.params, 0, record, sizeof record);
        micro.group = make_group(micro.params, micro.data);
        const Command tiny{kSnapshot, 1, 1, 0};
        double best = 1e30;
        for (int trial = 0; trial < 5; ++trial) best = std::min(best, bench_one(micro, tiny, 400));
        std::fprintf(stderr, "[bench] tiny dispatch: %.2f us each (400 in a row)\n", best * 1000.0 / 400.0);
        const double one = bench_one(micro, tiny, 1);
        std::fprintf(stderr, "[bench] submit and wait for one tiny dispatch: %.0f us\n", one * 1000.0);
        // per drawing run: the same run 8 times in a row, minus the same number of tiny dispatches
        const unsigned count = 8;
        double base = 1e30;
        for (int trial = 0; trial < 5; ++trial) base = std::min(base, bench_one(micro, tiny, count));
        if (os::env("PS2_GPU_BENCH_DETAIL") != "0")
            for (std::size_t i = 0; i < g_bench.subs.size(); ++i) {
                std::size_t info = 0;
                for (std::size_t n = 0; n < g_bench.subs[i].commands.size(); ++n) {
                    const Command &c = g_bench.subs[i].commands[n];
                    if (c.pipeline != kRaster && c.pipeline != kSnapshot) continue;
                    double t = 1e30;
                    for (int trial = 0; trial < 3; ++trial) t = std::min(t, bench_one(bufs[i], c, count));
                    const double us = std::max(0.0, t - base) * 1000.0 / count;
                    if (c.pipeline == kSnapshot) {
                        std::fprintf(stderr, "[bench-run] %zu.%zu snapshot groups %u us %.1f\n", i, n, c.x * c.y, us);
                        continue;
                    }
                    while (info < g_bench.subs[i].info.size() && g_bench.subs[i].info[info].index < n) ++info;
                    if (info >= g_bench.subs[i].info.size() || g_bench.subs[i].info[info].index != n) continue;
                    const BenchInfo &b = g_bench.subs[i].info[info];
                    std::fprintf(stderr,
                                 "[bench-run] %zu.%zu raster us %.1f tiles %u prims %u entries %u snapshot %u tri %u sprite %u line %u point %u tex %u blend %u ztest %u zwrite %u atest %u bilinear %u fog %u date %u fpsm %u tpsm %u setups %u area %.0f bbox %.0f\n",
                                 i, n, us, b.tiles, b.prims, b.entries, b.snapshot, b.kinds[0], b.kinds[1], b.kinds[2], b.kinds[3], b.textured, b.blended, b.ztest, b.zwrite,
                                 b.atest, b.bilinear, b.fog, b.date, b.fpsm, b.tpsm, b.setups, b.area, b.bbox);
                }
            }
        wgpuBindGroupRelease(micro.group);
        wgpuBufferRelease(micro.params);
        wgpuBufferRelease(micro.data);
    }
    // the memory after one more copy of the frame: a fingerprint to compare builds (and the whole memory in a file if asked for)
    bench_time(bufs, 0, 1, true);
    if (hw::enabled()) bench_shot("compute");
    std::vector<std::uint32_t> vram(static_cast<std::size_t>(kMemorySize / 4) * g_scale * g_scale);
    read_back(g_vram, vram.size() * 4, vram.data());
    std::fprintf(stderr, "[bench] memory after the frame: hash %016llx\n", static_cast<unsigned long long>(fnv_hash(vram, 0, vram.size())));
    if (const std::string path = os::env("PS2_GPU_BENCH_DUMP"); !path.empty()) {
        if (std::FILE *f = os::open(path.c_str(), "wb")) {
            std::fwrite(vram.data(), 4, vram.size(), f);
            std::fclose(f);
        }
    }
    if (hw::enabled()) {
        hw::survey_print();
        bench_card(vram, bufs, reps, bench_shot);
    }
    for (BenchBuffers &b : bufs) {
        wgpuBindGroupRelease(b.group);
        wgpuBufferRelease(b.params);
        wgpuBufferRelease(b.data);
    }
}

// The highest mip level the mipmap words `mip` (make_mip) let a pixel read: 0 when only the base texture is read. With LCM = 1 the level of
// detail is K alone, so at most the level after floor(K) is reached (the *_MIPMAP_LINEAR blend); K <= 0 magnifies (level 0).
#endif  // PS2_DEKO
std::uint32_t mip_top_of(const std::uint32_t *mip) {
    if (!mip[0]) return 0;
    const std::uint32_t mxl = (mip[0] >> 1) & 7u, mmin = (mip[0] >> 5) & 7u;
    if (mxl == 0 || mmin < 2) return 0;
    if (mip[0] & 1u) {
        const float lod = static_cast<float>(static_cast<std::int32_t>(((mip[0] >> 16) & 0xFFFu) << 20) >> 20) / 16.0f;
        if (lod <= 0.0f) return 0;
        return std::min(static_cast<std::uint32_t>(std::floor(lod)) + 1u, mxl);
    }
    return mxl;
}

// The shader's picture of a memory format: base address, pages per row, swizzle table, packed layout bits, pixel mask (what fmt_of in gs.wgsl used to compute per tile pass).
void fmt_words(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t *out) {
    constexpr std::uint32_t kOff32 = 0, kOffZ32 = 2048, kOff16 = 4096, kOff16S = 8192, kOffZ16 = 12288, kOffZ16S = 16384, kOff8 = 20480, kOff4 = 28672;
    std::uint32_t pws = 6, phs = 5, table = kOff32, amask = 0, nbit = 0, fixed = 0, mask = 0xFFFFFFFFu;
    switch (psm) {
    case 0x30: table = kOffZ32; break;
    case 0x31: table = kOffZ32; mask = 0xFFFFFFu; break;
    case 0x01: mask = 0xFFFFFFu; break;
    case 0x02: phs = 6; table = kOff16; amask = 2; mask = 0xFFFFu; break;
    case 0x0A: phs = 6; table = kOff16S; amask = 2; mask = 0xFFFFu; break;
    case 0x32: phs = 6; table = kOffZ16; amask = 2; mask = 0xFFFFu; break;
    case 0x3A: phs = 6; table = kOffZ16S; amask = 2; mask = 0xFFFFu; break;
    case 0x13: pws = 7; phs = 6; table = kOff8; amask = 3; mask = 0xFFu; break;
    case 0x14: pws = 7; phs = 7; table = kOff4; amask = 3; nbit = 1; mask = 0xFu; break;
    case 0x1B: fixed = 24; mask = 0xFFu; break;
    case 0x24: fixed = 24; mask = 0xFu; break;
    case 0x2C: fixed = 28; mask = 0xFu; break;
    default: break;
    }
    out[0] = bp * 256u;
    out[1] = std::max(1u, (bw * 64u) >> pws);
    out[2] = table;
    out[3] = pws | (phs << 4) | (amask << 8) | (nbit << 10) | (fixed << 11);
    out[4] = mask;
}

std::uint32_t make_setup(const State &st, std::uint64_t attr, std::uint32_t *w) {
    const Context &c = st.ctx[(attr >> 9) & 1u];
    std::uint32_t flags = 0;
    if (attr & 0x8u) flags |= 1u;
    if (attr & 0x10u) flags |= 2u;
    if (attr & 0x20u) flags |= 4u;
    if (attr & 0x40u) flags |= 8u;
    if (attr & 0x100u) flags |= 16u;
    if ((c.zbuf >> 32) & 1u) flags |= 32u;
    if (c.test & 1u) flags |= 64u;
    if ((c.test >> 14) & 1u) flags |= 128u;
    if ((c.test >> 15) & 1u) flags |= 256u;
    if ((c.test >> 16) & 1u) flags |= 512u;
    if (st.pabe & 1u) flags |= 1024u;
    if (st.colclamp & 1u) flags |= 2048u;
    if (c.fba & 1u) flags |= 4096u;
    if ((c.tex0 >> 34) & 1u) flags |= 8192u;
    if ((c.tex1 >> 5) & 1u) flags |= 16384u;
    if ((st.texa >> 15) & 1u) flags |= 32768u;
    const std::uint32_t zpsm = 0x30u | (static_cast<std::uint32_t>(c.zbuf >> 24) & 0xFu);
    w[0] = flags;
    w[1] = (static_cast<std::uint32_t>(c.frame) & 0x1FFu) * 32u;
    w[2] = static_cast<std::uint32_t>(c.frame >> 16) & 0x3Fu;
    w[3] = static_cast<std::uint32_t>(c.frame >> 24) & 0x3Fu;
    w[4] = static_cast<std::uint32_t>(c.frame >> 32);
    w[5] = (static_cast<std::uint32_t>(c.zbuf) & 0x1FFu) * 32u;
    w[6] = zpsm;
    w[7] = (static_cast<std::uint32_t>(c.test >> 1) & 7u) | ((static_cast<std::uint32_t>(c.test >> 12) & 3u) << 4) |
           ((static_cast<std::uint32_t>(c.test >> 17) & 3u) << 8) | ((static_cast<std::uint32_t>(c.alpha) & 0xFFu) << 12) |
           ((static_cast<std::uint32_t>(c.tex0 >> 35) & 3u) << 20) | ((static_cast<std::uint32_t>(c.clamp) & 0xFu) << 24) |
           ((static_cast<std::uint32_t>(st.scanmsk) & 3u) << 28);
    w[8] = static_cast<std::uint32_t>(c.test >> 4) & 0xFFu;
    w[9] = static_cast<std::uint32_t>(c.alpha >> 32) & 0xFFu;
    w[10] = (static_cast<std::uint32_t>(c.scissor) & 0x7FFu) | ((static_cast<std::uint32_t>(c.scissor >> 16) & 0x7FFu) << 16);
    w[11] = (static_cast<std::uint32_t>(c.scissor >> 32) & 0x7FFu) | ((static_cast<std::uint32_t>(c.scissor >> 48) & 0x7FFu) << 16);
    w[12] = static_cast<std::uint32_t>(c.tex0) & 0x3FFFu;
    w[13] = static_cast<std::uint32_t>(c.tex0 >> 14) & 0x3Fu;
    w[14] = static_cast<std::uint32_t>(c.tex0 >> 20) & 0x3Fu;
    w[15] = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 26) & 0xFu, 10u) | (std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 30) & 0xFu, 10u) << 8);
    w[16] = static_cast<std::uint32_t>(c.tex0 >> 51) & 0xFu;
    w[17] = static_cast<std::uint32_t>(c.tex0 >> 56) & 0x1Fu;
    w[18] = (static_cast<std::uint32_t>(c.clamp >> 4) & 0x3FFu) | ((static_cast<std::uint32_t>(c.clamp >> 14) & 0x3FFu) << 16);
    w[19] = (static_cast<std::uint32_t>(c.clamp >> 24) & 0x3FFu) | ((static_cast<std::uint32_t>(c.clamp >> 34) & 0x3FFu) << 16);
    w[20] = (static_cast<std::uint32_t>(st.texa) & 0xFFu) | ((static_cast<std::uint32_t>(st.texa >> 32) & 0xFFu) << 8);
    w[21] = static_cast<std::uint32_t>(st.fogcol) & 0xFFFFFFu;
    w[22] = g_clut_slot;
    w[23] = z_max(zpsm);
    w[24] = 0xFFFFFFFFu;
    fmt_words(w[14], w[12], w[13], w + 25);
    fmt_words(w[3], w[1], w[2], w + 30);
    fmt_words(w[6], w[5], w[2], w + 35);
    return flags;
}

// The mipmap words of a setup (docs/mipmap.md), kept out of the 40 setup words: [0] is 0 when the texture
// is sampled as before (one level and the same filter for magnification and reduction), else bit 31 plus TEX1's LCM (bit 0), MXL (bits 1-3,
// at most 6), MMAG (4), MMIN (5-7), L (8-9) and K (16-27, signed 7.4); [1..6] base pointer | buffer width << 14 of levels 1 to 6 (mip_levels).
// Returns the highest level a pixel can read: 0 when only the base texture is read.
std::uint32_t make_mip(const State &st, std::uint64_t attr, std::uint32_t *m) {
    std::fill(m, m + kMipWords, 0u);
    const bool off = ps2::gs::mipmap_off();  // PS2_MIPMAP=0 or the menu's row: level 0 and MMAG's filter, as before (an A/B aid)
    if (!(attr & 0x10u) || off) return 0;
    const Context &c = st.ctx[(attr >> 9) & 1u];
    const std::uint32_t lcm = c.tex1 & 1u, mxl = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex1 >> 2) & 7u, 6u), mmag = static_cast<std::uint32_t>(c.tex1 >> 5) & 1u;
    const std::uint32_t mmin = static_cast<std::uint32_t>(c.tex1 >> 6) & 7u, l = static_cast<std::uint32_t>(c.tex1 >> 19) & 3u, kraw = static_cast<std::uint32_t>(c.tex1 >> 32) & 0xFFFu;
    const bool min_linear = mmin == 1 || mmin >= 4, levels = mxl > 0 && mmin >= 2;
    if (mmag == (min_linear ? 1u : 0u) && !levels) return 0;
    m[0] = 0x80000000u | lcm | (mxl << 1) | (mmag << 4) | (mmin << 5) | (l << 8) | (kraw << 16);
    std::uint32_t bp[7], bw[7];
    mip_levels(c, bp, bw);
    for (int n = 1; n <= 6; ++n) m[n] = bp[n] | (bw[n] << 14);
    return mip_top_of(m);
}

// The bytes the mip levels 1 to `top` of a setup span (the base texture is cache.tex, the region of setup words 12 to 14).
Range mip_range(const std::uint32_t *setup, const std::uint32_t *mip, std::uint32_t top) {
    Range r;
    const std::uint32_t tw = setup[15] & 0xFFu, th = setup[15] >> 8;
    for (std::uint32_t n = 1; n <= top; ++n) {
        const std::uint32_t lw = tw > n ? tw - n : 0u, lh = th > n ? th - n : 0u;
        const int w = std::max(1 << lw, static_cast<int>((setup[18] >> 16) >> n) + 1), h = std::max(1 << lh, static_cast<int>((setup[19] >> 16) >> n) + 1);
        const Range level = region(mip[n] & 0x3FFFu, (mip[n] >> 14) & 0x3Fu, setup[14], 0, 0, w - 1, h - 1);
        r.add(level.lo, level.hi);
    }
    return r;
}

// The smallest and largest texel position (u0, v0, u1, v1, in texels, before any wrap mode) that the corners of a shape name; false when they cannot be said.
bool texel_extent(const std::uint32_t *setup, const Vertex *v, int count, std::uint32_t prim, bool fst, float &u0, float &v0, float &u1, float &v1) {
    const int tw = 1 << (setup[15] & 0xFFu), th = 1 << (setup[15] >> 8);
    u0 = v0 = 1e30f;
    u1 = v1 = -1e30f;
    for (int i = 0; i < count; ++i) {
        float u, t;
        if (fst) {
            u = static_cast<float>(v[i].u) / 16.0f;
            t = static_cast<float>(v[i].v) / 16.0f;
        } else {
            const float q = prim == 6 ? v[count - 1].q : v[i].q;
            if (!(q > 0.0f) || !(v[0].q > 0.0f) || !(v[count - 1].q > 0.0f)) return false;
            u = v[i].s / q * static_cast<float>(tw);
            t = v[i].t / q * static_cast<float>(th);
        }
        if (!std::isfinite(u) || !std::isfinite(t)) return false;
        u0 = std::min(u0, u);
        u1 = std::max(u1, u);
        v0 = std::min(v0, t);
        v1 = std::max(v1, t);
    }
    return true;
}

bool texel_rect(const std::uint32_t *setup, const Vertex *v, int count, std::uint32_t prim, bool fst, int rect[4]) {
    const int tw = 1 << (setup[15] & 0xFFu), th = 1 << (setup[15] >> 8);
    float u0, v0, u1, v1;
    if (!texel_extent(setup, v, count, prim, fst, u0, v0, u1, v1)) return false;
    const auto axis = [](std::uint32_t mode, float lo, float hi, int size, std::uint32_t clamp, int &a, int &b) {
        a = static_cast<int>(std::floor(lo)) - 1;
        b = static_cast<int>(std::ceil(hi)) + 1;
        switch (mode) {
        case 0:
            if (a < 0 || b >= size) {
                a = 0;
                b = size - 1;
            }
            return true;
        case 1:
            a = std::clamp(a, 0, size - 1);
            b = std::clamp(b, 0, size - 1);
            return true;
        case 2: {
            const int minv = static_cast<int>(clamp & 0x3FFu), maxv = static_cast<int>(clamp >> 16);
            a = std::clamp(a, minv, std::max(minv, maxv));
            b = std::clamp(b, minv, std::max(minv, maxv));
            return true;
        }
        default: return false;
        }
    };
    int ua, ub, va, vb;
    if (!axis((setup[7] >> 24) & 3u, u0, u1, tw, setup[18], ua, ub) || !axis((setup[7] >> 26) & 3u, v0, v1, th, setup[19], va, vb)) return false;
    rect[0] = std::max(ua, 0);
    rect[1] = std::max(va, 0);
    rect[2] = std::max(ub, 0);
    rect[3] = std::max(vb, 0);
    return true;
}

bool shares_frame(const std::uint32_t *setup, const Batch &b) {
    const auto wide = [](std::uint32_t psm) { return psm == PSMCT32 || psm == PSMCT24 || psm == PSMT8H || psm == PSMT4HL || psm == PSMT4HH; };
    return setup[12] == b.fbp && setup[13] == b.fbw && (setup[14] == b.fpsm || (wide(setup[14]) && wide(b.fpsm)));
}

bool drawn_under(const Batch &b, const int rect[4]) {
    const auto hits = [&](int x0, int y0, int x1, int y1) { return rect[0] <= x1 && x0 <= rect[2] && rect[1] <= y1 && y0 <= rect[3]; };
    const std::size_t prims = b.prims.size() / kPrimWords;
    if (prims > 64) return hits(b.minx, b.miny, b.maxx, b.maxy);
    for (std::size_t i = 0; i < prims; ++i) {
        const std::uint32_t lo = b.prims.data()[i * kPrimWords + 2], hi = b.prims.data()[i * kPrimWords + 3];
        if (hits(static_cast<int>(lo & 0xFFFFu), static_cast<int>(lo >> 16), static_cast<int>(hi & 0xFFFFu), static_cast<int>(hi >> 16))) return true;
    }
    return false;
}

// PS2_EXACT_SELFTEST=1 (any program will do, no disc: docs/mgs3.md, "Checking the word sets"): runs sprite_taps and exact_clear on random sprites in 32-bit colour against a
// look at every pixel, the way the draw program samples (the float arithmetic of shade_at with and without a fused multiply-add, every sub-sample of the pixel, every tap of
// the bilinear filter, the wrap modes) and the addresses of ps2::gs::address32, which this code does not share. A sprite that the word sets let join although a pixel reads a word
// an earlier sprite of the batch wrote, or a tap outside the range sprite_taps gives, is a failure; a sprite kept out without a shared word is only counted.
void exact_selftest() {
    std::uint64_t seed = 0x9E3779B97F4A7C15ull;
    const auto rnd = [&seed](std::uint32_t n) {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        return static_cast<std::uint32_t>((seed >> 11) % n);
    };
    const std::uint32_t saved_scale = g_scale;
    int failures = 0, sprites = 0, joined = 0, kept_out = 0, false_alarms = 0;
    for (int round = 0; round < 6000; ++round) {
        g_scale = 1 + rnd(3);
        reset_batch();
        std::uint32_t setup[kSetupWords] = {};
        const std::uint32_t tw = 5 + rnd(4), th = 5 + rnd(4), wms = rnd(4), wmt = rnd(4);
        const bool bilinear = rnd(2) != 0;
        setup[0] = 2u | 16u | (bilinear ? 16384u : 0u);
        setup[1] = 32u * rnd(3);
        setup[2] = 1u << (1 + rnd(3));
        setup[3] = PSMCT32;
        setup[7] = (wms << 24) | (wmt << 26);
        setup[12] = setup[1] + 32u * rnd(4);
        setup[13] = 1u << rnd(4);
        setup[14] = PSMCT32;
        setup[15] = tw | (th << 8);
        const auto bounds = [&](std::uint32_t mode, std::uint32_t bits, std::uint32_t &lo, std::uint32_t &hi) {
            const std::uint32_t size = 1u << bits;
            if (mode == 2) {
                lo = rnd(size / 2);
                hi = lo + rnd(size / 2);
            } else {
                lo = rnd(size);
                hi = rnd(size);
            }
        };
        std::uint32_t minu, maxu, minv, maxv;
        bounds(wms, tw, minu, maxu);
        bounds(wmt, th, minv, maxv);
        setup[18] = minu | (maxu << 16);
        setup[19] = minv | (maxv << 16);
        fmt_words(setup[14], setup[12], setup[13], setup + 25);
        fmt_words(setup[3], setup[1], setup[2], setup + 30);
        Batch &b = g_batch;
        b.setups.assign(setup, setup + kSetupWords);
        std::vector<std::uint32_t> written;
        const auto wrap = [&](std::uint32_t mode, int t, int size, std::uint32_t lo, std::uint32_t hi) {
            switch (mode) {
            case 0: return t & (size - 1);
            case 1: return std::clamp(t, 0, size - 1);
            case 2: return std::clamp(t, static_cast<int>(lo), static_cast<int>(hi));
            default: return static_cast<int>((static_cast<std::uint32_t>(t) & lo) | hi);
            }
        };
        const int count = 2 + static_cast<int>(rnd(6));
        for (int n = 0; n < count; ++n) {
            const int w = 1 + static_cast<int>(rnd(12)), h = 1 + static_cast<int>(rnd(6));
            const float x0 = static_cast<float>(rnd(100)) + 0.25f * static_cast<float>(rnd(4)), y0 = static_cast<float>(rnd(50)) + 0.25f * static_cast<float>(rnd(4));
            const float ratios[] = {1.0f, 1.0f, 2.0f, 0.5f, 1.5f, 0.75f, 3.0f};
            const float rw = ratios[rnd(7)], rh = ratios[rnd(7)];
            const float u0 = static_cast<float>(rnd((1u << tw) * 16u)) + (rnd(2) ? 8.0f : 0.0f), v0 = static_cast<float>(rnd((1u << th) * 16u)) + (rnd(2) ? 8.0f : 0.0f);
            const float u1 = u0 + std::floor(static_cast<float>(w) * rw * 16.0f), v1 = v0 + std::floor(static_cast<float>(h) * rh * 16.0f);
            const int minx = static_cast<int>(std::ceil(x0)), miny = static_cast<int>(std::ceil(y0)), maxx = static_cast<int>(std::ceil(x0 + static_cast<float>(w))) - 1, maxy = static_cast<int>(std::ceil(y0 + static_cast<float>(h))) - 1;
            if (minx > maxx || miny > maxy) continue;
            std::uint32_t rec[kPrimWords] = {};
            const float geometry[4] = {x0, y0, static_cast<float>(w), static_cast<float>(h)}, uv[6] = {u0, v0, 1.0f, u1, v1, 1.0f};
            rec[1] = 1;
            std::memcpy(rec + 4, geometry, sizeof geometry);
            std::memcpy(rec + 15, uv, sizeof uv);
            // what the draw program reads: floats as in shade_at, every sub-sample position and the whole position of the pixel (the nearest read of a sprite that is not scaled)
            std::vector<int> us[2];
            int actual_lo[2] = {1 << 30, 1 << 30}, actual_hi[2] = {-(1 << 30), -(1 << 30)};
            for (int axis = 0; axis < 2; ++axis) {
                const float origin = geometry[axis], d = geometry[2 + axis], a = uv[axis], bb = uv[3 + axis];
                for (int p = axis ? miny : minx; p <= (axis ? maxy : maxx); ++p)
                    for (std::uint32_t j = 0; j <= g_scale; ++j) {
                        const float centre = g_scale > 1 ? 0.5f / static_cast<float>(g_scale) - 0.5f : 0.0f;
                        const float position = j == g_scale ? static_cast<float>(p) : static_cast<float>(p) + static_cast<float>(j) / static_cast<float>(g_scale) + centre;
                        const float t = d != 0.0f ? (position - origin) / d : 0.0f;
                        for (const bool fused : {false, true}) {
                            const float u = (fused ? std::fma(bb - a, t, a) : a + (bb - a) * t) / 16.0f;
                            const int first = static_cast<int>(std::floor(bilinear ? u - 0.5f : u));
                            for (const int tap : {first, first + (bilinear ? 1 : 0)}) {
                                us[axis].push_back(tap);
                                actual_lo[axis] = std::min(actual_lo[axis], tap);
                                actual_hi[axis] = std::max(actual_hi[axis], tap);
                            }
                        }
                    }
            }
            int lo[2], hi[2];
            if (!sprite_taps(rec, setup, minx, miny, maxx, maxy, lo, hi)) {
                ++failures;
                std::fprintf(stderr, "[exact-selftest] FAIL: sprite_taps gives nothing for a textured sprite\n");
                continue;
            }
            for (int axis = 0; axis < 2; ++axis)
                if (actual_lo[axis] < lo[axis] || actual_hi[axis] > hi[axis]) {
                    ++failures;
                    std::fprintf(stderr, "[exact-selftest] FAIL: axis %d reads %d..%d, sprite_taps says %d..%d (scale %u, bilinear %d, d %g, u %g..%g)\n", axis, actual_lo[axis], actual_hi[axis], lo[axis], hi[axis], g_scale, bilinear, geometry[2 + axis], uv[axis], uv[3 + axis]);
                }
            std::vector<std::uint32_t> reads;
            for (const int v : us[1])
                for (const int u : us[0])
                    reads.push_back(address32(setup[12], setup[13], static_cast<std::uint32_t>(wrap(wms, u, 1 << tw, minu, maxu)), static_cast<std::uint32_t>(wrap(wmt, v, 1 << th, minv, maxv))) / 4);
            bool hazard = false;
            for (const std::uint32_t word : reads) hazard = hazard || std::find(written.begin(), written.end(), word) != written.end();
            ++sprites;
            if (!b.prims.empty()) {
                Range span;
                if (exact_clear(rec, setup, minx, miny, maxx, maxy, span)) {
                    ++joined;
                    if (hazard) {
                        ++failures;
                        std::fprintf(stderr, "[exact-selftest] FAIL: a sprite joined the batch although it reads a word an earlier sprite writes (round %d)\n", round);
                    }
                } else {
                    ++kept_out;
                    if (!hazard) ++false_alarms;
                    reset_batch();
                    b.setups.assign(setup, setup + kSetupWords);
                    written.clear();
                }
            }
            rec[0] = 0;
            rec[2] = static_cast<std::uint32_t>(minx) | (static_cast<std::uint32_t>(miny) << 16);
            rec[3] = static_cast<std::uint32_t>(maxx) | (static_cast<std::uint32_t>(maxy) << 16);
            b.prims.append(rec, kPrimWords);
            exact_follow(rec, setup);
            for (int y = miny; y <= maxy; ++y)
                for (int x = minx; x <= maxx; ++x) written.push_back(address32(setup[1], setup[2], static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)) / 4);
        }
    }
    reset_batch();
    g_scale = saved_scale;
    std::fprintf(stderr, "[exact-selftest] %s: %d sprites asked about, %d joined, %d kept out (%d of them with no shared word), %d failures\n", failures ? "FAIL" : "PASS", sprites, joined, kept_out, false_alarms, failures);
}

void attrs(std::uint32_t *rec, int n, const Vertex &v, bool fst, const Vertex *color) {
    const Vertex &c = color ? *color : v;
    rec[12 + n] = c.r | (static_cast<std::uint32_t>(c.g) << 8) | (static_cast<std::uint32_t>(c.b) << 16) | (static_cast<std::uint32_t>(c.a) << 24);
    rec[15 + n * 3] = f2u(fst ? static_cast<float>(v.u) : v.s);
    rec[16 + n * 3] = f2u(fst ? static_cast<float>(v.v) : v.t);
    rec[17 + n * 3] = f2u(fst ? 1.0f : v.q);
    rec[11] |= static_cast<std::uint32_t>(v.f) << (8 * n);
}

}

Mode g_current_mode = Mode::off;

#ifdef _WIN32
extern "C" unsigned long __stdcall GetModuleFileNameW(void *module, wchar_t *name, unsigned long size);
#endif

// The full path of dxcompiler.dll when it and dxil.dll sit next to the program (scripts/fetch_dxc.sh, copied by CMake), else "".
// PS2_DX12_COMPILER=fxc leaves DXC out, =dxc says so when it cannot be used; unset: DXC when the two files are there.
#ifndef PS2_DEKO
static std::string find_dxc() {
#ifdef _WIN32
    const std::string want = [] {
        std::string v = os::env("PS2_DX12_COMPILER");
        for (char &c : v) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return v;
    }();
    if (!want.empty() && want != "fxc" && want != "dxc") std::fprintf(stderr, "[gpu] PS2_DX12_COMPILER=%s is not fxc or dxc: ignored\n", want.c_str());
    if (want == "fxc") return {};
    wchar_t buf[1024] = {};
    const unsigned long n = GetModuleFileNameW(nullptr, buf, 1024);
    if (n == 0 || n >= 1024) return {};
    const std::filesystem::path dir = std::filesystem::path(std::wstring(buf, n)).parent_path();
    std::error_code ec;
    if (std::filesystem::exists(dir / "dxcompiler.dll", ec) && std::filesystem::exists(dir / "dxil.dll", ec)) return os::utf8(dir / "dxcompiler.dll");
    if (want == "dxc") std::fprintf(stderr, "[gpu] PS2_DX12_COMPILER=dxc: dxcompiler.dll and dxil.dll are not next to the program (scripts/fetch_dxc.sh): DXC unavailable\n");
#endif
    return {};
}

#endif  // !PS2_DEKO
static const char *g_dx12_compiler = nullptr;  // "DXC" or "FXC" once Direct3D 12 is open

// One try at starting a graphics API: an instance, an adapter and a device. On failure everything made is released again and false comes
// back, so the next API can be tried. A software adapter (Direct3D's WARP) is only taken when software_ok: a real graphics chip on
// another API is better.
#ifndef PS2_DEKO
static bool open_backend([[maybe_unused]] std::uint32_t backends, const char *name, bool software_ok, [[maybe_unused]] const std::string &dxc_dll) {
#if defined(__EMSCRIPTEN__) || defined(PS2_WGPU_DAWN)
    g_instance = wgpuCreateInstance(nullptr);  // Dawn has no instance extras chain: it opens its one backend (Vulkan on Android)
#else
    WGPUInstanceExtras extras = {};
    extras.chain.sType = static_cast<WGPUSType>(WGPUSType_InstanceExtras);
    extras.backends = backends;
    // Direct3D 12 turns the WGSL into HLSL and compiles that: with Microsoft's DXC (dxcompiler.dll + dxil.dll) or, without it, with the
    // old FXC that comes with Windows. A non-empty dxc_dll is the full path of dxcompiler.dll (dxil.dll sits beside it).
    if (!dxc_dll.empty()) {
        extras.dx12ShaderCompiler = WGPUDx12Compiler_Dxc;
        extras.dxcPath = WGPUStringView{dxc_dll.data(), dxc_dll.size()};
    } else {
        extras.dx12ShaderCompiler = WGPUDx12Compiler_Fxc;
    }
    WGPUInstanceDescriptor id = WGPU_INSTANCE_DESCRIPTOR_INIT;
    id.nextInChain = &extras.chain;
    g_instance = wgpuCreateInstance(&id);
#endif
#ifdef PS2_WGPU_DAWN
    g_poll_instance = g_instance;  // whose events every wait hands over (wgpu_compat.hpp)
#endif
    if (!g_instance) {
        std::fprintf(stderr, "[gpu] %s: no instance\n", name);
        return false;
    }
    WGPUAdapter adapter = nullptr;
    const auto give_up = [&] {
        if (g_device) wgpuDeviceRelease(g_device);
        if (adapter) wgpuAdapterRelease(adapter);
#ifdef PS2_WGPU_DAWN
        g_poll_instance = nullptr;
#endif
        wgpuInstanceRelease(g_instance);
        g_device = nullptr;
        g_instance = nullptr;
        return false;
    };
    bool adapter_done = false;
    WGPURequestAdapterOptions options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
    // PS2_GPU_LOW_POWER set (and not "0"): the power-saving graphics chip (port.sh's test runs; PS2_GPU_LOW_POWER=0 asks for the fast one there)
    const char *low_power = std::getenv("PS2_GPU_LOW_POWER");
    options.powerPreference = low_power && *low_power && std::strcmp(low_power, "0") != 0 ? WGPUPowerPreference_LowPower : WGPUPowerPreference_HighPerformance;
    options.forceFallbackAdapter = std::getenv("PS2_GPU_FALLBACK") != nullptr;
    WGPURequestAdapterCallbackInfo acb = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    acb.mode = WGPUCallbackMode_AllowSpontaneous;
    acb.callback = [](WGPURequestAdapterStatus status, WGPUAdapter a, WGPUStringView, void *out, void *done) {
        if (status == WGPURequestAdapterStatus_Success) *static_cast<WGPUAdapter *>(out) = a;
        *static_cast<bool *>(done) = true;
    };
    acb.userdata1 = &adapter;
    acb.userdata2 = &adapter_done;
    wgpuInstanceRequestAdapter(g_instance, &options, acb);
    while (!adapter_done) pump();
    if (!adapter) {
        std::fprintf(stderr, "[gpu] no adapter for %s\n", name);
        return give_up();
    }
    bool selected_dx12 = false;
    g_vendor_id = 0;
    WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
    if (wgpuAdapterGetInfo(adapter, &info) == WGPUStatus_Success) {
        selected_dx12 = info.backendType == WGPUBackendType_D3D12;
        g_vendor_id = info.vendorID;
        const char *api = info.backendType == WGPUBackendType_Vulkan ? "Vulkan" : info.backendType == WGPUBackendType_D3D12 ? "Direct3D 12" : info.backendType == WGPUBackendType_Metal ? "Metal" : "other";
        const bool software = info.adapterType == WGPUAdapterType_CPU;
        if (software && !software_ok)
            std::fprintf(stderr, "[gpu] %s has only a software adapter (%.*s): looking for a real graphics chip on another API first\n", name, static_cast<int>(info.device.length), info.device.data);
        else
            std::fprintf(stderr, "[gpu] %.*s (%.*s) on %s\n", static_cast<int>(info.device.length), info.device.data, static_cast<int>(info.description.length), info.description.data, api);
        wgpuAdapterInfoFreeMembers(info);
        if (software && !software_ok) return give_up();
    }
    WGPULimits supported = WGPU_LIMITS_INIT;
    wgpuAdapterGetLimits(adapter, &supported);
    WGPULimits limits = WGPU_LIMITS_INIT;
    limits.maxStorageBufferBindingSize = supported.maxStorageBufferBindingSize;
    limits.maxBufferSize = supported.maxBufferSize;
    WGPUDeviceDescriptor dd = WGPU_DEVICE_DESCRIPTOR_INIT;
    dd.requiredLimits = &limits;
    WGPUFeatureName features[2];
    g_timestamps = wgpuAdapterHasFeature(adapter, WGPUFeatureName_TimestampQuery);
    if (g_timestamps) features[dd.requiredFeatureCount++] = WGPUFeatureName_TimestampQuery;
    if (hw::enabled() && wgpuAdapterHasFeature(adapter, WGPUFeatureName_DualSourceBlending)) features[dd.requiredFeatureCount++] = WGPUFeatureName_DualSourceBlending;  // stored alpha in one draw; asked for only when the card path is on and the adapter offers it
    dd.requiredFeatures = features;
    dd.uncapturedErrorCallbackInfo.callback = on_error;
#ifdef PS2_WGPU_DAWN
    const DawnSwitches switches = dawn_switches(os::env("PS2_GPU_TRUSTED"), os::env("PS2_GPU_VALIDATE"));
    WGPUDawnTogglesDescriptor toggles = {};
    toggles.chain.sType = WGPUSType_DawnTogglesDescriptor;
    toggles.enabledToggleCount = switches.count;
    toggles.enabledToggles = switches.on;
    // Dawn rounds the chip's times to about 0.07 ms, which is as long as many a step. Only our own log reads them, so it may have them exact.
    static const char *const kExactTimes[1] = {"timestamp_quantization"};
    toggles.disabledToggleCount = 1;
    toggles.disabledToggles = kExactTimes;
    dd.nextInChain = &toggles.chain;
    std::fprintf(stderr, "[gpu] Dawn switches:%s%s%s\n", switches.count > 0 ? " " : " none", switches.count > 0 ? switches.on[0] : "", switches.count > 1 ? (std::string(" ") + switches.on[1]).c_str() : "");
#endif
    bool device_done = false;
    WGPURequestDeviceCallbackInfo dcb = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    dcb.mode = WGPUCallbackMode_AllowSpontaneous;
    dcb.callback = [](WGPURequestDeviceStatus status, WGPUDevice d, WGPUStringView message, void *out, void *done) {
        if (status == WGPURequestDeviceStatus_Success) *static_cast<WGPUDevice *>(out) = d;
        else std::fprintf(stderr, "[gpu] device: %.*s\n", static_cast<int>(message.length), message.data);
        *static_cast<bool *>(done) = true;
    };
    dcb.userdata1 = &g_device;
    dcb.userdata2 = &device_done;
    wgpuAdapterRequestDevice(adapter, &dd, dcb);
    while (!device_done) pump();
    if (!g_device) {
        std::fprintf(stderr, "[gpu] no device on %s\n", name);
        return give_up();
    }
    g_adapter = adapter;
    // The requested backend mask may include DX12 even when wgpu selects Metal or Vulkan.
    g_dx12_compiler = selected_dx12 ? (dxc_dll.empty() ? "FXC" : "DXC") : nullptr;
    return true;
}

#endif  // !PS2_DEKO
bool init(Mode m) {
    if (m == Mode::off) return false;
#ifdef PS2_DEKO
    if (m == Mode::mirror) {
        std::fprintf(stderr, "[gpu-deko] mirror mode is not supported by the deko backend yet; using the software renderer\n");
        return false;
    }
#endif
    stat::init();
    hwcache::init();
#ifdef PS2_DEKO
    if (!deko_device_init()) return false;
#else
    struct Try {
        std::uint32_t backends;  // WGPUInstanceBackend flags (the web build has none)
        const char *name;
    };
    std::vector<Try> order;
    bool forced = false;
#ifdef __EMSCRIPTEN__
    order.push_back({0, "WebGPU"});
#elif defined(PS2_WGPU_DAWN)
    order.push_back({0, "the best API"});  // Dawn opens its one backend; PS2_GPU_BACKEND names wgpu-native backends and does not apply
#else
    // PS2_GPU_BACKEND=vulkan, dx12 or d3d12 (any letter case) picks the graphics API and nothing else is tried. Another value is said so
    // and ignored. Unset: Windows tries Direct3D 12 first and Vulkan if that cannot start (docs/speed.md: on the Intel laptop Direct3D 12
    // draws the same pictures 18 to 52 % faster than Vulkan); elsewhere wgpu picks. The log line "[gpu] ... on <API>" names the API used.
    if (std::string backend = os::env("PS2_GPU_BACKEND"); !backend.empty()) {
        for (char &c : backend) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (backend == "vulkan") order.push_back({WGPUInstanceBackend_Vulkan, "Vulkan"}), forced = true;
        else if (backend == "dx12" || backend == "d3d12") order.push_back({WGPUInstanceBackend_DX12, "Direct3D 12"}), forced = true;
        else std::fprintf(stderr, "[gpu] PS2_GPU_BACKEND=%s is not vulkan, dx12 or d3d12: ignored\n", os::env("PS2_GPU_BACKEND").c_str());
    }
    if (order.empty()) {
#ifdef _WIN32
        if (hw::enabled()) {  // PS2_GPU_HW=1: on the one Windows laptop tried the card path ran faster on Vulkan while the painter is faster on Direct3D 12; PS2_GPU_BACKEND still wins.
            order.push_back({WGPUInstanceBackend_Vulkan, "Vulkan"});
            order.push_back({WGPUInstanceBackend_DX12, "Direct3D 12"});
        } else
        {
            order.push_back({WGPUInstanceBackend_DX12, "Direct3D 12"});
            order.push_back({WGPUInstanceBackend_Vulkan, "Vulkan"});
        }
#else
        order.push_back({WGPUInstanceBackend_Primary, "the best API"});
#endif
    }
#endif
    // First round: real graphics chips only; second round (when there is more than one API to try): software adapters too.
    const Try *chosen = nullptr;
    const std::string dxc = find_dxc();
    for (int round = 0; round < 2 && !chosen; ++round) {
        for (const Try &t : order) {
#if defined(__EMSCRIPTEN__) || defined(PS2_WGPU_DAWN)
            const bool dx12 = false;  // the browser picks the graphics API; Dawn has the one backend; neither has WGPUInstanceBackend flags in play
#else
            const bool dx12 = (t.backends & WGPUInstanceBackend_DX12) != 0;
#endif
            // DXC where Direct3D 12 may run; if that cannot start with it, the same API is tried again with FXC before the next API.
            bool opened = dx12 && !dxc.empty() && open_backend(t.backends, t.name, round == 1 || order.size() == 1, dxc);
            if (!opened) {
                if (dx12 && !dxc.empty()) std::fprintf(stderr, "[gpu] Direct3D 12 could not start with DXC: trying FXC\n");
                opened = open_backend(t.backends, t.name, round == 1 || order.size() == 1, std::string());
            }
            if (opened) {
                chosen = &t;
                break;
            }
        }
        if (order.size() == 1) break;
    }
    if (!chosen) return false;
    if (forced) std::fprintf(stderr, "[gpu] graphics API: %s (asked for by PS2_GPU_BACKEND)\n", chosen->name);
    else if (chosen == &order[0] && order.size() > 1) std::fprintf(stderr, "[gpu] graphics API: %s (the default on Windows%s; PS2_GPU_BACKEND=vulkan or dx12 picks)\n", chosen->name,
                 hw::enabled() ? " with PS2_GPU_HW=1" :
                 "");
    else if (order.size() > 1) std::fprintf(stderr, "[gpu] graphics API: %s (%s could not be used, see above)\n", chosen->name, order[0].name);
    if (g_dx12_compiler) std::fprintf(stderr, "[gpu] Direct3D 12 shader compiler: %s (PS2_DX12_COMPILER=fxc|dxc picks)\n", g_dx12_compiler);
    g_queue = wgpuDeviceGetQueue(g_device);
#endif  // PS2_DEKO

    if (const std::string spec = os::env("PS2_GPU_PROFILE"); !spec.empty()) {
        char path[512] = {};
        unsigned long long a = 0, z = 0;
        if (std::sscanf(spec.c_str(), "%llu,%llu,%511s", &a, &z, path) == 3) {
            g_profile_out = os::open(path, "w");
            g_profile_from = a;
            g_profile_to = z;
        }
    }
#ifndef PS2_DEKO
    if (const std::string every = os::env("PS2_GPU_STAGES"); !every.empty()) g_stages_every = std::strtoull(every.c_str(), nullptr, 10);
#ifdef __ANDROID__
    else if (const std::string log = os::env("PS2_FRAME_TIMER"); !log.empty() && log != "0") g_stages_every = 1200;
#endif
    if (const std::string spec = os::env("PS2_GPU_BENCH"); !spec.empty()) {
        unsigned long long at = 0, reps = 20;
        if (std::sscanf(spec.c_str(), "%llu,%llu", &at, &reps) >= 1 && at > 1) {
            g_bench.configured = true;
            g_bench.vblank = at;
            g_bench.reps = std::clamp<unsigned long long>(reps, 1, 500);
        }
    }
#endif  // !PS2_DEKO
    if (const char *scale = std::getenv("PS2_SCALE")) g_scale = std::clamp<std::uint32_t>(static_cast<std::uint32_t>(std::atoi(scale)), 1u, 4u);
#if !defined(PS2_DEKO) && !defined(__EMSCRIPTEN__)
    // The two largest buffers grow with the square of the scale (scratch is 2 M words at 1x), and a phone's chip often binds no more
    // than 128 MiB at once: 4x is a little over that. A scale this chip cannot bind becomes the largest one it can, instead of a
    // painter that draws nothing. The menu shows the scale in force (gs::gpu::scale()).
    if (WGPULimits have = WGPU_LIMITS_INIT; wgpuDeviceGetLimits(g_device, &have) == WGPUStatus_Success) {
        const std::uint64_t most = std::min(have.maxStorageBufferBindingSize, have.maxBufferSize);
        const std::uint32_t asked = g_scale;
        while (g_scale_limit > 1 && ((2ull << 20) * g_scale_limit * g_scale_limit + GS_PAIR_WORDS) * 4 > most) --g_scale_limit;
        g_scale = std::min(g_scale, g_scale_limit);
        if (g_scale != asked)
            std::fprintf(stderr, "[gpu] a resolution of %ux needs larger buffers than this graphics chip binds (%llu MB): %ux it is\n", asked,
                         static_cast<unsigned long long>(most >> 20), g_scale);
    }
#endif
    std::fprintf(stderr, "[gpu] painting at %ux\n", g_scale);
    // PS2_SHARP_2D: how upscaled 2D art (text, icons, menus) is filtered, see SHARP in gs.wgsl: 0 plain bilinear, 1 sharp (the
    // default), 2 sharpest
    if (const char *sharp = std::getenv("PS2_SHARP_2D")) g_sharp_2d = std::clamp<std::uint32_t>(static_cast<std::uint32_t>(std::atoi(sharp)), 0u, 2u);
    g_copy_words = (1u << 20) * g_scale * g_scale;
    if (const int tile = std::atoi(os::env("PS2_TILE").c_str()); tile == 4 || tile == 8 || tile == 16) g_tile = tile;
    tiles::configure(static_cast<int>(g_scale), g_tile);
#ifdef PS2_DEKO
    if (g_scale != 1 || g_tile != 8) {
        std::fprintf(stderr, "[gpu-deko] the precompiled shaders bake SCALE=1 and TILE=8 (PS2_SCALE=%u, PS2_TILE=%d); using the software renderer\n", g_scale, g_tile);
        return false;
    }
#endif
    g_field_words = (1u << 19) * g_scale * g_scale;
    g_vram = make_buffer(static_cast<std::uint64_t>(kMemorySize) * g_scale * g_scale, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    std::vector<std::uint32_t> tables;
    swizzle_tables(tables);
    g_swizzle = tables;
    if (!os::env("PS2_EXACT_SELFTEST").empty()) exact_selftest();
    g_tables = make_buffer(tables.size() * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
#ifdef PS2_DEKO
    std::memcpy(g_tables->cpu, tables.data(), tables.size() * 4);
#else
    wgpuQueueWriteBuffer(g_queue, g_tables, 0, tables.data(), tables.size() * 4);
#endif
    g_clut = make_buffer(static_cast<std::uint64_t>(kClutSlots) * kClutEntries * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    g_scratch = make_buffer((static_cast<std::uint64_t>(g_copy_words) + 2ull * g_field_words + GS_PAIR_WORDS) * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc);
    g_cache = make_buffer(static_cast<std::uint64_t>(kCacheWords) * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
    g_decoded = make_buffer((static_cast<std::uint64_t>(kCachedWords) + kDecodedWords) * 4, WGPUBufferUsage_Storage);  // the kept textures, then this submit's pictures
    if (const char *decode = std::getenv("PS2_DECODE")) g_decode = std::atoi(decode) != 0;
    if (const char *cache = std::getenv("PS2_DECODE_CACHE")) g_dec_on = std::atoi(cache) != 0, g_dec_small = std::atoi(cache) != 2;  // 0 off, 2 not for small batches
    g_dec_stat = !os::env("PS2_DECODE_CACHE_STAT").empty();
    read_hw_decode_keep();
    read_upload_packed();
    read_mirror_skip();
    dec_reset();
    g_cache_copy.assign(kCacheWords, 0);
    g_readback = make_buffer(static_cast<std::uint64_t>(g_copy_words) * 4, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
#ifndef PS2_DEKO
    if (g_timestamps) {
        WGPUQuerySetDescriptor qd = WGPU_QUERY_SET_DESCRIPTOR_INIT;
        qd.type = WGPUQueryType_Timestamp;
        qd.count = kTimed * 2;
        g_queries = wgpuDeviceCreateQuerySet(g_device, &qd);
        g_query_resolve = make_buffer(16, WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc);
        for (WGPUBuffer &b : g_query_read) b = make_buffer(16, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    }

#endif  // !PS2_DEKO
#ifdef PS2_DEKO
    if (!deko_load_shaders()) return false;
#else
    WGPUBindGroupLayoutEntry le[9] = {};
    const WGPUBufferBindingType types[9] = {WGPUBufferBindingType_Storage, WGPUBufferBindingType_ReadOnlyStorage, WGPUBufferBindingType_Uniform,
                                            WGPUBufferBindingType_ReadOnlyStorage, WGPUBufferBindingType_Storage, WGPUBufferBindingType_Storage,
                                            WGPUBufferBindingType_ReadOnlyStorage, WGPUBufferBindingType_Storage, WGPUBufferBindingType_ReadOnlyStorage};
    for (int i = 0; i < 9; ++i) {
        le[i] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        le[i].binding = static_cast<std::uint32_t>(i);
        le[i].visibility = WGPUShaderStage_Compute;
        le[i].buffer.type = types[i];
        le[i].buffer.hasDynamicOffset = i == 2;
        le[i].buffer.minBindingSize = i == 2 ? kParamStride : 0;
    }
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 8;
    ld.entries = le;
    g_layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &g_layout;
    g_pipeline_layout = wgpuDeviceCreatePipelineLayout(g_device, &pld);
#ifdef __ANDROID__
    // On an Adreno 830 at 2x, in like scenes of CTTR's park, "two passes" (2) took 74 % of the chip time of the first set and "plain memory" (1)
    // 89 % (128 blocks of the speed log). "Short reads" (3), which is 2 with the records read four words at a time, took 126 % of 2 (95 pairs).
    const std::string two_asked = os::env("PS2_RASTER_TWO").empty() ? "2" : os::env("PS2_RASTER_TWO");
#else
    const std::string two_asked = os::env("PS2_RASTER_TWO");  // off: measured nowhere but on software drivers, where it is the faster one above 1x
#endif
    std::string two_text, fours_text, fours_shared_text;  // two_shader: 1 and 2, 3, and 3 for the batches whose threads share words
    if (!two_asked.empty() && two_asked != "0" && os::env("PS2_GS_SHADER").empty() && os::env("PS2_RASTER_LITE") != "0") {
        two_text = two_shader(kGsShader, true, false);
        fours_text = two_shader(kGsShader, true, true);
        fours_shared_text = two_shader(kGsShader, false, true);
        if (two_text.empty() || fours_text.empty() || fours_shared_text.empty()) two_text.clear();
    }
    if (!two_text.empty()) {
        for (int i : {4, 5, 7}) le[i].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
        ld.entryCount = 9;
        if (!g_two_layout) g_two_layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
        pld.bindGroupLayouts = &g_two_layout;
        if (!g_two_pipeline_layout) g_two_pipeline_layout = wgpuDeviceCreatePipelineLayout(g_device, &pld);
    }
    g_two_turns = two_asked == "ab" || two_asked == "23";
    g_two_first = two_asked == "23" ? 2 : 0;

    // PS2_GS_SHADER=<file>: use this WGSL text instead of the built-in one (shader experiments without a rebuild)
    std::string shader_text;
    if (const std::string path = os::env("PS2_GS_SHADER"); !path.empty()) {
        if (std::FILE *f = os::open(path.c_str(), "rb")) {
            char buffer[65536];
            for (std::size_t n; (n = std::fread(buffer, 1, sizeof buffer, f)) > 0;) shader_text.append(buffer, n);
            const bool read_error = std::ferror(f) != 0;
            std::fclose(f);
            if (read_error || shader_text.empty()) {
                std::fprintf(stderr, "[gpu] PS2_GS_SHADER: %s %s, using the built-in shader\n", read_error ? "cannot finish reading" : "empty file", path.c_str());
                shader_text.clear();
            } else {
                std::fprintf(stderr, "[gpu] shader from %s (%zu bytes)\n", path.c_str(), shader_text.size());
            }
        } else {
            std::fprintf(stderr, "[gpu] PS2_GS_SHADER: cannot read %s, using the built-in shader\n", path.c_str());
        }
    }
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = shader_text.empty() ? view(kGsShader) : WGPUStringView{shader_text.data(), shader_text.size()};
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &source.chain;
    // DXC and the other compilers fuse a*b+c differently; with DXC the shader spells the fused sums out (EXPLICIT_FMA in gs.wgsl).
    const bool explicit_fma = g_dx12_compiler && std::strcmp(g_dx12_compiler, "DXC") == 0 && os::env("PS2_EXPLICIT_FMA") != "0";
    if (explicit_fma) std::fprintf(stderr, "[gpu] shader sums written as fma() (DXC)\n");
    const auto compile_start = std::chrono::steady_clock::now();
#ifdef __EMSCRIPTEN__
    WGPUShaderModule module = wgpuDeviceCreateShaderModule(g_device, &md);
#else
    // wgpu normally adds its own run-time checks to the shader: every buffer index clamped where the graphics API does not
    // bound it already, and a counter in every loop that breaks out after very many rounds. gs.wgsl keeps its indices inside
    // its buffers itself (the explicit bounds there) and all its loops end, so PS2_GPU_TRUSTED=1 makes
    // the built-in draw program without them (wgpu-native's wgpuDeviceCreateShaderModuleTrusted). On by default only for Intel graphics on Windows (trusted.hpp), where it was measured (a laptop); a shader loaded with PS2_GS_SHADER always keeps the checks.
#ifdef _WIN32
    const bool is_windows = true;
#else
    const bool is_windows = false;
#endif
    const char *trusted_why = "";
    // (PS2_GS_SHADER_TRUSTED=1 lets a shader loaded from a file go without them too, so a shader experiment is timed as the built-in one runs)
    const bool trusted = (shader_text.empty() || os::env("PS2_GS_SHADER_TRUSTED") == "1") &&
                         trusted_shader(g_vendor_id, is_windows, os::env("PS2_GPU_TRUSTED"), &trusted_why);
    if (trusted) std::fprintf(stderr, "[gpu] draw program without wgpu's run-time checks (%s)\n", trusted_why);
#ifdef PS2_WGPU_DAWN
    // Dawn has no trusted shader call (it is a wgpu.h extra): whether its shaders carry the checks was settled when the device was made (dawn_switches)
    WGPUShaderModule module = wgpuDeviceCreateShaderModule(g_device, &md);
#else
    WGPUShaderModule module = trusted ? wgpuDeviceCreateShaderModuleTrusted(g_device, &md, WGPUShaderRuntimeChecks_None) : wgpuDeviceCreateShaderModule(g_device, &md);
#endif
#endif
    // a shader loaded with PS2_GS_SHADER may lack the later constants; TILE, EXPLICIT_FMA, SHARP and HAS_MIP are listed only when it declares them
    const bool has_tile = shader_text.empty() || shader_text.find("override TILE") != std::string::npos;
    const bool has_fma = shader_text.empty() || shader_text.find("override EXPLICIT_FMA") != std::string::npos;
    const bool has_mip = shader_text.empty() || shader_text.find("override HAS_MIP") != std::string::npos;
    const bool has_sharp = shader_text.empty() || shader_text.find("override SHARP") != std::string::npos;
    const int scale = static_cast<int>(g_scale), tile = g_tile;
    const std::uint32_t sharp = g_sharp_2d;
    // `mip`: the draw program that reads mipmap levels (HAS_MIP in gs.wgsl); without it the program is the plain one
    // `cut`: 0 the program as it is, 1 with ONCE, 2 with ONCE and LITE, -2 with LITE alone
    const bool has_cut = shader_text.empty() || shader_text.find("override ONCE") != std::string::npos;
    g_two_errors = g_errors.load();
    WGPUShaderModule two_module = nullptr, fours_module = nullptr, fours_shared_module = nullptr;
    if (!two_text.empty()) {
        const auto text_module = [](const std::string &text) {
            WGPUShaderSourceWGSL two_source = WGPU_SHADER_SOURCE_WGSL_INIT;
            two_source.code = WGPUStringView{text.data(), text.size()};
            WGPUShaderModuleDescriptor two_md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
            two_md.nextInChain = &two_source.chain;
            return wgpuDeviceCreateShaderModule(g_device, &two_md);
        };
        two_module = text_module(two_text);
        fours_module = text_module(fours_text);
        fours_shared_module = text_module(fours_shared_text);
    }
    // `two`: from the other texts (two_shader), 1 raster itself, 2 raster_two, 3 raster_two with short reads, 4 raster with them for shared words
    auto make_pipeline = [=](const char *name, bool mip, int cut = 0, int two = 0) {
        WGPUComputePipelineDescriptor cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        cd.layout = two ? g_two_pipeline_layout : g_pipeline_layout;
        cd.compute.module = two == 4 ? fours_shared_module : two == 3 ? fours_module : two ? two_module : module;
        cd.compute.entryPoint = view(name);
        // a shader loaded with PS2_GS_SHADER may lack the later constants; each is listed only when the shader declares it
        WGPUConstantEntry constants[8];
        std::size_t count = 0;
        const auto set = [&](bool declared, const char *key, double value) {
            if (!declared) return;
            constants[count] = WGPU_CONSTANT_ENTRY_INIT;
            constants[count].key = view(key);
            constants[count].value = value;
            ++count;
        };
        set(true, "SCALE", static_cast<double>(scale));
        set(has_tile, "TILE", static_cast<double>(tile));
        set(has_fma, "EXPLICIT_FMA", explicit_fma ? 1.0 : 0.0);
        set(has_sharp, "SHARP", static_cast<double>(sharp));
        set(has_mip, "HAS_MIP", mip ? 1.0 : 0.0);
        set(has_cut, "ONCE", cut >= 1 ? 1.0 : 0.0);
        set(has_cut, "LITE", std::abs(cut) == 2 ? 1.0 : 0.0);
        set(two != 0, "TWO", two == 2 || two == 3 ? 1.0 : 0.0);
        cd.compute.constantCount = count;
        cd.compute.constants = constants;
        return wgpuDeviceCreateComputePipeline(g_device, &cd);
    };
    // The mipmap variant of the draw program: most games never use it, and on FXC it would double the start. Built in a thread beside the
    // plain programs and the game's own start (the browser build has none and does it after them); a batch with a mipmap table waits for
    // it (pipeline_of).
    if (g_raster_cut_thread) {
        if (g_raster_cut_thread->joinable()) g_raster_cut_thread->join();
        delete g_raster_cut_thread;
        g_raster_cut_thread = nullptr;
    }
    if (g_raster_mip_thread) {
        if (g_raster_mip_thread->joinable()) g_raster_mip_thread->join();
        delete g_raster_mip_thread;
        g_raster_mip_thread = nullptr;
    }
    g_raster_mip = nullptr;
    g_raster_once = g_raster_lite = nullptr;
    for (auto &kind : g_two_raster) kind[0] = kind[1] = nullptr;
    g_fours_raster[0] = g_fours_raster[1] = nullptr;
    g_two.store(0);
    g_raster_cut_ready.store(false, std::memory_order_release);
    const bool want_cut = has_cut && os::env("PS2_RASTER_LITE") != "0";
    g_raster_mip_ready.store(true, std::memory_order_release);  // nothing to wait for unless the thread below starts
    // the module is released by whoever finishes last: this function after the plain programs, the thread after its one
    auto users = std::make_shared<std::atomic<int>>(1 + (has_mip ? 1 : 0) + (want_cut ? 1 : 0));
    const auto release_module = [users, module]() {
        if (users->fetch_sub(1) == 1) wgpuShaderModuleRelease(module);
    };
    const auto build_mip = [make_pipeline, release_module]() {
        const auto start = std::chrono::steady_clock::now();
        g_raster_mip = make_pipeline(kEntryPoints[kRaster], true);
        std::fprintf(stderr, "[gpu] mipmap draw program %s in %.0f ms\n", g_raster_mip ? "compiled" : "FAILED (levels are ignored)", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        release_module();
    };
    const auto build_cut = [make_pipeline, release_module, two_module, fours_module, fours_shared_module, two_asked]() {
        const auto start = std::chrono::steady_clock::now();
        g_raster_once = make_pipeline(kEntryPoints[kRaster], false, 1);
        g_raster_lite = make_pipeline(kEntryPoints[kRaster], false, 2);
        std::fprintf(stderr, "[gpu] cut-down draw programs %s in %.0f ms\n", g_raster_once && g_raster_lite ? "compiled" : "FAILED (the plain one serves)", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        if (!two_module) g_two_turns = false;
        else {
            const auto two_start = std::chrono::steady_clock::now();
            const int asked = two_asked == "1" ? 1 : two_asked == "3" ? 3 : 2;
            bool made = true;
            for (int two = 1; two < kTwoKinds; ++two)
                for (int lite = 0; lite < 2 && (g_two_turns ? two >= g_two_first : two == asked); ++lite) {
                    made = (g_two_raster[two][lite] = make_pipeline(two >= 2 ? "raster_two" : kEntryPoints[kRaster], false, 1 + lite, two)) && made;
                    if (two == 3) made = (g_fours_raster[lite] = make_pipeline(kEntryPoints[kRaster], false, lite ? -2 : 0, 4)) && made;
                }
            for (WGPUShaderModule m : {two_module, fours_module, fours_shared_module}) wgpuShaderModuleRelease(m);
            if (made) g_two.store(asked);
            else g_two_turns = false;  // and no name in the log but the one that draws
            std::fprintf(stderr, "[gpu] second set of draw programs (PS2_RASTER_TWO=%s) %s in %.0f ms\n", two_asked.c_str(), made ? "compiled" : "FAILED (the others serve)",
                         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - two_start).count());
        }
        g_raster_cut_ready.store(true, std::memory_order_release);
        release_module();
    };
#ifndef __EMSCRIPTEN__
    if (want_cut) g_raster_cut_thread = new std::thread(build_cut);
    if (has_mip) {
        g_raster_mip_ready.store(false, std::memory_order_release);
        g_raster_mip_thread = new std::thread(build_mip);
    }
#endif
    for (int i = 0; i < kPipelines; ++i) {
        g_pipelines[i] = make_pipeline(kEntryPoints[i], false);
        if (!g_pipelines[i]) return false;
    }
    // upload_packed (gs.wgsl): the upload program that writes 4- and 8-bit texels a word at a time. Built only when the
    // shader declares it: a file loaded with PS2_GS_SHADER may predate it, and the plain program then serves every upload.
    if (shader_text.empty() || shader_text.find("fn upload_packed(") != std::string::npos) g_upload_packed = make_pipeline("upload_packed", false);
#ifndef __EMSCRIPTEN__
    // PS2_RASTER_LITE=wait: from the first shape on (a test that compares pictures or times wants no plain program at the start); =once: ONCE alone, no LITE
    if (const std::string v = os::env("PS2_RASTER_LITE"); want_cut && (v == "wait" || v == "once")) {
        g_raster_cut_thread->join();
        if (v == "once") g_raster_lite = nullptr;
    }
#endif
    std::fprintf(stderr, "[gpu] %d shaders compiled in %.0f ms\n", kPipelines, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - compile_start).count());
#ifdef __EMSCRIPTEN__
    if (has_mip) build_mip();  // the browser build has no threads
    if (want_cut) build_cut();
#endif
    release_module();
#endif  // PS2_DEKO
    ensure_capacity();
#ifndef PS2_DEKO
    if (hw::enabled() && !g_bench.configured && os::env("PS2_GPU_HW_LIVE") != "0") {  // PS2_GPU_HW=1 without the bench draws the running game's plain shapes on the card
        hw::Context hc{g_device, g_queue, g_vram, g_tables, g_clut, g_scratch, g_cache, g_layout, {}, kUpload, kLoadClut, kRaster, kDecode, kSnapshot, g_scale, nullptr, bytes_of_vram(), kGsShader};
        hc.sharp = g_sharp_2d;
        hc.time_pass = [](const char *what) { return step_writes(-1, what); };
        g_live = hw::live_init(hc);
    }
#endif  // !PS2_DEKO
#ifdef PS2_DEKO
    if (!deko_self_test()) return false;
    g_split_armed = g_split_enabled;  // round 14: the split wiring engages only now, so every self-test submit above ran the unsplit kernels
    g_split3_armed = g_split3_enabled;  // round 16: the L3 wiring engages only now, under the same rule
    if (hw::enabled() && !g_live) {  // PS2_GPU_HW=1: the plain shapes go through the card's own rasterizer (hwdraw_deko.cpp)
        static const std::string card_dir = [] { const std::string d = os::env("PS2_DEKO_SHADERS"); return d.empty() ? std::string("/switch/cttr-ps2/shaders") : d; }();
        hw::DekoCtx hc;
        hc.device = g_device;
        hc.queue = g_queue;
        hc.painter_ssbo = [](DkBufExtents out[8]) {
            const DkBuf *b[8] = {g_vram, g_tables, g_params, g_data, g_clut, g_scratch, g_cache, g_decoded};
            for (int i = 0; i < 8; ++i) out[i] = {b[i] ? b[i]->addr : 0, b[i] ? static_cast<std::uint32_t>(b[i]->size) : 0u};
        };
        hc.shader_dir = card_dir.c_str();
        hc.scale = g_scale;
        hc.presents = [] { return g_presentlog_frames_fwd(); };
        g_live = hw::live_init_deko(hc);
    }
#endif
    g_mode = m;
    g_current_mode = m;
    return true;
}

void draw(const State &st, const Vertex *v, int count) {
    if (g_image.active && !g_image.pending.empty()) flush_image();
    std::uint64_t attr = st.prim;
    if (!(st.prmodecont & 1u)) attr = (st.prim & 7u) | (st.prmode & ~7ull);
    const std::uint32_t prim = static_cast<std::uint32_t>(st.prim) & 7u;
    const Context &c = st.ctx[(attr >> 9) & 1u];
    SetupCache &cache = g_setup_cache;
    if (cache.generation != g_setup_generation || cache.attr != attr || cache.clut != g_clut_slot
        || (cache.waits && hw::live_ready_changed(cache.ready_seen))
        ) {
        cache.generation = g_setup_generation;
        cache.attr = attr;
        cache.clut = g_clut_slot;
        cache.serial = ++g_setup_serials;
        const std::uint32_t *w = cache.setup;
        cache.flags = make_setup(st, attr, cache.setup);
        cache.route = g_live ? hw::live_route(cache.setup) : 0;
        cache.look = g_live ? hw::live_look() : -1;
        cache.waits = g_live && cache.route == 0 && hw::live_waits();
        cache.key = static_cast<std::uint64_t>(w[1]) | (static_cast<std::uint64_t>(w[2]) << 14) | (static_cast<std::uint64_t>(w[3]) << 20) |
                    (static_cast<std::uint64_t>(w[5]) << 26) | (static_cast<std::uint64_t>(w[6]) << 40);
        cache.mip_top = make_mip(st, attr, cache.mip);
        if (cache.flags & 2u) {
            const std::uint32_t tw = w[15] & 0xFFu, th = w[15] >> 8;
            const int tex_w = std::max(1 << tw, static_cast<int>(w[18] >> 16) + 1), tex_h = std::max(1 << th, static_cast<int>(w[19] >> 16) + 1);
            cache.tex = region(w[12], w[13], w[14], 0, 0, tex_w - 1, tex_h - 1);
            if (cache.mip_top) {  // the other levels are read too: uploads, palette loads and the cuts below must see their memory as well
                const Range levels = mip_range(w, cache.mip, cache.mip_top);
                cache.tex.add(levels.lo, levels.hi);
            }
        }
    }
    const std::uint32_t *setup = cache.setup;
    const std::uint32_t flags = cache.flags;
    const bool fst = flags & 16u, iip = flags & 1u;
    const int ofx = static_cast<int>(c.xyoffset & 0xFFFFu), ofy = static_cast<int>((c.xyoffset >> 32) & 0xFFFFu);
    const int scax0 = static_cast<int>(setup[10] & 0xFFFFu), scax1 = static_cast<int>(setup[10] >> 16);
    const int scay0 = static_cast<int>(setup[11] & 0xFFFFu), scay1 = static_cast<int>(setup[11] >> 16);
    const auto sx = [&](const Vertex &p) { return (static_cast<float>(p.x) - static_cast<float>(ofx)) / 16.0f; };
    const auto sy = [&](const Vertex &p) { return (static_cast<float>(p.y) - static_cast<float>(ofy)) / 16.0f; };
    const float samples = static_cast<float>(g_scale);

    std::uint32_t rec[kPrimWords] = {};
    int minx, miny, maxx, maxy;
    switch (prim) {
    case 3: case 4: case 5: {
        if (count < 3) return;
        // the corners, the edge rule and the box as vectors (setup.hpp; tests/draw_setup.cpp checks it against the scalar arithmetic)
        int box[4];
        if (!prim_setup::triangle(rec, box, v, ofx, ofy, samples, setup[10], setup[11], fst, iip)) return;
        minx = box[0];
        miny = box[1];
        maxx = box[2];
        maxy = box[3];
        break;
    }
    case 6: {
        const float x0 = sx(v[0]), y0 = sy(v[0]), x1 = sx(v[1]), y1 = sy(v[1]);
        minx = std::max(scax0, static_cast<int>(std::ceil(std::min(x0, x1))));
        maxx = std::min(scax1, static_cast<int>(std::ceil(std::max(x0, x1))) - 1);
        miny = std::max(scay0, static_cast<int>(std::ceil(std::min(y0, y1))));
        maxy = std::min(scay1, static_cast<int>(std::ceil(std::max(y0, y1))) - 1);
        rec[1] = 1;
        rec[4] = f2u(x0);
        rec[5] = f2u(y0);
        rec[6] = f2u(x1 - x0);
        rec[7] = f2u(y1 - y0);
        attrs(rec, 0, v[0], fst, nullptr);
        attrs(rec, 1, v[1], fst, nullptr);
        rec[24] = v[1].z;
        break;
    }
    case 1: case 2: {
        const float x0 = sx(v[0]), y0 = sy(v[0]), x1 = sx(v[1]), y1 = sy(v[1]);
        const int steps = static_cast<int>(std::max(std::fabs(x1 - x0), std::fabs(y1 - y0)));
        minx = std::max(scax0, static_cast<int>(std::floor(std::min(x0, x1))) - 1);
        maxx = std::min(scax1, static_cast<int>(std::ceil(std::max(x0, x1))) + 1);
        miny = std::max(scay0, static_cast<int>(std::floor(std::min(y0, y1))) - 1);
        maxy = std::min(scay1, static_cast<int>(std::ceil(std::max(y0, y1))) + 1);
        rec[1] = 2;
        rec[4] = f2u(x0);
        rec[5] = f2u(y0);
        rec[6] = f2u(x1);
        rec[7] = f2u(y1);
        rec[8] = static_cast<std::uint32_t>(steps);
        attrs(rec, 0, v[0], fst, iip ? nullptr : &v[1]);
        attrs(rec, 1, v[1], fst, nullptr);
        rec[24] = v[0].z;
        rec[25] = f2u(static_cast<float>(static_cast<std::int64_t>(v[1].z) - static_cast<std::int64_t>(v[0].z)));
        break;
    }
    case 0: {
        const int x = static_cast<int>(sx(v[0])), y = static_cast<int>(sy(v[0]));
        minx = maxx = x;
        miny = maxy = y;
        if (x < scax0 || x > scax1 || y < scay0 || y > scay1) return;
        rec[1] = 3;
        rec[4] = static_cast<std::uint32_t>(x);
        rec[5] = static_cast<std::uint32_t>(y);
        attrs(rec, 0, v[0], fst, nullptr);
        rec[24] = v[0].z;
        break;
    }
    default:
        return;
    }
    minx = std::max(minx, 0);
    miny = std::max(miny, 0);
    maxx = std::min(maxx, 2047);
    maxy = std::min(maxy, 2047);
    if (minx > maxx || miny > maxy) return;
    if (stat::g_on) stat::shape(st, attr, v, count, flags, minx, miny, maxx, maxy, cache.tex.lo, cache.tex.hi);
    if (g_batch_log_frame > 1 && frame_count() == g_batch_log_frame) {  // PS2_BATCH_LOG=<frame>: every shape of that frame, for working out how the batches could be cut differently offline
        int r[4] = {0, 0, 0, 0};
        const bool ok = (flags & 2u) && texel_rect(setup, v, count, prim, fst, r);
        std::fprintf(stderr, "[shape] box %d %d %d %d tex %d ok %d rect %d %d %d %d tbp %u tpsm %u fbp %u fpsm %u zbp %u zte %d zmsk %d key %llu\n", minx, miny, maxx, maxy, (flags & 2u) ? 1 : 0, ok, r[0], r[1], r[2], r[3], setup[12], setup[14],
                     setup[1], setup[3], setup[5], (flags & 512u) ? 1 : 0, (flags & 32u) ? 1 : 0, static_cast<unsigned long long>(cache.key));
    }

    Batch &b = g_batch;
    const bool zte = flags & 512u;
    const std::uint64_t key = cache.key;
    if (b.key != ~0ull && b.key != key) {
        g_why = kWhyKey;
        emit_all();
    }
    int sroute = 0;
    if (g_live) {  // a batch is wholly card or wholly painter, cut at a switch; lines and points are the painter's, a shape the chip draws nothing for goes with the batch it is in
        sroute = (rec[1] & kKindMask) > 1 ? 0 : cache.route;
        if (sroute == 2) sroute = b.prims.empty() ? 0 : b.route;
        if (!b.prims.empty() && sroute != b.route) {
            g_why = kWhyRoute;
            emit_all();
        }
    }
    const Range &tex = cache.tex;
    if (flags & 2u) {
        if (!b.prims.empty()) {
            batch_ranges();
            // A texture made of the upper byte of 32-bit words (PSMT8H, PSMT4HL, PSMT4HH) is not changed by a 24-bit depth buffer: the drawing
            // program writes a PSMZ24 depth value with a 24-bit mask (and/or on the word), so bits 24 to 31 stay as they were. God of War I
            // keeps such a texture in the upper byte of its depth buffer and reads it in hundreds of small draws below deck (docs/gow1.md).
            const std::uint32_t tpsm = setup[14];
            const bool upper_byte = tpsm == PSMT8H || tpsm == PSMT4HL || tpsm == PSMT4HH;
            const bool z_untouched = upper_byte && b.zpsm == PSMZ24;
            // The same holds for a 24-bit colour buffer: write_frame (gs.wgsl) keeps bits 24 to 31 of a PSMCT24 word. Gundam vs. Zeta Gundam
            // keeps its font in the upper byte of its 24-bit colour buffer and reads it in thousands of small draws per menu frame (docs/gvz.md).
            const bool fb_untouched = upper_byte && b.fpsm == PSMCT24;
            const auto written = [&](const Range &t) { return (!fb_untouched && t.overlaps(b.fb_range.lo, b.fb_range.hi)) || (b.zwrite && !z_untouched && t.overlaps(b.z_range.lo, b.z_range.hi)); };
            int rect[4];
            if (written(tex) && cache.mip_top) {
                // The rectangle and word-set tests below know only the base level: a shape that reads other levels too is cut off whenever any level was drawn on.
                g_why = kWhyTexel;
                emit_all();
            } else if (written(tex)) {
                // The tests below are page and box tests. A sprite that reads the memory of the frame in another layout (indices of 8 bits read as the pixels of 32 bits, a
                // texture window with wrap mode 3) is cut off by them although it often touches no word that an earlier shape wrote: exact_clear looks at the words.
                const bool exact_ok = prim == 6 && !shares_frame(setup, b);
                const auto exact_join = [&]() {
                    Range reads;
                    return exact_clear(rec, setup, minx, miny, maxx, maxy, reads) && !(b.zwrite && !z_untouched && reads.overlaps(b.z_range.lo, b.z_range.hi));
                };
                if (!texel_rect(setup, v, count, prim, fst, rect)) {
                    if (!exact_ok || !exact_join()) {
                        g_why = kWhyTexel;
                        emit_all();
                    }
                } else {
                    const Range used = region(setup[12], setup[13], setup[14], rect[0], rect[1], rect[2], rect[3]);
                    const bool small = rect[2] - rect[0] < 64 && rect[3] - rect[1] < 64;
                    const bool cached = b.texflushes == g_texflushes && small && shares_frame(setup, b);
                    const bool same = shares_frame(setup, b);
                    const bool frame = !cached && (same ? drawn_under(b, rect) : used.overlaps(b.fb_range.lo, b.fb_range.hi));
                    const bool zhit = b.zwrite && !z_untouched && used.overlaps(b.z_range.lo, b.z_range.hi);
                    if ((frame || zhit) && !(frame && !zhit && exact_ok && exact_join())) {
                        if (g_batch_log_frame > 1 && frame_count() == g_batch_log_frame) {
                            int hit = -1;
                            const std::size_t n = b.prims.size() / kPrimWords;
                            for (std::size_t i = 0; i < n && hit < 0; ++i) {
                                const std::uint32_t lo = b.prims.data()[i * kPrimWords + 2], hi = b.prims.data()[i * kPrimWords + 3];
                                if (rect[0] <= static_cast<int>(hi & 0xFFFFu) && static_cast<int>(lo & 0xFFFFu) <= rect[2] && rect[1] <= static_cast<int>(hi >> 16) && static_cast<int>(lo >> 16) <= rect[3]) hit = static_cast<int>(i);
                            }
                            const std::uint32_t hl = hit >= 0 ? b.prims.data()[hit * kPrimWords + 2] : 0, hh = hit >= 0 ? b.prims.data()[hit * kPrimWords + 3] : 0;
                            std::fprintf(stderr, "[why] prim %d of batch (%zu shapes) type %u: texel rect %d,%d-%d,%d tex bp %u psm %u fb bp %u psm %u same %d cached %d small %d hit shape %d box %u,%u-%u,%u zwrite %d\n", count, n, prim, rect[0], rect[1], rect[2], rect[3],
                                         setup[12], setup[14], setup[1], setup[3], same, cached, small, hit, hl & 0xFFFFu, hl >> 16, hh & 0xFFFFu, hh >> 16, b.zwrite);
                        }
                        g_why = frame ? (same ? kWhyUnder : kWhyOverlap) : kWhyZ;
                        emit_all();
                    }
                }
            }
        }
    }
    if (b.prims.empty()) {
        b.texflushes = g_texflushes;
        b.key = key;
        b.fbp = setup[1];
        b.fbw = setup[2];
        b.fpsm = setup[3];
        b.zbp = setup[5];
        b.zpsm = setup[6];
        b.zte = false;
        b.zwrite = false;
        b.route = sroute;
        b.rx1 = -2;
    }
    b.zte = b.zte || zte;
    b.zwrite = b.zwrite || (zte && !(flags & 32u));
    const std::size_t setups = b.setups.size() / kSetupWords;
    std::uint32_t setup_index;
    if (setups && b.setup_serial == cache.serial) {
        // the setup words did not change since the shape that wrote the last entry (the cache is only rebuilt in the block at the top)
        setup_index = static_cast<std::uint32_t>(setups - 1);
    } else {
        if (setups && std::memcmp(b.setups.data() + (setups - 1) * kSetupWords, setup, kSetupWords * 4) == 0 &&
            std::memcmp(b.mips.data() + (setups - 1) * kMipWords, cache.mip, kMipWords * 4) == 0) {
            setup_index = static_cast<std::uint32_t>(setups - 1);
        } else {
            setup_index = static_cast<std::uint32_t>(setups);
            b.setups.insert(b.setups.end(), setup, setup + kSetupWords);
            b.mips.insert(b.mips.end(), cache.mip, cache.mip + kMipWords);
            if (cache.mip[0]) {
                b.any_mip = true;
                ++(cache.mip_top ? g_mip_setups : g_filter_setups);
            }
        }
        b.setup_serial = cache.serial;
    }
    if (cache.mip[0]) ++(cache.mip_top ? g_mip_shapes : g_filter_shapes);
    if (flags & 2u) {
        if (g_batch_reads.empty() || g_batch_reads.back().lo != tex.lo || g_batch_reads.back().hi != tex.hi) {
            bool known = false;
            for (const Range &t : g_batch_reads) known = known || (t.lo <= tex.lo && tex.hi <= t.hi);
            if (!known) g_batch_reads.push_back(tex);
        }
    }
    // Upscaled, a bilinear texture the GS drew itself (a copy of the picture for an effect) holds SCALE x SCALE samples per texel: the
    // shader then filters between those samples instead of between whole texels (kUpscaledSource, sample_upscaled in gs.wgsl). Only
    // the texels this shape reads count: a big texture may reach round to the frame buffer without reading it.
    if (g_scale > 1 && (flags & 2u) && (flags & 16384u)) {
        int rect[4];
        if (texel_rect(setup, v, count, prim, fst, rect)) {
            const Range used = region(setup[12], setup[13], setup[14], rect[0], rect[1], rect[2], rect[3]);
            if (rendered(pages(setup[12], setup[13], setup[14], rect[0], rect[1], rect[2], rect[3])) ||
                (!b.prims.empty() && used.overlaps(b.fb_range.lo, b.fb_range.hi)))
                rec[1] |= kUpscaledSource;
        }
    }
    rec[0] = setup_index;
    rec[2] = static_cast<std::uint32_t>(minx) | (static_cast<std::uint32_t>(miny) << 16);
    rec[3] = static_cast<std::uint32_t>(maxx) | (static_cast<std::uint32_t>(maxy) << 16);
    const bool fresh_batch = b.prims.empty();
    b.prims.append(rec, kPrimWords);
    // Every kStreamStep shapes of a big batch go to the tile helper at once (tiles.hpp), so its lists are mostly built when the batch ends.
    if (const std::size_t words = b.prims.size(); words % (kPrimWords * tiles::kStreamStep) == 0) {
        const std::uint32_t shapes = static_cast<std::uint32_t>(words / kPrimWords);
        if (g_stream) tiles::feed(g_stream, b.prims.data(), shapes);
        else if (tiles_to_helper() && tiles::backlog() < tiles::kMaxBacklog) g_stream = tiles::open(b.prims.data(), shapes);
    }
    if (g_exact.pending_valid || g_exact.state == 1) exact_follow(rec, setup);  // it does nothing else (most shapes: a call saved)
    if (g_live && b.route == 1) hw::live_shape(cache.look, setup, rec, fresh_batch);  // the card's checks start now
    b.minx = std::min(b.minx, minx);
    b.miny = std::min(b.miny, miny);
    b.maxx = std::max(b.maxx, maxx);
    b.maxy = std::max(b.maxy, maxy);
    if (b.prims.size() >= kPrimWords * 65536) {
        g_why = kWhySize;
        emit_all();
    }
}

void image_begin(const State &s) {
    flush_image();
    Image &im = g_image;
    const std::uint64_t buf = s.bitbltbuf, pos = s.trxpos, reg = s.trxreg;
    im = Image{};
    im.dbp = static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu;
    im.dbw = static_cast<std::uint32_t>(buf >> 48) & 0x3Fu;
    im.dpsm = static_cast<std::uint32_t>(buf >> 56) & 0x3Fu;
    im.dsax = static_cast<std::uint32_t>(pos >> 32) & 0x7FFu;
    im.dsay = static_cast<std::uint32_t>(pos >> 48) & 0x7FFu;
    im.rrw = static_cast<std::uint32_t>(reg) & 0xFFFu;
    im.total = im.rrw * (static_cast<std::uint32_t>(reg >> 32) & 0xFFFu);
    im.bpp = bits_per_pixel(im.dpsm);
    im.id = ++g_image_ids ? g_image_ids : ++g_image_ids;
    im.active = im.total != 0;
    if (stat::g_on && im.active) stat::upload(im.dbp, im.dbw, im.dpsm, static_cast<int>(im.dsax), static_cast<int>(im.dsay), im.rrw, im.total / im.rrw, static_cast<std::uint64_t>(im.total) * im.bpp / 8);
}

void image_data(const std::uint8_t *data, std::size_t bytes) {
    Image &im = g_image;
    if (!im.active) return;
    if (im.pending.empty() && !im.lead_bits) {
        const std::uint64_t used = queue_upload(data, bytes, 0);
        const std::size_t whole = static_cast<std::size_t>(used / 8);
        if (im.done < im.total && whole < bytes) im.pending.assign(data + whole, data + bytes);
        im.lead_bits = static_cast<std::uint32_t>(used % 8);
        finish_image_if_done();
        return;
    }
    im.pending.insert(im.pending.end(), data, data + bytes);
}

void local_copy(const State &s) {
    g_why = kWhyCopy;
    flush_all();
    g_why = kWhyFlush;
    const std::uint64_t buf = s.bitbltbuf, pos = s.trxpos, reg = s.trxreg;
    const std::uint32_t w = static_cast<std::uint32_t>(reg) & 0xFFFu, h = static_cast<std::uint32_t>(reg >> 32) & 0xFFFu;
    if (!w || !h) return;
    if (g_live) {  // the copy reads the source rectangle and overwrites the destination rectangle
        const int sx = static_cast<int>(pos) & 0x7FF, sy = static_cast<int>(pos >> 16) & 0x7FF, dx = static_cast<int>(pos >> 32) & 0x7FF, dy = static_cast<int>(pos >> 48) & 0x7FF;
        const Range from = pages(static_cast<std::uint32_t>(buf) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 16) & 0x3Fu, static_cast<std::uint32_t>(buf >> 24) & 0x3Fu, sx, sy, sx + static_cast<int>(w) - 1, sy + static_cast<int>(h) - 1);
        const Range to = pages(static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu, dx, dy, dx + static_cast<int>(w) - 1, dy + static_cast<int>(h) - 1);
        hw::live_position(static_cast<std::uint32_t>(g_commands.size()));
        hw::live_reader(from.lo, from.hi);
        hw::live_writer(to.lo, to.hi);
        hw::pal_write(static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu, dx, dy, dx + static_cast<int>(w) - 1, dy + static_cast<int>(h) - 1);
    }
    if (hwcache::g_on)
        hwcache::write_region(static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu,
                              static_cast<int>(pos >> 32) & 0x7FF, static_cast<int>(pos >> 48) & 0x7FF, (static_cast<int>(pos >> 32) & 0x7FF) + static_cast<int>(w) - 1,
                              (static_cast<int>(pos >> 48) & 0x7FF) + static_cast<int>(h) - 1, hwcache::kCopy);
    if (stat::g_on) stat::local_copy(static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu,
                                     static_cast<int>(pos >> 32) & 0x7FF, static_cast<int>(pos >> 48) & 0x7FF, w, h);
    mark_rendered(pages(static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu,
                        static_cast<int>(pos >> 32) & 0x7FF, static_cast<int>(pos >> 48) & 0x7FF, (static_cast<int>(pos >> 32) & 0x7FF) + static_cast<int>(w) - 1,
                        (static_cast<int>(pos >> 48) & 0x7FF) + static_cast<int>(h) - 1));
    if (g_dec_on)
        stamp_pages(pages(static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu,
                          static_cast<int>(pos >> 32) & 0x7FF, static_cast<int>(pos >> 48) & 0x7FF, (static_cast<int>(pos >> 32) & 0x7FF) + static_cast<int>(w) - 1,
                          (static_cast<int>(pos >> 48) & 0x7FF) + static_cast<int>(h) - 1),
                    true);
    const std::uint32_t read = push_params({static_cast<std::uint32_t>(buf) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 16) & 0x3Fu, static_cast<std::uint32_t>(buf >> 24) & 0x3Fu,
                                            static_cast<std::uint32_t>(pos) & 0x7FFu, static_cast<std::uint32_t>(pos >> 16) & 0x7FFu, w, h});
    const std::uint32_t write = push_params({static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu,
                                             static_cast<std::uint32_t>(pos >> 32) & 0x7FFu, static_cast<std::uint32_t>(pos >> 48) & 0x7FFu, w, h,
                                             static_cast<std::uint32_t>(pos >> 59) & 3u});
    dispatch_linear(kCopyRead, w * h * g_scale * g_scale, read);
    dispatch_linear(kCopyWrite, w * h * g_scale * g_scale, write);
}

void load_clut(std::uint64_t tex0, std::uint64_t texclut) {
    flush_image();
    if (g_clut_loads + 2 >= kClutSlots) {
        emit_all();
        submit();
    }
    const std::uint32_t psm = static_cast<std::uint32_t>(tex0 >> 20) & 0x3Fu;
    const std::uint32_t cpsm = (static_cast<std::uint32_t>(tex0 >> 51) & 0xFu) == 0 ? PSMCT32 : static_cast<std::uint32_t>(tex0 >> 51) & 0xFu;
    const std::uint32_t next = (g_clut_slot + 1) % kClutSlots;
    const std::uint32_t tc = static_cast<std::uint32_t>(texclut);
    const std::uint32_t cbp = static_cast<std::uint32_t>(tex0 >> 37) & 0x3FFFu, csm = static_cast<std::uint32_t>(tex0 >> 55) & 1u;
    const std::uint32_t cbw = tc & 0x3Fu, cou = (tc >> 6) & 0x3Fu, cov = (tc >> 12) & 0x3FFu;
    if (stat::g_on) stat::clut_load();
    PreOp op;
    op.clut = true;
    const std::uint32_t rec[10] = {g_clut_slot, next, cbp, cpsm, csm, static_cast<std::uint32_t>(tex0 >> 56) & 0x1Fu, (psm == PSMT8 || psm == PSMT8H) ? 1u : 0u, cbw, cou, cov};
    std::memcpy(op.rec, rec, sizeof rec);
    {  // word 10: the slot entries the load writes, for load_clut in gs.wgsl (clut_entry): the first, and how many from there (wrapping at 512)
        const bool eight = rec[6] != 0;
        const std::uint32_t csa = rec[5], start = csm ? (csa * 16u) & 511u : eight ? 0u : (csa & 15u) * 16u;
        op.rec[10] = start | (eight ? 256u : 16u) << 16;
    }
    op.range = csm ? region(cbp, cbw, cpsm, static_cast<int>(cou * 16), static_cast<int>(cov), static_cast<int>(cou * 16 + 255), static_cast<int>(cov))
                   : region(cbp, 1, cpsm, 0, 0, 15, 15);
    queue_pre(op);
    if (g_dec_on) id_clut(op.rec);
    if (g_live) hw::pal_clut(g_clut_slot, next, cbp, cpsm, csm, static_cast<std::uint32_t>(tex0 >> 56) & 0x1Fu, psm == PSMT8 || psm == PSMT8H);  // after queue_pre (a pending batch that overwrites the palette was flushed by it)
    if (hwcache::g_on) hwcache::clut_load(g_clut_slot, next, cbp, cpsm, csm, static_cast<std::uint32_t>(tex0 >> 56) & 0x1Fu, (psm == PSMT8 || psm == PSMT8H) ? 1u : 0u, cbw, cou, cov);
    g_clut_slot = next;
    ++g_clut_loads;
}

void texflush() { ++g_texflushes; }

void flush() {
    if (g_mode == Mode::off) return;
    flush_all();
    submit();
    wt::frame();
    if (stat::g_on) stat::frame_end();
    dec_stat_frame();
    mirror_skip_stat_frame();
    if (hwcache::g_on && hwcache::counting()) {
        if (hwcache::verify_on()) {
            static std::vector<std::uint8_t> memory(kMemorySize);
            download(memory.data(), 0, kMemorySize);
            hwcache::verify(memory.data());
        }
        hwcache::frame_end();
    }
    if (g_batch_log) {
        std::uint32_t runs = 0, prims = 0;
        for (int w = 0; w < kWhys; ++w) runs += g_why_runs[w], prims += g_why_prims[w];
        if (runs) {
            std::fprintf(stderr, "[batch] frame %llu: %u runs, %u shapes, ended by:", static_cast<unsigned long long>(frame_count()), runs, prims);
            for (int w = 0; w < kWhys; ++w)
                if (g_why_runs[w]) std::fprintf(stderr, " %s %u (%u shapes)", kWhyName[w], g_why_runs[w], g_why_prims[w]);
            std::fprintf(stderr, "; word test: %u asked, %u joined, %u real overlaps, %u not possible, processor time %.3f ms (asking %.3f, following %.3f)", g_exact.tests, g_exact.merged, g_exact.hazards, g_exact.refused, static_cast<double>(g_exact.ns[0] + g_exact.ns[1]) / 1e6, static_cast<double>(g_exact.ns[0]) / 1e6, static_cast<double>(g_exact.ns[1]) / 1e6);
            std::fprintf(stderr, "\n");
        }
        for (int w = 0; w < kWhys; ++w) g_why_runs[w] = g_why_prims[w] = 0;
        g_exact.tests = g_exact.merged = g_exact.hazards = g_exact.refused = 0;
        g_exact.ns[0] = g_exact.ns[1] = 0;
    }
    if (!g_bench.configured || g_bench.done) return;
    ++g_vblanks;
    if (g_bench.capturing) bench_run();
    else if (g_vblanks + 1 == g_bench.vblank) bench_start();
}

#ifdef PS2_DEKO
void wait_idle() {
    // Round 32: wait-site marker (D2-ROUND31-DESK.md section 5).
    if (g_enclog_enabled) std::fprintf(stderr, "[gpu-deko] [wait] wait_idle\n");
    flush_all();
    submit();
    post::drain();
    deko_wait_idle();
}

#else
void wait_idle() {
    flush_all();
    submit();
    post::drain();
    bool done = false;
    WGPUQueueWorkDoneCallbackInfo cb = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUQueueWorkDoneStatus, WGPUStringView, void *flag, void *) { *static_cast<bool *>(flag) = true; };
    cb.userdata1 = &done;
    wgpuQueueOnSubmittedWorkDone(g_queue, cb);
    wait_until(done);
}

#endif  // PS2_DEKO
struct PendingDownload {
    WGPUBuffer buffer = nullptr;
    std::uint64_t capacity = 0;
    std::uint8_t *memory = nullptr;
    std::uint32_t offset = 0, bytes = 0, serial = 0;
    bool busy = false, ready = false;
} g_pending;

#ifdef PS2_DEKO
void collect_download() {
    if (!g_pending.busy || !g_pending.ready) return;
    g_pending.busy = g_pending.ready = false;  // download_async already copied the bytes out
}

#else
void collect_download() {
    if (!g_pending.busy || !g_pending.ready) return;
    const void *mapped = wgpuBufferGetConstMappedRange(g_pending.buffer, 0, g_pending.bytes);
    if (mapped) std::memcpy(g_pending.memory + g_pending.offset, mapped, g_pending.bytes);
    wgpuBufferUnmap(g_pending.buffer);
    g_pending.busy = g_pending.ready = false;
}

#endif  // PS2_DEKO
#ifdef PS2_DEKO
bool download_async(std::uint8_t *memory, std::uint32_t offset, std::uint32_t bytes, std::uint32_t serial) {
    // No staging copy and no map under deko: the blocks are CPU-readable,
    // so the download completes before returning and finish_download only
    // confirms it. (The mirror mode that wants true asynchrony is refused
    // by this backend's init in D1.)
    collect_download();
    if (g_pending.busy) return false;
    flush_all();
    if (g_live) hw::live_position(static_cast<std::uint32_t>(g_commands.size())), hw::live_reader(offset, static_cast<std::uint64_t>(offset) + bytes);
    if (g_scale != 1) dispatch_linear(kResolve, bytes / 4, push_params({offset / 4}));
    submit();
    g_pending.memory = memory;
    g_pending.offset = offset;
    g_pending.bytes = bytes;
    g_pending.serial = serial;
    g_pending.busy = true;
    g_pending.ready = true;
    read_back(g_scale == 1 ? g_vram : g_scratch, bytes, memory + offset, offset);
    return true;
}

#else
bool download_async(std::uint8_t *memory, std::uint32_t offset, std::uint32_t bytes, std::uint32_t serial) {
    collect_download();
    if (g_pending.busy) return false;
    if (g_pending.capacity < bytes) {
        if (g_pending.buffer) wgpuBufferRelease(g_pending.buffer);
        g_pending.capacity = bytes;
        g_pending.buffer = make_buffer(bytes, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    }
    flush_all();
    if (g_live) hw::live_position(static_cast<std::uint32_t>(g_commands.size())), hw::live_reader(offset, static_cast<std::uint64_t>(offset) + bytes);
    if (g_scale != 1) dispatch_linear(kResolve, bytes / 4, push_params({offset / 4}));
    submit();
    post::drain();
    wt::Scope s(wt::kCopy);
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    wgpuCommandEncoderCopyBufferToBuffer(enc, g_scale == 1 ? g_vram : g_scratch, offset, g_pending.buffer, 0, bytes);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    g_pending.memory = memory;
    g_pending.offset = offset;
    g_pending.bytes = bytes;
    g_pending.serial = serial;
    g_pending.busy = true;
    WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *, void *) {
        if (status == WGPUMapAsyncStatus_Success) g_pending.ready = true;
        else g_pending.busy = false;
    };
    wgpuBufferMapAsync(g_pending.buffer, WGPUMapMode_Read, 0, bytes, cb);
    return true;
}

#endif  // PS2_DEKO
#ifdef PS2_DEKO
bool finish_download(std::uint32_t serial) {
    if (!g_pending.busy || g_pending.serial != serial) return false;
    const bool done = g_pending.ready;  // the bytes were placed by download_async itself
    collect_download();
    return done;
}

#else
bool finish_download(std::uint32_t serial) {
    if (!g_pending.busy || g_pending.serial != serial) return false;
    const bool diagnose = readback_log_enabled();
    const auto started = diagnose ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    wt::Scope s(wt::kWait);
    while (g_pending.busy && !g_pending.ready) pump();
    if (diagnose && log_slow_readback(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count())) std::fprintf(stderr, "[readback] async frame %llu serial %u bytes %u: wait %.3f ms\n",
        static_cast<unsigned long long>(frame_count()), serial, g_pending.bytes,
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
    const bool done = g_pending.ready;
    collect_download();
    return done;
}

#endif  // PS2_DEKO
void download(std::uint8_t *memory, std::uint32_t offset, std::uint32_t bytes) {
    flush_all();
    if (g_live) hw::live_position(static_cast<std::uint32_t>(g_commands.size())), hw::live_reader(offset, static_cast<std::uint64_t>(offset) + bytes);
    if (g_scale == 1) {
        submit();
        read_back(g_vram, bytes, memory + offset, offset);
        return;
    }
    dispatch_linear(kResolve, bytes / 4, push_params({offset / 4}));
    submit();
    read_back(g_scratch, bytes, memory + offset, offset);
}

void read_state(std::vector<std::uint32_t> &vram, std::uint32_t &scale, std::vector<std::uint32_t> &clut) {
    flush_all();
    if (g_live) hw::live_position(static_cast<std::uint32_t>(g_commands.size())), hw::live_reader(0, kMemorySize);  // states are the judge: everything the card holds goes back first
    submit();
    scale = g_scale;
    vram.resize(static_cast<std::size_t>(kMemorySize / 4) * g_scale * g_scale);
    read_back(g_vram, vram.size() * 4, vram.data());
    clut.resize(kClutEntries);
    read_back(g_clut, kClutEntries * 4, clut.data(), static_cast<std::uint64_t>(g_clut_slot) * kClutEntries * 4);
}

void write_state(const std::vector<std::uint32_t> &vram, std::uint32_t scale, const std::vector<std::uint32_t> &clut) {
    wait_idle();
    if (stat::g_on) stat::state_loaded();
    if (hwcache::g_on) hwcache::state_loaded();
    dec_reset();  // memory and palette are new: nothing kept is valid
    const std::size_t words = kMemorySize / 4;
    const std::uint32_t from = scale * scale, to = g_scale * g_scale;
    // A page counts as drawn by the GS when its samples differ within a texel; one that is the same in all of them was uploaded (or
    // is flat, which reads the same either way).
    std::fill(std::begin(g_rendered), std::end(g_rendered), false);
    if (from == to && to > 1 && vram.size() == words * to)
        for (std::size_t page = 0; page < 512; ++page)
            for (std::size_t w = page * 2048; w < (page + 1) * 2048 && !g_rendered[page]; ++w)
                for (std::uint32_t k = 1; k < to; ++k)
                    if (vram[w * to + k] != vram[w * to]) {
                        g_rendered[page] = true;
                        break;
                    }
    if (from == to && vram.size() == words * to) {
#ifdef PS2_DEKO
        std::memcpy(g_vram->cpu, vram.data(), vram.size() * 4);
#else
        wgpuQueueWriteBuffer(g_queue, g_vram, 0, vram.data(), vram.size() * 4);
#endif
    } else {
        std::vector<std::uint32_t> layers(words * to);
        for (std::size_t w = 0; w < words; ++w)
            for (std::uint32_t k = 0; k < to; ++k) layers[w * to + k] = vram[w * from];
#ifdef PS2_DEKO
        std::memcpy(g_vram->cpu, layers.data(), layers.size() * 4);
#else
        wgpuQueueWriteBuffer(g_queue, g_vram, 0, layers.data(), layers.size() * 4);
#endif
    }
    if (clut.size() >= kClutEntries)
#ifdef PS2_DEKO
        std::memcpy(g_clut->cpu + static_cast<std::uint64_t>(g_clut_slot) * kClutEntries * 4, clut.data(), kClutEntries * 4);
#else
        wgpuQueueWriteBuffer(g_queue, g_clut, static_cast<std::uint64_t>(g_clut_slot) * kClutEntries * 4, clut.data(), kClutEntries * 4);
#endif
    if (g_live) hw::pal_state(from == to && to == 1 && vram.size() == words ? vram.data() : nullptr, vram.size());
    if (g_live) hw::live_state_loaded();  // memory is the truth: the card's pictures are dropped, nothing is written back
    wait_idle();
}

void stats() {
    if (g_mode == Mode::off) return;
    if (g_live) hw::live_stats();
    if (tiles::owner()) finish_tiles(true);  // the lists of the batches that were flushed but not submitted yet count in the fingerprint below; not from the emulation thread,
                                             // which calls this at the end of a run while the window thread may still be placing jobs (a crash at the end, 2026-11-11)
    tiles::report();
    stat::report();
    hwcache::report();
    std::fprintf(stderr, "[gpu] %llu submits, dispatches:", static_cast<unsigned long long>(g_submits));
    for (int i = 0; i < kPipelines; ++i) std::fprintf(stderr, " %s %llu", kEntryPoints[i], static_cast<unsigned long long>(g_dispatches[i]));
    std::fprintf(stderr, "\n");
    std::fprintf(stderr, "[gpu] mipmaps: %llu setups (%llu shapes) read levels above 0, %llu setups (%llu shapes) only pick the filter per pixel\n",
                 static_cast<unsigned long long>(g_mip_setups), static_cast<unsigned long long>(g_mip_shapes), static_cast<unsigned long long>(g_filter_setups),
                 static_cast<unsigned long long>(g_filter_shapes));
}

#ifdef PS2_DEKO
// No surface in v1 (DEKO-PLAN Decision 6): gs.cpp's present() asks
// has_surface() first and falls back to the display() readback, which the
// SDL window presents exactly as it does for the software renderer.
// D4 native present (PS2_DEKO_PRESENT=1, the celosia-nx shape): a deko3d swapchain on the Switch's default NWindow. The
// picture goes from the scratch buffer into a stage image and is blitted (2D engine, linear filter, letterboxed) into the
// acquired swapchain image on the same queue, then presented: no GPU drain, no CPU readback, no SDL/GL upload. The window
// side (host/window.cpp) lets SDL's EGL surface go first, so the NWindow is free. Without the key nothing here is made.
extern "C" std::uint32_t nwindowSetDimensions(void *nw, std::uint32_t width, std::uint32_t height);  // libnx (Result)
namespace dpres {
constexpr std::uint32_t kImages = 3, kW = 1280, kH = 720;
DkMemBlock g_sc_mem = nullptr;
DkImage g_images[kImages];
DkSwapchain g_swapchain = nullptr;
DkMemBlock g_stage_mem = nullptr;
DkImage g_stage;
std::uint32_t g_stage_w = 0, g_stage_h = 0;
DkMemBlock g_ov_img_mem = nullptr;
DkImage g_ov_img;
DkBuf g_ov_buf;
std::uint32_t g_ov_w = 0, g_ov_h = 0, g_ov_x = 0, g_ov_y = 0, g_ov_cap_w = 0, g_ov_cap_h = 0;
bool g_ov_on = false;
std::uint64_t g_presents = 0, g_halved = 0;

bool layout(DkImageLayout &out, std::uint32_t w, std::uint32_t h, std::uint32_t flags, DkImageFormat format) {
    DkImageLayoutMaker lm;
    dkImageLayoutMakerDefaults(&lm, g_device);
    lm.flags = flags;
    lm.format = format;
    lm.dimensions[0] = w;
    lm.dimensions[1] = h;
    dkImageLayoutInitialize(&out, &lm);
    return true;
}

// One image in a block of its own (replaced when the size changes; the queue is idled first, a list may still use it).
bool make_image(DkImage &img, DkMemBlock &mem, std::uint32_t w, std::uint32_t h, std::uint32_t flags, DkImageFormat format) {
    DkImageLayout l;
    layout(l, w, h, flags, format);
    const std::uint64_t align = dkImageLayoutGetAlignment(&l);
    const std::uint64_t size = (dkImageLayoutGetSize(&l) + align - 1) & ~(align - 1);
    if (mem) {
        dkQueueWaitIdle(g_queue);
        dkMemBlockDestroy(mem);
        mem = nullptr;
    }
    mem = deko::make_mem(size, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
    if (!mem) return false;
    dkImageInitialize(&img, &l, mem, 0);
    return true;
}

bool ensure_stage(std::uint32_t w, std::uint32_t h) {
    if (g_stage_mem && g_stage_w == w && g_stage_h == h) return true;
    // RGBX: the copy ignores the PS2 alpha and the blit out of it writes 1.0, so the shown layer is opaque.
    if (!make_image(g_stage, g_stage_mem, w, h, DkImageFlags_Usage2DEngine, DkImageFormat_RGBX8_Unorm)) return false;
    g_stage_w = w;
    g_stage_h = h;
    return true;
}
}  // namespace dpres

bool attach_surface(const SurfaceTarget &target) {
    if (target.kind != SurfaceTarget::Nx || !target.surface || !g_device || !g_queue || dpres::g_swapchain) return false;
    nwindowSetDimensions(target.surface, dpres::kW, dpres::kH);
    DkImageLayout l;
    dpres::layout(l, dpres::kW, dpres::kH, DkImageFlags_UsageRender | DkImageFlags_UsagePresent | DkImageFlags_Usage2DEngine, DkImageFormat_RGBA8_Unorm);
    const std::uint64_t align = dkImageLayoutGetAlignment(&l);
    const std::uint64_t size = (dkImageLayoutGetSize(&l) + align - 1) & ~(align - 1);
    dpres::g_sc_mem = deko::make_mem(size * dpres::kImages, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image | DkMemBlockFlags_ZeroFillInit);
    if (!dpres::g_sc_mem) {
        std::fprintf(stderr, "[gpu-deko] [dpresent] swapchain memory allocation failed: presenting through SDL\n");
        return false;
    }
    DkImage const *images[dpres::kImages];
    for (std::uint32_t i = 0; i < dpres::kImages; ++i) {
        dkImageInitialize(&dpres::g_images[i], &l, dpres::g_sc_mem, static_cast<std::uint32_t>(i * size));
        images[i] = &dpres::g_images[i];
    }
    DkSwapchainMaker sm;
    dkSwapchainMakerDefaults(&sm, g_device, target.surface, images, dpres::kImages);
    dpres::g_swapchain = dkSwapchainCreate(&sm);
    if (!dpres::g_swapchain) {
        dkMemBlockDestroy(dpres::g_sc_mem);
        dpres::g_sc_mem = nullptr;
        std::fprintf(stderr, "[gpu-deko] [dpresent] dkSwapchainCreate failed: presenting through SDL\n");
        return false;
    }
    dkSwapchainSetSwapInterval(dpres::g_swapchain, 1);
    std::fprintf(stderr, "[gpu-deko] [dpresent] deko3d swapchain up: %u images %ux%u, presenting natively (no readback, no SDL)\n", dpres::kImages, dpres::kW, dpres::kH);
    return true;
}
void resize_surface(std::uint32_t, std::uint32_t) {}
void note_surface_window(void *, std::uint32_t, std::uint32_t) {}  // the Android surface lifecycle is the wgpu presenter's; this backend's window is the console's own
bool has_surface() { return dpres::g_swapchain != nullptr; }

#else
void configure_surface() {
    post::drain();  // no present of the old swap chain may be in flight
    if (!g_surface) return;  // surfaceless (the Android lifecycle, below): the size stands recorded in g_surface_width/height, and the surface is configured when it is remade
    WGPUSurfaceConfiguration config = WGPU_SURFACE_CONFIGURATION_INIT;
    config.device = g_device;
    config.format = g_surface_format;
    config.usage = WGPUTextureUsage_RenderAttachment;
    config.width = std::max(g_surface_width, 1u);
    config.height = std::max(g_surface_height, 1u);
    config.presentMode = g_present_mode;
    config.alphaMode = WGPUCompositeAlphaMode_Auto;
#if !defined(__EMSCRIPTEN__) && !defined(PS2_WGPU_DAWN)
    WGPUSurfaceConfigurationExtras extras = {};  // a wgpu-native chain: the frame-latency wish; Dawn's surface configuration has no such chain
    if (g_frame_latency) {
        extras.chain.sType = static_cast<WGPUSType>(WGPUSType_SurfaceConfigurationExtras);
        extras.desiredMaximumFrameLatency = g_frame_latency;
        config.nextInChain = &extras.chain;
    }
#endif
    wgpuSurfaceConfigure(g_surface, &config);
}

const char *present_mode_name(WGPUPresentMode mode) {
    switch (mode) {
    case WGPUPresentMode_Fifo: return "Fifo";
    case WGPUPresentMode_FifoRelaxed: return "FifoRelaxed";
    case WGPUPresentMode_Immediate: return "Immediate";
    case WGPUPresentMode_Mailbox: return "Mailbox";
    default: return "?";
    }
}

#ifdef __ANDROID__
void note_surface_attached(void *native);  // the Android lifecycle's bookkeeping for a surface made here (defined with the lifecycle, below)
#endif

// Takes the overlay's GPU objects down whole (a surface remake whose format is not the one its
// pipeline was built for). set_overlay remakes everything on the next panel: make_overlay_pipeline
// for the pipeline and rect, its capacity branch for the pixels and the group.
void drop_overlay_pipeline() {
    if (g_overlay.group) wgpuBindGroupRelease(g_overlay.group), g_overlay.group = nullptr;
    if (g_overlay.pipeline) wgpuRenderPipelineRelease(g_overlay.pipeline), g_overlay.pipeline = nullptr;
    if (g_overlay.layout) wgpuBindGroupLayoutRelease(g_overlay.layout), g_overlay.layout = nullptr;
    if (g_overlay.pixels) wgpuBufferRelease(g_overlay.pixels), g_overlay.pixels = nullptr;
    if (g_overlay.rect) wgpuBufferRelease(g_overlay.rect), g_overlay.rect = nullptr;
    g_overlay.capacity = 0;
    g_overlay.on = false;
}

// Makes (or remakes) the surface on the target's window: the surface object, the format and present
// mode the capabilities offer, the configure, and the blit pipeline that puts the painter's picture
// into the swap chain. attach_surface calls it for the first surface; the Android lifecycle calls it
// again when the window under the running game was replaced. Blit objects from an earlier surface go
// first, and if the new surface's format is not the one the overlay's pipeline was built for, the
// overlay is dropped whole (set_overlay remakes it for the next panel).
bool build_surface(const SurfaceTarget &target) {
    post::drain();
    if (g_surface) wgpuSurfaceRelease(g_surface), g_surface = nullptr;
    if (g_blit_group) wgpuBindGroupRelease(g_blit_group), g_blit_group = nullptr;
    if (g_blit) wgpuRenderPipelineRelease(g_blit), g_blit = nullptr;
    if (g_blit_params) wgpuBufferRelease(g_blit_params), g_blit_params = nullptr;
    WGPUSurfaceDescriptor sd = WGPU_SURFACE_DESCRIPTOR_INIT;
#ifdef __EMSCRIPTEN__
    WGPUEmscriptenSurfaceSourceCanvasHTMLSelector canvas = WGPU_EMSCRIPTEN_SURFACE_SOURCE_CANVAS_HTML_SELECTOR_INIT;
    canvas.selector = view(target.selector ? target.selector : "#canvas");
    sd.nextInChain = &canvas.chain;
#elif defined(_WIN32)
    WGPUSurfaceSourceWindowsHWND hwnd = WGPU_SURFACE_SOURCE_WINDOWS_HWND_INIT;
    if (target.kind != SurfaceTarget::Win32) return false;
    hwnd.hinstance = target.display;
    hwnd.hwnd = target.surface;
    sd.nextInChain = &hwnd.chain;
#elif defined(__APPLE__)
    if (target.kind != SurfaceTarget::Metal || !target.surface) return false;
    WGPUSurfaceSourceMetalLayer metal = WGPU_SURFACE_SOURCE_METAL_LAYER_INIT;
    metal.layer = target.surface;
    sd.nextInChain = &metal.chain;
#elif defined(__ANDROID__)
    if (target.kind != SurfaceTarget::Android || !target.surface) {
        std::fprintf(stderr, "[gpu] attach_surface: target kind is %d, native window %s\n", static_cast<int>(target.kind), target.surface ? "given" : "null");  // surface-probe, as above
        return false;
    }
    WGPUSurfaceSourceAndroidNativeWindow android = WGPU_SURFACE_SOURCE_ANDROID_NATIVE_WINDOW_INIT;
    android.window = target.surface;
    sd.nextInChain = &android.chain;
#else
    WGPUSurfaceSourceXlibWindow xlib = WGPU_SURFACE_SOURCE_XLIB_WINDOW_INIT;
    WGPUSurfaceSourceWaylandSurface wayland = WGPU_SURFACE_SOURCE_WAYLAND_SURFACE_INIT;
    if (target.kind == SurfaceTarget::X11) {
        xlib.display = target.display;
        xlib.window = target.window;
        sd.nextInChain = &xlib.chain;
    } else if (target.kind == SurfaceTarget::Wayland) {
        wayland.display = target.display;
        wayland.surface = target.surface;
        sd.nextInChain = &wayland.chain;
    } else {
        return false;
    }
#endif
    g_surface = wgpuInstanceCreateSurface(g_instance, &sd);
    if (!g_surface) {
#ifdef __ANDROID__
        std::fprintf(stderr, "[gpu] attach_surface: wgpuInstanceCreateSurface returned null\n");  // surface-probe, as above
#endif
        return false;
    }
#ifdef __ANDROID__
    std::fprintf(stderr, "[gpu] attach_surface: surface created, target %ux%u\n", target.width, target.height);  // surface-probe, as above
#endif
    WGPUSurfaceCapabilities caps = WGPU_SURFACE_CAPABILITIES_INIT;
    const WGPUStatus caps_status = wgpuSurfaceGetCapabilities(g_surface, g_adapter, &caps);
    if (caps_status != WGPUStatus_Success || !caps.formatCount) {
#ifdef __ANDROID__
        std::fprintf(stderr, "[gpu] attach_surface: surface capabilities status %d, %zu formats offered\n", static_cast<int>(caps_status), caps.formatCount);  // surface-probe, as above
#endif
        wgpuSurfaceRelease(g_surface);
        g_surface = nullptr;
        return false;
    }
    g_surface_format = caps.formats[0];
    for (std::size_t i = 0; i < caps.formatCount; ++i)
        if (caps.formats[i] == WGPUTextureFormat_BGRA8Unorm || caps.formats[i] == WGPUTextureFormat_RGBA8Unorm) {
            g_surface_format = caps.formats[i];
            break;
        }
    g_present_mode = WGPUPresentMode_Fifo;
    for (const WGPUPresentMode wanted : {WGPUPresentMode_Immediate, WGPUPresentMode_Mailbox})
        for (std::size_t i = 0; i < caps.presentModeCount; ++i)
            if (caps.presentModes[i] == wanted) g_present_mode = wanted;
    // PS2_PRESENT_MODE=fifo, relaxed, mailbox or immediate asks for one mode (when the surface offers it); PS2_FRAME_LATENCY=1..8 sets how many
    // pictures the swap chain keeps in flight. Both are for experiments (docs/speed.md); the log line below says what is used.
    if (std::string want = os::env("PS2_PRESENT_MODE"); !want.empty()) {
        for (char &c : want) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const WGPUPresentMode asked = want == "fifo" ? WGPUPresentMode_Fifo : want == "relaxed" ? WGPUPresentMode_FifoRelaxed : want == "mailbox" ? WGPUPresentMode_Mailbox : want == "immediate" ? WGPUPresentMode_Immediate : WGPUPresentMode_Undefined;
        bool offered = false;
        for (std::size_t i = 0; i < caps.presentModeCount; ++i) offered |= caps.presentModes[i] == asked;
        if (offered) g_present_mode = asked;
        else std::fprintf(stderr, "[gpu] PS2_PRESENT_MODE=%s is not fifo, relaxed, mailbox or immediate, or this surface does not offer it: ignored\n", want.c_str());
    }
    if (const int latency = std::atoi(os::env("PS2_FRAME_LATENCY").c_str()); latency >= 1 && latency <= 8) g_frame_latency = static_cast<std::uint32_t>(latency);
    {
        std::string offers;
        for (std::size_t i = 0; i < caps.presentModeCount; ++i) offers += std::string(i ? ", " : "") + present_mode_name(caps.presentModes[i]);
        std::fprintf(stderr, "[gpu] presenting with %s (the surface offers %s), frame latency %s\n", present_mode_name(g_present_mode), offers.c_str(),
                     g_frame_latency ? std::to_string(g_frame_latency).c_str() : "default");
    }
    wgpuSurfaceCapabilitiesFreeMembers(caps);
    g_surface_width = target.width;
    g_surface_height = target.height;
    configure_surface();

    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = view(kBlitShader);
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &source.chain;
    WGPUShaderModule module = wgpuDeviceCreateShaderModule(g_device, &md);
    WGPUBindGroupLayoutEntry le[2] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    le[0].binding = 0;
    le[0].visibility = WGPUShaderStage_Fragment;
    le[0].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    le[1].binding = 1;
    le[1].visibility = WGPUShaderStage_Fragment;
    le[1].buffer.type = WGPUBufferBindingType_Uniform;
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 2;
    ld.entries = le;
    WGPUBindGroupLayout layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &layout;
    WGPUPipelineLayout pipeline_layout = wgpuDeviceCreatePipelineLayout(g_device, &pld);
    WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
    color.format = g_surface_format;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = module;
    fragment.entryPoint = view("fs");
    fragment.targetCount = 1;
    fragment.targets = &color;
    WGPURenderPipelineDescriptor rd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    rd.layout = pipeline_layout;
    rd.vertex.module = module;
    rd.vertex.entryPoint = view("vs");
    rd.fragment = &fragment;
    g_blit = wgpuDeviceCreateRenderPipeline(g_device, &rd);
    wgpuShaderModuleRelease(module);
    wgpuPipelineLayoutRelease(pipeline_layout);
    g_blit_params = make_buffer(32, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    WGPUBindGroupEntry be[2] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
    be[0].binding = 0;
    be[0].buffer = g_scratch;
    be[0].size = WGPU_WHOLE_SIZE;
    be[1].binding = 1;
    be[1].buffer = g_blit_params;
    be[1].size = 32;
    WGPUBindGroupDescriptor bd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    bd.layout = layout;
    bd.entryCount = 2;
    bd.entries = be;
    g_blit_group = wgpuDeviceCreateBindGroup(g_device, &bd);
    wgpuBindGroupLayoutRelease(layout);
    g_blit_format = g_surface_format;
    if (g_overlay.pipeline && g_overlay_format != g_surface_format) drop_overlay_pipeline();
#ifdef __ANDROID__
    if (!g_blit) std::fprintf(stderr, "[gpu] attach_surface: the surface blit pipeline did not build\n");  // surface-probe, as above
#endif
    return g_blit != nullptr;
}

bool attach_surface(const SurfaceTarget &target) {
    if (g_mode != Mode::primary || !g_device) {
#ifdef __ANDROID__
        std::fprintf(stderr, "[gpu] attach_surface: mode is %d, device %s\n", static_cast<int>(g_mode), g_device ? "up" : "null");  // surface-probe: the attach's steps say why they stopped
#endif
        return false;
    }
    if (!build_surface(target)) return false;
    g_surface_presenter = true;
#ifdef __ANDROID__
    note_surface_attached(target.surface);
#endif
    return true;
}

void resize_surface(std::uint32_t width, std::uint32_t height) {
    if (width == g_surface_width && height == g_surface_height) return;
    g_surface_width = width;
    g_surface_height = height;
    if (g_surface) configure_surface();  // surfaceless (the Android lifecycle): the size stands recorded, and the remake configures with it
}

bool has_surface() { return g_surface_presenter; }

// PS2_PRESENT_LOG=1: once a second, where the window thread spent its time handing pictures to the screen (milliseconds per picture).
// "acquire" is the wait for the next picture of the swap chain: it is long when the graphics chip is still busy with the earlier ones.
#endif  // PS2_DEKO
#ifndef PS2_DEKO
struct PresentLog {
    using Clock = std::chrono::steady_clock;
    bool report = std::getenv("PS2_PRESENT_LOG") != nullptr;
    bool split = std::getenv("PS2_FRAME_SPLIT") != nullptr;  // the frame split (host/window.cpp) wants the steps too, for its acquire totals
    bool on = report || split || ps2::hitch::on();  // PS2_HITCH_LOG times the steps of every picture too
    Clock::time_point since = Clock::now(), mark = since;
    double flush = 0, acquire = 0, submit = 0, present = 0;
    std::uint32_t pictures = 0;
    void lap(double &into) {
        const auto now = Clock::now();
        into += std::chrono::duration<double, std::milli>(now - mark).count();
        mark = now;
    }
    void picture() {
        if (!report) return;
        ++pictures;
        const auto now = Clock::now();
        const double seconds = std::chrono::duration<double>(now - since).count();
        if (seconds < 1.0) return;
        std::fprintf(stderr, "[present] %u pictures in %.2f s; per picture: flush %.2f ms, acquire %.2f ms, submit %.2f ms, present %.2f ms (%s)\n", pictures, seconds,
                     flush / pictures, acquire / pictures, submit / pictures, present / pictures, present_mode_name(g_present_mode));
        since = now;
        flush = acquire = submit = present = 0;
        pictures = 0;
    }
};

// Getting the next picture of the swap chain can block: on NVIDIA with Wayland the driver waits for the compositor to give a buffer back.
// wgpu-native (wgpu-core, FRAME_TIMEOUT_MS) waits at most 1 s inside and then answers Timeout; Outdated and Lost mean the swap chain has
// to be made again; Error means it is not configured; Occluded (Metal only) means the window is covered and nothing was acquired.
// A picture that did not come is dropped (the game goes on, the screen keeps the old picture); the swap chain is made again only for
// Outdated, Lost and Error, or after kTimeoutsBeforeReconfigure Timeouts in a row. Every problem (and every wait over kSlowMs) leaves a
// line in the log: the first 20, then every 100th.
constexpr double kSlowMs = 500.0;
constexpr unsigned kTimeoutsBeforeReconfigure = 3;

const char *acquire_status_name(unsigned status) {
    switch (status) {
    case WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal: return "SuccessOptimal";
    case WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal: return "SuccessSuboptimal";
    case WGPUSurfaceGetCurrentTextureStatus_Timeout: return "Timeout";
    case WGPUSurfaceGetCurrentTextureStatus_Outdated: return "Outdated";
    case WGPUSurfaceGetCurrentTextureStatus_Lost: return "Lost";
    case WGPUSurfaceGetCurrentTextureStatus_Error: return "Error";
#if !defined(__EMSCRIPTEN__) && !defined(PS2_WGPU_DAWN)
    case WGPUSurfaceGetCurrentTextureStatus_Occluded: return "Occluded";  // a wgpu-native status; Dawn's enum has no Occluded
#endif
    default: return "unknown";
    }
}

// Notes one acquire (status and how long it took); returns true when the swap chain should be configured again.
bool note_acquire(unsigned status, double ms) {
    static unsigned problems = 0, timeouts_in_row = 0;
    const bool success = status == WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal || status == WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal;
    timeouts_in_row = status == WGPUSurfaceGetCurrentTextureStatus_Timeout ? timeouts_in_row + 1 : 0;
    bool reconfigure = false;
    if (!success) {
        reconfigure = status != WGPUSurfaceGetCurrentTextureStatus_Timeout
#if !defined(__EMSCRIPTEN__) && !defined(PS2_WGPU_DAWN)
                      && status != WGPUSurfaceGetCurrentTextureStatus_Occluded
#endif
                      ;
        if (timeouts_in_row >= kTimeoutsBeforeReconfigure) {
            reconfigure = true;
            timeouts_in_row = 0;
        }
    }
    if (!success || ms > kSlowMs) {
        if (problems < 20 || problems % 100 == 0)
            std::fprintf(stderr, "[present] getting the next screen picture: status %s after %.0f ms (problem %u)%s%s\n", acquire_status_name(status), ms, problems + 1,
                         success ? "" : ": this picture is dropped", reconfigure ? ", the swap chain is made again" : "");
        ++problems;
    }
#ifdef __ANDROID__
    if (status == WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal) {
        // On Android a suboptimal picture is the steady state, not a fault (the surface's rotation never
        // matches the compositor's): it is logged, throttled like the problems, and the swap chain is
        // never remade for it. (Above, success already keeps it from counting as a problem.)
        static unsigned suboptimal = 0;
        if (suboptimal < 20 || suboptimal % 100 == 0)
            std::fprintf(stderr, "[present] getting the next screen picture: status SuccessSuboptimal after %.0f ms (suboptimal %u): the picture is shown, the swap chain is not remade\n", ms, suboptimal + 1);
        ++suboptimal;
    }
#endif
    return reconfigure;
}

#ifdef __ANDROID__
// --- the Android surface lifecycle ---
// Android takes the native window away under a running app (pause, rotation, a surface change) and
// hands back a different one; a wgpu surface made on the old window is dead from that moment, and no
// in-place reconfigure revives it. The shape follows the surveyed Android ports (the SafeHouse
// survey, Dec 28): the platform side watches the window, the presenter polls. The host reports the
// native window SDL currently holds on every window tick (note_surface_window, through window.cpp);
// the poll at the head of every present compares it with the window the live surface was made from.
// A report of no window at all (SDL holds none between a surface's destruction and the next one's
// creation) drops the surface too: the presenter stays surfaceless until a window is reported again.
// A changed window (or an acquire that answers Outdated, Lost or Error) drops the surface; while
// there is none, presents draw and submit as usual and only the screen misses the pictures — the
// game never waits on a surface. A dead surface is remade from the host's current window, retried
// at most every so many presents (30 after a failure, doubling to 600), counted in presents like
// the surveyed ports count frames.
void *g_surface_native = nullptr;        // the ANativeWindow the live surface was made from
void *g_host_native = nullptr;           // the newest native window the host reported
std::uint32_t g_host_width = 0, g_host_height = 0;  // and its size, for the remake's target
bool g_surface_dead = false;             // the surface is gone (or its window was replaced)
unsigned g_surface_retry = 0;            // presents to wait before the next remake attempt
unsigned g_surface_backoff = 30;         // the wait after a failed remake, doubling to the cap
constexpr unsigned kSurfaceBackoffMax = 600;
std::uint64_t g_surface_pictures = 0;    // pictures the live surface has actually shown; a remake that never shows one was made on a dead window

void drop_surface() {
    if (!g_surface) return;
    post::drain();  // no present of the old swap chain may be in flight
    wgpuSurfaceRelease(g_surface);
    g_surface = nullptr;
}

void surface_lost(const char *why) {
    if (!g_surface && g_surface_dead) return;  // already mourned
    drop_surface();
    g_surface_native = nullptr;
    g_surface_dead = true;
    if (g_surface_pictures == 0) {
        // This surface never showed a picture: the remake was made on a window that was already dead
        // (a resume can hand over a window whose surface is gone before its first picture is asked
        // for). Remaking on that same window at once, forever, is the black-screen loop of Dec 29:
        // generations 3 to 510, every first acquire answering Error, the game running on unseen.
        // Wait the remake backoff out instead, and lengthen it the way a failed remake does; a
        // different window reported by the host clears the wait (note_surface_window).
        g_surface_retry = g_surface_backoff;
        g_surface_backoff = std::min(g_surface_backoff * 2, 120u);  // two seconds at most: somebody is looking at a black screen
    } else {
        g_surface_retry = 0;  // the first remake is tried at the next present
        g_surface_backoff = 30;
    }
    std::fprintf(stderr, "[gpu] the surface is gone (%s): the game goes on without presenting until the window is back\n", why);
}

void surface_shown() {
    if (g_surface_pictures++ == 0) g_surface_backoff = 30;  // a live window: the next loss starts from the short wait again
}

void surface_poll() {
    if (!g_surface_presenter) return;
    if (g_surface && g_host_native != g_surface_native) {
        surface_lost(g_host_native ? "the window was replaced" : "the window is gone");
        g_surface_retry = 0;  // the wait is for trying the same window again; the next one gets its chance at once
        g_surface_backoff = 30;
    }
    if (!g_surface_dead) return;
    if (!g_host_native) return;  // no window yet: stay surfaceless
    if (g_surface_retry) {
        --g_surface_retry;
        return;
    }
    SurfaceTarget target{};
    target.kind = SurfaceTarget::Android;
    target.surface = g_host_native;
    target.width = g_host_width ? g_host_width : g_surface_width;
    target.height = g_host_height ? g_host_height : g_surface_height;
    if (build_surface(target)) {
        g_surface_native = g_host_native;
        g_surface_dead = false;
        g_surface_pictures = 0;  // the wait stays as long as it has grown until a picture is really shown (surface_shown)
        std::fprintf(stderr, "[gpu] the surface is remade for the new window (generation %llu, %ux%u): presenting again\n",
                     static_cast<unsigned long long>(++g_surface_generation), target.width, target.height);
    } else {
        g_surface_retry = g_surface_backoff;
        std::fprintf(stderr, "[gpu] remaking the surface failed: trying again in %u presents\n", g_surface_backoff);
        g_surface_backoff = std::min(g_surface_backoff * 2, kSurfaceBackoffMax);
    }
}

void note_surface_attached(void *native) {
    g_surface_native = native;
    g_host_native = native;
    g_surface_dead = false;
    g_surface_pictures = 0;
    std::fprintf(stderr, "[gpu] surface generation %llu\n", static_cast<unsigned long long>(++g_surface_generation));
}
#endif  // __ANDROID__

void note_surface_window(void *native, std::uint32_t width, std::uint32_t height) {
#ifdef __ANDROID__
    if (native != g_host_native && g_surface_dead) g_surface_retry = 0;  // a different window than the one that died: try it at the next present, do not sit out the backoff
    g_host_native = native;
    g_host_width = width;
    g_host_height = height;
#else
    (void)native, (void)width, (void)height;
#endif
}

// PS2_PRESENT_FAKE=<status>:<n> (a test aid) makes every n-th picture answer with that status number (3 Timeout, 4 Outdated, 5 Lost,
// 6 Error) without asking the driver, to check the handling above. Status 0 stands still for 12 s inside the wait instead (a stuck
// driver: the watchdog must say where the window thread is) and then asks the driver as usual.
struct FakeStatus {
    unsigned status = 0, every = 0, count = 0;
    FakeStatus() {
        if (const char *t = std::getenv("PS2_PRESENT_FAKE")) std::sscanf(t, "%u:%u", &status, &every);
    }
    bool hit() { return every && ++count % every == 0; }
};

// The parameters of the display kernel (gs.wgsl): the picture of the main read circuit, where to put it in the scratch buffer, and the
// rectangle of the second read circuit that goes over it (all zero when there is none).
// The display kernel's work: the picture comes from a card target when one holds it current, else from memory (after what the card holds newer there is written back).
#endif  // !PS2_DEKO
void push_display(const DisplaySource &src, std::uint32_t scratch_at, std::uint32_t param) {
    if (g_live) {
        const DisplayOverlay &o = src.overlay;
        hw::live_position(static_cast<std::uint32_t>(g_commands.size()));
        const std::uint32_t words[19] = {src.fbp, src.fbw, src.psm, src.dbx, src.dby, src.width, src.height, src.halved ? 1u : 0u, scratch_at,
                                         o.active ? 1u : 0u, o.fbp, o.fbw, o.psm, o.dbx, o.dby, static_cast<std::uint32_t>(o.x), static_cast<std::uint32_t>(o.y), o.width, o.height};
        const hw::LiveDisplay d{src.fbp, src.fbw, src.psm, src.dbx, src.dby, src.width, src.height, scratch_at, src.halved, o.active};
        if (hw::live_display(d, words, 19)) return;
        const int rows = src.halved ? static_cast<int>((src.height + 1) / 2) : static_cast<int>(src.height);
        const Range r = pages(src.fbp, src.fbw, src.psm, static_cast<int>(src.dbx), static_cast<int>(src.dby), static_cast<int>(src.dbx + src.width) - 1, static_cast<int>(src.dby) + rows - 1);
        hw::live_reader(r.lo, r.hi);
        if (o.active) {
            const Range q = pages(o.fbp, o.fbw, o.psm, static_cast<int>(o.dbx), static_cast<int>(o.dby), static_cast<int>(o.dbx + o.width) - 1, static_cast<int>(o.dby + o.height) - 1);
            hw::live_reader(q.lo, q.hi);
        }
    }
    g_commands.push_back({kDisplay, (src.width * g_scale + 7) / 8, (src.height * g_scale + 7) / 8, param});
}

std::uint32_t display_params(const DisplaySource &src, std::uint32_t scratch_at) {
    const DisplayOverlay &o = src.overlay;
    return push_params({src.fbp, src.fbw, src.psm, src.dbx, src.dby, src.width, src.height, src.halved ? 1u : 0u, scratch_at,
                        o.active ? 1u : 0u, o.fbp, o.fbw, o.psm, o.dbx, o.dby, static_cast<std::uint32_t>(o.x), static_cast<std::uint32_t>(o.y), o.width, o.height});
}

#ifdef PS2_DEKO
bool present(const DisplaySource &src) {
    if (!dpres::g_swapchain) return false;
    const bool presentlog = g_presentlog_enabled;
    const auto t_from = presentlog ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    flush_all();
    const auto t_flushed = presentlog ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    const std::uint32_t param = display_params(src, 0);
    push_display(src, 0, param);
    submit();
    if (presentlog) {  // where the present's own time goes: the batches still open (flush_all), and the submit (encode + its waits)
        static double flush_ms = 0, submit_ms = 0;
        static unsigned n = 0;
        const auto t_sub = std::chrono::steady_clock::now();
        flush_ms += std::chrono::duration<double, std::milli>(t_flushed - t_from).count();
        submit_ms += std::chrono::duration<double, std::milli>(t_sub - t_flushed).count();
        if (++n == 300) {
            std::fprintf(stderr, "[gpu-deko] [present-split] 300 presents: flush_all %.2f ms, submit %.2f ms per present\n", flush_ms / 300, submit_ms / 300);
            flush_ms = submit_ms = 0, n = 0;
        }
    }
    const std::uint32_t w = src.width * g_scale, h = src.height * g_scale;
    if (!w || !h || w > 4096 || h > 4096 || !g_queue || !g_cmdbuf) return true;
    if (!dpres::ensure_stage(w, h)) return false;
    if (src.halved) ++dpres::g_halved;  // v1 shows the current field's picture without the weave blend (counted, see the summary)
    const auto t_acquire = presentlog ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    // One picture in flight, as async present keeps it (that shape survived every boot; native present running up to the
    // swapchain's 3 images ahead faulted the channel, "kickoff failed" at frame ~2,021): the previous picture's present list
    // must have finished before this picture's goes in. Its own two fences, after the pipelined path's pair.
    DkFence *frame_fences = deko::g_fences + deko::kSlots + 6;
    // PS2_DEKO_FRAMES=<1..3>: pictures in flight (default 1); "ab": blocks of 300 pictures alternate 1 (even) and 2 (odd). Four fences, a ring.
    static const int frames_cfg = [] { const std::string v = os::env("PS2_DEKO_FRAMES"); return v == "ab" ? 0 : v.empty() ? 1 : std::clamp(std::atoi(v.c_str()), 1, 3); }();
    const std::uint64_t frames_ahead = frames_cfg ? static_cast<std::uint64_t>(frames_cfg) : ((g_presentlog_frames_fwd() / 300) & 1) ? 2u : 1u;
    static std::uint64_t frame_n = 0;
    for (std::uint64_t k = frame_n >= 3 ? frame_n - 3 : 0; k + frames_ahead <= frame_n; ++k) dkFenceWait(&frame_fences[k & 3u], -1);  // every picture older than the allowance has finished
    const int target = [] {
        const frame_timer::Span span(frame_timer::kWaitScreen);
        return dkQueueAcquireImage(g_queue, dpres::g_swapchain);  // the queue waits for the image; the CPU only when all three are taken
    }();
    const auto t_record = presentlog ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    if (target < 0 || target >= static_cast<int>(dpres::kImages)) return true;
    const std::uint32_t slot = deko::take_slot();
    dkFenceWait(&deko::g_fences[slot], -1);  // the slot's command memory is free again
    dkCmdBufClear(g_cmdbuf);
    dkCmdBufAddMemory(g_cmdbuf, deko::g_cmd_mem, slot * deko::kSlotBytes, deko::kSlotBytes - 256);
    DkImageView stage, dst;
    dkImageViewDefaults(&stage, &dpres::g_stage);
    dkImageViewDefaults(&dst, &dpres::g_images[target]);
    const DkCopyBuf from{static_cast<DkBuf *>(g_scratch)->addr, 0, 0};
    const DkImageRect whole{0, 0, 0, w, h, 1};
    dkCmdBufBarrier(g_cmdbuf, DkBarrier_Full, DkInvalidateFlags_L2Cache);  // the display kernel's writes are in memory
    dkCmdBufCopyBufferToImage(g_cmdbuf, &from, &stage, &whole, 0);
    dkCmdBufBarrier(g_cmdbuf, DkBarrier_Full, DkInvalidateFlags_Image);
    const float aspect = g_options.widescreen ? 16.0f / 9.0f : 4.0f / 3.0f;
    const std::uint32_t vw = static_cast<std::uint32_t>(std::min(static_cast<float>(dpres::kW), dpres::kH * aspect));
    const std::uint32_t vh = static_cast<std::uint32_t>(vw / aspect);
    const DkImageRect view{(dpres::kW - vw) / 2, (dpres::kH - vh) / 2, 0, vw, vh, 1};
    dkCmdBufBlitImage(g_cmdbuf, &stage, &whole, &dst, &view, DkBlitFlag_FilterLinear | DkBlitFlag_ModeBlit, 0);
    if (dpres::g_ov_on && dpres::g_ov_w && dpres::g_ov_h) {
        DkImageView ov;
        dkImageViewDefaults(&ov, &dpres::g_ov_img);
        const DkCopyBuf ovfrom{dpres::g_ov_buf.addr, 0, 0};
        const DkImageRect ovr{0, 0, 0, dpres::g_ov_w, dpres::g_ov_h, 1};
        dkCmdBufCopyBufferToImage(g_cmdbuf, &ovfrom, &ov, &ovr, 0);
        dkCmdBufBarrier(g_cmdbuf, DkBarrier_Full, DkInvalidateFlags_Image);
        const std::uint32_t ox = std::min(dpres::g_ov_x, dpres::kW - 1), oy = std::min(dpres::g_ov_y, dpres::kH - 1);
        const DkImageRect ovsrc{0, 0, 0, std::min(dpres::g_ov_w, dpres::kW - ox), std::min(dpres::g_ov_h, dpres::kH - oy), 1};
        const DkImageRect ovdst{ox, oy, 0, ovsrc.width, ovsrc.height, 1};
        dkCmdBufBlitImage(g_cmdbuf, &ov, &ovsrc, &dst, &ovdst, DkBlitFlag_FilterNearest | DkBlitFlag_ModeAlphaBlend, 0);
    }
    dkCmdBufBarrier(g_cmdbuf, DkBarrier_Full, DkInvalidateFlags_Image);
    dkCmdBufSignalFence(g_cmdbuf, &deko::g_fences[slot], true);
    dkCmdBufSignalFence(g_cmdbuf, &frame_fences[frame_n & 3u], true);
    dkQueueSubmitCommands(g_queue, dkCmdBufFinishList(g_cmdbuf));
    {
        const frame_timer::Span span(frame_timer::kWaitScreen);
        dkQueuePresentImage(g_queue, dpres::g_swapchain, target);
    }
    dkQueueFlush(g_queue);
    ++frame_n;
    ++dpres::g_presents;
    if (presentlog) {
        const auto t_done = std::chrono::steady_clock::now();
        g_presentlog_wait_us = presentlog_us(t_acquire, t_record);  // acquire (the CPU blocks only when every image is in flight)
        g_presentlog_copy_us = presentlog_us(t_record, t_done);
        presentlog_frame(presentlog_us(t_from, t_done), static_cast<std::uint64_t>(w) * h * 4);
        if (dpres::g_presents % 300 == 0)
            std::fprintf(stderr, "[gpu-deko] [dpresent] %llu presents, %llu with a halved (field) picture shown unblended\n",
                         static_cast<unsigned long long>(dpres::g_presents), static_cast<unsigned long long>(dpres::g_halved));
    }
    return true;
}
#else
// Does the screen show this picture already (repeat.hpp)? Asked once per refresh, with everything drawn so far flushed.
bool picture_repeats(const DisplaySource &src) {
    const DisplayOverlay &o = src.overlay;
    const int rows = src.halved ? static_cast<int>((src.height + 1) / 2) : static_cast<int>(src.height);
    const Range main = pages(src.fbp, src.fbw, src.psm, static_cast<int>(src.dbx), static_cast<int>(src.dby), static_cast<int>(src.dbx + src.width) - 1, static_cast<int>(src.dby) + rows - 1);
    const Range second = o.active ? pages(o.fbp, o.fbw, o.psm, static_cast<int>(o.dbx), static_cast<int>(o.dby), static_cast<int>(o.dbx + o.width) - 1, static_cast<int>(o.dby + o.height) - 1) : Range{};
    const PictureFit fit = fit_picture(static_cast<float>(g_surface_width), static_cast<float>(g_surface_height));
    const auto tenth = [](float v) { return static_cast<std::uint32_t>(static_cast<std::int32_t>(v * 10.0f)); };
    const bool blends = src.halved && !ps2::gs::weave_off();
    const Repeats::Look look{src.fbp, src.fbw, src.psm, src.dbx, src.dby, src.width, src.height, src.halved ? 1u : 0u, blends ? 1u : 0u, g_scale,
                             o.active ? 1u : 0u, o.fbp, o.fbw, o.psm, o.dbx, o.dby, static_cast<std::uint32_t>(o.x), static_cast<std::uint32_t>(o.y), o.width, o.height,
                             g_surface_width, g_surface_height, static_cast<std::uint32_t>(g_surface_generation), ps2::video_options(), fit.lost, fit.full_w, fit.full_h,
                             tenth(fit.x), tenth(fit.y), tenth(fit.w), tenth(fit.h), g_overlay_version};
    return g_repeats.repeats(main.lo, main.hi, second.lo, second.hi, look, blends);
}

// PS2_PRESENT_REPEATS=1 hands every refresh to the screen, 0 only the ones with a new picture. 0 on Android, where a hand-over waits long;
// elsewhere 1, as before.
bool hand_over_repeats() {
    static const bool all = [] {
        const std::string v = os::env("PS2_PRESENT_REPEATS");
#ifdef __ANDROID__
        const bool def = false;
#else
        const bool def = true;
#endif
        const bool on = v.empty() ? def : v != "0";
        if (on != def || !def) std::fprintf(stderr, "[gpu] refreshes without a new picture are %s\n", on ? "handed to the screen too" : "not handed to the screen again (PS2_PRESENT_REPEATS=1 hands over all)");
        return on;
    }();
    return all;
}

bool present(const DisplaySource &src) {
#ifdef __ANDROID__
    surface_poll();
    if (!g_surface && !g_surface_presenter) return false;  // surfaceless with a presenter (the lifecycle) goes on below: the frame is drawn and submitted, only the screen misses it
#else
    if (!g_surface) return false;
#endif
    static PresentLog log;
    const double flush0 = log.flush, acquire0 = log.acquire, submit0 = log.submit, present0 = log.present;
    if (log.on) log.mark = PresentLog::Clock::now();
    flush_all();
    if (g_surface && !hand_over_repeats() && picture_repeats(src)) {
        submit();  // the chip goes on with what was drawn for the next picture
        frame_timer::count(frame_timer::kRepeats);
        ++g_repeats_left_out;
        return true;
    }
    if (log.on) log.lap(log.flush);
    const std::uint32_t current = field_base(g_field), previous = field_base(g_field + 1);
    const bool blend = src.halved && g_have_previous && g_last_width == src.width && g_last_height == src.height && !ps2::gs::weave_off();
    const std::uint32_t param = display_params(src, current);
    push_display(src, current, param);
    const float sw = static_cast<float>(g_surface_width), sh = static_cast<float>(g_surface_height);
    const PictureFit fit = fit_picture(sw, sh);
    const std::uint32_t blit[8] = {src.width * g_scale, src.height * g_scale, current, previous, blend ? 1u : 0u, fit.full_w, fit.full_h, ps2::video_options() | fit.lost};
    post::drain();  // the last picture is presented before this one's acquire
    std::memcpy(post::g_blit, blit, sizeof blit);  // written by the next submit (its job with the submit thread), before the frame's other writes
    post::g_blit_pending = true;
    ++g_field;
    g_have_previous = true;
    g_last_width = src.width;
    g_last_height = src.height;
    if (log.on) log.lap(log.flush);
    if (!g_surface) {  // surfaceless (the Android lifecycle; the head above lets it through only there)
        submit();      // the chip still gets the work; only the screen misses this picture
        return true;
    }
    static FakeStatus fake;
    WGPUSurfaceTexture st = WGPU_SURFACE_TEXTURE_INIT;
    const auto acquire_from = PresentLog::Clock::now();
    ps2::hitch::enter_present_stage("waiting for the next screen picture (wgpuSurfaceGetCurrentTexture)");
    const bool faked = fake.hit();
    if (faked && !fake.status) std::this_thread::sleep_for(std::chrono::seconds(12));
    if (faked && fake.status) st.status = static_cast<WGPUSurfaceGetCurrentTextureStatus>(fake.status);
    else {
        wt::Scope s(wt::kAcquire);
        const frame_timer::Span span(frame_timer::kWaitScreen);
        wgpuSurfaceGetCurrentTexture(g_surface, &st);
    }
    ps2::hitch::enter_present_stage(nullptr);
    const double acquire_ms = std::chrono::duration<double, std::milli>(PresentLog::Clock::now() - acquire_from).count();
    if (log.on) log.lap(log.acquire);
    const bool reconfigure = note_acquire(st.status, acquire_ms);
    if (st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal && st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal) {
        if (st.texture) wgpuTextureRelease(st.texture);
        g_repeats.lost();
        submit();  // the chip still gets the work; only the screen misses this picture
        if (reconfigure) {
#ifdef __ANDROID__
            if (st.status == WGPUSurfaceGetCurrentTextureStatus_Outdated || st.status == WGPUSurfaceGetCurrentTextureStatus_Lost || st.status == WGPUSurfaceGetCurrentTextureStatus_Error)
                surface_lost(acquire_status_name(st.status));  // an in-place configure cannot revive a dead window's surface; the lifecycle remakes it from the host's current window
            else
                configure_surface();
#else
            configure_surface();
#endif
        }
        return true;
    }
#ifdef __ANDROID__
    surface_shown();  // the acquire answered: this surface's window is a live one
#endif
    WGPUTextureView target = wgpuTextureCreateView(st.texture, nullptr);
    const auto submit_from = PresentLog::Clock::now();
    ps2::hitch::enter_present_stage("submitting the picture (submit)");
    post::g_present_texture = st.texture;
    submit(target);
    post::g_present_texture = nullptr;
    if (log.on) log.lap(log.submit);
    if (!post::g_presented_async) {  // else the submit thread presents it and releases the texture (post)
#ifndef __EMSCRIPTEN__
        ps2::hitch::enter_present_stage("presenting the picture (wgpuSurfacePresent)");
        {
            wt::Scope s(wt::kPresent);
            const frame_timer::Span span(frame_timer::kWaitHandOver);
            wgpuSurfacePresent(g_surface);
        }
#endif
        ps2::hitch::enter_present_stage(nullptr);
        if (log.on) log.lap(log.present);
        if (const double ms = std::chrono::duration<double, std::milli>(PresentLog::Clock::now() - submit_from).count(); ms > kSlowMs) {
            static unsigned slow = 0;
            if (slow < 20 || slow % 100 == 0) std::fprintf(stderr, "[present] submitting and presenting a picture took %.0f ms (slow %u)\n", ms, slow + 1);
            ++slow;
        }
        wgpuTextureViewRelease(target);
        wgpuTextureRelease(st.texture);
    }
    ps2::hitch::enter_present_stage(nullptr);
    if (ps2::hitch::on() || log.split) {  // the steps of this picture: PS2_HITCH_LOG=<ms> prints the slow hand-overs (docs/hitches.md); PS2_FRAME_SPLIT adds them into hitch::picture_totals for the host's working/waiting split
        const double f = log.flush - flush0, a = log.acquire - acquire0, s = log.submit - submit0, p = log.present - present0;
        if (log.split) {
            ps2::hitch::PictureTotals &totals = ps2::hitch::picture_totals();
            totals.flush += f;
            totals.acquire += a;
            totals.submit += s;
            totals.present += p;
            ++totals.pictures;
        }
        if (ps2::hitch::on()) ps2::hitch::picture_times() = {f, a, s, p};
        if (ps2::hitch::on()) {
        if (f + a + s + p > ps2::hitch::threshold_ms())
            std::fprintf(stderr, "[hitch] hand-over of a picture took %.1f ms: flush %.1f, waiting for the next screen picture %.1f, submit %.1f, present %.1f\n", f + a + s + p, f, a, s, p);
        if (f + a + s + p > ps2::hitch::threshold_ms()) {
            const HitchWork *pictures[4] = {&g_hitch_now, &g_hitch_before[0], &g_hitch_before[1], &g_hitch_before[2]};
            for (int i = 0; i < 4; ++i) {
                const HitchWork &w = *pictures[i];
                std::fprintf(stderr, "[hitch]   given to the chip %d picture(s) ago: %u submits, %.2f MB of data;", i, w.submits, w.arena_bytes / 1048576.0);
                for (int k = 0; k < kPipelines; ++k)
                    if (w.commands[k]) std::fprintf(stderr, " %s %u cmds %llu groups;", kEntryPoints[k], w.commands[k], static_cast<unsigned long long>(w.groups[k]));
                std::fprintf(stderr, "\n");
            }
        }
        g_hitch_before[2] = g_hitch_before[1];
        g_hitch_before[1] = g_hitch_before[0];
        g_hitch_before[0] = g_hitch_now;
        g_hitch_now = HitchWork{};
        }
    }
    log.picture();
    return true;
}

#endif  // PS2_DEKO
#ifndef PS2_DEKO
namespace {

// The overlay's shader: a triangle that covers the viewport (set to the panel's rectangle), each pixel read from the buffer.
constexpr const char *kOverlayShader = R"(
struct Rect { x: u32, y: u32, width: u32, height: u32 };
@group(0) @binding(0) var<storage, read> pixels: array<u32>;
@group(0) @binding(1) var<uniform> rect: Rect;
@vertex
fn vs(@builtin(vertex_index) i: u32) -> @builtin(position) vec4<f32> {
    let p = vec2<f32>(f32((i << 1u) & 2u), f32(i & 2u));
    return vec4<f32>(p * 2.0 - 1.0, 0.0, 1.0);
}
@fragment
fn fs(@builtin(position) at: vec4<f32>) -> @location(0) vec4<f32> {
    let x = min(u32(max(at.x - f32(rect.x), 0.0)), rect.width - 1u);
    let y = min(u32(max(at.y - f32(rect.y), 0.0)), rect.height - 1u);
    return unpack4x8unorm(pixels[y * rect.width + x]);
}
)";

bool make_overlay_pipeline() {
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = view(kOverlayShader);
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &source.chain;
    WGPUShaderModule module = wgpuDeviceCreateShaderModule(g_device, &md);
    WGPUBindGroupLayoutEntry le[2] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    le[0].binding = 0;
    le[0].visibility = WGPUShaderStage_Fragment;
    le[0].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    le[1].binding = 1;
    le[1].visibility = WGPUShaderStage_Fragment;
    le[1].buffer.type = WGPUBufferBindingType_Uniform;
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 2;
    ld.entries = le;
    g_overlay.layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &g_overlay.layout;
    WGPUPipelineLayout pipeline_layout = wgpuDeviceCreatePipelineLayout(g_device, &pld);
    WGPUBlendState blend = WGPU_BLEND_STATE_INIT;
    blend.color.operation = WGPUBlendOperation_Add;
    blend.color.srcFactor = WGPUBlendFactor_SrcAlpha;
    blend.color.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    blend.alpha.operation = WGPUBlendOperation_Add;
    blend.alpha.srcFactor = WGPUBlendFactor_One;
    blend.alpha.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
    color.format = g_surface_format;
    color.blend = &blend;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = module;
    fragment.entryPoint = view("fs");
    fragment.targetCount = 1;
    fragment.targets = &color;
    WGPURenderPipelineDescriptor rd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    rd.layout = pipeline_layout;
    rd.vertex.module = module;
    rd.vertex.entryPoint = view("vs");
    rd.fragment = &fragment;
    g_overlay.pipeline = wgpuDeviceCreateRenderPipeline(g_device, &rd);
    wgpuShaderModuleRelease(module);
    wgpuPipelineLayoutRelease(pipeline_layout);
    g_overlay.rect = make_buffer(16, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    g_overlay_format = g_surface_format;
    if (!g_overlay.pipeline) std::fprintf(stderr, "[gpu] cannot make the overlay's pipeline: the quick menu is not shown\n");
    return g_overlay.pipeline != nullptr;
}

}  // namespace

#endif  // !PS2_DEKO
#ifdef PS2_DEKO
void set_overlay(const std::uint32_t *rgba, std::uint32_t width, std::uint32_t height, std::uint32_t x, std::uint32_t y) {
    g_overlay.on = false;  // the wgpu overlay pass is not in this backend
    // D4 native present: the quick menu's panel rides the deko3d present (copied into an image, alpha-blended by the 2D engine).
    if (!dpres::g_swapchain || !rgba || !width || !height || width > dpres::kW || height > dpres::kH) {
        dpres::g_ov_on = false;
        return;
    }
    const std::uint64_t bytes = static_cast<std::uint64_t>(width) * height * 4;
    if (width != dpres::g_ov_cap_w || height != dpres::g_ov_cap_h) {
        dkQueueWaitIdle(g_queue);  // a queued present may still read the old panel
        if (dpres::g_ov_buf.mem) dkMemBlockDestroy(dpres::g_ov_buf.mem);
        dpres::g_ov_buf = DkBuf{};
        dpres::g_ov_buf.mem = deko::make_mem(bytes, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
        if (!dpres::g_ov_buf.mem || !dpres::make_image(dpres::g_ov_img, dpres::g_ov_img_mem, width, height, DkImageFlags_Usage2DEngine, DkImageFormat_RGBA8_Unorm)) {
            dpres::g_ov_on = false;
            dpres::g_ov_cap_w = dpres::g_ov_cap_h = 0;
            return;
        }
        dpres::g_ov_buf.addr = dkMemBlockGetGpuAddr(dpres::g_ov_buf.mem);
        dpres::g_ov_buf.cpu = static_cast<std::uint8_t *>(dkMemBlockGetCpuAddr(dpres::g_ov_buf.mem));
        dpres::g_ov_buf.size = bytes;
        dpres::g_ov_cap_w = width;
        dpres::g_ov_cap_h = height;
    }
    std::memcpy(dpres::g_ov_buf.cpu, rgba, bytes);  // a present still in flight may show a torn panel for one picture (menu only)
    dpres::g_ov_w = width;
    dpres::g_ov_h = height;
    dpres::g_ov_x = x;
    dpres::g_ov_y = y;
    dpres::g_ov_on = true;
    static unsigned noted = 0;
    if (++noted <= 8)
        std::fprintf(stderr, "[gpu-deko] [dpresent] overlay %ux%u at %u,%u (centre pixel 0x%08x)\n", width, height, x, y, rgba[(height / 2) * width + width / 2]);
}

#else
void set_overlay(const std::uint32_t *rgba, std::uint32_t width, std::uint32_t height, std::uint32_t x, std::uint32_t y) {
    post::drain();
    if (!rgba || !width || !height || !g_surface) {
        if (g_overlay.on) ++g_overlay_version;
        g_overlay.on = false;
        return;
    }
    if (!g_overlay.pipeline && !make_overlay_pipeline()) return;
    const std::uint64_t bytes = static_cast<std::uint64_t>(width) * height * 4;
    if (bytes > g_overlay.capacity) {
        if (g_overlay.group) wgpuBindGroupRelease(g_overlay.group);
        if (g_overlay.pixels) wgpuBufferRelease(g_overlay.pixels);
        g_overlay.capacity = std::max<std::uint64_t>(bytes, 1u << 20);
        g_overlay.pixels = make_buffer(g_overlay.capacity, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        WGPUBindGroupEntry be[2] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
        be[0].binding = 0;
        be[0].buffer = g_overlay.pixels;
        be[0].size = WGPU_WHOLE_SIZE;
        be[1].binding = 1;
        be[1].buffer = g_overlay.rect;
        be[1].size = 16;
        WGPUBindGroupDescriptor bd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        bd.layout = g_overlay.layout;
        bd.entryCount = 2;
        bd.entries = be;
        g_overlay.group = wgpuDeviceCreateBindGroup(g_device, &bd);
    }
    wgpuQueueWriteBuffer(g_queue, g_overlay.pixels, 0, rgba, bytes);
    const std::uint32_t rect[4] = {x, y, width, height};
    wgpuQueueWriteBuffer(g_queue, g_overlay.rect, 0, rect, sizeof rect);
    g_overlay.x = x;
    g_overlay.y = y;
    g_overlay.width = width;
    g_overlay.height = height;
    ++g_overlay_version;
    g_overlay.on = g_overlay.group != nullptr;
}

#endif  // PS2_DEKO
#ifdef PS2_DEKO
// D4 native present: the quick menu's redraw while the game waits. The last picture is still in the stage image, so it is
// blitted again into a fresh swapchain image with the panel over it (the same blits as present(), no new game work).
bool present_again() {
    static unsigned again = 0;
    if (++again <= 8)
        std::fprintf(stderr, "[gpu-deko] [dpresent] present_again %u: swapchain %d stage %ux%u overlay %d\n", again, dpres::g_swapchain ? 1 : 0, dpres::g_stage_w,
                     dpres::g_stage_h, dpres::g_ov_on ? 1 : 0);
    if (!dpres::g_swapchain || !dpres::g_stage_mem || !g_queue || !g_cmdbuf) return false;
    dkQueueWaitIdle(g_queue);  // the game is paused; keep the redraw simple and in order with the last picture
    const int target = dkQueueAcquireImage(g_queue, dpres::g_swapchain);
    if (target < 0 || target >= static_cast<int>(dpres::kImages)) return false;
    const std::uint32_t slot = deko::take_slot();
    dkFenceWait(&deko::g_fences[slot], -1);
    dkCmdBufClear(g_cmdbuf);
    dkCmdBufAddMemory(g_cmdbuf, deko::g_cmd_mem, slot * deko::kSlotBytes, deko::kSlotBytes - 256);
    DkImageView stage, dst;
    dkImageViewDefaults(&stage, &dpres::g_stage);
    dkImageViewDefaults(&dst, &dpres::g_images[target]);
    const DkImageRect whole{0, 0, 0, dpres::g_stage_w, dpres::g_stage_h, 1};
    const float aspect = g_options.widescreen ? 16.0f / 9.0f : 4.0f / 3.0f;
    const std::uint32_t vw = static_cast<std::uint32_t>(std::min(static_cast<float>(dpres::kW), dpres::kH * aspect));
    const std::uint32_t vh = static_cast<std::uint32_t>(vw / aspect);
    const DkImageRect view{(dpres::kW - vw) / 2, (dpres::kH - vh) / 2, 0, vw, vh, 1};
    dkCmdBufBlitImage(g_cmdbuf, &stage, &whole, &dst, &view, DkBlitFlag_FilterLinear | DkBlitFlag_ModeBlit, 0);
    if (dpres::g_ov_on && dpres::g_ov_w && dpres::g_ov_h) {
        DkImageView ov;
        dkImageViewDefaults(&ov, &dpres::g_ov_img);
        const DkCopyBuf ovfrom{dpres::g_ov_buf.addr, 0, 0};
        const DkImageRect ovr{0, 0, 0, dpres::g_ov_w, dpres::g_ov_h, 1};
        dkCmdBufBarrier(g_cmdbuf, DkBarrier_Full, DkInvalidateFlags_Image);
        dkCmdBufCopyBufferToImage(g_cmdbuf, &ovfrom, &ov, &ovr, 0);
        dkCmdBufBarrier(g_cmdbuf, DkBarrier_Full, DkInvalidateFlags_Image);
        const std::uint32_t ox = std::min(dpres::g_ov_x, dpres::kW - 1), oy = std::min(dpres::g_ov_y, dpres::kH - 1);
        const DkImageRect ovsrc{0, 0, 0, std::min(dpres::g_ov_w, dpres::kW - ox), std::min(dpres::g_ov_h, dpres::kH - oy), 1};
        const DkImageRect ovdst{ox, oy, 0, ovsrc.width, ovsrc.height, 1};
        dkCmdBufBlitImage(g_cmdbuf, &ov, &ovsrc, &dst, &ovdst, DkBlitFlag_FilterNearest | DkBlitFlag_ModeAlphaBlend, 0);
    }
    dkCmdBufBarrier(g_cmdbuf, DkBarrier_Full, DkInvalidateFlags_Image);
    dkCmdBufSignalFence(g_cmdbuf, &deko::g_fences[slot], true);
    dkQueueSubmitCommands(g_queue, dkCmdBufFinishList(g_cmdbuf));
    dkQueuePresentImage(g_queue, dpres::g_swapchain, target);
    dkQueueFlush(g_queue);
    return true;
}

#else
bool present_again() {
#ifdef __ANDROID__
    surface_poll();  // the menu can be up across a pause/resume: the surface may need remaking before the redraw
#endif
    if (!g_surface || !g_have_previous) return false;
    post::drain();
    // the same picture as the last present (its fields are still in the scratch buffer: the game draws nothing while it waits), with the
    // window's size and the picture look of now
    const float sw = static_cast<float>(g_surface_width), sh = static_cast<float>(g_surface_height);
    const PictureFit fit = fit_picture(sw, sh);
    const std::uint32_t tail[3] = {fit.full_w, fit.full_h, ps2::video_options() | fit.lost};
    wgpuQueueWriteBuffer(g_queue, g_blit_params, 20, tail, sizeof tail);
    WGPUSurfaceTexture st = WGPU_SURFACE_TEXTURE_INIT;
    wgpuSurfaceGetCurrentTexture(g_surface, &st);
    if (st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal && st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal) {
        if (st.texture) wgpuTextureRelease(st.texture);
        if (st.status == WGPUSurfaceGetCurrentTextureStatus_Outdated || st.status == WGPUSurfaceGetCurrentTextureStatus_Lost) {
#ifdef __ANDROID__
            surface_lost(acquire_status_name(st.status));  // as in present(): the lifecycle remakes it, an in-place configure cannot
#else
            configure_surface();
#endif
        }
        return false;
    }
#ifdef __ANDROID__
    surface_shown();  // the acquire answered: this surface's window is a live one
#endif
    WGPUTextureView target = wgpuTextureCreateView(st.texture, nullptr);
    submit(target);
#ifndef __EMSCRIPTEN__
    wgpuSurfacePresent(g_surface);
#endif
    wgpuTextureViewRelease(target);
    wgpuTextureRelease(st.texture);
    return true;
}

#endif  // PS2_DEKO
// The speed log asks at the end of each block: which draw programs it ran on, and with PS2_RASTER_TWO=ab the next block gets the next ones.
void gather_uploads(bool on) { g_gather = on; }
const char *draw_programs(bool next) {
#ifdef PS2_DEKO
    return nullptr;
#else
    if (!g_two_layout) return nullptr;
    const int now = g_two.load();
    if (next && g_two_turns && g_raster_cut_ready.load(std::memory_order_acquire)) g_two.store(now + 1 < kTwoKinds ? now + 1 : g_two_first);
    return kTwoNames[now];
#endif
}
std::uint32_t scale() { return g_scale; }
std::uint32_t scale_limit() { return g_scale_limit; }

std::uint64_t repeats_left_out() { return g_repeats_left_out; }

double busy_ms() {
#ifndef PS2_DEKO
    return g_chip_time.ms();
#endif
    if (!g_measured) return 0.0;
    return static_cast<double>(g_measured_ns) / static_cast<double>(g_measured) * static_cast<double>(g_total_passes) / 1e6;
}

struct Copy {
    WGPUBuffer buffer = nullptr;
    std::uint64_t size = 0, order = 0;
    std::uint32_t width = 0, height = 0;
    bool busy = false, ready = false;
};
Copy g_copies[3];
std::uint64_t g_copy_order = 0;

#ifdef PS2_DEKO
// Async present (PS2_ASYNC_PRESENT=1, D4 window stage): instead of draining the GPU at every present, queue a GPU copy of
// this picture into one of two CPU-cached staging blocks behind its own fence and hand back the PREVIOUS picture, whose copy
// has normally finished long ago. The render thread goes on to the next frame while the GPU still rasterises this one, so
// the GPU no longer idles through the window's upload/present and the next frame's gif work. One picture of latency.
// The first picture (or a size change) waits for its own copy. Guest reads (download / read_back) still drain as before.
struct PresentStage {
    DkBuf buf{};
    std::uint32_t width = 0, height = 0;
    bool valid = false;
};
PresentStage g_pstage[2];
std::uint32_t g_pnext = 0;

bool deko_present_stage_ensure(PresentStage &p, std::uint64_t bytes) {
    if (p.buf.mem && p.buf.size >= bytes) return true;
    dkQueueWaitIdle(g_queue);  // a queued copy may still target the old block
    if (p.buf.mem) dkMemBlockDestroy(p.buf.mem);
    p.buf = DkBuf{};
    p.valid = false;
    p.buf.mem = deko::make_mem(bytes, DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached);
    if (!p.buf.mem) return false;
    p.buf.addr = dkMemBlockGetGpuAddr(p.buf.mem);
    p.buf.cpu = static_cast<std::uint8_t *>(dkMemBlockGetCpuAddr(p.buf.mem));
    p.buf.size = bytes;
    return true;
}

bool display_async_pipelined(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    const bool presentlog = g_presentlog_enabled;
    const auto t_from = presentlog ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    flush_all();
    const std::uint32_t param = display_params(src, 0);
    push_display(src, 0, param);
    submit();
    const std::uint32_t w = src.width * g_scale, h = src.height * g_scale;
    const std::uint64_t bytes = static_cast<std::uint64_t>(w) * h * 4;
    if (!g_queue || !g_cmdbuf || bytes > 0xFFFFFFFFull) return false;
    const std::uint32_t k = g_pnext, prev = k ^ 1u;
    PresentStage &cur = g_pstage[k];
    if (!deko_present_stage_ensure(cur, bytes)) return false;
    DkFence *fences = deko::g_fences + deko::kSlots + 4;  // two free fences in the slot-fence block (64 fit, kSlots + 4 used)
    // deko_stage_readback's slot pattern without the wait: the copy goes in behind everything submitted for this picture.
    const std::uint32_t slot = deko::take_slot();
    dkFenceWait(&deko::g_fences[slot], -1);
    dkCmdBufClear(g_cmdbuf);
    dkCmdBufAddMemory(g_cmdbuf, deko::g_cmd_mem, slot * deko::kSlotBytes, deko::kSlotBytes - 256);
    dkCmdBufCopyBuffer(g_cmdbuf, static_cast<DkBuf *>(g_scratch)->addr, cur.buf.addr, static_cast<std::uint32_t>(bytes));
    dkCmdBufSignalFence(g_cmdbuf, &deko::g_fences[slot], true);
    dkCmdBufSignalFence(g_cmdbuf, &fences[k], true);
    dkQueueSubmitCommands(g_queue, dkCmdBufFinishList(g_cmdbuf));
    dkQueueFlush(g_queue);
    cur.width = w;
    cur.height = h;
    cur.valid = true;
    g_pnext = prev;
    PresentStage &show = (g_pstage[prev].valid && g_pstage[prev].width == w && g_pstage[prev].height == h) ? g_pstage[prev] : cur;
    const std::uint32_t show_k = &show == &cur ? k : prev;
    const auto t_wait = presentlog ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    dkFenceWait(&fences[show_k], -1);
    const auto t_copy = presentlog ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    dkMemBlockFlushCpuCache(show.buf.mem, 0, static_cast<std::uint32_t>(bytes));
    width = show.width;
    height = show.height;
    rgba.resize(static_cast<std::size_t>(width) * height);
    std::memcpy(rgba.data(), show.buf.cpu, bytes);  // prev is always the last call's picture (the first picture shows itself, then once more)
    if (presentlog) {
        const auto t_done = std::chrono::steady_clock::now();
        g_presentlog_wait_us = presentlog_us(t_wait, t_copy);
        g_presentlog_copy_us = presentlog_us(t_copy, t_done);
        presentlog_frame(presentlog_us(t_from, t_done), bytes);
    }
    return true;
}

bool display_async(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    // PS2_ASYNC_PRESENT=1: always pipelined. =2 (in-boot A/B, same GPU clock): blocks of 300 presented pictures alternate,
    // even blocks synchronous, odd blocks pipelined; the [present] summary at frame 300k covers block k-1.
    static const int async_mode = [] { const char *v = std::getenv("PS2_ASYNC_PRESENT"); return v ? std::atoi(v) : 0; }();
    static bool was_pipelined = false;
    const bool pipelined = async_mode == 1 || (async_mode == 2 && ((g_presentlog_frames / 300) & 1));
    if (pipelined && !was_pipelined) g_pstage[0].valid = g_pstage[1].valid = false;  // no stale picture from an earlier block
    was_pipelined = pipelined;
    if (pipelined) return display_async_pipelined(src, rgba, width, height);
    // Synchronous, like display(): the async download ring belongs to the
    // mirror mode this backend refuses in D1.
    // PS2_DEKO_PRESENTLOG: with the key on, the whole call is
    // timed and the read_back is armed (the instrument state
    // at read_back); with it off, nothing is timed.
    const bool presentlog = g_presentlog_enabled;
    const auto presentlog_from = presentlog ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    flush_all();
    const std::uint32_t param = display_params(src, 0);
    push_display(src, 0, param);
    submit();
    width = src.width * g_scale;
    height = src.height * g_scale;
    rgba.resize(static_cast<std::size_t>(width) * height);
    g_presentlog_armed = presentlog;
    read_back(g_scratch, rgba.size() * 4, rgba.data());
    g_presentlog_armed = false;
    if (presentlog) presentlog_frame(presentlog_us(presentlog_from, std::chrono::steady_clock::now()), static_cast<std::uint64_t>(rgba.size()) * 4);
    return true;
}

#else
bool display_async(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    post::drain();
#ifdef __EMSCRIPTEN__
    wgpuInstanceProcessEvents(g_instance);
#else
    wgpuDevicePoll(g_device, false, nullptr);
#endif
    Copy *newest = nullptr;
    for (Copy &c : g_copies)
        if (c.ready && (!newest || c.order > newest->order)) newest = &c;
    if (newest) {
        const std::uint64_t bytes = static_cast<std::uint64_t>(newest->width) * newest->height * 4;
        const void *mapped = wgpuBufferGetConstMappedRange(newest->buffer, 0, bytes);
        if (mapped) {
            rgba.resize(static_cast<std::size_t>(newest->width) * newest->height);
            std::memcpy(rgba.data(), mapped, bytes);
            width = newest->width;
            height = newest->height;
        }
        for (Copy &c : g_copies)
            if (c.ready && c.order <= newest->order) {
                wgpuBufferUnmap(c.buffer);
                c.ready = c.busy = false;
            }
        if (!mapped) newest = nullptr;
    }
    Copy *slot = nullptr;
    for (Copy &c : g_copies)
        if (!c.busy) slot = &c;
    if (slot) {
        const std::uint64_t bytes = static_cast<std::uint64_t>(src.width) * src.height * g_scale * g_scale * 4;
        if (slot->size < bytes) {
            if (slot->buffer) wgpuBufferRelease(slot->buffer);
            slot->size = bytes;
            slot->buffer = make_buffer(bytes, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
        }
        flush_all();
        const std::uint32_t param = display_params(src, 0);
        push_display(src, 0, param);
        submit();
        WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
        wgpuCommandEncoderCopyBufferToBuffer(enc, g_scratch, 0, slot->buffer, 0, bytes);
        WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
        wgpuQueueSubmit(g_queue, 1, &cmd);
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(enc);
        slot->busy = true;
        slot->order = ++g_copy_order;
        slot->width = src.width * g_scale;
        slot->height = src.height * g_scale;
        WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *copy, void *) {
            Copy &c = *static_cast<Copy *>(copy);
            if (status == WGPUMapAsyncStatus_Success) c.ready = true;
            else c.busy = false;
        };
        cb.userdata1 = slot;
        wgpuBufferMapAsync(slot->buffer, WGPUMapMode_Read, 0, bytes, cb);
    }
    return newest != nullptr;
}

#endif  // PS2_DEKO
bool display(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
#ifdef PS2_DEKO
    // PS2_DEKO_PRESENTLOG: the sync_pictures twin of
    // display_async, timed the same way with the key on (the
    // instrument state lives at the deko read_back).
    const bool presentlog = g_presentlog_enabled;
    const auto presentlog_from = presentlog ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
#endif
    flush_all();
    const std::uint32_t param = display_params(src, 0);
    push_display(src, 0, param);
    submit();
    width = src.width * g_scale;
    height = src.height * g_scale;
    rgba.resize(static_cast<std::size_t>(width) * height);
#ifdef PS2_DEKO
    g_presentlog_armed = presentlog;
#endif
    read_back(g_scratch, rgba.size() * 4, rgba.data());
#ifdef PS2_DEKO
    g_presentlog_armed = false;
    if (presentlog) presentlog_frame(presentlog_us(presentlog_from, std::chrono::steady_clock::now()), static_cast<std::uint64_t>(rgba.size()) * 4);
#endif
    return true;
}

}

namespace ps2::gs::gpu {
// The quick menu's decode-cache-stats row, live: the next 300-frame print follows it.
void set_decode_stat(bool on) { g_dec_stat = on; }
}
