// cttr-nx in-place updater — public surface (QoL workstream 2).
//
// Design: QOL-UPDATE-DESIGN.md in the campaign records. This module is
// deliberately NOT wired into the shipping boot path: the quick menu
// (another workstream's files) will call poll()/start_*() through this
// header, and switch_entry will call recover_on_init() at integration
// time. Until then it is exercised only by updater_test_main.cpp.
//
// The core is platform-free C++17 (std::filesystem + the Transport
// interface below). The production transport is libcurl (see
// updater_transport_curl.cpp, compiled under CTTR_HAVE_CURL once the
// switch-curl portlib is installed); tests use the file transport.

#pragma once

#include <functional>
#include <string>
#include <vector>

#ifndef CTTR_NX_VERSION
#define CTTR_NX_VERSION "0.0.0-test"
#endif

// Release repo coordinates: ONE place in the tree names them. The
// skeleton's test value is the upstream PC-port repo (real releases,
// used to prove the API path); the shipped build sets these to
// Brandon's cttr-nx release repo. See QOL-UPDATE-DESIGN.md section 8.
#ifndef CTTR_UPDATE_REPO_OWNER
#define CTTR_UPDATE_REPO_OWNER "Miguel0827"
#endif
#ifndef CTTR_UPDATE_REPO_NAME
#define CTTR_UPDATE_REPO_NAME "Crash-Tag-Team-Racing-PC"
#endif

namespace cttr::update {

// ---- versions -------------------------------------------------------

struct Version {
    int part[4] = {0, 0, 0, 0};
    bool valid = false;
};

// Parses "v1.4.1" / "1.4" etc. A tag with a pre-release suffix
// ("1.2.0-rc1") parses as invalid: such tags are never offered.
Version parse_version(const std::string &tag);
// -1 / 0 / +1. Invalid compares below every valid version.
int compare_versions(const Version &a, const Version &b);

// ---- release info ---------------------------------------------------

struct Asset {
    std::string name;
    std::string url;    // browser_download_url
    std::string sha256; // hex, from the API asset "digest" ("" if absent)
    long long size = -1;
};

struct ReleaseInfo {
    bool ok = false;
    std::string tag;
    std::vector<Asset> assets;
    const Asset *find(const std::string &name) const;
};

// Minimal field extraction over the GitHub Releases API JSON (no JSON
// library exists in this tree; the three fields per asset we need are
// pulled by a small scanner, unit-tested against a real API response).
ReleaseInfo parse_release_json(const std::string &json);

// Asset names the updater understands (QOL-UPDATE-DESIGN.md section 6).
inline const char *kNroAsset = "cttr-nx.nro";
inline const char *kShadersAsset = "cttr-nx-shaders.zip";

// ---- transport ------------------------------------------------------

struct Transport {
    virtual ~Transport() = default;
    // Fetch url to dest (streamed). Returns false on any failure and
    // leaves no partial file behind. got (optional) receives the size.
    virtual bool fetch_to_file(const std::string &url, const std::string &dest,
                               long long *got) = 0;
};

// ---- status / orchestration -----------------------------------------

enum class Stage {
    Idle,
    Checking,
    UpToDate,
    Available,      // a newer release exists; nothing downloaded yet
    Downloading,
    Verifying,
    Swapping,
    ReadyToRestart, // installed + journal closed; offer restart
    Failed,         // message says at which step; install untouched
};

struct Status {
    Stage stage = Stage::Idle;
    std::string latest_tag; // valid when stage >= Available
    std::string message;
    long long dl_done = 0, dl_total = 0;
};

class Updater {
public:
    // app_dir: the folder holding cttr-nx.nro ("/switch/cttr-ps2" on
    // card, without the sdmc: prefix — the config layer's convention).
    Updater(std::string app_dir, Transport *transport);

    Status poll() const { return status_; }

    // Synchronous in the skeleton; integration wraps these in the
    // menu's worker thread (design section 1). run_check records the
    // state file's last_check stamp only on a completed check.
    bool run_check(const std::string &current_version = CTTR_NX_VERSION);
    // Only from Available. Downloads, verifies (SHA-256 vs the API
    // digest), then swaps exactly cttr-nx.nro + shaders/*.dksh.
    bool run_install();

    // Boot-side journal recovery (design section 4): a leftover
    // "swapping" journal rolls back; an "installed" journal confirms
    // the boot and cleans the backups up. Call before anything that
    // can fail. Returns true if it changed anything.
    bool recover_on_init();

private:
    bool fail(const std::string &msg);
    bool read_state();
    bool write_state();
    std::string stage_dir() const { return app_dir_ + "/update-stage"; }
    std::string journal_path() const { return app_dir_ + "/update-journal.txt"; }
    std::string state_path() const { return app_dir_ + "/update-state.txt"; }

    std::string app_dir_;
    Transport *transport_;
    Status status_;
    ReleaseInfo release_;
    long long last_check_unix_ = 0;
    std::string installed_tag_;
};

// NACP identity check on a staged payload: the file must be an NRO
// whose embedded NACP name is "cttr-nx" (design section 3.4).
bool nro_identity_ok(const std::string &path);

// Integration seams (defined in the transport/extract units):
// - make_file_transport: offline fixture transport (tests).
// - make_curl_transport: production HTTPS transport; declared here,
//   defined only under CTTR_HAVE_CURL (updater_transport_curl.cpp).
// - set_archive_extractor: (zip_path, out_dir) -> bool. Production
//   wires vendored miniz through this (design section 7); tests wire
//   a fixture copier. Until wired, run_install fails cleanly there.
Transport *make_file_transport(const std::string &root);
Transport *make_curl_transport(const std::string &ca_path);
void set_archive_extractor(std::function<bool(const std::string &, const std::string &)> fn);

} // namespace cttr::update
