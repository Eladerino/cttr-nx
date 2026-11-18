#!/usr/bin/env python3
"""Apply the PS2_DEKO backend edits to this tree's gpu.cpp and
switch/switch_entry.cpp.

Every edit is guarded by #ifdef PS2_DEKO (or #ifndef): a build without the
define compiles the original text unchanged. The wgpu mechanics bodies stay
in the file for the desktop/emscripten builds; the deko build replaces them
at the mechanics layer only.

Usage: deko-patch.py <tree-root> [--check]
  --check verifies every anchor against the current files and changes
  nothing. Without it, backups land in spike-scratch/pre-deko-backup/ and
  the edits are applied. Refuses to run twice.
"""

import shutil
import sys
from pathlib import Path

CHECK_ONLY = "--check" in sys.argv
ROOT = Path(sys.argv[1])

GPU = ROOT / "runtime/src/gs/gpu/gpu.cpp"
ENTRY = ROOT / "switch/switch_entry.cpp"

failures = []


def rep(text, old, new, count=1, label=""):
    n = text.count(old)
    if n != count:
        failures.append(f"rep [{label}]: anchor found {n}x, expected {count}: {old[:70]!r}")
        return text
    return text.replace(old, new)


def span(text, start_anchor, end_anchor, mode, new_text=None, label="", end_inclusive=False):
    """Replace the span from start_anchor to end_anchor (exclusive unless
    end_inclusive, which extends through the end anchor's line)."""
    if text.count(start_anchor) != 1:
        failures.append(f"span [{label}]: start anchor found {text.count(start_anchor)}x: {start_anchor[:70]!r}")
        return text
    start = text.index(start_anchor)
    try:
        end = text.index(end_anchor, start + len(start_anchor))
    except ValueError:
        failures.append(f"span [{label}]: end anchor not found after start: {end_anchor[:70]!r}")
        return text
    if end_inclusive:
        nl = text.find("\n", end + len(end_anchor))
        end = len(text) if nl == -1 else nl + 1
    orig = text[start:end]
    if not orig.endswith("\n"):
        orig += "\n"
    if mode == "wrap_ifndef":
        repl = "#ifndef PS2_DEKO\n" + orig + "#endif  // !PS2_DEKO\n"
    elif mode == "ifdef_else":
        repl = "#ifdef PS2_DEKO\n" + new_text + "#else\n" + orig + "#endif  // PS2_DEKO\n"
    elif mode == "replace":
        repl = new_text
    else:
        raise ValueError(mode)
    return text[:start] + repl + text[end:]


# ---------------------------------------------------------------------------
# The deko implementation section (inserted before wt::post_totals).
# ---------------------------------------------------------------------------

