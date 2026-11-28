// Setup pipeline — see setup_core.hpp. The verification half mirrors
// the read-only skeleton's main.cpp flow step for step; the install
// half is QOL-EXTRACTOR-DESIGN.md §4 step 6.
#include "setup_core.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

#include "install_files.hpp"
#include "pnach.hpp"
#include "sha256.hpp"

namespace {

bool ends_with_iso(const std::string &name) {
    if (name.size() < 4) return false;
    const char *ext = name.c_str() + name.size() - 4;
    return (ext[0] == '.' && (ext[1] == 'i' || ext[1] == 'I') && (ext[2] == 's' || ext[2] == 'S') &&
            (ext[3] == 'o' || ext[3] == 'O'));
}

void scan_dir(const std::string &dir, int depth, int max_depth, std::vector<std::string> &out) {
    DIR *d = opendir(dir.c_str());
    if (!d) return;
    std::vector<std::string> names;
    while (const dirent *e = readdir(d)) names.emplace_back(e->d_name);
    closedir(d);
    std::sort(names.begin(), names.end());
    for (const std::string &name : names) {
        if (name.empty() || name[0] == '.') continue;  // ".", "..", hidden entries
        const std::string path = dir + name;
        struct stat st;
        if (stat(path.c_str(), &st) != 0) continue;
        if (S_ISREG(st.st_mode)) {
            if (ends_with_iso(name)) out.push_back(path);
        } else if (S_ISDIR(st.st_mode) && depth < max_depth && name != "Nintendo") {
            // "Nintendo" is the console-managed folder: huge, and never
            // a place a user drops a PS2 ISO for this tool.
            scan_dir(path + "/", depth + 1, max_depth, out);
        }
    }
}

// mkdir -p for one path; the final stat is the verdict (intermediate
// mkdir failures on existing components are expected and ignored).
bool ensure_dir_recursive(const std::string &path) {
    std::string cur;
    std::size_t i = 0;
    while (i <= path.size()) {
        const std::size_t slash = path.find('/', i);
        const std::string comp =
            path.substr(i, slash == std::string::npos ? slash : slash - i);
        if (!comp.empty()) {
            if (!cur.empty() && cur.back() != '/') cur += '/';
            cur += comp;
            mkdir(cur.c_str(), 0777);
        } else if (cur.empty()) {
            cur = "/";  // leading slash of an absolute host path
        }
        if (slash == std::string::npos) break;
        i = slash + 1;
    }
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool rename_over(const std::string &tmp, const std::string &path) {
    if (std::rename(tmp.c_str(), path.c_str()) == 0) return true;
    // Some FAT stacks refuse to rename over an existing file; the
    // content is verified-identical, so dropping the old copy and
    // retrying is safe.
    struct stat st;
    if (stat(path.c_str(), &st) == 0) {
        std::remove(path.c_str());
        return std::rename(tmp.c_str(), path.c_str()) == 0;
    }
    return false;
}

bool write_atomic(const std::string &path, const void *data, std::size_t size, std::string &error) {
    const std::string tmp = path + ".tmp";
    std::FILE *f = std::fopen(tmp.c_str(), "wb");
    if (!f) {
        error = "cannot create " + tmp;
        return false;
    }
    bool ok = size == 0 || std::fwrite(data, 1, size, f) == size;
    if (std::fflush(f) != 0) ok = false;
    if (std::fclose(f) != 0) ok = false;
    if (!ok) {
        std::remove(tmp.c_str());
        error = "write failed for " + path + " (card full?)";
        return false;
    }
    if (!rename_over(tmp, path)) {
        std::remove(tmp.c_str());
        error = "cannot move " + path + " into place";
        return false;
    }
    return true;
}

bool file_size_is(const std::string &path, std::uint64_t expected) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 && std::uint64_t(st.st_size) == expected;
}

// Free bytes on the filesystem holding path, walking up to the
// nearest existing ancestor. -1 when no ancestor answers.
std::int64_t free_space_for(std::string path) {
    while (!path.empty()) {
        struct statvfs sv;
        if (statvfs(path.c_str(), &sv) == 0 && sv.f_frsize > 0)
            return std::int64_t(sv.f_bavail) * std::int64_t(sv.f_frsize);
        const std::size_t slash = path.find_last_of('/');
        if (slash == std::string::npos) break;
        path.erase(slash ? slash : 1);
    }
    return -1;
}

std::string mb(std::uint64_t bytes) { return std::to_string(bytes >> 20) + " MB"; }

}  // namespace

