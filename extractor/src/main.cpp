// cttr-nx setup — on-device extractor/installer for the cttr-nx port.
//
// The flow (QOL-EXTRACTOR-DESIGN.md §4): find the user's ISO on the
// card, read it through the ISO9660 core, identify it by content,
// extract the boot ELF, run the pnach applies in memory and check
// every hash against the constants the shipping cttr-nx build was
// translated from — and only when every gate passes, write the
// install tree under switch/cttr-ps2/games/cttr_us/. Verification
// always comes first: a failed gate means nothing is written.
// memcard.ps2 is never touched; the runtime creates it when absent
// and the user's saves are theirs.
#include <switch.h>

#include <cstdio>
#include <string>
#include <sys/stat.h>
#include <vector>

#include "install_files.hpp"
#include "iso9660.hpp"
#include "setup_core.hpp"
#include "sha256.hpp"

namespace {

std::vector<std::string> g_report;

void say(const std::string &line) {
    std::printf("%s\n", line.c_str());
    consoleUpdate(nullptr);
    g_report.push_back(line);
}

// The places a user plausibly drops the ISO. The game folder itself is
// a scan root too: the scan is recursive (setup_core), so an ISO
// already sitting in games/cttr_us/ — the install's own disc.iso — is
// found, and installing from it needs no copy.
const std::vector<std::string> kScanRoots = {
    "sdmc:/", "sdmc:/switch/", "sdmc:/cttr-iso/", "sdmc:/games/", "sdmc:/switch/cttr-ps2/",
};
const char *kGameDir = "sdmc:/switch/cttr-ps2/games/cttr_us";

std::string file_sha256(const char *path) {
    std::FILE *f = std::fopen(path, "rb");
    if (!f) return "";
    Sha256 hash;
    std::uint8_t chunk[1 << 16];
    std::size_t got;
    while ((got = std::fread(chunk, 1, sizeof chunk, f)) > 0) hash.update(chunk, got);
    std::fclose(f);
    std::uint8_t digest[32];
    hash.finish(digest);
    static const char hexd[] = "0123456789abcdef";
    std::string out;
    for (std::uint8_t b : digest) {
        out += hexd[b >> 4];
        out += hexd[b & 15];
    }
    return out;
}

void write_log() {
    mkdir("sdmc:/switch/cttr-nx-setup", 0777);
    std::FILE *f = std::fopen("sdmc:/switch/cttr-nx-setup/setup.log", "w");
    if (!f) return;
    for (const std::string &line : g_report) std::fprintf(f, "%s\n", line.c_str());
    std::fclose(f);
}

// The skeleton's report lines for one candidate, in full.
void report_full(const std::string &path, const VerifyFacts &facts, VerifyOutcome outcome) {
    say("ISO: " + path);
    if (outcome == VerifyOutcome::kCannotRead) {
        say("Cannot read it: " + facts.error);
        return;
    }
    say("Volume: " + facts.volume_id);
    if (outcome == VerifyOutcome::kNotPs2) {
        say("No SYSTEM.CNF: this is not a PS2 game image.");
        return;
    }
    say("Boot program: " + facts.boot_name);
    if (outcome == VerifyOutcome::kEuDisc) {
        say("This is the European disc. This cttr-nx build is");
        say("for the US disc (SLUS-21191) only.");
        return;
    }
    if (outcome == VerifyOutcome::kWrongGame) {
        say("Not a supported Crash Tag Team Racing disc.");
        return;
    }
    if (outcome == VerifyOutcome::kElfUnreadable) {
        say("Cannot extract the boot program: " + facts.error);
        return;
    }
    char line[128];
    std::snprintf(line, sizeof line, "ELF CRC: %08X (expected %08X)", facts.elf_crc,
                  kGameUs.elf_crc);
    say(line);
    say(std::string("Raw ELF matches the US disc: ") + (facts.raw_sha_ok ? "yes" : "NO"));
    if (outcome == VerifyOutcome::kGateFailed) return;
    if (outcome == VerifyOutcome::kPatchFailed) {
        say("Patch application failed: " + facts.error);
        return;
    }
    say(std::string("Patched ELF matches cttr-nx: ") + (facts.patched_sha_ok ? "yes" : "NO"));
    say(std::string("Runtime patch list matches: ") + (facts.run_sha_ok ? "yes" : "NO"));
    say("");
    if (outcome == VerifyOutcome::kVerified) {
        say("VERDICT: this ISO produces exactly the install");
        say("cttr-nx expects. Setup can install from it.");
    } else {
        say("VERDICT: this ISO does NOT match this cttr-nx");
        say("build. Nothing was changed.");
    }
}

// One line for a candidate that was checked and not used.
void report_skip(const std::string &path, const VerifyFacts &facts, VerifyOutcome outcome) {
    say("ISO: " + path);
    switch (outcome) {
        case VerifyOutcome::kCannotRead:
            say("  skipped: cannot be read (" + facts.error + ")");
            break;
        case VerifyOutcome::kNotPs2:
            say("  skipped: not a PS2 game image");
            break;
        case VerifyOutcome::kEuDisc:
            say("  skipped: European disc (this build is for the US disc only)");
            break;
        case VerifyOutcome::kWrongGame:
            say("  skipped: boot program " +
                (facts.boot_name.empty() ? std::string("(none named)") : facts.boot_name) +
                " is not a supported CTTR disc");
            break;
        case VerifyOutcome::kElfUnreadable:
            say("  skipped: the boot program cannot be extracted");
            break;
        case VerifyOutcome::kGateFailed:
            say("  skipped: the ELF does not match the US disc");
            break;
        case VerifyOutcome::kPatchFailed:
            say("  skipped: patch application failed");
            break;
        case VerifyOutcome::kOutputMismatch:
            say("  skipped: patched output does not match this cttr-nx build");
            break;
        case VerifyOutcome::kVerified:
            break;
    }
}

}  // namespace

