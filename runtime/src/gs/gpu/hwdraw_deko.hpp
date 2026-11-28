#pragma once
// The card path (hwdraw_deko.cpp) on deko3d: what gpu.cpp's deko backend hands it and the calls it makes at a submit.
// The CPU side of the card path (routing, the card's pictures and their bookkeeping, runs, write-backs) is hwdraw.cpp's;
// only the GPU layer differs (render targets, draws and the load / write-back work are recorded into the painter's own
// command list, in order with its compute commands).

#include <deko3d.h>

#include <cstdint>

namespace ps2::gs::gpu::hw {

struct DekoCtx {
    DkDevice device = nullptr;
    DkQueue queue = nullptr;
    // the painter's eight storage buffers as the compute shaders bind them (vram, tables, params, data, clut, scratch, cache, decoded),
    // read at every submit: the painter grows some of them
    void (*painter_ssbo)(DkBufExtents out[8]) = nullptr;
    const char *shader_dir = nullptr;
    std::uint32_t scale = 1;
    std::uint64_t (*presents)() = nullptr;  // the present counter (PS2_GPU_HW_AB: blocks of 300 pictures alternate painter / card)
};

bool live_init_deko(const DekoCtx &ctx);  // after the painter's self-test; false: the painter draws everything
// submit: the card's vertices, setups and parameters go into the data block of command slot `slot` (its previous list has finished)
void live_prepare_deko(std::uint32_t slot);
// submit: record the card's work that goes before painter command `upto` into `cb`. `room(user, units)` is called before every piece of
// work with its size in the painter's chunk units (128 bytes of command memory each); it returns true when it closed the list and opened
// a new one, after which the card's state is recorded again. The caller restores its own compute state afterwards.
void live_encode_deko(DkCmdBuf cb, std::uint32_t upto, bool (*room)(void *user, std::uint32_t units), void *user);
std::uint32_t live_units();  // a size estimate of this submit's card work, for the cross-submit in-flight window
bool live_dirty(std::uint64_t lo, std::uint64_t hi);  // a picture the card holds is newer than memory somewhere in [lo, hi)
// PS2_GPU_HW_TSOP=1: GPU timestamps around each card op; stamp(user, sub) before an op (sub 0..7: store, store z, display, load, load z, copy, draw, fed draw), stamp(user, -1) after it
extern void (*g_card_ts)(void *user, int sub);
extern void *g_card_ts_user;

}  // namespace ps2::gs::gpu::hw
