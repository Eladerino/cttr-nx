#pragma once

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <algorithm>
#include <filesystem>
#include <map>
#include <string>
#include <vector>
#include <system_error>
#include <thread>

#ifdef _WIN32
#include <io.h>
#elif !defined(__EMSCRIPTEN__)
#include <unistd.h>
#endif

// Paths and environment values are UTF-8 inside the runner. Windows reads a char* path in the ANSI code page, so a name with
// characters outside it (a Chinese folder name, say) breaks there; every file the runner opens for the user goes through these.
namespace ps2::os {

inline std::filesystem::path path(const std::string &text) {
    try {
        return std::filesystem::path(std::u8string(text.begin(), text.end()));
    } catch (const std::exception &) {
        return std::filesystem::path(text);  // not valid UTF-8: take it as the system's own encoding
    }
}

inline std::string utf8(const std::filesystem::path &p) {
    const std::u8string text = p.u8string();
    return std::string(text.begin(), text.end());
}

inline std::FILE *open(const std::string &text, const char *mode) {
#ifdef _WIN32
    return _wfopen(path(text).c_str(), std::wstring(mode, mode + std::strlen(mode)).c_str());
#else
    return std::fopen(text.c_str(), mode);
#endif
}

#if defined(PS2_CONFIG_FILE)
namespace detail {
// Horizon has no process environment, so the settings the launcher passes as PS2_* variables on other platforms
// live in a KEY=VALUE file instead (one setting per line, '#' comments; the path is PS2_CONFIG_PATH, settable at
// build time). The file is read once, on first use; set_env() below writes through to the same table, so env()
// reads back exactly what was set, as it does on the other platforms.
#ifndef PS2_CONFIG_PATH
#define PS2_CONFIG_PATH "sdmc:/switch/cttr-ps2/config.txt"
#endif
// The file the table is read from and flushed to. On Android the file lives in the app's own files folder,
// whose path only the entry knows (it belongs to the package, and the package id is not final), so the entry
// names it in the PS2_CONFIG_PATH environment variable before the host runs and that name wins; everywhere
// else, and on Android when the entry has not named one, the build-time path above is the file.
#if defined(__ANDROID__) && !defined(PS2_CONFIG_PATH_AT_RUN)
#define PS2_CONFIG_PATH_AT_RUN 1  // (tests/config_table.cpp sets it by hand, to check the rule below on the build machine)
#endif
inline const char *config_file_path() {
#if defined(PS2_CONFIG_PATH_AT_RUN)
    const char *named = std::getenv("PS2_CONFIG_PATH");
    if (named && *named) return named;
#endif
    return PS2_CONFIG_PATH;
}
inline std::map<std::string, std::string> read_config_file() {
    std::map<std::string, std::string> parsed;
    if (std::FILE *f = std::fopen(config_file_path(), "r")) {
        char line[512];
        while (std::fgets(line, sizeof line, f)) {
            std::string s(line);
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
            if (s.empty() || s.front() == '#') continue;
            const std::size_t eq = s.find('=');
            if (eq == std::string::npos) continue;
            parsed[s.substr(0, eq)] = s.substr(eq + 1);
        }
        std::fclose(f);
    }
    return parsed;
}
inline std::map<std::string, std::string> &config_table() {
#if defined(PS2_CONFIG_PATH_AT_RUN)
    // The file is read once, but not before the entry has named it. Some switches are namespace-scope constants (tiles.cpp's
    // PS2_TILE_LOG), so env() already runs while the library loads, long before SDL_main: reading then found no file and kept an
    // empty table for the whole run, and every config.txt line that only env() reads did nothing on the phone.
    const char *named = std::getenv("PS2_CONFIG_PATH");
    if (!named || !*named) {
        static std::map<std::string, std::string> early;
        return early;
    }
#endif
    static std::map<std::string, std::string> table = read_config_file();
    return table;
}
}  // namespace detail

#if !defined(_WIN32) && !defined(__SWITCH__)
// Puts every PS2_ line of the config file into the process environment, for the many readers that ask std::getenv and not env()
// above. Without it a line only half of the program sees looks set in the menu and does nothing: the Resolution row wrote
// PS2_SCALE=4 on the phone and gpu.cpp went on painting at 1. An empty value stays out, because several switches only ask whether
// the name is there. Called once by the entry, after it has named the file and before anything starts. Returns "NAME=value" of the
// lines that went in.
inline std::vector<std::string> config_to_environment(const std::vector<std::string> &leave_out = {}) {
    std::vector<std::string> put;
    for (const auto &[key, value] : detail::config_table()) {
        if (key.rfind("PS2_", 0) != 0 || key == "PS2_CONFIG_PATH" || value.empty()) continue;
        if (std::find(leave_out.begin(), leave_out.end(), key) != leave_out.end()) continue;
        if (setenv(key.c_str(), value.c_str(), 1) == 0) put.push_back(key + "=" + value);
    }
    return put;
}
#endif
#endif

inline std::string env(const char *name) {
#if defined(PS2_CONFIG_FILE)
    const std::map<std::string, std::string> &table = detail::config_table();
    const auto found = table.find(name);
    if (found != table.end()) return found->second;
#endif
#ifdef _WIN32
    const wchar_t *value = _wgetenv(std::wstring(name, name + std::strlen(name)).c_str());
    return value ? utf8(value) : std::string();
#else
    const char *value = std::getenv(name);
    return value ? value : std::string();
#endif
}

// Sets an environment value for this process and the code it runs later; the value is UTF-8. env() reads back exactly what
// was set, also for names with characters outside the ANSI code page. Returns false when the system refused.
inline bool set_env(const char *name, const std::string &value) {
#if defined(PS2_CONFIG_FILE)
    detail::config_table()[name] = value;
    return true;
#endif
#ifdef _WIN32
    return _wputenv_s(std::wstring(name, name + std::strlen(name)).c_str(), path(value).c_str()) == 0;
#else
    return setenv(name, value.c_str(), 1) == 0;
#endif
}

// Moves the file `from` over `to` (UTF-8 paths) in one step, and returns only once the new name is on the disk: on Windows
// MoveFileExW with MOVEFILE_REPLACE_EXISTING and MOVEFILE_WRITE_THROUGH, elsewhere rename() and then a sync of the folder. Without
// that last part a power cut a moment after the move can bring back the old file, or on some file systems a file of zeros.
// Returns false (and why, if asked) when the move did not happen. Defined in runtime/src/os.cpp.
bool move_replacing(const std::string &from, const std::string &to, std::string *why = nullptr);

// Holds a lock file for as long as this object lives (in practice: the whole run), so that two runs of the program never use the
// same memory card at the same time; each would write its own card over the other's saves. On Windows the file is opened with no
// sharing and is deleted when it is closed, which the system also does when the program crashes or is killed; elsewhere it is an
// flock(), which ends with the process too, and the empty file stays.
class FileLock {
public:
    FileLock() = default;
    FileLock(const FileLock &) = delete;
    FileLock &operator=(const FileLock &) = delete;
    ~FileLock() { release(); }
    // false when another run holds it (or the file cannot be made: then `why` says so and `busy` is false)
    bool take(const std::string &file, bool &busy, std::string &why);
    void release();
    bool held() const { return handle_ != -1; }

private:
    std::intptr_t handle_ = -1;
};

// Replaces the file `target` (a UTF-8 path) with `size` bytes from `data` so that the file is always whole, the old one or the
// new one: the bytes go to "<target>.tmp" in the same folder, are forced to the disk, and the finished file then takes the old
// one's place in one step (move_replacing above). A crash, a kill, a power cut or a full disk in the middle leaves the old file
// as it was, plus a stray .tmp file that the next write overwrites.
// Returns false (and why, if asked) when the file was not replaced; the old file is then untouched.
// PS2_TEST_CUT_BEFORE_RENAME=1 ends the program right before the rename, as a crash there would (tests/save_files.cpp).
inline bool replace_file(const std::string &target, const void *data, std::size_t size, std::string *why = nullptr) {
    const std::string temp = target + ".tmp";
    std::FILE *f = open(temp, "wb");
    if (!f) {
        if (why) *why = "cannot create " + temp;
        return false;
    }
    bool ok = size == 0 || std::fwrite(data, 1, size, f) == size;
    ok = std::fflush(f) == 0 && ok;
#ifdef _WIN32
    ok = _commit(_fileno(f)) == 0 && ok;
#elif !defined(__EMSCRIPTEN__)
    ok = fsync(fileno(f)) == 0 && ok;
#endif
    ok = std::fclose(f) == 0 && ok;
    std::error_code error;
    if (!ok) {
        if (why) *why = "cannot write " + temp + " (is the disk full?)";
        std::filesystem::remove(path(temp), error);
        return false;
    }
    static const bool cut = !env("PS2_TEST_CUT_BEFORE_RENAME").empty();
    if (cut) std::_Exit(3);
    // On Windows a virus scanner often opens a file that was just written for a moment, and the rename then fails with "the file
    // is used by another process" (seen with a 45 MB save state); it is tried again for up to a second.
    std::string failed;
    for (int attempt = 0; attempt < 20; ++attempt) {
        if (attempt) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (move_replacing(temp, target, &failed)) return true;
    }
    if (why) *why = "cannot replace " + target + ": " + failed;
    std::filesystem::remove(path(temp), error);
    return false;
}

#if defined(PS2_CONFIG_FILE)
// Writes the named keys of the config table back to the config file (PS2_CONFIG_PATH), with the values the table
// holds now; the quick menu calls it on close with the keys it changed (MENU-INPUT-SETTINGS.md §2.4). The write
// is line-surgical, like keymap's rewrite of keys.ini: a line that already names one of the keys is rewritten in
// place with the table's value, keys with no line yet are appended at the end, and every other line — unknown
// keys, comments, blank and even malformed lines — is carried over byte for byte, so a hand-maintained file
// keeps its shape and a file from another build stays safe. The new text replaces the file through
// replace_file() (a .tmp file renamed over it), so a power cut mid-flush leaves the old file or the new one,
// never a torn one. Returns the keys that were written; an empty result (and the file untouched) when there was
// nothing to write or the write failed. Boot never calls this: a run that does not touch the menu leaves the
// file byte-stable.
inline std::vector<std::string> config_flush(const std::vector<std::string> &keys) {
    if (keys.empty()) return {};
    const std::map<std::string, std::string> &table = detail::config_table();
    std::vector<std::string> wanted;
    for (const std::string &key : keys)
        if (table.count(key) && std::find(wanted.begin(), wanted.end(), key) == wanted.end()) wanted.push_back(key);
    if (wanted.empty()) return {};
    std::string text;
    if (std::FILE *f = std::fopen(detail::config_file_path(), "r")) {
        char chunk[4096];
        std::size_t n = 0;
        while ((n = std::fread(chunk, 1, sizeof chunk, f)) > 0) text.append(chunk, n);
        std::fclose(f);
    }
    std::vector<char> done(wanted.size(), 0);
    std::string out;
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t eol = text.find('\n', at);
        const std::size_t len = eol == std::string::npos ? text.size() - at : eol - at + 1;
        const std::string line = text.substr(at, len);
        std::string bare = line;
        while (!bare.empty() && (bare.back() == '\n' || bare.back() == '\r')) bare.pop_back();
        const std::size_t eq = bare.find('=');
        int hit = -1;
        if (eq != std::string::npos && !bare.empty() && bare.front() != '#')
            for (std::size_t i = 0; i < wanted.size(); ++i)
                if (!done[i] && bare.compare(0, eq, wanted[i]) == 0) {
                    hit = static_cast<int>(i);
                    break;
                }
        if (hit >= 0) {
            out += wanted[hit] + "=" + table.at(wanted[hit]) + "\n";
            done[hit] = 1;
        } else {
            out += line;
        }
        at += len;
    }
    if (!out.empty() && out.back() != '\n') out += '\n';
    for (std::size_t i = 0; i < wanted.size(); ++i)
        if (!done[i]) out += wanted[i] + "=" + table.at(wanted[i]) + "\n";
    std::string why;
    if (!replace_file(detail::config_file_path(), out.data(), out.size(), &why)) return {};
    return wanted;
}
#endif

}