std::vector<std::string> find_isos(const std::vector<std::string> &roots, int max_depth) {
    std::vector<std::string> found;
    for (std::string root : roots) {
        if (root.empty() || root.back() != '/') root += '/';
        scan_dir(root, 0, max_depth, found);
    }
    std::sort(found.begin(), found.end());
    found.erase(std::unique(found.begin(), found.end()), found.end());
    return found;
}

VerifyOutcome verify_iso(const std::string &path, VerifiedIso &out, VerifyFacts &facts) {
    Iso9660 iso;
    if (!iso.open(path.c_str())) {
        facts.error = iso.error();
        return VerifyOutcome::kCannotRead;
    }
    facts.volume_id = iso.volume_id();

    IsoEntry cnf;
    std::vector<std::uint8_t> cnf_bytes;
    if (!iso.find("SYSTEM.CNF", cnf) || !iso.read_all(cnf, cnf_bytes))
        return VerifyOutcome::kNotPs2;
    const std::string boot = boot_program(std::string(cnf_bytes.begin(), cnf_bytes.end()));
    facts.boot_name = boot;
    if (boot == "SLES_534.39") return VerifyOutcome::kEuDisc;
    if (boot != kGameUs.boot_name) return VerifyOutcome::kWrongGame;

    IsoEntry entry;
    std::vector<std::uint8_t> raw_elf;
    if (!iso.find(boot.c_str(), entry) || !iso.read_all(entry, raw_elf)) {
        facts.error = iso.error();
        return VerifyOutcome::kElfUnreadable;
    }
    facts.elf_crc = elf_crc(raw_elf.data(), raw_elf.size());
    facts.raw_sha_ok = sha256_hex(raw_elf.data(), raw_elf.size()) == kGameUs.raw_elf_sha256;
    if (facts.elf_crc != kGameUs.elf_crc || !facts.raw_sha_ok) return VerifyOutcome::kGateFailed;

    // The two applies, exactly as the PC installer runs them: each
    // section separately against the RAW ELF; the widescreen apply's
    // ELF is the install's patched ELF, both lists concatenate into
    // the runtime list. The PSP section is NOT applied here any more:
    // the PSP content unlock moved to the CHEATS page (session-only cheat
    // row, NOT install-time), so patches_run.txt
    // carries widescreen + 60 FPS only. kPnachUs still carries the
    // upstream PSP section text, unapplied.
    auto apply_section = [&](const char *section, std::vector<std::uint8_t> &elf_io,
                             std::string &list_out) {
        PnachFile parsed;
        if (!pnach_parse(kPnachUs, {section}, parsed, facts.error)) return false;
        PnachApply applied;
        if (!pnach_apply(elf_io, parsed.patches, applied, facts.error)) return false;
        list_out = applied.list_text;
        return true;
    };
    std::string fps_list;
    out.patched_elf = raw_elf;
    if (!apply_section(kSectionWidescreen, out.patched_elf, out.patches_txt))
        return VerifyOutcome::kPatchFailed;
    std::vector<std::uint8_t> scratch = raw_elf;
    if (!apply_section(kSectionFps, scratch, fps_list)) return VerifyOutcome::kPatchFailed;
    out.patches_run_txt = out.patches_txt + fps_list;

    facts.patched_sha_ok =
        sha256_hex(out.patched_elf.data(), out.patched_elf.size()) == kGameUs.patched_elf_sha256;
    facts.run_sha_ok =
        sha256_hex(out.patches_run_txt.data(), out.patches_run_txt.size()) ==
        kGameUs.patches_run_sha256;
    if (!facts.patched_sha_ok || !facts.run_sha_ok) return VerifyOutcome::kOutputMismatch;

    out.image_size = iso.image_size();
    return VerifyOutcome::kVerified;
}