DEKO_SECTION = r'''#ifdef PS2_DEKO
// ---------------------------------------------------------------------------
// The deko3d backend. gpu.cpp's portable logic (batching, tiles, the decode
// cache, the command queue) is backend-agnostic; only the mechanics below
// this line and the guarded bodies further down know the painter runs on
// deko3d instead of wgpu. The correspondence with the wgpu build:
//
//   wgpu buffer            -> DkBuf (a DkMemBlock plus its CPU/GPU addresses)
//   wgpu bind group        -> the same eight storage buffers bound per submit
//   params dynamic offset  -> the params block bound whole, plus the record
//                             index pushed as a uniform per dispatch
//   wgpu's implicit        -> an explicit full barrier between every pair of
//   inter-dispatch barrier    commands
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
// Submit chunking.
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
constexpr std::uint32_t kCodeBytes = 256 * 1024;

DkMemBlock g_cmd_mem = nullptr;
DkMemBlock g_fence_mem = nullptr;
DkFence *g_fences = nullptr;
DkFence *g_chunk_fences = nullptr;  // the 4-fence chunk ring, at g_fences + kSlots in the same block
std::uint32_t g_next_slot = 0;
// The data and params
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
// Timestamp instrument: a query
// block of counter pairs bracketing every dispatch, one region per
// command slot, read back when the slot is next taken (its fence
// has passed by then). CpuUncached|GpuUncached per the ecosystem
// query row. Only allocated when PS2_DEKO_TIMESTAMPS is on; with
// the key off nothing records anything and the submit stream is
// unchanged.
constexpr std::uint32_t kTsMax = 256;                   // dispatches stamped per submit (cap; overflow is logged, never wrapped) -- raised 64 -> 256: a park submit carries 154-157 dispatches, so the 64 cap stamped only its first 4 rasters
constexpr std::uint32_t kTsSlotBytes = kTsMax * 2 * 16;  // counter pairs per slot: one 16 B report structure per counter (see deko_ts_readback)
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

std::uint32_t take_slot() {
    const std::uint32_t slot = g_next_slot;
    g_next_slot = (g_next_slot + 1) % kSlots;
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

// Growth of a ring-owned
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

// The Dispatch uniform carries one value: the params record index
// of the dispatch about to run. dkCmdBufPushConstants cannot deliver it to
// a compute dispatch: it records 3D-engine constbuf methods
// (ConstbufSelector + LoadConstbufData on the 3D subchannel), while the
// compute engine's uniform buffers are bound by address through the queue's
// control commands and read from memory (queue_compute.cpp). The first
// gate boot proved the consequence: every dispatch ran with the zero-filled
// block's index 0, so in any multi-command submit every dispatch after the
// first read another command's params record and the painter faulted on a
// garbage offset. The index therefore lives in memory, one 256 B slot per
// record index, slot k prefilled with k (the contents never change), and
// deko_submit_commands binds each command's own slot before dispatching it
// -- per-dispatch dkCmdBufBindUniformBuffer;
// PushConstants are used nowhere. Grows with the params records, from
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
    // The flush-log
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
    if (g_flushlog_enabled)
        std::fprintf(stderr, "[gpu-deko] [flushlog] wait_idle post: after submit %llu, slot %u, queue errstate %d\n",
                     static_cast<unsigned long long>(g_submits), slot, dkQueueIsInErrorState(g_queue) ? 1 : 0);
    dkFenceWait(&deko::g_fences[slot], -1);
}

// Timestamp readback: the slot's
// fence has passed (submit() waited on it), so the
// counters its last submit wrote are final. Prints per-dispatch
// durations and the inter-dispatch gaps between them -- the gap
// is the barrier price, the primary metric -- plus the submit's
// GPU span and CPU encode time, and feeds busy_ms()'s accumulators
// with the sum of durations. Timestamp ticks x 1.6276 = ns
// A list that errored
// mid-submit leaves stale counter pairs behind; a non-monotonic
// read is discarded loudly instead of poisoning the record.
void deko_ts_readback(std::uint32_t slot) {
    const deko::TsSlot &ts = deko::g_ts_slots[slot];
    const std::uint64_t *t = deko::g_query_cpu + slot * (deko::kTsSlotBytes / 8);
    // A dkCmdBufReportCounter report is a 16 B
    // structure -- counter value at +0, timestamp at +8 -- and
    // its address must be 16 B aligned (dk_variable.cpp:
    // DK_DEBUG_DATA_ALIGN(addr, 16)). The instrument's first
    // layout packed bare uint64s at an 8 B stride, so every
    // post-dispatch report sat at ts_base + 8 (mod 16) and the
    // first timestamped submit FATALed in the alignment check
    // Reports now sit one per 16 B cell (pair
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
    std::fprintf(stderr, "[gpu-deko] ts submit %llu slot %u: %u dispatches%s, span %.3f ms, busy %.3f ms, gaps %.3f ms, cpu %.3f ms\n",
                 static_cast<unsigned long long>(ts.serial), slot, n, ts.overflow ? " (overflow)" : "",
                 span_ticks * tick_ms, busy_ticks * tick_ms, gap_ticks * tick_ms, ts.cpu_ms);
    for (std::uint32_t i = 0; i < n; ++i) {
        const double dur = (stamp(2 * i + 1) - stamp(2 * i)) * tick_ms;
        if (i)
            std::fprintf(stderr, "[gpu-deko] ts   [%u] %s dur %.3f ms gap %.3f ms\n", i, kEntryPoints[ts.kinds[i]], dur,
                         (stamp(2 * i) - stamp(2 * i - 1)) * tick_ms);
        else
            std::fprintf(stderr, "[gpu-deko] ts   [%u] %s dur %.3f ms gap -\n", i, kEntryPoints[ts.kinds[i]], dur);
    }
    g_measured_ns += static_cast<std::uint64_t>(busy_ticks * 1.6276 + 0.5);
    ++g_measured;
}

void deko_submit_commands(unsigned skip, std::uint32_t slot) {
    // The slot was
    // taken and its fence waited by submit(), before the
    // rewrites of the slot's data/params blocks; the
    // [wait] slot-reuse marker prints there now, ahead of the
    // wait it names. This list binds the slot's blocks through
    // g_data / g_params, which submit() re-pointed.
    // Timestamps: this slot's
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
    // The two-dispatch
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
    // The L3 kernel split's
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
    // count -- inert. As with the two-dispatch split, the records are pushed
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
    // The buffer
    // base map, printed once at the first submit (all eight
    // buffers are live by then), so a fault VA decomposes
    // to (buffer, word index) by subtraction alone. Six of
    // the buffers are fixed for the process's life; data
    // and params are ring-owned (one block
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
    // Submit
    // chunking. The flushlog window convicted a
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
    // shape, held per chunk) -- and re-records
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
    // exactly the previous tail sequence, and the
    // encoded stream is byte-identical to the
    // pre-chunking stream -- zero added flushes, fences
    // or waits. A boundary never falls inside a dispatch
    // or inside a split group: the plain path breaks in
    // whole commands, the split path in whole
    // gather/scatter pairs, the split3 path in whole
    // 4-stage groups, and the timestamp counter pairs
    // ride inside their chunk (the breaks sit between
    // dispatches), so the timestamp accounting is
    // unchanged. The FLUSHLOG pre-marker prints once per
    // submit, inside chunk 0's close, ahead of its submit
    // (the position); the post-marker prints
    // after the final chunk's flush; a gated per-chunk
    // line ahead of each chunk's submit names the chunk a
    // future death dies in.
    std::uint32_t chunk_index = 0;  // chunk of this submit being encoded
    std::uint32_t chunk_cmds = 0;   // dispatches encoded into the current chunk
    auto open_chunk = [&](std::uint32_t k) {
        // Sliding window of 2: chunk k-2 has completed
        // before chunk k is encoded. For k >=
        // kChunksPerSlot this also covers the sub-segment
        // guard below (chunk k-kChunksPerSlot <= k-2 was
        // waited when chunk k-kChunksPerSlot+2 opened).
        if (k >= 2) dkFenceWait(&deko::g_chunk_fences[(k - 2) % 4], -1);
        // Sub-segment guard: sub-segment k % kChunksPerSlot
        // was last written by chunk k-kChunksPerSlot; wait
        // its fence before the segment is rewritten.
        // Already complete under the window (see above);
        // kept as a belt-and-braces measure, returns at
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
    // The flush-log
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
    for (std::size_t ci = 0; ci < g_commands.size(); ++ci) {
        const Command &c = g_commands[ci];
        if (skip & (1u << c.pipeline)) continue;
        ++g_dispatches[c.pipeline];
        // The encode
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
            // The UBO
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
                        //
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
                    //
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
            // This command runs as EXPAND -> LOCATE ->
            // FETCH -> STORE per chunk (plan built above). Each
            // stage is its own dispatch; the barrier before every
            // stage after the submit's first is the loop's own
            // inter-command barrier, the ordering the backend
            // gives any pair of commands (Decision 4), now between
            // stages instead of halves. STORE's is the only vram
            // store. SPLIT3 takes precedence over the
            // split when both are on.
            DkShader *expand = c.pipeline == kUpload ? &g_upload_expand_shader : &g_copywrite_expand_shader;
            DkShader *stage_shaders[4] = {expand, &g_texel_locate_shader, &g_texel_fetch_shader, &g_texel_store_shader};
            for (const Split3Chunk &ch : split3_plan[ci]) {
                chunk_break(4);  // a 4-stage group never straddles a submit-chunk boundary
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
                    ++chunk_cmds;
                }
            }
            continue;
        }
        if (split_live && !split_plan[ci].empty()) {
            // This command runs as gather -> barrier ->
            // scatter per chunk (plan built above). The barrier
            // between the halves is the loop's own inter-command
            // barrier, which is exactly the ordering the split
            // needs; the scatter's store is the only vram store.
            DkShader *gather = c.pipeline == kUpload ? &g_upload_gather_shader : &g_copywrite_gather_shader;
            for (const SplitChunk &ch : split_plan[ci]) {
                chunk_break(2);  // a gather/scatter pair never straddles a submit-chunk boundary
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
                ++chunk_cmds;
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
                ++chunk_cmds;
            }
            continue;
        }
        chunk_break(1);  // close the chunk at kChunkMaxCmds dispatches (a no-op inside it)
        if (!first) dkCmdBufBarrier(g_cmdbuf, DkBarrier_Full, DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader);
        first = false;
        DkShader *shader = pipeline_of(c);
        if (shader != bound) {
            const DkShader *one[1] = {shader};
            dkCmdBufBindShaders(g_cmdbuf, DkStageFlag_Compute, one, 1);
            bound = shader;
        }
        // Bind the command's dispatch-UBO slot before every dispatch,
        // unconditionally (the index-changed shortcut assumed
        // QMD constbuf state persists across dispatches; the library's
        // job struct says it does, but the first-light boot faulted
        // identically to the unfixed build, so the state tracking is
        // removed as a variable -- and the uniform is rebound per
        // dispatch as a matter of course). One control command.
        dkCmdBufBindUniformBuffer(g_cmdbuf, DkStage_Compute, 0, deko::g_ubo_addr + static_cast<DkGpuAddr>(c.param) * 256, 256);
        ts_pre(c.pipeline);
        dkCmdBufDispatchCompute(g_cmdbuf, c.x, c.y, 1);
        ts_post();
        ++chunk_cmds;
    }
    close_chunk(true);  // the final chunk's close -- the slot-fence signal, the markers, the submit and the flush live in close_chunk (the only close for submits inside kChunkMaxCmds)
    // Timestamps: hand this submit's stamp record to the slot;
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
    // The chunk fence ring shares the slot fences'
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
    // (Instrument only): the two echo programs the bind
    // probes read record delivery back through. Loaded fail-soft:
    // a missing echo file must not cost the painter its backend;
    // the probes fail loudly in that case instead.
    g_echo_ok = load("echo", &g_echo_shader);
    g_echo1_ok = load("echo1", &g_echo1_shader);
    if (!g_echo_ok || !g_echo1_ok)
        std::fprintf(stderr, "[gpu-deko] echo shaders unavailable; round-10 probes will fail loudly\n");
    // (Instrument only): the one-variable ladder arms --
    // the echo with its target buffer (echov), its store
    // opcode (echoas), both (echoav), or its register pressure
    // (echop) changed. Same fail-soft rule as the echo programs above.
    g_echov_ok = load("echov", &g_echov_shader);
    g_echoas_ok = load("echoas", &g_echoas_shader);
    g_echoav_ok = load("echoav", &g_echoav_shader);
    g_echop_ok = load("echop", &g_echop_shader);
    if (!g_echov_ok || !g_echoas_ok || !g_echoav_ok || !g_echop_ok)
        std::fprintf(stderr, "[gpu-deko] ladder shaders unavailable; round-11 probes will fail loudly\n");
    // The two-dispatch gather/scatter split programs
    // Same fail-soft rule as the
    // instruments above: missing files log here and fail the r13
    // probe phases as r13/split-load, never the backend.
    g_split_shaders_ok = load("upload_gather", &g_upload_gather_shader) &&
                         load("upload_scatter", &g_upload_scatter_shader) &&
                         load("copywrite_gather", &g_copywrite_gather_shader);
    if (!g_split_shaders_ok)
        std::fprintf(stderr, "[gpu-deko] split shaders unavailable; round-13 probes will fail loudly\n");
    // (Instrument only): the edge echo -- the
    // echo with its output slot at the pair arena's first word
    // Same fail-soft rule as the
    // instruments above: a missing file logs here and fails the
    // r15/edge phase as r15/edge-load, never the backend.
    g_echoedge_ok = load("echo_edge", &g_echoedge_shader);
    if (!g_echoedge_ok)
        std::fprintf(stderr, "[gpu-deko] edge echo shader unavailable; round-15 probe will fail loudly\n");
    // The L3 kernel-split stage programs
    // Same fail-soft rule as the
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
    // pair. Same fail-soft
    // rule as the instruments above: missing files log here and
    // fail the mp probe phases as mp/load, never the backend.
    g_mp_ok = load("mp_vram", &g_mp_vram_shader) &&
              load("mp_scratch", &g_mp_scratch_shader);
    if (!g_mp_ok)
        std::fprintf(stderr, "[gpu-deko] micro-probe shaders unavailable; mp probe phases will fail loudly\n");
    // The feed-path bisection ladder programs
    // Same fail-soft rule as the
    // instruments above: missing files log here and fail
    // the mp2 probe phases as mp2/load, never the backend.
    // V4 needs no file of its own: it dispatches the
    // STORE stage (g_texel_store_shader, gated by
    // g_split3_shaders_ok in the probe phase).
    g_mp2_ok = load("mp2_v1", &g_mp2_v1_shader) &&
               load("mp2_v2", &g_mp2_v2_shader) &&
               load("mp2_v3w", &g_mp2_v3w_shader) &&
               load("mp2_v3", &g_mp2_v3_shader);
    if (!g_mp2_ok)
        std::fprintf(stderr, "[gpu-deko] mp2 ladder shaders unavailable; mp2 probe phases will fail loudly\n");
    // The arena-truth provenance pair
    // Same fail-soft rule as the
    // instruments above: missing files log here and
    // fail the mp7 provenance phases as mp7/sa-load /
    // mp7/sb-load, never the backend. The DUMP phase
    // needs no file of its own: it dispatches the
    // stage programs (gated by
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
    // PS2_DEKO_TIMESTAMPS: the per-dispatch GPU timestamp
    // instrument, read once, through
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
    // PS2_DEKO_ENCLOG: the encode-log instrument
    // read once, through the
    // config layer. Default off; when off, nothing is logged
    // at encode or wait sites and the submit stream is
    // unchanged.
    const std::string enclog_env = os::env("PS2_DEKO_ENCLOG");
    g_enclog_enabled = !enclog_env.empty() && enclog_env != "0";
    if (g_enclog_enabled)
        std::fprintf(stderr, "[gpu-deko] PS2_DEKO_ENCLOG on: per-command encode log and wait-site markers\n");
    // PS2_DEKO_FLUSHLOG: the flush-log instrument
    // read once, through the
    // config layer. Default off; when off, nothing is logged
    // at the submit/flush sites and the submit stream is
    // unchanged.
    const std::string flushlog_env = os::env("PS2_DEKO_FLUSHLOG");
    g_flushlog_enabled = !flushlog_env.empty() && flushlog_env != "0";
    if (g_flushlog_enabled)
        std::fprintf(stderr, "[gpu-deko] PS2_DEKO_FLUSHLOG on: pre/post markers around submit+flush and the wait_idle flush\n");
    // PS2_DEKO_PRESENTLOG: the present-path instrument
    // read once, through the config
    // layer. Default off; when off, nothing is armed, timed or
    // logged at the present sites and the present path is
    // unchanged.
    const std::string presentlog_env = os::env("PS2_DEKO_PRESENTLOG");
    g_presentlog_enabled = !presentlog_env.empty() && presentlog_env != "0";
    if (g_presentlog_enabled)
        std::fprintf(stderr, "[gpu-deko] PS2_DEKO_PRESENTLOG on: per-frame present timing (wait / copy / total) at the display readback, summary every 300 frames\n");
    return true;
}


// Phase 3 of the self-test: every storage bind through a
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
    // A failed phase no longer ends the suite. Every phase
    // runs and every phase's first wrong word is reported, so one
    // boot prices all the binds (the upload-from-arena verdict was
    // still owed when the cache phase stopped the suite).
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

    // Permutation-map instrument for the two failing upload
    // shapes. The audit exonerates the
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
    // between the two reads. Re-expression: the second
    // dispatch is staged fresh (the same record body appended
    // again -- the arena was cleared by the first submit, so it
    // lands at the same offset -- and the same record pushed
    // again, a new index). The original form dispatched ONE
    // params index from two submits, which measured the single
    // shared params block's persistence across submits, a
    // backend behaviour the ring removes by design;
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

    // Full-vram store census + position triangulation. The
    // maps read only the destination block, so a store that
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
    // store was the only in-strip change; the census sees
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
    // scratch; a kernel proven clean in every position since the first version).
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

    // Execution-level discriminator. The census proved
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
    // beside upload.dksh for a same-NRO A/B boot.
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
    // wherever they land (mapped only the two blocks).
    for (std::uint32_t i = 0; i < 128; ++i) cache[128 + i] = 0xE5000000u + i;
    for (std::uint32_t i = 0; i < 128; ++i) cache[512 + i] = 0xE6000000u + i;
    seed_block(0, 16);
    seed_block(32, 16);
    {
        // Both records in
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

    // Copy_write population gradient. cachemap's 27
    // single-lane upload stores all landed; copy_write
    // at 64 lanes stored nothing anywhere. These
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





    // Map the cache read path's index transformation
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


    // Params echo. Every earlier round inferred what the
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
            // The arena bodies are staged per submit
            // window. submit() clears the arena staging after
            // every submit and the ring gives each
            // submit its own data block, so bodies appended once
            // exist only in the first run's image -- with the
            // layout, pechoR and pecho2 read a previous slot image's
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
                stage_bodies();  // this window stages the bodies its two records read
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


    // One-variable ladder off the echo. The echo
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
    // Every arm echoes the plants (the upload-shaped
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
            // Staged per submit window, exactly as in
            // the echo phases (see the stage_bodies note there): the
            // first call stages a1pecho's window and fixes a_at;
            // every later arm re-stages before its submit. (In
            // the earlier layout the arms passed only because the slots
            // they landed on still held echo images with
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


    // The edge echo. The
    // split's gather faulted on its first pair store at scratch
    // byte 0x800000 -- the first byte past the previous scratch
    // size, in the tail the growth appended. This phase
    // runs the proven echo kernel with its output slot
    // moved to the pair arena's first word (GS_PAIR_BASE): the same
    // short program, the same plain scratch stores, at the arena's
    // address, through the snapshot pipeline slot in its own
    // submit. The params record is the upload-shaped plant
    // with word 0 = GS_PAIR_BASE; the destination is seeded through
    // the CPU pointer exactly as the echo phases seed. Decisive
    // lines:
    //   - a GPU page fault at scratch base + 0x800000 in this
    //     phase's fence wait (the dkFenceWait block) convicts the
    //     grown tail's mapping extent; the readback then reports
    //     the seed against r15/edge-*, and the seed is then relocated.
    //   - no fault and no r15/edge FAILED line: the arena address
    //     is writable by a short kernel, and the gather kernel
    //     itself stands convicted instead.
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
            // the submit, below: the sample was moved to
            // the block this phase's list actually binds.
            for (std::uint32_t k = 0; k < 64; ++k) edge_scratch[GS_PAIR_BASE + k] = 0xDEAD0000u + k;
            g_pipelines[kSnapshot] = g_echoedge_shader;
            const std::uint32_t param = push_params({pv[0], pv[1], pv[2], pv[3], pv[4], pv[5], pv[6], pv[7],
                                                     pv[8], pv[9], pv[10], pv[11], pv[12], pv[13], pv[14], pv[15]});
            dispatch_linear(kSnapshot, 64, param);
            submit(nullptr);
            deko_wait_idle();
            // The arena expectation is sampled HERE,
            // after the submit, from g_data as submit() left it
            // -- the executing slot's block, the one this phase's
            // list bound. (The previous code sampled before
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


    // The mp2-v4 phase verbatim, transplanted
    // to the r16 block's doorstep. Construction is V4's exactly -- host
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

    // The L3 kernel-split phases. Each of the three standing shapes runs through the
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
                restage();  // stage this window's arena inputs, if the shape has any (the data64 payload)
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
                              // FETCH reads the payload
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

    // Micro-probe: the
    // smallest possible store-bearing programs, built to convict
    // or clear the (address, data) pairing inside the memory
    // pipeline -- the sole surviving address now that both SASS
    // reads (the upload trace) prove the compiled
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
    // log carries the full map. Placed before the split
    // phases on purpose: anything after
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

    // The feed-path bisection ladder
    // The micro-probe above proved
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
    //
    // Placed before the split phases on purpose.
    // Missing ladder shaders fail as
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

    // The chain bisection.
    // The ladder exonerated every single feed element:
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
    // it.
    // Placed before the split phases on purpose.
    // Missing stage shaders fail the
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

    // The r16 cache shape replicated stage
    // for stage, transplanted late. Construction is the r16 phase's exactly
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
    // Placed before the split phases on purpose.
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

    // mp4-p1's full lineage with the store
    // targets remapped to consecutive vram words in lane
    // order. The stage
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

    // mp2-v4's construction with the store
    // targets set to the PS2 page-swizzled addresses
    // mp4-p1 used. The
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

    // Q3 (control): mp4-p1 rebuilt through Q1's
    // record form. The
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

    // P1's descriptor end-state, host-authored
    // P1's phase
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

    // The deviation control. R-A verbatim except the two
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
    // swizzled targets.
    // the gate scores the REGISTERED pattern above --
    // word 0 holding lane 0's or lane 1's value, word 1
    // STALE, every other word exact -- not the clean
    // values: the clean-value fail()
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
            bool ra2_registered = true;  // registered-pattern accounting (see the header comment)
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
                // Only an outcome OUTSIDE the registered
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

    // P1 under full lineage with the
    // 64 texels split across 4 rectangle records
    // Everything is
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

    // P1 under full lineage with
    // the 64 texels split across 16 rectangle records
    // Everything is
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

    // P1's lineage, then the arena truth
    // Construction is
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
    // arena holds no header or count words. The diff
    // against R-A's host-written list is computed by a
    // host-side diff script.
    // Stage mismatches fail() as mp7/dump-expand /
    // -locate / -fetch in the standing form
    // (provenance, not the verdict); the STORE verdict
    // also fail()s as mp7/dump-store. Missing stage
    // shaders fail the phase as mp7/dump-load, never
    // the backend. Placed before the split phases
    // on purpose.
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

    // Provenance, minimal touch
    // R-A verbatim --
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

    // Provenance, full copy
    // R-A verbatim --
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

    // Scatter/gather isolation instruments
    // The r13 phases share one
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

    // The two-dispatch gather/scatter phases
    // Each phase runs the split form
    // of a standing failing shape through the snapshot pipeline
    // slot, exactly like the echo family.
    // The two dispatches go in SEPARATE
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
    // Phase 2: per-dispatch params record index delivery. The
    // test above cannot distinguish "the dispatch UBO delivered index 0"
    // from "the index read as 0 anyway" -- and the first multi-command
    // submit of both gate boots faulted because every dispatch ran on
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

'''

