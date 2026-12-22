// Updater test entry point — NOT part of the shipping boot path.
// Exercises the whole module offline against the file transport:
//   1. SHA-256 against the FIPS test vectors.
//   2. Version parse/compare.
//   3. Release-JSON parse against a REAL captured GitHub API response
//      (upstream PC-port repo, trimmed) — proves the API field shape.
//   4. End-to-end: a synthetic release in a "remote" folder -> check
//      finds it -> install downloads, verifies digests, swaps exactly
//      the NRO + shaders in a sandbox app dir; config.txt and games/
//      are hash-checked untouched before/after.
//   5. Negative: a corrupted digest must fail with the install intact.
//   6. Rollback: a planted mid-swap journal + backups must restore.
// Prints one PASS/FAIL line per check; exit code = number of failures.
// Host build runs it for real; the Switch build only link-checks it.

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "updater.hpp"
#include "updater_sha256.hpp"

namespace fs = std::filesystem;
using namespace cttr::update;

static int g_fail = 0;
static void check(bool ok, const char *name) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) g_fail++;
}
static std::string slurp(const std::string &p) {
    std::ifstream in(p, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}
static void dump(const std::string &p, const std::string &data) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out << data;
}
// Fabricate an NRO-shaped payload: "NRO0" magic at 0x10, total size at
// 0x18, NACP name ("cttr-nx") at that offset — the layout
// nro_identity_ok() reads, matching elf2nro's output structure.
static void make_fake_nro(const std::string &path, const std::string &filler) {
    std::string hdr(0x80, '\0');
    std::memcpy(&hdr[0x10], "NRO0", 4);
    uint32_t size = 0x80;
    std::memcpy(&hdr[0x18], &size, 4);
    std::string nacp(0x200, '\0');
    std::memcpy(&nacp[0], "cttr-nx", 8);
    dump(path, hdr + nacp + filler);
}

