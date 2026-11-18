// ISO9660 reader for PS2 CD/DVD images — the on-device counterpart of
// the engine converter's scripts/disc.py. Same reading rules: primary
// volume descriptor at sector 16, a second layer is looked for on DVD9
// images, directory walks are depth-capped and loop-guarded, damaged
// records are skipped with a warning instead of trusted, and names are
// checked before they are ever used as paths.
//
// Only what the setup tool needs: find a file by path, read it whole
// (SYSTEM.CNF, the boot ELF), or stream it to a file (disc.iso copy).
#pragma once

#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

struct IsoEntry {
    std::string path;      // as stored, e.g. "SLUS_211.91" or "DATA/FOO.BIN"
    std::uint64_t offset;  // byte offset of the file's data in the image
    std::uint32_t size;
};

class Iso9660 {
public:
    ~Iso9660();
    // Opens the image and parses the volume descriptors. On failure
    // returns false and sets error() (not an ISO, truncated, ...).
    bool open(const char *path);
    const std::string &error() const { return error_; }
    std::uint64_t image_size() const { return size_; }
    const std::string &volume_id() const { return volume_; }

    // Case-insensitive lookup by path ("SYSTEM.CNF", "SLUS_211.91").
    bool find(const char *path, IsoEntry &out);

    // Reads a whole entry into memory (refuses absurd sizes).
    bool read_all(const IsoEntry &entry, std::vector<std::uint8_t> &out);

    // Streams an entry to an already-open FILE*, in chunks, invoking
    // progress(done, total) about every chunk (may be empty).
    bool copy_to(const IsoEntry &entry, std::FILE *out,
                 const std::function<void(std::uint64_t, std::uint64_t)> &progress);

    // Streams a byte range of the image itself (used to copy the whole
    // ISO file through the same progress path when needed).
    bool copy_image_to(std::FILE *out,
                       const std::function<void(std::uint64_t, std::uint64_t)> &progress);

private:
    struct Layer {
        std::uint64_t base_sector;
        std::uint32_t sectors;
        std::uint32_t root_lba;
        std::uint32_t root_size;
    };
    std::FILE *file_ = nullptr;
    std::uint64_t size_ = 0;
    std::string error_;
    std::string volume_;
    std::vector<Layer> layers_;
    std::vector<IsoEntry> entries_;
    bool walked_ = false;

    bool read_sector(std::uint64_t sector, std::uint8_t *dst);
    bool parse_pvd(std::uint64_t sector, Layer &layer, bool first);
    bool walk();
    void walk_dir(const Layer &layer, std::uint32_t lba, std::uint32_t size,
                  const std::string &prefix, int depth, std::vector<std::uint64_t> &seen);
    bool fail(const std::string &message) {
        error_ = message;
        return false;
    }
};

// Parses the BOOT2 line out of SYSTEM.CNF text the way the converter's
// boot2.awk does: "BOOT2 = cdrom0:\SLUS_211.91;1" -> "SLUS_211.91".
// Returns "" when no boot program is named.
std::string boot_program(const std::string &system_cnf);