GLOBALS_NEW = r'''#ifndef PS2_DEKO
WGPUQuerySet g_queries = nullptr;
WGPUBuffer g_query_resolve = nullptr, g_query_read = nullptr;
#endif
bool g_query_pending = false, g_query_ready = false;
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
// g_params and g_data are the
// CURRENT command slot's blocks, re-pointed by submit() after it waits
// the slot's fence; the per-slot blocks live in deko::g_params_ring /
// deko::g_data_ring and are grown uniformly by ensure_capacity().
DkShader g_pipelines[kPipelines];
DkShader g_raster_mip_shader;
bool g_raster_mip_ok = false;
DkShader g_echo_shader, g_echo1_shader;  // params-echo instrument programs (not pipeline entries; see deko_bind_probes)
bool g_echo_ok = false, g_echo1_ok = false;
DkShader g_echov_shader, g_echoas_shader, g_echoav_shader, g_echop_shader;  // one-variable ladder arms (not pipeline entries; see deko_bind_probes)
bool g_echov_ok = false, g_echoas_ok = false, g_echoav_ok = false, g_echop_ok = false;
DkShader g_upload_gather_shader, g_upload_scatter_shader, g_copywrite_gather_shader;  // two-dispatch gather/scatter split (not pipeline entries; see deko_bind_probes)
bool g_split_shaders_ok = false;
DkShader g_echoedge_shader;  // edge echo at the pair-arena base (not a pipeline entry; see deko_bind_probes)
bool g_echoedge_ok = false;
DkShader g_upload_expand_shader, g_copywrite_expand_shader, g_texel_locate_shader, g_texel_fetch_shader, g_texel_store_shader;  // L3 kernel-split stages (not pipeline entries; see deko_bind_probes)
bool g_split3_shaders_ok = false;
DkShader g_mp_vram_shader, g_mp_scratch_shader;  // micro-probe: per-lane constant store pair (not pipeline entries; see deko_bind_probes)
bool g_mp_ok = false;
DkShader g_mp2_v1_shader, g_mp2_v2_shader, g_mp2_v3w_shader, g_mp2_v3_shader;  // feed-path bisection ladder off the micro-probe (not pipeline entries; see deko_bind_probes)
bool g_mp2_ok = false;
DkShader g_mp7_touch_shader, g_mp7_copy_shader;  // arena-truth provenance pair (not pipeline entries; see deko_bind_probes)
bool g_mp7_ok = false;
bool g_split3_enabled = false;  // PS2_DEKO_SPLIT3, read once in deko_load_shaders
bool g_split3_armed = false;    // set once the init self-test has run: production submits only
bool g_split_enabled = false;  // PS2_DEKO_SPLIT, read once in deko_load_shaders
bool g_split_armed = false;    // set once the init self-test has run: production submits only
bool g_ts_enabled = false;  // PS2_DEKO_TIMESTAMPS, read once in deko_load_shaders
bool g_enclog_enabled = false;  // PS2_DEKO_ENCLOG, read once in deko_load_shaders
bool g_flushlog_enabled = false;  // PS2_DEKO_FLUSHLOG, read once in deko_load_shaders
bool g_presentlog_enabled = false;  // PS2_DEKO_PRESENTLOG, read once in deko_load_shaders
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
std::uint64_t g_params_size = 0, g_data_size = 0;
#ifndef PS2_DEKO
WGPUBindGroupLayout g_layout = nullptr;
WGPUPipelineLayout g_pipeline_layout = nullptr;
WGPUBindGroup g_group = nullptr;
WGPUComputePipeline g_pipelines[kPipelines] = {};
#endif
'''