static int run(const std::string &fixture_json, const std::string &work) {
    // 1. SHA-256 vectors.
    {
        Sha256 a;
        check(a.hex_digest() == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
              "sha256 empty");
        Sha256 b;
        b.update("abc", 3);
        check(b.hex_digest() == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
              "sha256 abc");
    }
    // 2. Versions.
    check(compare_versions(parse_version("v1.4.1"), parse_version("1.4.0")) > 0, "ver v1.4.1 > 1.4.0");
    check(compare_versions(parse_version("0.1.0"), parse_version("v0.1.0")) == 0, "ver equal");
    check(!parse_version("1.2.0-rc1").valid, "ver prerelease rejected");
    // 3. Real API fixture.
    {
        ReleaseInfo ri = parse_release_json(slurp(fixture_json));
        check(ri.ok && ri.tag == "v1.4.1", "fixture tag v1.4.1");
        check(ri.assets.size() == 2, "fixture 2 assets");
        const Asset *z = ri.find("CTTR-PC-Port-v1.4.1.zip");
        check(z && z->sha256.size() == 64 && z->size == 2332751, "fixture asset digest+size");
    }
    // 4. End-to-end in a sandbox.
    std::error_code ec;
    fs::remove_all(work, ec);
    std::string remote = work + "/remote";
    std::string app = work + "/app";
    fs::create_directories(remote);
    fs::create_directories(app + "/shaders");
    fs::create_directories(app + "/games/cttr_us");
    // Live install (the "old build").
    make_fake_nro(app + "/cttr-nx.nro", "OLD-NRO");
    dump(app + "/shaders/raster.dksh", "OLD-RASTER");
    dump(app + "/config.txt", "PS2_SCALE=1\nPS2_NO_LOG_COPY=1\n");
    dump(app + "/games/cttr_us/memcard.ps2", "SAVES");
    std::string cfg_hash = sha256_file(app + "/config.txt");
    std::string mem_hash = sha256_file(app + "/games/cttr_us/memcard.ps2");
    // Remote release v9.9.9: new NRO + a "shaders.zip" (the fixture
    // extractor below treats it as a directory of payload shaders —
    // miniz lands at integration; everything else here is real).
    make_fake_nro(remote + "/cttr-nx.nro", "NEW-NRO");
    fs::create_directories(remote + "/cttr-nx-shaders.zip");
    dump(remote + "/cttr-nx-shaders.zip/raster.dksh", "NEW-RASTER");
    dump(remote + "/cttr-nx-shaders.zip/upload.dksh", "NEW-UPLOAD");
    std::string nro_hash = sha256_file(remote + "/cttr-nx.nro");
    // The shaders "zip" is a directory in the fixture; its digest in
    // the synthetic release JSON is over a marker file standing in for
    // the archive bytes the transport will fetch.
    dump(remote + "/cttr-nx-shaders.zip.bin", "SHADER-ARCHIVE-BYTES");
    std::string zip_hash = sha256_file(remote + "/cttr-nx-shaders.zip.bin");
    {
        std::ofstream j(remote + "/latest", std::ios::trunc);
        j << "{\"tag_name\":\"v9.9.9\",\"assets\":["
          << "{\"name\":\"cttr-nx.nro\",\"size\":123,\"digest\":\"sha256:" << nro_hash
          << "\",\"browser_download_url\":\"fixture://remote/cttr-nx.nro\"},"
          << "{\"name\":\"cttr-nx-shaders.zip\",\"size\":20,\"digest\":\"sha256:" << zip_hash
          << "\",\"browser_download_url\":\"fixture://remote/cttr-nx-shaders.zip.bin\"}]}";
    }
    Transport *t = make_file_transport(remote);
    Updater up(app, t);
    check(up.run_check("0.1.0"), "e2e check runs");
    check(up.poll().stage == Stage::Available && up.poll().latest_tag == "v9.9.9",
          "e2e update available");
    // Wire the fixture extractor now that remote is known.
    set_archive_extractor([remote](const std::string &, const std::string &out) {
        std::error_code e2;
        fs::create_directories(out, e2);
        for (const auto &e : fs::directory_iterator(remote + "/cttr-nx-shaders.zip"))
            fs::copy_file(e.path(), out + "/" + e.path().filename().string(),
                          fs::copy_options::overwrite_existing, e2);
        return !e2;
    });
    check(up.run_install(), "e2e install runs");
    check(up.poll().stage == Stage::ReadyToRestart, "e2e ready to restart");
    check(slurp(app + "/cttr-nx.nro").find("NEW-NRO") != std::string::npos, "e2e nro swapped");
    check(slurp(app + "/shaders/raster.dksh") == "NEW-RASTER", "e2e shader swapped");
    check(slurp(app + "/shaders/upload.dksh") == "NEW-UPLOAD", "e2e shader created");
    check(sha256_file(app + "/config.txt") == cfg_hash, "e2e config untouched");
    check(sha256_file(app + "/games/cttr_us/memcard.ps2") == mem_hash, "e2e saves untouched");
    check(fs::exists(app + "/cttr-nx.nro.upd-bak"), "e2e backup kept until boot confirm");
    // Boot confirmation on next init cleans journal + backups.
    Updater up2(app, t);
    check(up2.recover_on_init(), "e2e boot confirm acts");
    check(!fs::exists(app + "/cttr-nx.nro.upd-bak") && !fs::exists(app + "/update-journal.txt"),
          "e2e backup+journal cleaned");
    // 5. Negative: corrupt the digest, install must refuse cleanly.
    {
        std::ofstream j(remote + "/latest", std::ios::trunc);
        j << "{\"tag_name\":\"v9.9.10\",\"assets\":[{\"name\":\"cttr-nx.nro\",\"size\":1,"
          << "\"digest\":\"sha256:0000000000000000000000000000000000000000000000000000000000000000\","
          << "\"browser_download_url\":\"fixture://remote/cttr-nx.nro\"}]}";
    }
    Updater up3(app, t);
    check(up3.run_check("0.1.0") && up3.poll().stage == Stage::Available, "neg check available");
    check(!up3.run_install(), "neg install refuses bad digest");
    check(slurp(app + "/cttr-nx.nro").find("NEW-NRO") != std::string::npos, "neg install untouched");
    // 6. Rollback of a planted mid-swap state.
    dump(app + "/cttr-nx.nro.upd-bak", slurp(app + "/cttr-nx.nro")); // stand-in backup
    dump(app + "/update-journal.txt",
         "phase=swapping\ntag=v9.9.11\nswapped=" + app + "/cttr-nx.nro\n");
    dump(app + "/cttr-nx.nro", "HALF-SWAPPED");
    Updater up4(app, t);
    check(up4.recover_on_init(), "rollback acts");
    check(slurp(app + "/cttr-nx.nro").find("NEW-NRO") != std::string::npos &&
              !fs::exists(app + "/update-journal.txt"),
          "rollback restored previous nro");
    // 7. A crash after the journal line but before the backup: the live build was never touched and must survive.
    {
        const std::string before = slurp(app + "/cttr-nx.nro");
        fs::remove(app + "/cttr-nx.nro.upd-bak", ec);
        dump(app + "/update-journal.txt", "phase=swapping\ntag=v9.9.12\nswapped=" + app + "/cttr-nx.nro\n");
        Updater up5(app, t);
        check(up5.recover_on_init(), "early-crash rollback acts");
        check(fs::exists(app + "/cttr-nx.nro") && slurp(app + "/cttr-nx.nro") == before &&
                  !fs::exists(app + "/update-journal.txt"),
              "early-crash rollback keeps the live nro");
    }
    // 8. A version part too long for an int is refused, not thrown.
    check(!parse_version("v99999999999.0").valid, "ver overlong part rejected");
    // 9. A release with no shaders archive: the download count is the NRO's size once.
    {
        make_fake_nro(remote + "/cttr-nx.nro", "NEWER-NRO");
        const std::string h = sha256_file(remote + "/cttr-nx.nro");
        const auto n = static_cast<long long>(fs::file_size(remote + "/cttr-nx.nro"));
        std::ofstream j(remote + "/latest", std::ios::trunc);
        j << "{\"tag_name\":\"v9.9.13\",\"assets\":[{\"name\":\"cttr-nx.nro\",\"size\":" << n
          << ",\"digest\":\"sha256:" << h << "\",\"browser_download_url\":\"fixture://remote/cttr-nx.nro\"}]}";
        j.close();
        Updater up6(app, t);
        check(up6.run_check("0.1.0") && up6.run_install(), "nro-only install runs");
        check(up6.poll().dl_done == n, "nro-only download counted once");
        check(slurp(app + "/cttr-nx.nro").find("NEWER-NRO") != std::string::npos, "nro-only nro swapped");
    }
    delete t;
    std::printf("DONE failures=%d\n", g_fail);
    return g_fail;
}

int main(int argc, char **argv) {
#ifdef __SWITCH__
    // Link-check only: the Switch build never runs this on hardware in
    // the skeleton phase. If it ever is launched, it writes its log
    // beside the test NRO and exits.
    std::string fixture = "/switch/cttr-ps2/updater-test/fixture.json";
    std::string work = "/switch/cttr-ps2/updater-test/work";
    return run(fixture, work);
#else
    if (argc < 3) {
        std::printf("usage: updater_test <fixture.json> <workdir>\n");
        return 2;
    }
    return run(argv[1], argv[2]);
#endif
}
