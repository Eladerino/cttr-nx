// First-run setup, built into cttr-nx.nro: the player copies their own Crash Tag Team Racing
// ISO to the SD card and launches the game; when the game folder is not set up yet, this runs
// before the game starts, finds the ISO, checks it, and builds switch/cttr-ps2/games/cttr_us/.
//
// The checking and installing is the extractor's setup core (extractor/src/setup_core.*), the
// same code as the standalone setup app, so the rules are the same: the disc is identified by its
// content, every hash gate passes before anything is written, each file lands whole or not at
// all, and memcard.ps2 is never touched.
//
// One difference from the standalone app: an ISO found on the SD card is MOVED into place as
// games/cttr_us/disc.iso (a rename on the same card, instant) instead of copied, so setup needs
// no extra space for a second copy of the disc. The install then sees disc.iso already in place.
//
// This runs on the libnx text console before SDL or deko3d open the screen, and closes it again
// before the game starts.
#include "first_run.hpp"

#include <switch.h>

#include <cstdio>
#include <string>
#include <sys/stat.h>
#include <vector>

#include "install_files.hpp"
#include "iso9660.hpp"
#include "setup_core.hpp"

namespace {

const char *kGameDir = "sdmc:/switch/cttr-ps2/games/cttr_us";
const std::vector<std::string> kScanRoots = {
    "sdmc:/", "sdmc:/switch/", "sdmc:/cttr-iso/", "sdmc:/games/", "sdmc:/switch/cttr-ps2/",
};

bool exists(const std::string &p) {
    struct stat st;
    return ::stat(p.c_str(), &st) == 0;
}

// The files the game opens at start (switch_entry.cpp's argument set). A folder with all of them
// is treated as set up; checking hashes here would read the whole patched ELF on every start.
bool installed() {
    const std::string d = kGameDir;
    return exists(d + "/disc.iso") && exists(d + "/patched/" + kGameUs.boot_name) && exists(d + "/patches_run.txt") &&
           exists(d + "/patches.txt") && exists(d + "/region.json") && exists(d + "/keys.ini");
}

void say(const std::string &line) {
    std::printf("%s\n", line.c_str());
    std::fprintf(stderr, "[setup] %s\n", line.c_str());
    consoleUpdate(nullptr);
}

const char *why(VerifyOutcome o) {
    switch (o) {
    case VerifyOutcome::kCannotRead: return "cannot be read as a disc image";
    case VerifyOutcome::kNotPs2: return "not a PS2 game image";
    case VerifyOutcome::kEuDisc: return "European disc; this build needs the US disc (SLUS-21191)";
    case VerifyOutcome::kWrongGame: return "not Crash Tag Team Racing";
    case VerifyOutcome::kElfUnreadable: return "the game program cannot be read from it";
    case VerifyOutcome::kGateFailed: return "not the US disc this build was made from";
    case VerifyOutcome::kPatchFailed: return "the game fixes could not be applied";
    case VerifyOutcome::kOutputMismatch: return "the result does not match this build";
    case VerifyOutcome::kVerified: return "ok";
    }
    return "?";
}

// Waits for + and returns false (quit) or A and returns true (try again).
bool wait_retry(PadState &pad) {
    say("");
    say("Press A to look again, or + to quit.");
    while (appletMainLoop()) {
        padUpdate(&pad);
        const u64 down = padGetButtonsDown(&pad);
        if (down & HidNpadButton_A) return true;
        if (down & HidNpadButton_Plus) return false;
    }
    return false;
}

// One pass: find, verify, move, install. Returns true when the folder is set up.
bool attempt() {
    say("Looking for your Crash Tag Team Racing ISO on the SD card...");
    const std::vector<std::string> isos = find_isos(kScanRoots, 3);
    if (isos.empty()) {
        say("");
        say("No ISO found. Copy your own Crash Tag Team Racing (PS2, US,");
        say("SLUS-21191) disc image to the root of the SD card as a .iso");
        say("file, then look again.");
        return false;
    }
    VerifiedIso verified;
    std::string chosen;
    for (const std::string &path : isos) {
        VerifyFacts facts;
        VerifiedIso candidate;
        const VerifyOutcome o = verify_iso(path, candidate, facts);
        if (o == VerifyOutcome::kVerified) {
            say("Found and checked: " + path);
            verified = std::move(candidate);
            chosen = path;
            break;
        }
        say("Skipped " + path + ": " + why(o));
    }
    if (chosen.empty()) {
        say("");
        say("None of the ISOs on the card can be used with this build.");
        return false;
    }

    const std::string game_dir = kGameDir;
    const std::string disc = game_dir + "/disc.iso";
    if (chosen != disc) {
        ::mkdir("sdmc:/switch/cttr-ps2/games", 0777);
        ::mkdir(kGameDir, 0777);
        if (exists(disc)) {
            // A different disc.iso is already there (an older or partial copy). Keep it out of the
            // way rather than delete it.
            const std::string old = game_dir + "/disc.iso.old";
            std::remove(old.c_str());
            std::rename(disc.c_str(), old.c_str());
        }
        if (std::rename(chosen.c_str(), disc.c_str()) == 0) {
            say("Moved the ISO into switch/cttr-ps2/games/cttr_us/disc.iso");
            chosen = disc;
        } else {
            say("Could not move the ISO; it will be copied instead (needs free space).");
        }
    }

    Iso9660 iso;
    if (!iso.open(chosen.c_str())) {
        say("Could not reopen the ISO: " + iso.error());
        return false;
    }
    std::string error;
    say("Setting up the game files...");
    if (!install_tree(iso, chosen, game_dir, verified, InstallOptions{}, [](const std::string &l) { say("  " + l); }, error)) {
        say("Setup failed: " + error);
        say("Nothing half-written was left behind; fix the problem and look again.");
        return false;
    }
    return installed();
}

} // namespace

bool cttr_first_run_setup() {
    if (installed()) return true;

    consoleInit(nullptr);
    PadState pad;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    appletLockExit();  // no Home-menu close in the middle of a file being written

    say("cttr-nx first-time setup");
    say("The game files are not set up yet. This uses your own disc image");
    say("and only writes to switch/cttr-ps2/games/cttr_us/. Your saves");
    say("(memcard.ps2) are never touched.");
    say("");

    bool ok = false;
    while (!(ok = attempt())) {
        if (!wait_retry(pad)) break;
        consoleClear();
    }

    if (ok) {
        say("");
        say("Setup complete. Starting the game...");
        svcSleepThread(1500000000ull);
    }
    appletUnlockExit();
    consoleExit(nullptr);
    return ok;
}
