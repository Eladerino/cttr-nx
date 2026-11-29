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

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <cctype>
#include <dirent.h>
#include <sys/stat.h>
#include <vector>

#include "install_files.hpp"
#include "iso9660.hpp"
#include "setup_core.hpp"

namespace {

const char *kGameDir = "sdmc:/switch/cttr-ps2/games/cttr_us";
// The places a player drops the ISO, looked at one folder deep each (no recursive walk: an SD
// card holds tens of thousands of files under atmosphere/, emuMMC/ and the like, and stat()ing
// them all took minutes on hardware). The game folder comes first so an existing disc.iso is used
// in place.
const std::vector<std::string> kScanDirs = {
    "sdmc:/switch/cttr-ps2/games/cttr_us/", "sdmc:/", "sdmc:/switch/cttr-ps2/", "sdmc:/switch/",
    "sdmc:/cttr-iso/", "sdmc:/games/", "sdmc:/isos/", "sdmc:/ISOs/",
};

bool iso_name(const std::string &n) {
    if (n.size() < 4 || n[0] == '.') return false;
    std::string ext = n.substr(n.size() - 4);
    for (char &c : ext) c = char(std::tolower((unsigned char)c));
    return ext == ".iso";
}

// *.iso directly inside dir. Uses readdir's d_type, so no stat() per entry.
void list_isos(const std::string &dir, std::vector<std::string> &out) {
    DIR *d = opendir(dir.c_str());
    if (!d) return;
    while (const dirent *e = readdir(d)) {
        if (e->d_type == DT_DIR) continue;
        const std::string name = e->d_name;
        if (!iso_name(name)) continue;
        const std::string path = dir + name;
        if (std::find(out.begin(), out.end(), path) == out.end()) out.push_back(path);
    }
    closedir(d);
}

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
    std::fflush(stdout);
    std::fprintf(stderr, "[setup] %s\n", line.c_str());
    consoleUpdate(nullptr);
}

// One line redrawn in place: a bar and a label, for the long steps.
void bar(const std::string &label, std::uint64_t done, std::uint64_t total) {
    const int width = 30;
    const int fill = total ? int(done * width / total) : 0;
    std::string b(std::size_t(fill), '#');
    b.resize(std::size_t(width), '-');
    const int pct = total ? int(done * 100 / total) : 0;
    std::printf("\r  [%s] %3d%%  %s   ", b.c_str(), pct, label.c_str());
    std::fflush(stdout);
    consoleUpdate(nullptr);
}

// install_tree's step lines: its copy progress ("  disc.iso: X MB / Y MB") becomes the bar,
// everything else is printed as a line.
void install_progress(const std::string &l) {
    static bool on_bar = false;
    const std::string key = "  disc.iso: ";
    if (l.compare(0, key.size(), key) == 0 && l.find(" / ") != std::string::npos) {
        const std::string rest = l.substr(key.size());
        const std::uint64_t done = std::strtoull(rest.c_str(), nullptr, 10);
        const std::uint64_t total = std::strtoull(rest.substr(rest.find(" / ") + 3).c_str(), nullptr, 10);
        bar("copying the disc", done, total);
        on_bar = true;
        std::fprintf(stderr, "[setup] %s\n", l.c_str());
        return;
    }
    if (on_bar) { std::printf("\n"); on_bar = false; }
    say("  " + l);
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
    say("Step 1 of 3: looking for your Crash Tag Team Racing ISO on the SD card...");
    std::vector<std::string> isos;
    for (std::size_t i = 0; i < kScanDirs.size(); ++i) {
        bar("searching " + kScanDirs[i].substr(5), i, kScanDirs.size());
        list_isos(kScanDirs[i], isos);
    }
    bar("search done", 1, 1);
    std::printf("\n");
    if (isos.empty()) {
        say("");
        say("No ISO found. Copy your own Crash Tag Team Racing (PS2, US,");
        say("SLUS-21191) disc image to the root of the SD card as a .iso");
        say("file, then look again.");
        return false;
    }
    VerifiedIso verified;
    std::string chosen;
    say("Step 2 of 3: checking the disc (this reads the game program and applies the fixes)...");
    for (const std::string &path : isos) {
        say("  checking " + path + " ...");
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
    say("Step 3 of 3: writing the game files...");
    if (!install_tree(iso, chosen, game_dir, verified, InstallOptions{}, install_progress, error)) {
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