PIPELINE_OF_NEW = r'''DkShader *pipeline_of(const Command &c) {
    if (c.mip && c.pipeline == kRaster && g_raster_mip_ok) return &g_raster_mip_shader;
    return &g_pipelines[c.pipeline];
}

'''

ENSURE_CAPACITY_NEW = r'''void ensure_capacity() {
    const std::uint64_t data_bytes = std::max<std::uint64_t>((g_arena.size() + g_shapes.begin) * 4, 16);
    if (data_bytes > g_data_size) {
        // The per-slot
        // arenas grow by doubling from a 1 MiB rounding -- the
        // shared block's 4 MiB rounding would cost 32 MiB
        // across the ring, and the largest arena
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

'''

MAKE_BUFFER_NEW = r'''DkBuf *make_buffer(std::uint64_t size, WGPUBufferUsage) { return deko_new_buffer(size); }

'''

SUBMIT_NEW = r'''void submit(WGPUTextureView present_view = nullptr) {
    (void)present_view;  // v1 has no surface: present is the SDL readback path
    if (g_commands.empty()) return;
    post::drain();
    finish_tiles(true);
    place_shapes();
    // Take this
    // submit's command slot and wait its fence BEFORE
    // ensure_capacity() / upload_data() / the params memcpy
    // rewrite the slot's data/params blocks -- the wait
    // deko_submit_commands used to pay at its head,
    // relocated to before the rewrites, so no list still
    // executing can observe another submit's arena or
    // params state. The [wait] slot-reuse marker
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
    g_commands.clear();
    g_command_info.clear();
    ++g_serial;
    g_param_records.clear();
    g_arena.clear();
    g_shapes.restart();
    g_decoded_used = 0;
    g_clut_loads = 0;
}

'''