bool install_tree(Iso9660 &iso, const std::string &iso_source_path, const std::string &game_dir,
                  const VerifiedIso &verified, const InstallOptions &options,
                  const std::function<void(const std::string &)> &progress, std::string &error) {
    const std::string disc_dest = game_dir + "/disc.iso";
    const bool copy_needed = iso_source_path != disc_dest;
    const std::string region = region_json_us();
    const std::string keys = keys_ini_switch();
    const std::uint64_t small_total = verified.patched_elf.size() + verified.patches_txt.size() +
                                      verified.patches_run_txt.size() + region.size() +
                                      keys.size();
    const std::uint64_t required =
        small_total + (copy_needed ? verified.image_size : 0) + (1u << 20);

    // Precheck before anything is written (design §4.6).
    const std::int64_t available =
        options.available_override >= 0 ? options.available_override : free_space_for(game_dir);
    if (available >= 0) {
        progress("Free space: " + mb(std::uint64_t(available)) + " available, " + mb(required) +
                 " needed");
        if (std::uint64_t(available) < required) {
            error = "not enough free space: " + mb(required) + " needed, " +
                    mb(std::uint64_t(available)) + " available";
            return false;
        }
    } else {
        progress("Free space could not be checked; continuing carefully.");
    }

    if (!ensure_dir_recursive(game_dir) || !ensure_dir_recursive(game_dir + "/patched") ||
        !ensure_dir_recursive(game_dir + "/overlays")) {
        error = "cannot create the install folder " + game_dir;
        return false;
    }

    const std::string patched_path = game_dir + "/patched/" + kGameUs.boot_name;
    if (!write_atomic(patched_path, verified.patched_elf.data(), verified.patched_elf.size(),
                      error) ||
        !write_atomic(game_dir + "/patches.txt", verified.patches_txt.data(),
                      verified.patches_txt.size(), error) ||
        !write_atomic(game_dir + "/patches_run.txt", verified.patches_run_txt.data(),
                      verified.patches_run_txt.size(), error) ||
        !write_atomic(game_dir + "/region.json", region.data(), region.size(), error) ||
        !write_atomic(game_dir + "/keys.ini", keys.data(), keys.size(), error) ||
        !write_atomic(game_dir + "/entries.txt", "", 0, error))
        return false;
    progress("Install files written: patched/" + std::string(kGameUs.boot_name) +
             ", patches.txt, patches_run.txt, region.json, keys.ini, entries.txt");

    if (!copy_needed) {
        progress("disc.iso: already in place, copy skipped");
        return true;
    }
    const std::string tmp = disc_dest + ".tmp";
    std::remove(tmp.c_str());  // an interrupted earlier copy is redone, never trusted
    std::FILE *f = std::fopen(tmp.c_str(), "wb");
    if (!f) {
        error = "cannot create " + tmp;
        return false;
    }
    progress("Copying disc.iso (" + mb(verified.image_size) + ")...");
    std::uint64_t next_mark = 256u << 20;
    auto copy_progress = [&](std::uint64_t done, std::uint64_t total) {
        if (done >= next_mark || done == total) {
            progress("  disc.iso: " + mb(done) + " / " + mb(total));
            while (next_mark <= done) next_mark += 256u << 20;
        }
    };
    const bool copied = iso.copy_image_to(f, copy_progress);
    const bool closed = std::fclose(f) == 0;
    if (!copied || !closed) {
        std::remove(tmp.c_str());
        error = copied ? "write failed finishing disc.iso (card full?)" : iso.error();
        return false;
    }
    if (!file_size_is(tmp, verified.image_size)) {
        std::remove(tmp.c_str());
        error = "disc.iso copy has the wrong size; not installed";
        return false;
    }
    if (!rename_over(tmp, disc_dest)) {
        std::remove(tmp.c_str());
        error = "cannot move disc.iso into place";
        return false;
    }
    progress("disc.iso: copied, size verified");
    return true;
}
