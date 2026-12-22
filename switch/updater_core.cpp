// cttr-nx updater — core logic (platform-free). QOL-UPDATE-DESIGN.md.
#include "updater.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>

#include "updater_sha256.hpp"

namespace fs = std::filesystem;

namespace cttr::update {

// The archive step is the one piece that lands with the libcurl
// portlib (vendored miniz; design section 7). Until an extractor is
// wired, run_install fails cleanly at that step — everything before
// (download, digest verify) and after (journal, swap, rollback) is
// real and tested. Tests wire a fixture extractor.
static std::function<bool(const std::string &, const std::string &)> g_extractor;
void set_archive_extractor(std::function<bool(const std::string &, const std::string &)> fn) {
    g_extractor = std::move(fn);
}

// ---- versions -------------------------------------------------------

Version parse_version(const std::string &tag) {
    Version v;
    std::string s = tag;
    if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(0, 1);
    if (s.empty() || s.find_first_not_of("0123456789.") != std::string::npos)
        return v; // suffixes / junk: never offered (design section 1)
    std::stringstream ss(s);
    std::string part;
    int i = 0;
    while (std::getline(ss, part, '.')) {
        // nine digits at most: std::stoi throws on a part too long for an int, and nothing here catches it
        if (part.empty() || part.size() > 9 || i >= 4) return Version{};
        v.part[i++] = std::stoi(part);
    }
    v.valid = i > 0;
    return v;
}

int compare_versions(const Version &a, const Version &b) {
    if (a.valid != b.valid) return a.valid ? 1 : -1;
    for (int i = 0; i < 4; i++)
        if (a.part[i] != b.part[i]) return a.part[i] < b.part[i] ? -1 : 1;
    return 0;
}

// ---- release JSON ---------------------------------------------------

namespace {
// Extracts the string value of "key" inside json[begin, end), or "".
std::string json_str(const std::string &json, size_t begin, size_t end, const char *key) {
    std::string pat = std::string("\"") + key + "\"";
    size_t p = json.find(pat, begin);
    if (p == std::string::npos || p >= end) return "";
    p = json.find(':', p + pat.size());
    if (p == std::string::npos || p >= end) return "";
    p = json.find('"', p);
    if (p == std::string::npos || p >= end) return "";
    std::string out;
    for (size_t i = p + 1; i < end && json[i] != '"'; i++) {
        if (json[i] == '\\' && i + 1 < end) i++;
        out += json[i];
    }
    return out;
}

long long json_num(const std::string &json, size_t begin, size_t end, const char *key) {
    std::string pat = std::string("\"") + key + "\"";
    size_t p = json.find(pat, begin);
    if (p == std::string::npos || p >= end) return -1;
    p = json.find(':', p + pat.size());
    if (p == std::string::npos || p >= end) return -1;
    p++;
    while (p < end && (json[p] == ' ' || json[p] == '\t')) p++;
    try {
        return std::stoll(json.substr(p, end - p));
    } catch (...) {
        return -1;
    }
}
} // namespace

const Asset *ReleaseInfo::find(const std::string &name) const {
    for (const auto &a : assets)
        if (a.name == name) return &a;
    return nullptr;
}

ReleaseInfo parse_release_json(const std::string &json) {
    ReleaseInfo ri;
    ri.tag = json_str(json, 0, json.size(), "tag_name");
    if (ri.tag.empty()) return ri;
    size_t apos = json.find("\"assets\"");
    if (apos == std::string::npos) return ri;
    // Walk the asset objects at depth 1 of the assets array.
    size_t i = json.find('[', apos);
    if (i == std::string::npos) return ri;
    i++;
    while (i < json.size()) {
        while (i < json.size() && (std::isspace((unsigned char)json[i]) || json[i] == ',')) i++;
        if (i >= json.size() || json[i] == ']') break;
        if (json[i] != '{') break;
        size_t begin = i;
        int depth = 0;
        for (; i < json.size(); i++) {
            if (json[i] == '{') depth++;
            else if (json[i] == '}' && --depth == 0) { i++; break; }
        }
        Asset a;
        a.name = json_str(json, begin, i, "name");
        a.url = json_str(json, begin, i, "browser_download_url");
        std::string digest = json_str(json, begin, i, "digest");
        if (digest.rfind("sha256:", 0) == 0) digest.erase(0, 7);
        a.sha256 = digest;
        a.size = json_num(json, begin, i, "size");
        if (!a.name.empty() && !a.url.empty()) ri.assets.push_back(a);
    }
    ri.ok = true;
    return ri;
}

// ---- NRO identity ---------------------------------------------------

bool nro_identity_ok(const std::string &path) {
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    uint8_t hdr[0x20];
    bool ok = std::fread(hdr, 1, sizeof hdr, f) == sizeof hdr &&
              std::memcmp(hdr + 0x10, "NRO0", 4) == 0;
    uint32_t nro_size = 0;
    if (ok) std::memcpy(&nro_size, hdr + 0x18, 4);
    char name[0x200] = {0};
    if (ok && nro_size > 0 && std::fseek(f, (long)nro_size, SEEK_SET) == 0)
        ok = std::fread(name, 1, sizeof name - 1, f) > 0;
    std::fclose(f);
    return ok && std::string(name) == "cttr-nx";
}

// ---- Updater --------------------------------------------------------

Updater::Updater(std::string app_dir, Transport *transport)
    : app_dir_(std::move(app_dir)), transport_(transport) {
    read_state();
}

bool Updater::fail(const std::string &msg) {
    status_.stage = Stage::Failed;
    status_.message = msg;
    return false;
}

bool Updater::read_state() {
    std::ifstream in(state_path());
    if (!in) return false;
    std::string line;
    while (std::getline(in, line)) {
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "last_check_unix") {
            try { last_check_unix_ = std::stoll(v); } catch (...) {}
        } else if (k == "installed_tag") {
            installed_tag_ = v;
        }
    }
    return true;
}