READ_BACK_NEW = r'''// Present-path instrument (PS2_DEKO_PRESENTLOG): every presented picture pays a full
// GPU drain (deko_wait_idle in read_back below) and an
// uncached frame copy, both on the render thread's CPU,
// between submits -- no GPU-side instrument can see either:
// the timestamps price dispatches inside submits, and the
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
std::uint32_t g_presentlog_wait_samples[300] = {}, g_presentlog_copy_samples[300] = {}, g_presentlog_total_samples[300] = {};  // the last 300 frames, ring by frame count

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
    const std::uint32_t i = static_cast<std::uint32_t>(g_presentlog_frames % 300);
    g_presentlog_wait_samples[i] = static_cast<std::uint32_t>(g_presentlog_wait_us);
    g_presentlog_copy_samples[i] = static_cast<std::uint32_t>(g_presentlog_copy_us);
    g_presentlog_total_samples[i] = static_cast<std::uint32_t>(total_us);
    ++g_presentlog_frames;
    std::fprintf(stderr, "[gpu-deko] [present] frame %llu: total %llu us, wait %llu us, copy %llu us (%llu bytes)\n",
                 static_cast<unsigned long long>(g_presentlog_frames), static_cast<unsigned long long>(total_us),
                 static_cast<unsigned long long>(g_presentlog_wait_us), static_cast<unsigned long long>(g_presentlog_copy_us),
                 static_cast<unsigned long long>(bytes));
    if (g_presentlog_frames % 300 == 0) {
        std::uint32_t w[300], c[300], t[300];
        std::memcpy(w, g_presentlog_wait_samples, sizeof w);
        std::memcpy(c, g_presentlog_copy_samples, sizeof c);
        std::memcpy(t, g_presentlog_total_samples, sizeof t);
        std::fprintf(stderr, "[gpu-deko] [present] summary at frame %llu (last 300): total median %u us p90 %u us; wait median %u us p90 %u us; copy median %u us p90 %u us\n",
                     static_cast<unsigned long long>(g_presentlog_frames),
                     presentlog_percentile(t, 300, 50), presentlog_percentile(t, 300, 90),
                     presentlog_percentile(w, 300, 50), presentlog_percentile(w, 300, 90),
                     presentlog_percentile(c, 300, 50), presentlog_percentile(c, 300, 90));
    }
}

void read_back(WGPUBuffer source, std::uint64_t bytes, void *out, std::uint64_t offset = 0) {
    post::drain();
    if (!source || !bytes) return;
    // Wait-site marker.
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
    std::memcpy(out, static_cast<DkBuf *>(source)->cpu + offset, bytes);
    if (presentlog_timed) {
        const auto presentlog_done = std::chrono::steady_clock::now();
        g_presentlog_wait_us = presentlog_us(presentlog_wait_from, presentlog_copy_from);
        g_presentlog_copy_us = presentlog_us(presentlog_copy_from, presentlog_done);
    }
}

'''

