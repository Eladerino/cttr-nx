// Host test for the extractor's install-write step: runs the exact
// pipeline the Switch NRO runs (setup_core: verify_iso + install_tree)
// against the user's real ISO on the LOQ, into a scratch tree, then
// proves the produced tree three ways:
//   1. byte-for-byte against the PC install (the ground truth),
//   2. by running the read half against the produced tree (the
//      produced disc.iso re-verifies end to end; the produced patched
//      ELF passes the existing-install hash check),
//   3. by the refusal paths (a truncated ISO never verifies; a forced
//      tiny free-space budget makes install_tree refuse before it
//      writes a single byte).
//   install_test <game.iso> <install games/cttr_us dir> <work dir>
// Exit code 0 only when every check passes.
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "src/install_files.hpp"
#include "src/iso9660.hpp"
#include "src/setup_core.hpp"
#include "src/sha256.hpp"

namespace fs = std::filesystem;

namespace {

int failures = 0;

void check(bool ok, const std::string &what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) ++failures;
}

std::vector<std::uint8_t> slurp(const std::string &path) {
    std::vector<std::uint8_t> data;
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return data;
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (size > 0) {
        data.assign(std::size_t(size), 0);
        if (std::fread(data.data(), 1, data.size(), f) != data.size()) data.clear();
    }
    std::fclose(f);
    return data;
}

bool same_bytes(const std::vector<std::uint8_t> &a, const std::vector<std::uint8_t> &b) {
    if (a.size() != b.size()) {
        std::printf("  size differs: %zu vs %zu\n", a.size(), b.size());
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i)
        if (a[i] != b[i]) {
            std::printf("  first difference at byte %zu: %02x vs %02x\n", i, a[i], b[i]);
            return false;
        }
    return true;
}

std::string file_sha256(const std::string &path) {
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return "";
    Sha256 hash;
    std::uint8_t chunk[1 << 20];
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

bool tree_has_files(const std::string &dir) {
    std::error_code ec;
    if (!fs::exists(dir, ec)) return false;
    return !fs::is_empty(dir, ec);
}

}  // namespace

