// texswap.hpp: swap whole Pure3D image payloads as they come off the disc, matched by content.
//
// A swap file holds entries of {payload length, FNV-1a 64 of the original payload, one replacement payload per layout}. The
// payload is the palette + pixel bytes that follow a "P3DI" image header (header: "P3DI", type, width, height, bpp, palette bytes,
// pixel bytes; the payload starts 28 bytes after the magic). Every disc read is scanned for the magic; a payload whose length and
// hash match an entry is replaced in the read buffer with the current layout's bytes. A payload cut by the end of a read is
// completed from the disc (one extra small read) and its location remembered, so the rest of it is replaced when the next read
// brings it in. Locations of matched payloads are kept, so a later read that starts inside one is patched too. The disc is
// read-only, so a remembered location always still holds the original bytes; open() of another image calls reset().
//
// Layouts (the button prompts: 0 = buttons by label, 1 = by position): set_layout() changes the bytes later reads get, and also
// rewrites copies the game already holds in its memory (palette and pixels searched separately, every match collected before
// any is written, so two layouts that trade pictures do not undo each other).
//
// Inert without a swap file: apply() returns at once. Header-only so the desk test, disc.cpp and the window share the exact code.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <vector>

namespace ps2::texswap {

using RawReader = std::function<std::size_t(std::uint64_t offset, void *out, std::size_t size)>;

struct Entry {
    std::uint32_t length = 0;
    std::uint32_t palette = 0;  // bytes of palette at the start of the payload (the rest is pixels); 0 = unknown
    std::uint64_t hash = 0;
    std::vector<std::vector<std::uint8_t>> layouts;  // one replacement payload per layout
    const std::vector<std::uint8_t> &bytes(int layout) const {
        return layouts[static_cast<std::size_t>(std::clamp(layout, 0, static_cast<int>(layouts.size()) - 1))];
    }
};

struct Known {
    std::uint64_t start;  // disc offset of the payload
    std::uint32_t entry;
};

inline std::vector<Entry> g_entries;
inline std::vector<Known> g_known;  // small: one per distinct payload location seen this session
inline std::uint32_t g_swapped = 0;
inline int g_layout = 1;            // set before the game reads (the window, from keys.ini) and by set_layout()
inline std::atomic<int> g_replay{0};  // set by set_layout (any thread), taken by the GS thread (see the GS side below)
inline bool g_log = true;

inline std::uint64_t fnv64(const std::uint8_t *p, std::size_t n, std::uint64_t h = 0xcbf29ce484222325ull) {
    for (std::size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}

inline std::uint32_t rd32(const std::uint8_t *p) {
    std::uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

inline bool active() { return !g_entries.empty(); }

inline void reset() { g_known.clear(); }

// File: "TXSW0002", u32 count, u32 layouts, then per entry u32 length, u32 palette bytes, u64 hash, layouts x length bytes.
// Returns the number of entries loaded (0 on any damage: then nothing is swapped).
inline std::size_t load(std::FILE *f) {
    g_entries.clear();
    g_known.clear();
    if (!f) return 0;
    char magic[8];
    std::uint32_t count = 0, layouts = 0;
    if (std::fread(magic, 1, 8, f) != 8 || std::memcmp(magic, "TXSW0002", 8) != 0 || std::fread(&count, 4, 1, f) != 1 ||
        std::fread(&layouts, 4, 1, f) != 1 || count > 4096 || layouts < 1 || layouts > 8)
        return 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        Entry e;
        if (std::fread(&e.length, 4, 1, f) != 1 || std::fread(&e.palette, 4, 1, f) != 1 || std::fread(&e.hash, 8, 1, f) != 1 ||
            e.length == 0 || e.length > (1u << 20) || e.palette > e.length) {
            g_entries.clear();
            return 0;
        }
        e.layouts.resize(layouts);
        for (auto &b : e.layouts) {
            b.resize(e.length);
            if (std::fread(b.data(), 1, e.length, f) != e.length) {
                g_entries.clear();
                return 0;
            }
        }
        g_entries.push_back(std::move(e));
    }
    return g_entries.size();
}

inline bool length_wanted(std::uint32_t n) {
    for (const Entry &e : g_entries)
        if (e.length == n) return true;
    return false;
}

inline void patch_known(const Known &k, std::uint64_t offset, std::uint8_t *buf, std::size_t size) {
    const Entry &e = g_entries[k.entry];
    const std::uint64_t a = k.start > offset ? k.start : offset;
    const std::uint64_t b = (k.start + e.length) < (offset + size) ? (k.start + e.length) : (offset + size);
    if (a >= b) return;
    std::memcpy(buf + (a - offset), e.bytes(g_layout).data() + (a - k.start), static_cast<std::size_t>(b - a));
}

inline void remember(std::uint64_t start, std::uint32_t entry) {
    for (const Known &k : g_known)
        if (k.start == start) return;
    if (g_known.size() < 4096) g_known.push_back({start, entry});
}

// Look at a payload whose magic is at disc offset `magic_at`; `head` holds the 28 header bytes from the magic on.
inline void consider(std::uint64_t magic_at, const std::uint8_t *head, std::uint64_t offset, std::uint8_t *buf, std::size_t size,
                     const RawReader &raw) {
    const std::uint32_t pal = rd32(head + 20), pix = rd32(head + 24);
    if (pal > (1u << 20) || pix > (1u << 20)) return;
    const std::uint32_t length = pal + pix;
    if (!length_wanted(length)) return;
    const std::uint64_t start = magic_at + 28;
    // The payload's bytes: from the buffer where it has them, the rest from the disc.
    std::vector<std::uint8_t> payload(length);
    for (std::uint32_t i = 0; i < length;) {
        const std::uint64_t at = start + i;
        if (at >= offset && at < offset + size) {
            const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(length - i, offset + size - at));
            std::memcpy(payload.data() + i, buf + (at - offset), n);
            i += static_cast<std::uint32_t>(n);
        } else {
            // before the buffer cannot happen (the magic is inside it); after it: read the remainder straight from the disc
            const std::size_t n = length - i;
            if (raw(at, payload.data() + i, n) != n) return;
            i += static_cast<std::uint32_t>(n);
        }
    }
    const std::uint64_t h = fnv64(payload.data(), length);
    for (std::uint32_t k = 0; k < g_entries.size(); ++k) {
        const Entry &e = g_entries[k];
        if (e.length != length || e.hash != h) continue;
        remember(start, k);
        patch_known({start, k}, offset, buf, size);
        if (g_log && g_swapped < 64)
            std::fprintf(stderr, "[texswap] swapped payload %u (%u bytes, layout %d) at disc offset %llu\n", k, length, g_layout,
                         static_cast<unsigned long long>(start));
        ++g_swapped;
        return;
    }
}

// Called after every successful disc read of `size` bytes at disc offset `offset` into `buf`.
inline void apply(std::uint64_t offset, void *out, std::size_t size, const RawReader &raw) {
    if (g_entries.empty() || size == 0) return;
    std::uint8_t *buf = static_cast<std::uint8_t *>(out);
    // 1. payloads already seen (a read that starts inside one, or the rest of one cut by the previous read)
    for (const Known &k : g_known) patch_known(k, offset, buf, size);
    // 2. new payloads: a magic that starts in this buffer. Its header may run past the end; then read it from the disc.
    static const std::uint8_t kMagic[4] = {'P', '3', 'D', 'I'};
    std::size_t p = 0;
    while (p < size) {
        const void *hit = std::memchr(buf + p, 'P', size - p);
        if (!hit) break;
        p = static_cast<std::size_t>(static_cast<const std::uint8_t *>(hit) - buf);
        std::uint8_t head[28];
        bool have = false;
        if (p + 28 <= size) {
            if (std::memcmp(buf + p, kMagic, 4) == 0) {
                std::memcpy(head, buf + p, 28);
                have = true;
            }
        } else {
            const std::size_t inside = size - p;
            const std::size_t cmp = inside < 4 ? inside : 4;
            if (std::memcmp(buf + p, kMagic, cmp) == 0) {  // a possible magic cut by the end of the read
                std::memcpy(head, buf + p, inside);
                have = raw(offset + size, head + inside, 28 - inside) == 28 - inside && std::memcmp(head, kMagic, 4) == 0;
            }
        }
        if (have) consider(offset + p, head, offset, buf, size, raw);
        ++p;
    }
}

// Every place in mem[0, size) that holds `pattern` (n bytes), found with a first-word memchr and a memcmp.
inline void find_all(const std::uint8_t *mem, std::size_t size, const std::uint8_t *pattern, std::size_t n, std::vector<std::size_t> &out) {
    if (n == 0 || n > size) return;
    std::size_t p = 0;
    while (p + n <= size) {
        const void *hit = std::memchr(mem + p, pattern[0], size - n + 1 - p);
        if (!hit) return;
        p = static_cast<std::size_t>(static_cast<const std::uint8_t *>(hit) - mem);
        if (std::memcmp(mem + p, pattern, n) == 0) {
            out.push_back(p);
            p += n;
        } else {
            ++p;
        }
    }
}

// Change the layout. Later reads get the new pictures; copies already in `mem` (the game's memory) are rewritten in place.
// Returns how many pieces (palettes and pixel blocks) were rewritten in memory.
inline int set_layout(int layout, std::uint8_t *mem, std::size_t size) {
    if (layout == g_layout || g_entries.empty()) {
        g_layout = layout;
        return 0;
    }
    struct Write {
        std::size_t at;
        const std::uint8_t *bytes;
        std::size_t n;
    };
    std::vector<Write> writes;
    std::vector<std::size_t> hits;
    for (const Entry &e : g_entries) {
        const auto &from = e.bytes(g_layout), &to = e.bytes(layout);
        if (from == to) continue;
        // palette and pixels on their own: the game may keep them apart once the file is parsed
        const std::size_t cut = e.palette ? e.palette : e.length;
        const std::size_t parts[2][2] = {{0, cut}, {cut, e.length - cut}};
        for (const auto &part : parts) {
            if (part[1] == 0 || std::memcmp(from.data() + part[0], to.data() + part[0], part[1]) == 0) continue;
            hits.clear();
            find_all(mem, size, from.data() + part[0], part[1], hits);
            for (std::size_t at : hits) writes.push_back({at, to.data() + part[0], part[1]});
        }
    }
    for (const Write &w : writes) std::memcpy(mem + w.at, w.bytes, w.n);
    if (g_log) std::fprintf(stderr, "[texswap] layout %d -> %d: %zu pieces rewritten in memory\n", g_layout, layout, writes.size());
    g_layout = layout;
    g_replay.store(1);  // and the GS thread sends the pictures the game keeps in GS memory again
    return static_cast<int>(writes.size());
}

// ---- GS side: pictures the game uploaded once and keeps in GS memory ----
// The GS thread reports every host-to-GS image transfer that arrives whole in one piece (note_upload). One whose bytes are a
// swapped pixel block (any layout) is remembered with its destination. A later transfer that lands on the same GS memory
// forgets it (the place now holds something else). After a layout change, the GS thread sends the remembered transfers again
// with the new layout's pixels, at the next transfer boundary (replay_due / for_each_replay), so pictures the game never
// uploads again change too. Pixel blocks only: all the tiles share one palette, so a resident CLUT stays right.
struct Upload {
    std::uint64_t bitbltbuf, trxpos, trxreg;
    std::uint32_t lo, hi;    // GS memory bytes the transfer covers (a conservative page range)
    std::uint32_t entry;
};
inline std::vector<Upload> g_uploads;          // GS thread only

inline void forget_overlapping(std::uint32_t lo, std::uint32_t hi) {
    g_uploads.erase(std::remove_if(g_uploads.begin(), g_uploads.end(), [&](const Upload &u) { return u.lo < hi && lo < u.hi; }),
                    g_uploads.end());
}

// `lo`/`hi`: the GS memory the transfer writes. `data`/`bytes`: the whole transfer (bytes == the transfer's size), or nullptr
// when it does not come in one piece (it still makes older records there stale).
inline void note_upload(std::uint64_t bitbltbuf, std::uint64_t trxpos, std::uint64_t trxreg, std::uint32_t lo, std::uint32_t hi,
                        const std::uint8_t *data, std::size_t bytes) {
    if (g_entries.empty()) return;
    forget_overlapping(lo, hi);
    if (!data) return;
    for (std::uint32_t k = 0; k < g_entries.size(); ++k) {
        const Entry &e = g_entries[k];
        const std::size_t pix = e.length - e.palette;
        if (bytes != pix || pix == 0) continue;
        for (const auto &layout : e.layouts) {
            if (std::memcmp(layout.data() + e.palette, data, pix) != 0) continue;
            if (g_uploads.size() < 256) g_uploads.push_back({bitbltbuf, trxpos, trxreg, lo, hi, k});
            return;
        }
    }
}

// Diagnostic (PS2_TEXSWAP_DIAG=1): where swapped pixel rows show up inside host-to-GS transfers. Cheap enough to leave on
// through movies: one 8-byte probe of a small table per 16 bytes of upload. Keys are the first 8 bytes of every 64-byte row
// (16 CT32 pixels) of every pixel block, uniform rows left out; a probe hit is confirmed on the whole row.
struct DiagKey {
    std::uint64_t key = 0;
    const std::uint8_t *row = nullptr;
    std::uint32_t entry = 0, layout = 0, index = 0;
};
inline std::vector<DiagKey> g_diag_table;  // open addressing, 1024 slots
inline std::uint32_t diag_slot(std::uint64_t k) { return static_cast<std::uint32_t>((k * 0x9E3779B97F4A7C15ull) >> 54); }
inline void diag_build() {
    g_diag_table.assign(1024, DiagKey{});
    for (std::uint32_t k = 0; k < g_entries.size(); ++k) {
        const Entry &e = g_entries[k];
        for (std::uint32_t l = 0; l < e.layouts.size(); ++l) {
            const std::uint8_t *pix = e.layouts[l].data() + e.palette;
            const std::size_t n = e.length - e.palette;
            for (std::uint32_t r = 0; r * 64 + 64 <= n; ++r) {
                const std::uint8_t *row = pix + r * 64;
                bool uniform = true;
                for (int i = 1; i < 64 && uniform; ++i) uniform = row[i] == row[0];
                if (uniform) continue;
                std::uint64_t key;
                std::memcpy(&key, row, 8);
                std::uint32_t s = diag_slot(key);
                for (int probe = 0; probe < 1024 && g_diag_table[s].row; ++probe) s = (s + 1) & 1023;
                if (!g_diag_table[s].row) g_diag_table[s] = {key, row, k, l, r};
            }
        }
    }
}
inline void diag_chunk(std::uint64_t bitbltbuf, std::uint64_t trxpos, std::uint64_t trxreg, std::size_t done, const std::uint8_t *data,
                       std::size_t bytes) {
    static int lines = 0;
    static std::uint64_t last_buf = ~0ull, last_pos = ~0ull;
    if (lines >= 300) return;
    if (g_diag_table.empty()) diag_build();
    const std::size_t first = (16 - (done & 15)) & 15;  // 16-byte steps counted from the transfer's start
    for (std::size_t at = first; at + 64 <= bytes; at += 16) {
        std::uint64_t key;
        std::memcpy(&key, data + at, 8);
        for (std::uint32_t s = diag_slot(key); g_diag_table[s].row; s = (s + 1) & 1023) {
            const DiagKey &d = g_diag_table[s];
            if (d.key != key || std::memcmp(d.row, data + at, 64) != 0) continue;
            if (bitbltbuf == last_buf && trxpos == last_pos && d.index != 0) break;  // one line per transfer unless a block starts here
            last_buf = bitbltbuf;
            last_pos = trxpos;
            if (lines++ < 300)
                std::fprintf(stderr, "[texswap-diag] entry %u layout %u row %u at transfer byte %zu (chunk %zu) buf %016llx pos %016llx reg %016llx\n",
                             d.entry, d.layout, d.index, done + at, bytes, static_cast<unsigned long long>(bitbltbuf),
                             static_cast<unsigned long long>(trxpos), static_cast<unsigned long long>(trxreg));
            break;
        }
    }
}

inline bool replay_due() { return g_replay.load(std::memory_order_relaxed) != 0 && g_replay.exchange(0) != 0; }

// fn(bitbltbuf, trxpos, trxreg, pixels, bytes) for every remembered transfer, with the current layout's pixels
template <typename Fn>
inline void for_each_replay(Fn &&fn) {
    for (const Upload &u : g_uploads) {
        const Entry &e = g_entries[u.entry];
        fn(u.bitbltbuf, u.trxpos, u.trxreg, e.bytes(g_layout).data() + e.palette, static_cast<std::size_t>(e.length - e.palette));
    }
    if (g_log) std::fprintf(stderr, "[texswap] GS: sent %zu resident pictures again (layout %d)\n", g_uploads.size(), g_layout);
}

}  // namespace ps2::texswap
