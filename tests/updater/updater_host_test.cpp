// Host test for the in-app updater: the shared core (switch/self_updater.cpp) with the cttr-nx
// glue (switch/updater_cttr.cpp), driven through the same calls the quick menu makes. The
// network is replaced by a fixture: the "API" returns a release list naming a zip that
// release/package.sh's layout rules produced, and the "download" copies that zip.
//
// Built and run by tests/updater/run.sh. Checks:
//   - version policy (newer / older / prerelease / junk tags)
//   - check -> download -> verify (size + sha256 digest) -> install -> restart request
//   - the player's files survive: games/ and config.txt are never replaced
//   - a zip with a stray top-level directory entry is refused, nothing installed
//   - a download left waiting (Later) is resumed on the next start without the network
//   - an apply that fails partway puts every replaced file back and leaves staging whole
#include "self_updater.h"
#include "updater_cttr.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>

namespace {
std::string g_json, g_zip;
int g_fail = 0;

#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++g_fail; } } while (0)

std::string slurp(const std::string &p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss; ss << f.rdbuf(); return ss.str();
}
bool settled(selfupd::State s) {
    return s != selfupd::State::Checking && s != selfupd::State::Downloading && s != selfupd::State::Verifying &&
           s != selfupd::State::Applying;
}
selfupd::State wait() {
    for (int i = 0; i < 500; ++i) {
        cttr_update_generation();  // what the menu does each frame
        const selfupd::State s = selfupd::status().state;
        if (settled(s)) return s;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return selfupd::status().state;
}
} // namespace

namespace selfupd::detail {
bool http_get_to_memory(const char *url, const Config &, std::string &out, FailReason &) {
    std::fprintf(stderr, "[fixture] GET %s\n", url);
    out = g_json;
    return true;
}
bool http_download_to_file(const char *url, const char *path, long long, const Config &,
                           bool (*progress)(long long, long long, void *), void *ctx,
                           std::string &digest_hex_out, FailReason &) {
    std::fprintf(stderr, "[fixture] download %s\n", url);
    const std::string data = slurp(g_zip);
    std::ofstream(path, std::ios::binary).write(data.data(), (std::streamsize)data.size());
    if (progress) progress((long long)data.size(), (long long)data.size(), ctx);
    digest_hex_out.clear();  // the core hashes the file itself
    return true;
}
} // namespace selfupd::detail

int main(int argc, char **argv) {
    if (argc < 4) { std::fprintf(stderr, "usage: %s mode release.json release.zip\n", argv[0]); return 2; }
    const std::string mode = argv[1];
    g_json = slurp(argv[2]);
    g_zip = argv[3];

    if (mode == "policy") {
        using selfupd::Verdict;
        auto c = selfupd::compare_semver_prerelease;
        CHECK(c("0.1.0", "v0.2.0", nullptr) == Verdict::Newer);
        CHECK(c("0.1.0", "v0.1.0", nullptr) == Verdict::NotNewer);
        CHECK(c("0.2.0", "v0.1.9", nullptr) == Verdict::NotNewer);
        CHECK(c("0.1.0", "v0.1.1-beta.1", nullptr) == Verdict::Newer);
        CHECK(c("0.1.1-beta.1", "v0.1.1", nullptr) == Verdict::Newer);
        CHECK(c("0.1.0", "nightly", nullptr) == Verdict::NotNewer);
        CHECK(std::strcmp(cttr_update_version(), "0.1.0") == 0);
    } else if (mode == "install") {
        cttr_update_init();
        CHECK(std::strcmp(cttr_update_label(), "Check for updates") == 0);
        CHECK(!cttr_update_later_visible());
        cttr_update_tap();
        CHECK(wait() == selfupd::State::Available);
        CHECK(std::strcmp(cttr_update_label(), "Download 0.2.0") == 0);
        CHECK(std::strcmp(cttr_update_state_text(), "0.2.0 available") == 0);
        cttr_update_tap();
        CHECK(wait() == selfupd::State::ReadyToApply);
        CHECK(cttr_update_later_visible());
        CHECK(std::strcmp(cttr_update_label(), "Restart to update") == 0);
        CHECK(!cttr_update_wants_quit());
        cttr_update_tap();
        for (int i = 0; i < 500 && !selfupd::applied(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        CHECK(selfupd::applied());
        CHECK(cttr_update_wants_quit());
        cttr_update_set_spanish(true);
        std::printf("label after install (es): %s\n", cttr_update_label());
    } else if (mode == "refuse") {
        cttr_update_init();
        cttr_update_tap();
        CHECK(wait() == selfupd::State::Available);
        cttr_update_tap();
        CHECK(wait() == selfupd::State::Failed);
        CHECK(selfupd::status().reason == selfupd::FailReason::Layout);
        CHECK(std::strcmp(cttr_update_label(), "Try again") == 0);
    } else if (mode == "later") {
        cttr_update_init();
        cttr_update_tap();
        CHECK(wait() == selfupd::State::Available);
        cttr_update_tap();
        CHECK(wait() == selfupd::State::ReadyToApply);
        cttr_update_later();
        CHECK(!cttr_update_later_visible());
    } else if (mode == "blocked") {
        // run.sh blocks the NRO's step (its old copy cannot be moved aside); the shader moved before it must go back
        cttr_update_init();
        cttr_update_tap();
        CHECK(wait() == selfupd::State::Available);
        cttr_update_tap();
        CHECK(wait() == selfupd::State::ReadyToApply);
        cttr_update_tap();
        CHECK(wait() == selfupd::State::Failed);
        CHECK(!selfupd::applied());
        CHECK(selfupd::status().reason == selfupd::FailReason::Io);
    } else if (mode == "resume") {
        g_json = "garbage: the network must not be used";
        cttr_update_init();
        CHECK(selfupd::status().state == selfupd::State::ReadyToApply);
        CHECK(std::strcmp(cttr_update_state_text(), "0.2.0 ready") == 0);
        cttr_update_tap();
        for (int i = 0; i < 500 && !selfupd::applied(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        CHECK(selfupd::applied());
        CHECK(cttr_update_wants_quit());
    } else {
        std::fprintf(stderr, "unknown mode %s\n", mode.c_str());
        return 2;
    }
    std::printf("%s: %s\n", mode.c_str(), g_fail ? "FAILED" : "ok");
    return g_fail ? 1 : 0;
}
