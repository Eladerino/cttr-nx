// cttr-nx setup — on-device extractor/verifier for the cttr-nx port.
//
// This build is the
// read-only half. It finds the user's ISO on the card, reads it through
// the ISO9660 core, extracts the boot ELF, runs the pnach applies in
// memory and checks every hash against the constants the shipping
// cttr-nx build was translated from — then reports. It writes only
// its own setup.log. The install writes (patched ELF, lists, disc.iso
// copy) land in the follow-up once this build is proven on hardware,
// so a skeleton bug can never touch the existing game install or its
// memcard.
#include <switch.h>

#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <vector>

#include "install_files.hpp"
#include "iso9660.hpp"
#include "pnach.hpp"
#include "sha256.hpp"

namespace {

std::vector<std::string> g_report;

void say(const std::string &line) {
    std::printf("%s\n", line.c_str());
    consoleUpdate(nullptr);
    g_report.push_back(line);
}

bool ends_with_iso(const char *name) {
    const std::size_t n = std::strlen(name);
    if (n < 4) return false;
    const char *ext = name + n - 4;
    return (ext[0] == '.' && (ext[1] == 'i' || ext[1] == 'I') && (ext[2] == 's' || ext[2] == 'S') &&
            (ext[3] == 'o' || ext[3] == 'O'));
}

// The places a user plausibly drops the ISO. The game folder itself is
// included: an ISO already sitting there only needs the small files.
const char *kScanDirs[] = {
    "sdmc:/", "sdmc:/switch/", "sdmc:/cttr-iso/", "sdmc:/games/", "sdmc:/switch/cttr-ps2/",
};

std::vector<std::string> find_isos() {
    std::vector<std::string> found;
    for (const char *dir : kScanDirs) {
        DIR *d = opendir(dir);
        if (!d) continue;
        while (const dirent *e = readdir(d)) {
            if (e->d_type == DT_REG && ends_with_iso(e->d_name))
                found.push_back(std::string(dir) + e->d_name);
        }
        closedir(d);
    }
    return found;
}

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

}  // namespace

int main(int, char **) {
    consoleInit(nullptr);
    PadState pad;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    appletLockExit();

    say("cttr-nx setup");
    say("Checks your Crash Tag Team Racing ISO against what this");
    say("cttr-nx build expects. Read-only: nothing is installed yet.");
    say("");

    const std::vector<std::string> isos = find_isos();
    if (isos.empty()) {
        say("No ISO found. Copy your Crash Tag Team Racing ISO to the");
        say("root of the SD card (or into switch/) and run this again.");
    } else {
        if (isos.size() > 1) {
            say("Found " + std::to_string(isos.size()) + " ISOs; checking the first:");
        }
        const std::string &path = isos.front();
        say("ISO: " + path);

        Iso9660 iso;
        if (!iso.open(path.c_str())) {
            say("Cannot read it: " + iso.error());
        } else {
            say("Volume: " + iso.volume_id());
            IsoEntry cnf;
            std::vector<std::uint8_t> cnf_bytes;
            if (!iso.find("SYSTEM.CNF", cnf) || !iso.read_all(cnf, cnf_bytes)) {
                say("No SYSTEM.CNF: this is not a PS2 game image.");
            } else {
                const std::string boot =
                    boot_program(std::string(cnf_bytes.begin(), cnf_bytes.end()));
                say("Boot program: " + boot);
                if (boot == "SLES_534.39") {
                    say("This is the European disc. This cttr-nx build is");
                    say("for the US disc (SLUS-21191) only.");
                } else if (boot != kGameUs.boot_name) {
                    say("Not a supported Crash Tag Team Racing disc.");
                } else {
                    IsoEntry entry;
                    std::vector<std::uint8_t> raw_elf;
                    if (!iso.find(boot.c_str(), entry) || !iso.read_all(entry, raw_elf)) {
                        say("Cannot extract the boot program: " + iso.error());
                    } else {
                        const std::uint32_t crc = elf_crc(raw_elf.data(), raw_elf.size());
                        char line[128];
                        std::snprintf(line, sizeof line, "ELF CRC: %08X (expected %08X)", crc,
                                      kGameUs.elf_crc);
                        say(line);
                        const std::string raw_sha = sha256_hex(raw_elf.data(), raw_elf.size());
                        say(std::string("Raw ELF matches the US disc: ") +
                            (raw_sha == kGameUs.raw_elf_sha256 ? "yes" : "NO"));

                        bool ok = crc == kGameUs.elf_crc && raw_sha == kGameUs.raw_elf_sha256;
                        if (ok) {
                            // The three applies, in memory, as the PC installer runs them.
                            auto apply = [&](const char *section, std::string &list_out) {
                                PnachFile parsed;
                                std::string error;
                                if (!pnach_parse(kPnachUs, {section}, parsed, error)) return false;
                                std::vector<std::uint8_t> elf = raw_elf;
                                PnachApply applied;
                                if (!pnach_apply(elf, parsed.patches, applied, error)) return false;
                                list_out = applied.list_text;
                                return true;
                            };
                            std::string ws_list, fps_list, psp_list;
                            PnachFile parsed;
                            std::string error;
                            std::vector<std::uint8_t> patched = raw_elf;
                            PnachApply applied;
                            ok = pnach_parse(kPnachUs, {kSectionWidescreen}, parsed, error) &&
                                 pnach_apply(patched, parsed.patches, applied, error) &&
                                 apply(kSectionFps, fps_list) && apply(kSectionPsp, psp_list);
                            if (!ok) {
                                say("Patch application failed: " + error);
                            } else {
                                ws_list = applied.list_text;
                                const std::string patched_sha =
                                    sha256_hex(patched.data(), patched.size());
                                const std::string run_text = ws_list + fps_list + psp_list;
                                const std::string run_sha =
                                    sha256_hex(run_text.data(), run_text.size());
                                say(std::string("Patched ELF matches cttr-nx: ") +
                                    (patched_sha == kGameUs.patched_elf_sha256 ? "yes" : "NO"));
                                say(std::string("Runtime patch list matches: ") +
                                    (run_sha == kGameUs.patches_run_sha256 ? "yes" : "NO"));
                                ok = patched_sha == kGameUs.patched_elf_sha256 &&
                                     run_sha == kGameUs.patches_run_sha256;
                                say("");
                                if (ok) {
                                    say("VERDICT: this ISO produces exactly the install");
                                    say("cttr-nx expects. Setup can install from it.");
                                } else {
                                    say("VERDICT: this ISO does NOT match this cttr-nx");
                                    say("build. Nothing was changed.");
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // Existing install state, for the report.
    const std::string installed = file_sha256(
        "sdmc:/switch/cttr-ps2/games/cttr_us/patched/SLUS_211.91");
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