int main(int argc, char **argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: install_test <game.iso> <install games/cttr_us dir> <work dir>\n");
        return 2;
    }
    const std::string iso_path = argv[1];
    const std::string golden = argv[2];
    const std::string work = argv[3];
    const std::string game_dir = work + "/games/cttr_us";

    std::error_code ec;
    fs::remove_all(work, ec);
    fs::create_directories(work, ec);

    // --- the read half, unchanged: the ISO must verify end to end ---
    VerifiedIso verified;
    VerifyFacts facts;
    const VerifyOutcome outcome = verify_iso(iso_path, verified, facts);
    check(outcome == VerifyOutcome::kVerified, "source ISO verifies (all gates pass)");
    if (failures) return 1;
    check(facts.volume_id == "CTTR", "volume id is CTTR");
    check(verified.image_size == 3533438976ull, "image size is the recorded 3,533,438,976 B");

    // --- the write step, exactly as the NRO runs it ---
    Iso9660 iso;
    check(iso.open(iso_path.c_str()), "source ISO reopens for the copy");
    std::string error;
    auto quiet = [](const std::string &) {};
    const bool installed =
        install_tree(iso, iso_path, game_dir, verified, InstallOptions{}, quiet, error);
    check(installed, "install_tree succeeds" + (installed ? std::string() : ": " + error));
    if (failures) return 1;

    // --- 1. the produced tree vs the PC install, byte for byte ---
    check(same_bytes(slurp(game_dir + "/patched/" + kGameUs.boot_name),
                     slurp(golden + "/patched/" + kGameUs.boot_name)),
          "produced patched ELF byte-identical to the install's");
    check(same_bytes(slurp(game_dir + "/patches.txt"), slurp(golden + "/patches.txt")),
          "produced patches.txt byte-identical");
    check(same_bytes(slurp(game_dir + "/patches_run.txt"), slurp(golden + "/patches_run.txt")),
          "produced patches_run.txt byte-identical");
    check(same_bytes(slurp(game_dir + "/region.json"), slurp(golden + "/region.json")),
          "produced region.json byte-identical");
    check(same_bytes(slurp(game_dir + "/entries.txt"), slurp(golden + "/entries.txt")),
          "produced entries.txt byte-identical (empty)");
    // keys.ini: the install's file carries scale = 2; the Switch
    // staging rewrites it to scale = 1 (stage-build.sh). The produced
    // file must equal the install's with exactly that one change.
    std::string golden_keys;
    {
        const std::vector<std::uint8_t> raw = slurp(golden + "/keys.ini");
        golden_keys.assign(raw.begin(), raw.end());
    }
    const std::size_t at = golden_keys.find("scale = 2");
    check(at != std::string::npos, "install keys.ini carries scale = 2 as recorded");
    if (at != std::string::npos) golden_keys.replace(at, 9, "scale = 1");
    const std::vector<std::uint8_t> produced_keys = slurp(game_dir + "/keys.ini");
    check(same_bytes(produced_keys,
                     std::vector<std::uint8_t>(golden_keys.begin(), golden_keys.end())),
          "produced keys.ini == install's with only scale 2 -> 1");
    check(std::string(produced_keys.begin(), produced_keys.end()) == keys_ini_switch(),
          "produced keys.ini == keys_ini_switch()");
    check(fs::is_directory(game_dir + "/overlays"), "produced overlays/ exists");
    check(!fs::exists(game_dir + "/memcard.ps2"), "no memcard.ps2 created (never the extractor's job)");
    check(file_sha256(game_dir + "/disc.iso") == file_sha256(iso_path),
          "produced disc.iso is byte-identical to the source ISO (sha256)");

    // --- 2. the read half against the produced tree ---
    VerifiedIso reverified;
    VerifyFacts refacts;
    check(verify_iso(game_dir + "/disc.iso", reverified, refacts) == VerifyOutcome::kVerified,
          "produced disc.iso re-verifies end to end");
    check(file_sha256(game_dir + "/patched/" + kGameUs.boot_name) == kGameUs.patched_elf_sha256,
          "produced patched ELF passes the existing-install hash check");
    // The recursive scan finds the produced install's own disc.iso —
    // the CT-4 gap (it sat one level below the old scan) is closed.
    const std::vector<std::string> found = find_isos({work + "/"}, 3);
    check(found.size() == 1 && found.front() == game_dir + "/disc.iso",
          "recursive scan finds games/cttr_us/disc.iso");
    // Installing from an ISO that already is the install's disc.iso
    // skips the copy and still lands the small files.
    {
        const std::string again = work + "/again/games/cttr_us";
        Iso9660 iso2;
        check(iso2.open((game_dir + "/disc.iso").c_str()), "produced ISO reopens (in-place run)");
        std::string error2;
        InstallOptions opts;
        const bool ok2 = install_tree(iso2, again + "/disc.iso", again, reverified, opts, quiet,
                                      error2);
        // Source path == destination path for this call means the copy
        // is skipped; the source file itself is the produced tree's,
        // a different directory, so this also proves the small files
        // land when no copy is needed.
        check(ok2, "second install (disc.iso already in place) succeeds" +
                       (ok2 ? std::string() : ": " + error2));
        check(!fs::exists(again + "/disc.iso"),
              "copy skipped: no duplicate disc.iso written");
        check(same_bytes(slurp(again + "/patched/" + kGameUs.boot_name),
                         slurp(golden + "/patched/" + kGameUs.boot_name)),
              "second install's patched ELF byte-identical");
    }

    // --- 3. refusal paths ---
    // A garbage file with the GameCube image's filename (the two
    // images share it) must be rejected by content, never by name.
    const std::string trap = work + "/Crash Tag Team Racing (USA).iso";
    {
        std::FILE *f = std::fopen(trap.c_str(), "wb");
        const std::string junk(1 << 20, 'G');
        std::fwrite(junk.data(), 1, junk.size(), f);
        std::fclose(f);
    }
    {
        VerifiedIso v;
        VerifyFacts f2;
        check(verify_iso(trap, v, f2) != VerifyOutcome::kVerified,
              "shared-filename garbage file rejected by content");
    }
    // A truncated copy of the real ISO must never verify, so the flow
    // never reaches the write step with it.
    const std::string truncated = work + "/truncated.iso";
    {
        std::FILE *in = std::fopen(iso_path.c_str(), "rb");
        std::FILE *out = std::fopen(truncated.c_str(), "wb");
        std::vector<std::uint8_t> chunk(1 << 20);
        const std::size_t got = std::fread(chunk.data(), 1, chunk.size(), in);
        std::fwrite(chunk.data(), 1, got, out);
        std::fclose(in);
        std::fclose(out);
    }
    {
        VerifiedIso v;
        VerifyFacts f3;
        check(verify_iso(truncated, v, f3) != VerifyOutcome::kVerified,
              "truncated ISO never verifies");
    }
    // A known-insufficient free-space budget refuses before any write.
    {
        const std::string refused = work + "/refused/games/cttr_us";
        Iso9660 iso3;
        check(iso3.open(iso_path.c_str()), "source ISO reopens (refusal run)");
        InstallOptions opts;
        opts.available_override = 1024;  // 1 KB: cannot fit anything
        std::string error4;
        const bool ok4 = install_tree(iso3, iso_path, refused, verified, opts, quiet, error4);
        check(!ok4, "install_tree refuses on insufficient space");
        check(!tree_has_files(work + "/refused"), "refusal wrote nothing at all");
    }

    std::printf(failures ? "INSTALL_TEST_FAILED (%d)\n" : "INSTALL_TEST_ALL_PASS\n", failures);
    return failures ? 1 : 0;
}