bool Updater::write_state() {
    std::ofstream out(state_path(), std::ios::trunc);
    if (!out) return false;
    out << "last_check_unix=" << last_check_unix_ << "\n";
    if (!installed_tag_.empty()) out << "installed_tag=" << installed_tag_ << "\n";
    return true;
}

bool Updater::run_check(const std::string &current_version) {
    status_ = Status{};
    status_.stage = Stage::Checking;
    std::string api = std::string("https://api.github.com/repos/") + CTTR_UPDATE_REPO_OWNER +
                      "/" + CTTR_UPDATE_REPO_NAME + "/releases/latest";
    std::error_code ec;
    fs::create_directories(stage_dir(), ec);
    std::string json_path = stage_dir() + "/release.json";
    long long got = 0;
    if (!transport_->fetch_to_file(api, json_path, &got))
        return fail("couldn't check (network)"); // offline fails soft
    std::ifstream in(json_path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    release_ = parse_release_json(ss.str());
    fs::remove(json_path, ec);
    if (!release_.ok) return fail("couldn't check (bad reply)");
    last_check_unix_ = (long long)std::time(nullptr);
    write_state(); // only a completed check stamps the time (design 1)
    status_.latest_tag = release_.tag;
    Version cur = parse_version(current_version);
    Version latest = parse_version(release_.tag);
    if (latest.valid && compare_versions(latest, cur) > 0) {
        status_.stage = Stage::Available;
        status_.message = "update available: " + release_.tag;
    } else {
        status_.stage = Stage::UpToDate;
        status_.message = "up to date";
    }
    return true;
}

namespace {
bool move_file(const std::string &from, const std::string &to);
// Undo one journalled swap: a "created" file is removed; a "swapped" one is put back from its backup, but only when the
// backup exists. The journal line is written before anything moves, so a line whose backup was never made means the live
// file was never touched, and it must be left alone (removing it would delete the build that is still installed).
void undo_swap(const std::string &live, bool existed) {
    std::error_code ec;
    if (!existed) {
        fs::remove(live, ec);
        return;
    }
    if (!fs::exists(live + ".upd-bak", ec)) return;
    fs::remove(live, ec);
    move_file(live + ".upd-bak", live);
}

bool move_file(const std::string &from, const std::string &to) {
    std::error_code ec;
    fs::rename(from, to, ec);
    if (!ec) return true;
    // Same tree, so rename should work; fall back to copy+remove.
    if (fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec)) {
        fs::remove(from, ec);
        return true;
    }
    return false;
}
} // namespace

