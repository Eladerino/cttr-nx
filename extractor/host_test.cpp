// Host test for the extractor core: runs the exact TUs the Switch NRO
// links (iso9660, pnach, sha256) against the user's real ISO on the
// LOQ and byte-compares every output against the PC install's files —
// the ground truth the on-device flow must reproduce.
//   host_test <game.iso> <install games/cttr_us dir>
// Exit code 0 only when every check passes.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "src/install_files.hpp"
#include "src/iso9660.hpp"
#include "src/pnach.hpp"
#include "src/sha256.hpp"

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

bool same_bytes(const std::vector<std::uint8_t> &a, const std::vector<std::uint8_t> &b,
                const std::string &what) {
    if (a.size() != b.size()) {
        std::printf("  size differs: %zu vs %zu\n", a.size(), b.size());
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i)
        if (a[i] != b[i]) {
            std::printf("  first difference at byte %zu: %02x vs %02x\n", i, a[i], b[i]);
            return false;
        }
    (void)what;
    return true;
}

bool same_text(const std::string &a, const std::vector<std::uint8_t> &b, const std::string &what) {
    return same_bytes(std::vector<std::uint8_t>(a.begin(), a.end()), b, what);
}

void sha_vectors() {
    check(sha256_hex("", 0) ==
              "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
          "sha256 empty");
    check(sha256_hex("abc", 3) ==
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
          "sha256 abc");
    const char *v = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    check(sha256_hex(v, std::strlen(v)) ==
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
          "sha256 56-byte vector");
    Sha256 h;
    const std::string chunk(1000, 'a');
    for (int i = 0; i < 1000; ++i) h.update(chunk.data(), chunk.size());
    std::uint8_t digest[32];
    h.finish(digest);
    static const char hexd[] = "0123456789abcdef";
    std::string got;
    for (std::uint8_t b : digest) {
        got += hexd[b >> 4];
        got += hexd[b & 15];
    }
    check(got == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0",
          "sha256 million-a streaming");
}

}  // namespace

int main(int argc, char **argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: host_test <game.iso> <install games/cttr_us dir>\n");
        return 2;
    }
    const std::string iso_path = argv[1];
    const std::string golden = argv[2];

    sha_vectors();

    Iso9660 iso;
    const bool opened = iso.open(iso_path.c_str());
    check(opened, "ISO opens: " + iso.error());
    if (failures) return 1;
    std::printf("  volume id: %s, image %llu bytes\n", iso.volume_id().c_str(),
                (unsigned long long)iso.image_size());

    IsoEntry cnf;
    check(iso.find("SYSTEM.CNF", cnf), "SYSTEM.CNF found");
    std::vector<std::uint8_t> cnf_bytes;
    check(iso.read_all(cnf, cnf_bytes), "SYSTEM.CNF read");
    const std::string boot = boot_program(std::string(cnf_bytes.begin(), cnf_bytes.end()));
    check(boot == kGameUs.boot_name, "BOOT2 names " + std::string(kGameUs.boot_name) + " (got " + boot + ")");

    IsoEntry elf_entry;
    check(iso.find(boot.c_str(), elf_entry), "boot ELF found in image");
    std::vector<std::uint8_t> raw_elf;
    check(iso.read_all(elf_entry, raw_elf), "boot ELF extracted");
    const std::vector<std::uint8_t> golden_raw = slurp(golden + "/disc/" + kGameUs.boot_name);
    check(same_bytes(raw_elf, golden_raw, "raw"), "extracted ELF byte-identical to the install's disc/ ELF");
    check(elf_crc(raw_elf.data(), raw_elf.size()) == kGameUs.elf_crc, "ELF CRC is AA525269");
    check(sha256_hex(raw_elf.data(), raw_elf.size()) == kGameUs.raw_elf_sha256, "raw ELF sha256 matches the recorded constant");

    // The three applies, exactly as the PC installer runs them: each
    // section separately against the RAW ELF.
    auto apply_section = [&](const char *section, std::vector<std::uint8_t> &elf_out,
                             std::string &list_out) {
        PnachFile parsed;
        std::string error;
        if (!pnach_parse(kPnachUs, {section}, parsed, error)) {
            std::printf("  parse failed for [%s]: %s\n", section, error.c_str());
            return false;
        }
        elf_out = raw_elf;
        PnachApply applied;
        if (!pnach_apply(elf_out, parsed.patches, applied, error)) {
            std::printf("  apply failed for [%s]: %s\n", section, error.c_str());
            return false;
        }
        list_out = applied.list_text;
        std::printf("  [%s]: %zu patches, %d in ELF, %d runtime-only, %d cave blocks\n", section,
                    parsed.patches.size(), applied.in_elf, applied.zeroed, applied.cave_blocks);
        return true;
    };

    std::vector<std::uint8_t> ws_elf, unused;
    std::string ws_list, fps_list, psp_list;
    check(apply_section(kSectionWidescreen, ws_elf, ws_list), "widescreen apply runs");
    check(apply_section(kSectionFps, unused, fps_list), "60 FPS apply runs");
    check(apply_section(kSectionPsp, unused, psp_list), "PSP apply runs");

    const std::vector<std::uint8_t> golden_patched = slurp(golden + "/patched/" + kGameUs.boot_name);
    check(same_bytes(ws_elf, golden_patched, "patched"), "patched ELF byte-identical to the install's patched/ ELF");
    check(sha256_hex(ws_elf.data(), ws_elf.size()) == kGameUs.patched_elf_sha256,
          "patched ELF sha256 matches the recorded constant");

    const std::vector<std::uint8_t> golden_patches = slurp(golden + "/patches.txt");
    check(same_text(ws_list, golden_patches, "patches.txt"), "patches.txt byte-identical");
    const std::string run_text = ws_list + fps_list + psp_list;
    const std::vector<std::uint8_t> golden_run = slurp(golden + "/patches_run.txt");
    check(same_text(run_text, golden_run, "patches_run.txt"), "patches_run.txt (ws+fps+psp) byte-identical");
    check(sha256_hex(run_text.data(), run_text.size()) == kGameUs.patches_run_sha256,
          "patches_run.txt sha256 matches the recorded constant");

    const std::vector<std::uint8_t> golden_region = slurp(golden + "/region.json");
    check(same_text(region_json_us(), golden_region, "region.json"), "region.json byte-identical");

    std::printf(failures ? "HOST_TEST_FAILED (%d)\n" : "HOST_TEST_ALL_PASS\n", failures);
    return failures ? 1 : 0;
}