int main(int, char **) {
    consoleInit(nullptr);
    PadState pad;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    appletLockExit();

    say("cttr-nx setup");
    say("Checks your Crash Tag Team Racing ISO and installs the");
    say("files this cttr-nx build needs under switch/cttr-ps2/.");
    say("Your saves are never touched: memcard.ps2 is left alone.");
    say("");

    const std::vector<std::string> isos = find_isos(kScanRoots, 3);
    if (isos.empty()) {
        say("No ISO found. Copy your Crash Tag Team Racing ISO to the");
        say("root of the SD card (or into switch/ or switch/cttr-ps2/)");
        say("and run this again.");
    } else {
        if (isos.size() > 1) {
            say("Found " + std::to_string(isos.size()) + " ISOs; checking each until one verifies:");
        }
        // Try candidates in order; the first that passes every gate is
        // the one installed from. Facts are kept for the report.
        struct Tried {
            VerifyFacts facts;
            VerifyOutcome outcome = VerifyOutcome::kCannotRead;
            bool tried = false;
        };
        std::vector<Tried> results(isos.size());
        VerifiedIso verified;
        int chosen = -1;
        for (std::size_t i = 0; i < isos.size(); ++i) {
            VerifiedIso candidate;
            results[i].outcome = verify_iso(isos[i], candidate, results[i].facts);
            results[i].tried = true;
            if (results[i].outcome == VerifyOutcome::kVerified) {
                verified = candidate;
                chosen = int(i);
                break;
            }
        }
        const std::size_t report_idx = chosen >= 0 ? std::size_t(chosen) : 0;
        for (std::size_t i = 0; i < isos.size(); ++i) {
            if (i == report_idx) {
                report_full(isos[i], results[i].facts, results[i].outcome);
            } else if (results[i].tried) {
                report_skip(isos[i], results[i].facts, results[i].outcome);
            } else {
                say("ISO: " + isos[i]);
                say("  not checked: an earlier ISO already verified");
            }
        }

        if (chosen >= 0) {
            say("");
            say("Installing to switch/cttr-ps2/games/cttr_us/ ...");
            Iso9660 iso;
            std::string error;
            if (!iso.open(isos[chosen].c_str())) {
                say("Install failed: the ISO could not be reopened (" + iso.error() + ").");
            } else if (!install_tree(iso, isos[chosen], kGameDir, verified, InstallOptions{},
                                     [](const std::string &line) { say(line); }, error)) {
                say("Install failed: " + error);
                say("Each file is written whole or not at all; fix the");
                say("problem and run setup again.");
            } else {
                say("Install complete. You can launch cttr-nx now.");
            }
        }
    }

    // Existing install state, for the report (after an install this
    // re-verifies what was just written, from disk).
    const std::string installed =
        file_sha256((std::string(kGameDir) + "/patched/" + kGameUs.boot_name).c_str());
    if (!installed.empty()) {
        say("");
        say(std::string("Existing install's patched ELF: ") +
            (installed == kGameUs.patched_elf_sha256 ? "verified" : "DIFFERS from this build"));
    }

    say("");
    say("Full report written to switch/cttr-nx-setup/setup.log");
    say("Press + to exit.");
    write_log();

    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
    }
    consoleExit(nullptr);
    return 0;
}
