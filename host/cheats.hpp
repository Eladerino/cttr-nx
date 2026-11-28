#pragma once

// CTTR overlay menu — session-only cheats (Step 5 build).
// Shape A (OVERLAY-CHEATS-MECHANISM-DESIGN.md §5.1): this module owns in-memory
// Patch entries fed by menu toggles, on the runtime Patch list (struct Patch,
// runtime/include/ps2/system.hpp:26; applied every frame by apply_patches(false),
// runtime/src/system.cpp:396, and at boot by apply_patches(true), :764).
// The EE write path is the one that already ships: ps2::st* over g_ram
// (runtime/include/ps2/memory.hpp). The PSP content unlock (#22) shipped through it until Nov 26, 2026,
// when it moved into this module as a one-shot cheat row (CHEATS page, NOT install-time);
// the install-time patches_run.txt line was removed at the same time (extractor/src/setup_core.cpp).
// Session-only by construction: every flag is a plain process-lifetime bool,
// default OFF, with NO config key and NO file representation. reset_all() clears
// every flag and removes every cheat Patch entry; the flags vanish with the
// process in any case. No cheat entry is ever written to patches_run.txt or
// config.txt — the install-time list and the cheat list are different objects;
// only the install-time list is loaded from disk, at boot, by load_patches().
//
// Thread note (design §3.2, open question 7 — confirmed at build time): the menu
// runs on the host/window thread while the game is held (g_menu_hold,
// host/window.cpp open_menu()), so a toggle can never land mid-frame and the
// emulation thread can never walk g_options.patches while the menu mutates it.
// Plain bools are sufficient; no atomics.
//
// Addresses come from OVERLAY-CHEATS-VERIFICATION.md §3 (decrypted CodeBreaker
// lines; type-4 multi-writes expanded into explicit per-item entries from the
// measured per-item pattern — never a blind multi-write, verification §3.4).
// Rows without a verified address are NOT in this module: #1-6 (built-in codes,
// flag addresses unknown), #7/#15 (excluded), #17-21 (bundles, addresses
// unknown). #22 (PSP content unlock) IS in this module since stage-menu6.

#include <cstdint>

namespace cheat {

// The nine rows the CHEATS page carries (verification numbers in the comments).
enum class Id : std::uint8_t {
    coins_hold,  // #8 infinite coins (hold: place-1 Patch, re-applied every frame)
    coins_max,   // #9 max coins (one-shot at toggle-on: 9,999,999, then the player spends down)
    crystals,    // #10 all Power Crystals (one-shot: 142)
    movies,      // #11 unlock all movies (hold: place-1 code patch in RAM)
    tracks,      // #12 all tracks completed (one-shot: 15 entries)
    arenas,      // #13 all arenas completed (one-shot: 4 entries)
    dieoramas,   // #14 all Die-O-Ramas collected (one-shot: 34 entries)
    vehicles,    // #16 all vehicles unlocked (one-shot: 8 x (u32 + u8))
    psp,         // #22 PSP content unlock (one-shot at toggle-on: 1 byte at 0x009D488C, value 1)
};

bool is_on(Id id);
// Flip a toggle. Hold cheats: on writes their entries once at once (so the
// effect is immediate) and appends their place-1 Patch entries to
// g_options.patches for the frame path to re-apply; off removes the entries
// again, which stops the writes. One-shot cheats: on writes their entries once
// through ps2::st* at toggle time and keeps nothing in the list; off only
// clears the flag — it cannot un-grant what the game already recorded (the
// modal and the per-row help say so).
void set(Id id, bool on);
// Run end (menu_command's Quit case, next to flush_memory_card): clear every
// flag and remove every cheat Patch entry. By construction the flags vanish
// with the process in any case; this is the explicit half of the reset.
void reset_all();
// The BEFORE YOU CHEAT gate was accepted this session (plain bool, process
// lifetime; cleared at process start, never persisted).
bool warned();
void set_warned(bool v);
// CHEAT WARNINGS preference — the page's ONLY persisted setting (config.txt
// key PS2_CHEAT_WARNINGS, default on). Cache-and-invalidate getter (the JSRF
// warn_get fix, OVERLAY-STEP0-REPORT.md §3.4): the value is cached after the
// first read from the in-memory config table and the cache is dropped whenever
// the row writes a new value, so no getter in the draw path ever touches the
// disk. The write itself goes through the menu's normal menu_set_config() ->
// config_flush() path (window.cpp); this module only owns the cache.
bool warnings_on();
void invalidate_warnings();  // drop the cache (called after the row writes)

}  // namespace cheat