WAIT_GPU_NEW = r'''void wait_gpu() { deko_wait_idle(); }

'''

WAIT_IDLE_NEW = r'''void wait_idle() {
    // Wait-site marker.
    if (g_enclog_enabled) std::fprintf(stderr, "[gpu-deko] [wait] wait_idle\n");
    flush_all();
    submit();
    post::drain();
    deko_wait_idle();
}

'''

COLLECT_NEW = r'''void collect_download() {
    if (!g_pending.busy || !g_pending.ready) return;
    g_pending.busy = g_pending.ready = false;  // download_async already copied the bytes out
}

'''

DOWNLOAD_ASYNC_NEW = r'''bool download_async(std::uint8_t *memory, std::uint32_t offset, std::uint32_t bytes, std::uint32_t serial) {
    // No staging copy and no map under deko: the blocks are CPU-readable,
    // so the download completes before returning and finish_download only
    // confirms it. (The mirror mode that wants true asynchrony is refused
    // by this backend's init.)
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

'''

FINISH_DOWNLOAD_NEW = r'''bool finish_download(std::uint32_t serial) {
    if (!g_pending.busy || g_pending.serial != serial) return false;
    const bool done = g_pending.ready;  // the bytes were placed by download_async itself
    collect_download();
    return done;
}

'''

SURFACE_NEW = r'''// No surface in v1: gs.cpp's present() asks
// has_surface() first and falls back to the display() readback, which the
// SDL window presents exactly as it does for the software renderer.
bool attach_surface(const SurfaceTarget &) { return false; }
void resize_surface(std::uint32_t, std::uint32_t) {}
bool has_surface() { return false; }

'''

SET_OVERLAY_NEW = r'''void set_overlay(const std::uint32_t *rgba, std::uint32_t width, std::uint32_t height, std::uint32_t x, std::uint32_t y) {
    (void)rgba;
    (void)width;
    (void)height;
    (void)x;
    (void)y;
    g_overlay.on = false;  // the overlay rides the surface path, which this backend does not have in v1
}

'''

DISPLAY_ASYNC_NEW = r'''bool display_async(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    // Synchronous, like display(): the async download ring belongs to the
    // mirror mode this backend refuses.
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

'''

POST_RUN_NEW = "void run(Job &) {}\n\n"
POST_LOOP_NEW = "void loop() {}\n\n"
POST_SLOT_NEW = """Job &slot() {
    static Job dummy;
    return dummy;
}

"""
POST_GO_NEW = "void go() {}\n\n"

BENCH_STUBS_NEW = "void bench_start() {}\nvoid bench_run() {}\n\n"
BENCH_CAPTURE_NEW = "void bench_capture() {}\n\n"

ENTRY_INCLUDE_OLD = "#include <cstdio>\n#include <cstdlib>"
ENTRY_INCLUDE_NEW = "#include <cstdio>\n#include <cstdlib>\n#ifdef PS2_DEKO\n#include <cstring>\n#endif"

ENTRY_BRIDGE = r'''
#ifdef PS2_DEKO
    // The deko build chooses its backend the way gs.cpp always has, through
    // PS2_GS, but gs.cpp reads that knob with std::getenv, which the config
    // file cannot reach. Bridge it here, for the same reason PS2_SDL_RENDERER
    // is set above: a PS2_GS= line in config.txt is honoured, and without
    // one gs.cpp's own default (the GPU path) rules.
    if (FILE *config = std::fopen("sdmc:/switch/cttr-ps2/config.txt", "r")) {
        char line[256];
        while (std::fgets(line, sizeof line, config)) {
            if (std::strncmp(line, "PS2_GS=", 7) == 0) {
                char *value = line + 7;
                value[std::strcspn(value, "\r\n ")] = '\0';
                if (*value) {
                    setenv("PS2_GS", value, 1);
                    std::fprintf(stderr, "[cttr-nx] PS2_GS=%s (from config.txt)\n", value);
                }
            }
        }
        std::fclose(config);
    }
#endif
'''


