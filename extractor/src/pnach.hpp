// PCSX2 .pnach application — a port of the engine converter's
// scripts/pnach.py (parse + apply) to C++. This is the one piece of
// the PC conversion pipeline the setup tool re-implements: it turns
// the raw boot ELF extracted from the user's ISO into the patched ELF
// the cttr-nx build was translated from, plus the runtime patch lists.
//
// Fidelity rules (same as pnach.py):
//  - sections: lines outside a section always apply; a section applies
//    only when its name is in the wanted set;
//  - kinds byte/short/word/double, big-endian variants, and raw bytes;
//  - extended codes 0/1/2 are 8/16/32-bit writes; codes 3/4/5/6 consume
//    following lines the way pnach.py consumes them; D-type conditionals
//    are dropped with a note (their guarded lines apply unconditionally,
//    as in pnach.py);
//  - E-type conditionals (a variable guards the lines after them) are
//    NOT supported: pnach.py resolves them against the file's own
//    writes and can turn them into runtime toggles, which this tool
//    refuses rather than approximates. The patched-ELF hash gate in
//    the setup flow is the backstop for anything this port gets wrong.
//  - patches landing in a loadable segment's file range are written
//    into the ELF; executable-segment bss patches first grow the
//    segment the way grow() does; bss-only patches of other segments
//    stay runtime-only; patches outside every segment become new
//    segments (caves()/add_segments()).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct PnachPatch {
    int place;              // 0 = at boot, 1 = every frame (PCSX2 semantics)
    std::uint32_t address;  // physical EE address
    int size;               // bytes, 1..8
    std::uint64_t value;
};

struct PnachFile {
    std::vector<PnachPatch> patches;
    std::vector<std::string> skipped;                     // notes, mirrors pnach.py's "skipped" prints
    std::vector<std::pair<std::string, bool>> sections;   // (name, used)
};

// Parses pnach text. wanted holds the section names to apply (exact
// matches, as pnach.py's --section). Returns false + error on malformed
// input or an unsupported E-type conditional.
bool pnach_parse(const std::string &text, const std::vector<std::string> &wanted, PnachFile &out,
                 std::string &error);

// The PCSX2 game CRC pnach.py computes: XOR of the ELF's little-endian
// words. (Not a CRC32 — the patch files are named by this value.)
std::uint32_t elf_crc(const std::uint8_t *data, std::size_t size);

struct PnachApply {
    int in_elf = 0;    // patches written into the ELF's file bytes
    int zeroed = 0;    // patches in bss: runtime-only
    int cave_blocks = 0;
    bool grew = false;
    std::string list_text;  // the runtime patch list ("place ADDRESS size VALUE" per line)
};

// Applies patches to the ELF in place (it may grow). list_text always
// lists every patch, in order — the runtime applies them all in memory.
bool pnach_apply(std::vector<std::uint8_t> &elf, const std::vector<PnachPatch> &patches,
                 PnachApply &out, std::string &error);
