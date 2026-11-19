// The setup pipeline shared by the Switch app (main.cpp) and the host
// test (install_test.cpp): find candidate ISOs, verify one end to end
// against the constants the shipping cttr-nx build was translated
// from, and — only after every gate has passed — write the install
// tree the game loads. See QOL-EXTRACTOR-DESIGN.md §4.
//
// The verification half is the read-only skeleton's pipeline, moved
// here unchanged in behaviour: ISO9660 open, SYSTEM.CNF/BOOT2
// identify (by content, never by filename), boot-ELF extract, the
// XOR-CRC and SHA-256 gates, the three in-memory pnach applies, and
// the patched-ELF / runtime-list hash gates. install_tree() is the
// follow-up write step; nothing in it runs unless verify_iso()
// returned kVerified.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "iso9660.hpp"

// Recursive scan for *.iso under each root (the CT-4 fix: the skeleton
// scanned non-recursively, so an ISO already sitting in
// games/cttr_us/ — one level below the deepest scan directory — was
// invisible). Directories are descended to max_depth levels below each
// root; dot-entries and the console-managed "Nintendo" folder are
// skipped. The result is sorted and deduplicated so the candidate
// order is deterministic.
std::vector<std::string> find_isos(const std::vector<std::string> &roots, int max_depth);

enum class VerifyOutcome {
    kVerified,        // every gate passed; VerifiedIso is filled
    kCannotRead,      // the image cannot be opened/parsed as ISO9660
    kNotPs2,          // no SYSTEM.CNF: not a PS2 game image
    kEuDisc,          // SLES_534.39: recognised, refused (US-only build)
    kWrongGame,       // some other boot program
    kElfUnreadable,   // the boot ELF cannot be extracted whole
    kGateFailed,      // ELF CRC or raw-ELF SHA-256 mismatch
    kPatchFailed,     // a pnach parse/apply failed
    kOutputMismatch,  // patched ELF or runtime list hash mismatch
};

// The payloads a verified ISO produces — exactly the bytes the install
// writes (plus the image itself for disc.iso).
struct VerifiedIso {
    std::uint64_t image_size = 0;
    std::vector<std::uint8_t> patched_elf;
    std::string patches_txt;      // widescreen list == the install's patches.txt
    std::string patches_run_txt;  // all three lists == patches_run.txt
};

// Facts gathered along the way, for the caller's report lines. Fields
// are meaningful only up to the step the outcome names.
struct VerifyFacts {
    std::string volume_id;
    std::string boot_name;
    std::uint32_t elf_crc = 0;
    bool raw_sha_ok = false;
    bool patched_sha_ok = false;
    bool run_sha_ok = false;
    std::string error;  // reader/apply detail for the failure outcomes
};

VerifyOutcome verify_iso(const std::string &path, VerifiedIso &out, VerifyFacts &facts);

struct InstallOptions {
    // Test hook: when >= 0, overrides the free-space probe result so
    // the refusal path can be exercised without filling a disk.
    std::int64_t available_override = -1;
};

// Writes the verified install into game_dir (the games/cttr_us folder
// itself, created with its parents as needed):
//   patched/<boot name>, patches.txt, patches_run.txt, region.json,
//   keys.ini (Switch staging content), empty entries.txt, overlays/,
//   and disc.iso streamed from the still-open verified image — skipped
//   when iso_source_path already is game_dir + "/disc.iso".
// Every file lands via a .tmp sibling + rename; the free-space
// precheck runs before anything is written. memcard.ps2 is never
// touched: not created, not overwritten, not deleted.
// progress receives human-readable step lines. On failure returns
// false with a plain-language error; files already landed are whole
// and verified, never partial.
bool install_tree(Iso9660 &iso, const std::string &iso_source_path, const std::string &game_dir,
                  const VerifiedIso &verified, const InstallOptions &options,
                  const std::function<void(const std::string &)> &progress, std::string &error);