def patch_gpu(text):
    # Includes: the deko3d header joins under the define.
    text = rep(text,
               "#include <webgpu/webgpu.h>\n#ifndef __EMSCRIPTEN__\n#include <webgpu/wgpu.h>\n#endif\n",
               "#include <webgpu/webgpu.h>\n#ifndef __EMSCRIPTEN__\n#include <webgpu/wgpu.h>\n#endif\n#ifdef PS2_DEKO\n#include <deko3d.h>\n#endif\n",
               label="include")

    # Surface/blit globals: wgpu-only.
    text = span(text, "WGPUInstance g_instance = nullptr;", "WGPUBuffer g_blit_params = nullptr;",
                "wrap_ifndef", label="surface globals", end_inclusive=True)

    # Device/buffer globals: the DkBuf seam.
    text = span(text, "WGPUQuerySet g_queries = nullptr;", "WGPUComputePipeline g_pipelines[kPipelines] = {};",
                "replace", new_text=GLOBALS_NEW, label="device globals", end_inclusive=True)

    # Mip pipeline globals: the deko build loads the variant at init instead.
    text = span(text, "WGPUComputePipeline g_raster_mip = nullptr;", "std::mutex g_raster_mip_lock;",
                "wrap_ifndef", label="mip globals", end_inclusive=True)

    # pipeline_of: DkShader* under deko.
    text = span(text, "WGPUComputePipeline pipeline_of(const Command &c) {",
                "struct CommandInfo {",
                "ifdef_else", new_text=PIPELINE_OF_NEW, label="pipeline_of")

    # wt::write: a memcpy into the block under deko.
    text = rep(text,
               "    wgpuQueueWriteBuffer(queue, buffer, offset, data, size);",
               "#ifdef PS2_DEKO\n        (void)queue;\n        if (buffer && data && size) std::memcpy(static_cast<DkBuf *>(buffer)->cpu + offset, data, size);\n#else\n    wgpuQueueWriteBuffer(queue, buffer, offset, data, size);\n#endif",
               label="wt::write")

    # post:: the submit thread never runs under deko.
    text = rep(text, "int mode() {\n#ifdef __EMSCRIPTEN__",
               "int mode() {\n#if defined(__EMSCRIPTEN__) || defined(PS2_DEKO)",
               label="post::mode")
    text = span(text, "void run(Job &j) {", "void loop() {", "ifdef_else", new_text=POST_RUN_NEW, label="post::run")
    text = span(text, "void loop() {", "void drain() {", "ifdef_else", new_text=POST_LOOP_NEW, label="post::loop")
    text = span(text, "Job &slot() {", "void go() {", "ifdef_else", new_text=POST_SLOT_NEW, label="post::slot")
    text = span(text, "void go() {", "}  // namespace post", "ifdef_else", new_text=POST_GO_NEW, label="post::go")

    # The decoded-texture cache buffer keeps its name, changes its type.
    text = rep(text, "WGPUBuffer g_cache = nullptr;",
               "#ifdef PS2_DEKO\nDkBuf *g_cache = nullptr;\n#else\nWGPUBuffer g_cache = nullptr;\n#endif",
               label="g_cache")

    # pump(): nothing to poll; the caller just wants to yield.
    text = rep(text,
               "void pump() {\n#ifdef __EMSCRIPTEN__\n    browser_yield();\n    wgpuInstanceProcessEvents(g_instance);\n#else\n    if (g_device) wgpuDevicePoll(g_device, true, nullptr);\n    else wgpuInstanceProcessEvents(g_instance);\n#endif\n}",
               "void pump() {\n#ifdef PS2_DEKO\n    std::this_thread::yield();\n#elif defined(__EMSCRIPTEN__)\n    browser_yield();\n    wgpuInstanceProcessEvents(g_instance);\n#else\n    if (g_device) wgpuDevicePoll(g_device, true, nullptr);\n    else wgpuInstanceProcessEvents(g_instance);\n#endif\n}",
               label="pump")

    # The deko implementation section.
    text = rep(text, "bool wt::post_totals(std::uint64_t &ns, std::uint64_t &jobs) {",
               DEKO_SECTION + "bool wt::post_totals(std::uint64_t &ns, std::uint64_t &jobs) {",
               label="deko section")

    # make_buffer / make_group / ensure_capacity.
    text = rep(text,
               "WGPUBuffer make_buffer(std::uint64_t size, WGPUBufferUsage usage) {\n    WGPUBufferDescriptor d = WGPU_BUFFER_DESCRIPTOR_INIT;\n    d.size = size;\n    d.usage = usage;\n    return wgpuDeviceCreateBuffer(g_device, &d);\n}",
               "#ifdef PS2_DEKO\n" + MAKE_BUFFER_NEW + "#else\nWGPUBuffer make_buffer(std::uint64_t size, WGPUBufferUsage usage) {\n    WGPUBufferDescriptor d = WGPU_BUFFER_DESCRIPTOR_INIT;\n    d.size = size;\n    d.usage = usage;\n    return wgpuDeviceCreateBuffer(g_device, &d);\n}\n#endif",
               label="make_buffer")
    text = span(text, "WGPUBindGroup make_group(WGPUBuffer params, WGPUBuffer data) {",
                "// The data buffer holds the arena", "wrap_ifndef", label="make_group")
    text = span(text, "void ensure_capacity() {", "void profile_submit() {",
                "ifdef_else", new_text=ENSURE_CAPACITY_NEW, label="ensure_capacity")

    # profile_submit + bench_capture: profile never runs (its only caller is
    # the wgpu submit); bench_capture needs an inert body because submit's
    # portable head still names it.
    text = span(text, "void profile_submit() {", "void submit(WGPUTextureView present_view = nullptr) {",
                "ifdef_else", new_text=BENCH_CAPTURE_NEW, label="profile/bench_capture")

    # submit / read_back / wait_gpu.
    text = span(text, "void submit(WGPUTextureView present_view = nullptr) {", "void read_back(WGPUBuffer source",
                "ifdef_else", new_text=SUBMIT_NEW, label="submit")
    text = span(text, "void read_back(WGPUBuffer source", "void wait_gpu() {",
                "ifdef_else", new_text=READ_BACK_NEW, label="read_back")
    text = span(text, "void wait_gpu() {", "void bench_start() {",
                "ifdef_else", new_text=WAIT_GPU_NEW, label="wait_gpu")

    # The bench apparatus is wgpu-only; flush() still calls its two hooks.
    text = span(text, "void bench_start() {", "std::uint32_t mip_top_of(const std::uint32_t *mip) {",
                "ifdef_else", new_text=BENCH_STUBS_NEW, label="bench span")

    # find_dxc / open_backend: replaced by deko_device_init() in init.
    text = span(text, "static std::string find_dxc() {", "static const char *g_dx12_compiler",
                "wrap_ifndef", label="find_dxc")
    text = span(text, "static bool open_backend(", "bool init(Mode m) {",
                "wrap_ifndef", label="open_backend")

    # init: mirror refusal, backend open, bench knob, tile/scale gate,
    # tables upload, timestamps, layouts + shader module, hw context, self-test.
    text = rep(text, "    if (m == Mode::off) return false;\n    stat::init();",
               "    if (m == Mode::off) return false;\n#ifdef PS2_DEKO\n    if (m == Mode::mirror) {\n        std::fprintf(stderr, \"[gpu-deko] mirror mode is not supported by the deko backend yet; using the software renderer\\n\");\n        return false;\n    }\n#endif\n    stat::init();",
               label="init mirror")
    text = span(text, "    struct Try {", "    g_queue = wgpuDeviceGetQueue(g_device);",
                "ifdef_else", new_text="    if (!deko_device_init()) return false;\n", label="init backend", end_inclusive=True)
    text = span(text, "    if (const std::string spec = os::env(\"PS2_GPU_BENCH\"); !spec.empty()) {",
                "    if (const char *scale = std::getenv(\"PS2_SCALE\"))",
                "wrap_ifndef", label="init bench knob")
    text = rep(text, "    tiles::configure(static_cast<int>(g_scale), g_tile);",
               "    tiles::configure(static_cast<int>(g_scale), g_tile);\n#ifdef PS2_DEKO\n    if (g_scale != 1 || g_tile != 8) {\n        std::fprintf(stderr, \"[gpu-deko] the precompiled shaders bake SCALE=1 and TILE=8 (PS2_SCALE=%u, PS2_TILE=%d); using the software renderer\\n\", g_scale, g_tile);\n        return false;\n    }\n#endif",
               label="init tile gate")
    text = rep(text, "    wgpuQueueWriteBuffer(g_queue, g_tables, 0, tables.data(), tables.size() * 4);",
               "#ifdef PS2_DEKO\n    std::memcpy(g_tables->cpu, tables.data(), tables.size() * 4);\n#else\n    wgpuQueueWriteBuffer(g_queue, g_tables, 0, tables.data(), tables.size() * 4);\n#endif",
               label="init tables")
    text = span(text, "    if (g_timestamps) {\n        WGPUQuerySetDescriptor qd", "    WGPUBindGroupLayoutEntry le[8] = {};",
                "wrap_ifndef", label="init timestamps")
    text = span(text, "    WGPUBindGroupLayoutEntry le[8] = {};", "    ensure_capacity();",
                "ifdef_else", new_text="    if (!deko_load_shaders()) return false;\n", label="init shaders")
    text = span(text, "    if (hw::enabled() && !g_bench.configured && os::env(\"PS2_GPU_HW_LIVE\") != \"0\") {", "        g_live = hw::live_init(hc);\n    }",
                "wrap_ifndef", label="init hw context", end_inclusive=True)
    # The pair-arena constants and the appended scratch region.
    text = rep(text, "std::uint32_t g_scale = 1, g_copy_words = 1u << 20, g_field_words = 1u << 19;",
               "std::uint32_t g_scale = 1, g_copy_words = 1u << 20, g_field_words = 1u << 19;\n// The gather/scatter pair arena\n// appended to scratch -- 65,536 (final word, shift, mask, value) pairs.\n// GS_PAIR_BASE is the previous scratch total in words at SCALE=1\n// (g_copy_words + 2 * g_field_words); the deko backend bakes SCALE=1.\nconstexpr std::uint64_t GS_PAIR_WORDS = 65536ull * 4;\nconstexpr std::uint32_t GS_PAIR_BASE = 2097152u;",
               label="pairwords")
    text = rep(text, "    g_scratch = make_buffer((static_cast<std::uint64_t>(g_copy_words) + 2ull * g_field_words) * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc);",
               "    g_scratch = make_buffer((static_cast<std::uint64_t>(g_copy_words) + 2ull * g_field_words + GS_PAIR_WORDS) * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc);",
               label="scratch pair arena")
    text = rep(text, "    g_mode = m;\n    g_current_mode = m;",
               "#ifdef PS2_DEKO\n    if (!deko_self_test()) return false;\n    g_split_armed = g_split_enabled;  // the split wiring engages only now, so every self-test submit above ran the unsplit kernels\n    g_split3_armed = g_split3_enabled;  // the L3 wiring engages only now, under the same rule\n#endif\n    g_mode = m;\n    g_current_mode = m;",
               label="init self-test")

    # wait_idle (its span ends at the PendingDownload struct), then the
    # download family behind it.
    text = span(text, "void wait_idle() {", "struct PendingDownload {",
                "ifdef_else", new_text=WAIT_IDLE_NEW, label="wait_idle")
    text = span(text, "void collect_download() {", "bool download_async(std::uint8_t *memory",
                "ifdef_else", new_text=COLLECT_NEW, label="collect_download")
    text = span(text, "bool download_async(std::uint8_t *memory", "bool finish_download(std::uint32_t serial) {",
                "ifdef_else", new_text=DOWNLOAD_ASYNC_NEW, label="download_async")
    text = span(text, "bool finish_download(std::uint32_t serial) {", "void download(std::uint8_t *memory",
                "ifdef_else", new_text=FINISH_DOWNLOAD_NEW, label="finish_download")

    # write_state's three uploads.
    text = rep(text, "        wgpuQueueWriteBuffer(g_queue, g_vram, 0, vram.data(), vram.size() * 4);",
               "#ifdef PS2_DEKO\n        std::memcpy(g_vram->cpu, vram.data(), vram.size() * 4);\n#else\n        wgpuQueueWriteBuffer(g_queue, g_vram, 0, vram.data(), vram.size() * 4);\n#endif",
               label="write_state vram")
    text = rep(text, "        wgpuQueueWriteBuffer(g_queue, g_vram, 0, layers.data(), layers.size() * 4);",
               "#ifdef PS2_DEKO\n        std::memcpy(g_vram->cpu, layers.data(), layers.size() * 4);\n#else\n        wgpuQueueWriteBuffer(g_queue, g_vram, 0, layers.data(), layers.size() * 4);\n#endif",
               label="write_state layers")
    text = rep(text, "    if (clut.size() >= kClutEntries) wgpuQueueWriteBuffer(g_queue, g_clut, static_cast<std::uint64_t>(g_clut_slot) * kClutEntries * 4, clut.data(), kClutEntries * 4);",
               "    if (clut.size() >= kClutEntries)\n#ifdef PS2_DEKO\n        std::memcpy(g_clut->cpu + static_cast<std::uint64_t>(g_clut_slot) * kClutEntries * 4, clut.data(), kClutEntries * 4);\n#else\n        wgpuQueueWriteBuffer(g_queue, g_clut, static_cast<std::uint64_t>(g_clut_slot) * kClutEntries * 4, clut.data(), kClutEntries * 4);\n#endif",
               label="write_state clut")

    # Surface machinery out; three stubs in.
    text = span(text, "void configure_surface() {", "struct PresentLog {",
                "ifdef_else", new_text=SURFACE_NEW, label="surface span")
    text = span(text, "struct PresentLog {", "void push_display(const DisplaySource &src, std::uint32_t scratch_at, std::uint32_t param) {",
                "wrap_ifndef", label="present log span")

    # present(): unreachable without a surface; keep the symbol honest.
    idx_shader = text.index("const char *kOverlayShader")
    idx_ns = text.rfind("namespace {", 0, idx_shader)
    start = text.index("bool present(const DisplaySource &src) {")
    orig = text[start:idx_ns]
    if not orig.endswith("\n"):
        orig += "\n"
    text = text[:start] + "#ifdef PS2_DEKO\nbool present(const DisplaySource &) { return false; }\n#else\n" + orig + "#endif  // PS2_DEKO\n" + text[idx_ns:]

    # Overlay shader/pipeline out; set_overlay and present_again stubbed.
    idx_shader = text.index("const char *kOverlayShader")
    idx_ns = text.rfind("namespace {", 0, idx_shader)
    end = text.index("void set_overlay(const std::uint32_t *rgba, std::uint32_t width, std::uint32_t height, std::uint32_t x, std::uint32_t y) {")
    orig = text[idx_ns:end]
    if not orig.endswith("\n"):
        orig += "\n"
    text = text[:idx_ns] + "#ifndef PS2_DEKO\n" + orig + "#endif  // !PS2_DEKO\n" + text[end:]
    text = span(text, "void set_overlay(const std::uint32_t *rgba, std::uint32_t width, std::uint32_t height, std::uint32_t x, std::uint32_t y) {",
                "bool present_again() {", "ifdef_else", new_text=SET_OVERLAY_NEW, label="set_overlay")
    text = span(text, "bool present_again() {", "double busy_ms() {",
                "ifdef_else", new_text="bool present_again() { return false; }\n\n", label="present_again")

    # display_async: synchronous under deko.
    text = span(text, "bool display_async(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {",
                "bool display(const DisplaySource &src", "ifdef_else", new_text=DISPLAY_ASYNC_NEW, label="display_async")
    return text


