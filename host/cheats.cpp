#include "cheats.hpp"

#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <cstdio>
#include <vector>

namespace cheat {
namespace {

// One Patch-shaped entry: bytes / EE address / value. Place is fixed by kind:
// hold cheats are place 1 (re-applied every frame); one-shots are applied once
// at toggle time and never enter the list.
struct Entry {
    std::uint8_t bytes;
    std::uint32_t address;
    std::uint64_t value;
};

// Write one entry straight to EE RAM, then read it back: the read-back proves
// the patch landed (design §7 gate 4). A mismatch is logged, not fatal — the
// frame path re-applies hold cheats every frame, so a transient miss repairs
// itself on the next frame.
void write_now(const Entry &e) {
    switch (e.bytes) {
    case 1: ps2::st8(e.address, static_cast<std::uint8_t>(e.value)); break;
    case 2: ps2::st16(e.address, static_cast<std::uint16_t>(e.value)); break;
    case 4: ps2::st32(e.address, static_cast<std::uint32_t>(e.value)); break;
    default: break;  // no cheat in this module writes 8 bytes; a wider entry is a bug, not a write
    }
    std::uint64_t back = 0;
    switch (e.bytes) {
    case 1: back = ps2::ld8(e.address); break;
    case 2: back = ps2::ld16(e.address); break;
    case 4: back = ps2::ld32(e.address); break;
    default: break;
    }
    if (back != e.value)
        std::fprintf(stderr, "[cheat] read-back mismatch at 0x%08X: wrote 0x%llX, read 0x%llX\n", e.address,
                     static_cast<unsigned long long>(e.value), static_cast<unsigned long long>(back));
}

// The entries per toggle (verification §3; type-4 codes expanded per-item, §3.4).
std::vector<Entry> entries_for(Id id) {
    switch (id) {
    case Id::coins_hold:  // #8: 16-bit hold at the coin counter
        return {{2, 0x009D4848, 0xFFFF}};
    case Id::coins_max:  // #9: 32-bit set of the same counter, 9,999,999
        return {{4, 0x009D4848, 0x0098967F}};
    case Id::crystals:  // #10: 142 Power Crystals, two counters
        return {{4, 0x009D484C, 0x8E}, {4, 0x009D4854, 0x8E}};
    case Id::movies:  // #11: code patch in RAM (addiu v1,zero,1; sw v1,4(v0))
        return {{4, 0x00102080, 0x24030001}, {4, 0x00102084, 0xAC430004}};
    case Id::tracks: {  // #12: 15 tracks, stride 4
        std::vector<Entry> out;
        for (std::uint32_t k = 0; k < 15; ++k) out.push_back({4, 0x0060D1FC + 4 * k, 1});
        return out;
    }
    case Id::arenas: {  // #13: 4 arenas, stride 4
        std::vector<Entry> out;
        for (std::uint32_t k = 0; k < 4; ++k) out.push_back({4, 0x0060D19C + 4 * k, 1});
        return out;
    }
    case Id::dieoramas: {  // #14: 34 Die-O-Ramas, stride 12
        std::vector<Entry> out;
        for (std::uint32_t k = 0; k < 34; ++k) out.push_back({4, 0x005B20F4 + 12 * k, 1});
        return out;
    }
    case Id::vehicles: {  // #16: 8 slots, stride 8, two fields per slot
        std::vector<Entry> out;
        for (std::uint32_t k = 0; k < 8; ++k) {
            out.push_back({4, 0x005B20A8 + 8 * k, 0x05A863A7});
            out.push_back({1, 0x005B20AC + 8 * k, 0xFF});
        }
        return out;
    }
    case Id::psp:  // #22: PSP content unlock (verification §4: PCSX2 .pnach patch=1,EE,209D488C,byte,1)
        return {{1, 0x009D488C, 0x01}};
    }
    return {};
}

bool is_hold(Id id) { return id == Id::coins_hold || id == Id::movies; }

const char *name_for(Id id) {
    switch (id) {
    case Id::coins_hold: return "infinite coins";
    case Id::coins_max: return "max coins";
    case Id::crystals: return "all Power Crystals";
    case Id::movies: return "unlock all movies";
    case Id::tracks: return "all tracks completed";
    case Id::arenas: return "all arenas completed";
    case Id::dieoramas: return "all Die-O-Ramas collected";
    case Id::vehicles: return "all vehicles unlocked";
    case Id::psp: return "PSP content unlock";
    }
    return "?";
}

bool g_flag[9] = {};  // one per Id, process lifetime, default OFF; no config key, no file
bool g_warned = false;  // the gate was accepted this session; cleared at process start

// The cheat entries currently on the runtime list, as appended (exact tuples).
// Removal matches these tuples, so an install-time line (different address, or
// different place/bytes/value) is never touched.
std::vector<ps2::Patch> g_listed;

void append_listed(const Entry &e) {
    const ps2::Patch p{1, e.bytes, e.address, e.value};
    for (const ps2::Patch &have : ps2::g_options.patches)
        if (have.place == p.place && have.bytes == p.bytes && have.address == p.address && have.value == p.value) return;  // already on
    ps2::g_options.patches.push_back(p);
    g_listed.push_back(p);
}

void remove_listed(const Entry &e) {
    const auto same = [&](const ps2::Patch &p) { return p.place == 1 && p.bytes == e.bytes && p.address == e.address && p.value == e.value; };
    ps2::g_options.patches.erase(std::remove_if(ps2::g_options.patches.begin(), ps2::g_options.patches.end(), same),
                                 ps2::g_options.patches.end());
    g_listed.erase(std::remove_if(g_listed.begin(), g_listed.end(), same), g_listed.end());
}

int g_warnings_cache = -1;  // -1 unfilled; 0 off; 1 on (JSRF warn_get cache-and-invalidate)

}  // namespace

bool is_on(Id id) { return g_flag[static_cast<int>(id)]; }

void set(Id id, bool on) {
    const std::vector<Entry> entries = entries_for(id);
    if (on) {
        if (is_hold(id)) {
            for (const Entry &e : entries) { write_now(e); append_listed(e); }  // immediate + every frame
            std::fprintf(stderr, "[cheat] %s on (%zu place-1 entries)\n", name_for(id), entries.size());
        } else {
            for (const Entry &e : entries) write_now(e);  // one-shot: applied once, nothing kept
            std::fprintf(stderr, "[cheat] %s applied (%zu writes, one-shot)\n", name_for(id), entries.size());
        }
        g_flag[static_cast<int>(id)] = true;
    } else {
        if (is_hold(id))
            for (const Entry &e : entries) remove_listed(e);  // removing the entries stops the writes
        g_flag[static_cast<int>(id)] = false;
        std::fprintf(stderr, "[cheat] %s off\n", name_for(id));
    }
}

void reset_all() {
    // Every flag off, every cheat entry off the runtime list. The install-time
    // list is untouched: only the exact tuples this module appended are removed.
    for (int i = 0; i < 9; ++i) g_flag[i] = false;
    const std::vector<ps2::Patch> listed = g_listed;
    for (const ps2::Patch &p : listed) {
        const auto same = [&](const ps2::Patch &q) { return q.place == p.place && q.bytes == p.bytes && q.address == p.address && q.value == p.value; };
        ps2::g_options.patches.erase(std::remove_if(ps2::g_options.patches.begin(), ps2::g_options.patches.end(), same),
                                     ps2::g_options.patches.end());
    }
    g_listed.clear();
    g_warned = false;
    std::fprintf(stderr, "[cheat] reset: all flags off, %zu entries removed\n", listed.size());
}

bool warned() { return g_warned; }
void set_warned(bool v) { g_warned = v; }

bool warnings_on() {
    if (g_warnings_cache < 0)
        g_warnings_cache = ps2::os::env("PS2_CHEAT_WARNINGS") != "0" ? 1 : 0;  // absent or anything but "0": on
    return g_warnings_cache != 0;
}

void invalidate_warnings() { g_warnings_cache = -1; }

}  // namespace cheat