bool Updater::run_install() {
    if (status_.stage != Stage::Available || !release_.ok)
        return fail("install requested with no update available");
    const Asset *nro = release_.find(kNroAsset);
    if (!nro) return fail("release has no " + std::string(kNroAsset));
    const Asset *shaders = release_.find(kShadersAsset); // optional
    if (nro->sha256.empty() || (shaders && shaders->sha256.empty()))
        return fail("release publishes no SHA-256 digest; refusing");

    std::error_code ec;
    fs::remove_all(stage_dir(), ec);
    std::string dl = stage_dir() + "/dl";
    std::string payload = stage_dir() + "/payload";
    fs::create_directories(dl + "", ec);
    fs::create_directories(payload + "/shaders", ec);

    status_.stage = Stage::Downloading;
    status_.dl_total = nro->size + (shaders ? shaders->size : 0);
    status_.dl_done = 0;
    long long got = 0;
    if (!transport_->fetch_to_file(nro->url, dl + "/cttr-nx.nro", &got))
        return fail("download failed (nro)");
    status_.dl_done += got;
    if (shaders) {
        if (!transport_->fetch_to_file(shaders->url, dl + "/cttr-nx-shaders.zip", &got))
            return fail("download failed (shaders)");
        status_.dl_done += got;  // (without shaders this used to add the NRO's size a second time)
    }

    status_.stage = Stage::Verifying;
    if (sha256_file(dl + "/cttr-nx.nro") != nro->sha256)
        return fail("NRO hash mismatch; nothing installed");
    if (shaders && sha256_file(dl + "/cttr-nx-shaders.zip") != shaders->sha256)
        return fail("shaders hash mismatch; nothing installed");

    if (!move_file(dl + "/cttr-nx.nro", payload + "/cttr-nx.nro"))
        return fail("staging failed");
    if (shaders) {
        if (!g_extractor)
            return fail("archive extraction lands with the portlib (design section 7)");
        if (!g_extractor(dl + "/cttr-nx-shaders.zip", payload + "/shaders"))
            return fail("shaders archive did not extract");
    }
    if (!nro_identity_ok(payload + "/cttr-nx.nro"))
        return fail("payload is not a cttr-nx NRO; nothing installed");

    // ---- journal + swap: exactly the NRO and shaders/*.dksh ----
    status_.stage = Stage::Swapping;
    std::vector<std::pair<std::string, bool>> moves; // live path, existed?
    {
        std::ofstream j(journal_path(), std::ios::trunc);
        if (!j) return fail("cannot write update journal");
        j << "phase=swapping\n";
        j << "tag=" << release_.tag << "\n";
    }
    // The journal line and the in-memory record come before anything moves. Written after both moves (as before), a failure
    // or a crash between the backup and the new file's move left the live file missing and recorded nowhere, so neither
    // the rollback below nor recover_on_init() put the old build back.
    auto swap_one = [&](const std::string &staged, const std::string &live) -> bool {
        const bool existed = fs::exists(live);
        // A backup left over from an earlier run (recover_on_init has already dealt with any journal) would be mistaken for
        // this swap's backup if the move below failed, so it goes first.
        if (existed) fs::remove(live + ".upd-bak", ec);
        {
            std::ofstream j(journal_path(), std::ios::app);
            if (!j) return false;
            j << (existed ? "swapped=" : "created=") << live << "\n";
            if (!j.flush()) return false;
        }
        moves.emplace_back(live, existed);
        if (existed && !move_file(live, live + ".upd-bak")) return false;
        return move_file(staged, live);
    };
    bool ok = swap_one(payload + "/cttr-nx.nro", app_dir_ + "/cttr-nx.nro");
    if (ok && fs::exists(payload + "/shaders")) {
        fs::create_directories(app_dir_ + "/shaders", ec);
        for (const auto &e : fs::directory_iterator(payload + "/shaders")) {
            if (!e.is_regular_file()) continue;
            std::string name = e.path().filename().string();
            if (name.size() < 5 || name.substr(name.size() - 5) != ".dksh") continue;
            if (!swap_one(e.path().string(), app_dir_ + "/shaders/" + name)) { ok = false; break; }
        }
    }
    if (!ok) {
        // Roll back from the in-memory move list (journal mirrors it).
        for (auto it = moves.rbegin(); it != moves.rend(); ++it) undo_swap(it->first, it->second);
        fs::remove(journal_path(), ec);
        fs::remove_all(stage_dir(), ec);
        return fail("swap failed midway; previous build restored");
    }
    {
        std::ofstream j(journal_path(), std::ios::trunc);
        j << "phase=installed\n";
        j << "tag=" << release_.tag << "\n";
        for (const auto &m : moves) j << (m.second ? "swapped=" : "created=") << m.first << "\n";
    }
    installed_tag_ = release_.tag;
    write_state();
    fs::remove_all(stage_dir(), ec);
    status_.stage = Stage::ReadyToRestart;
    status_.message = "installed " + release_.tag + "; restart to run it";
    return true;
}

bool Updater::recover_on_init() {
    std::ifstream in(journal_path());
    if (!in) return false;
    std::string line, phase;
    std::vector<std::pair<std::string, bool>> moves;
    while (std::getline(in, line)) {
        if (line.rfind("phase=", 0) == 0) phase = line.substr(6);
        else if (line.rfind("swapped=", 0) == 0) moves.emplace_back(line.substr(8), true);
        else if (line.rfind("created=", 0) == 0) moves.emplace_back(line.substr(8), false);
    }
    in.close();
    std::error_code ec;
    if (phase == "swapping") {
        // Crashed mid-swap: restore every backup, drop created files.
        for (auto it = moves.rbegin(); it != moves.rend(); ++it) undo_swap(it->first, it->second);
        fs::remove(journal_path(), ec);
        return true;
    }
    if (phase == "installed") {
        // The new build reached init: boot confirmed. Clean up.
        for (const auto &m : moves)
            if (m.second) fs::remove(m.first + ".upd-bak", ec);
        fs::remove(journal_path(), ec);
        return true;
    }
    return false;
}

} // namespace cttr::update