def patch_entry(text):
    text = rep(text, ENTRY_INCLUDE_OLD, ENTRY_INCLUDE_NEW, label="entry include")
    text = rep(text, "    std::setvbuf(stdout, nullptr, _IOLBF, 0);",
               "    std::setvbuf(stdout, nullptr, _IOLBF, 0);" + ENTRY_BRIDGE, label="entry bridge")
    return text


def main():
    gpu_text = GPU.read_text()
    entry_text = ENTRY.read_text()
    if "PS2_DEKO" in gpu_text:
        print("gpu.cpp already carries PS2_DEKO edits; refusing to patch twice")
        return 1
    new_gpu = patch_gpu(gpu_text)
    new_entry = patch_entry(entry_text)
    if failures:
        print("ANCHOR FAILURES:")
        for f in failures:
            print(" -", f)
        return 1
    if CHECK_ONLY:
        print("all anchors OK (check only, nothing written)")
        return 0
    backup = ROOT / "spike-scratch/pre-deko-backup"
    backup.mkdir(parents=True, exist_ok=True)
    shutil.copy2(GPU, backup / "gpu.cpp")
    shutil.copy2(ENTRY, backup / "switch_entry.cpp")
    GPU.write_text(new_gpu)
    ENTRY.write_text(new_entry)
    print(f"patched gpu.cpp ({len(gpu_text)} -> {len(new_gpu)} bytes) and switch_entry.cpp; backups in {backup}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
