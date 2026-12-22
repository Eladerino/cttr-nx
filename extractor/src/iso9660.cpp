// ISO9660 reader — see iso9660.hpp. The walk mirrors scripts/disc.py in
// the engine tree so the on-device tool and the PC converter agree on
// what an image contains, including the damaged-image defences.
#include "iso9660.hpp"

#include <cctype>
#include <cstring>

namespace {

constexpr std::uint32_t kSector = 2048;
constexpr std::uint32_t kMaxDirectory = 16u << 20;

std::uint32_t le32(const std::uint8_t *p) {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) |
           (std::uint32_t(p[3]) << 24);
}

// disc.py's safe_name: a raw name from an image must never become a path
// outside the destination folder.
bool safe_name(const std::string &name) {
    if (name.empty() || name == "." || name == "..") return false;
    for (char c : name)
        if (c == '/' || c == '\\' || c == ':' || std::uint8_t(c) < 32) return false;
    return true;
}

std::string upper(std::string s) {
    for (char &c : s) c = char(std::toupper(std::uint8_t(c)));
    return s;
}

}  // namespace

Iso9660::~Iso9660() {
    if (file_) std::fclose(file_);
}

bool Iso9660::read_sector(std::uint64_t sector, std::uint8_t *dst) {
    if (std::fseek(file_, long(sector * kSector), SEEK_SET) != 0) return false;
    return std::fread(dst, 1, kSector, file_) == kSector;
}

bool Iso9660::parse_pvd(std::uint64_t sector, Layer &layer, bool first) {
    std::uint8_t pvd[kSector];
    if (!read_sector(sector, pvd)) return false;
    if (pvd[0] != 1 || std::memcmp(pvd + 1, "CD001", 5) != 0) {
        if (first) fail("not an ISO 9660 image: no primary volume descriptor at sector 16");
        return false;
    }
    layer.base_sector = first ? 0 : sector - 16;
    layer.sectors = le32(pvd + 80);
    layer.root_lba = le32(pvd + 158);
    layer.root_size = le32(pvd + 166);
    if (first) {
        const char *id = reinterpret_cast<const char *>(pvd + 40);
        std::size_t n = 32;
        while (n && id[n - 1] == ' ') --n;
        volume_.assign(id, n);
    }
    return true;
}

bool Iso9660::open(const char *path) {
    file_ = std::fopen(path, "rb");
    if (!file_) return fail(std::string("cannot open ") + path);
    std::fseek(file_, 0, SEEK_END);
    const long end = std::ftell(file_);
    if (end < 0) return fail("cannot size the image");
    size_ = std::uint64_t(end);
    if (size_ < 17 * kSector) return fail("image too small to be an ISO 9660 image");
    Layer layer0;
    if (!parse_pvd(16, layer0, true)) return false;
    layers_.push_back(layer0);
    // A second layer (DVD9): disc.py scans the sectors after layer 0's
    // end for another volume descriptor.
    const std::uint64_t first = layer0.sectors;
    const std::uint64_t limit = first + 64 < size_ / kSector ? first + 64 : size_ / kSector;
    for (std::uint64_t sector = first; sector < limit; ++sector) {
        std::uint8_t head[6];
        if (std::fseek(file_, long(sector * kSector), SEEK_SET) != 0) break;
        if (std::fread(head, 1, 6, file_) != 6) break;
        if (head[0] == 1 && std::memcmp(head + 1, "CD001", 5) == 0) {
            Layer layer1;
            if (parse_pvd(sector, layer1, false)) layers_.push_back(layer1);
            break;
        }
    }
    return true;
}

void Iso9660::walk_dir(const Layer &layer, std::uint32_t lba, std::uint32_t size,
                       const std::string &prefix, int depth, std::vector<std::uint64_t> &seen) {
    if (depth > 16) return;
    const std::uint64_t here = layer.base_sector + lba;
    for (std::uint64_t s : seen)
        if (s == here) return;
    seen.push_back(here);
    if (size > kMaxDirectory) return;
    std::vector<std::uint8_t> data(size);
    if (std::fseek(file_, long(here * kSector), SEEK_SET) != 0) return;
    if (size && std::fread(data.data(), 1, size, file_) != size) {
        fail("the disc image ends early (truncated rip or copy?)");
        return;
    }
    std::uint32_t offset = 0;
    while (offset < size) {
        const std::uint8_t length = data[offset];
        if (length == 0) {
            offset = (offset / kSector + 1) * kSector;
            continue;
        }
        if (length < 34 || offset + length > data.size() || 33 + data[offset + 32] > length) return;
        const std::uint8_t *record = data.data() + offset;
        offset += length;
        const std::uint32_t extent = le32(record + 2);
        const std::uint32_t extent_size = le32(record + 10);
        const std::uint8_t name_len = record[32];
        if (name_len == 1 && (record[33] == 0 || record[33] == 1)) continue;  // "." / ".."
        std::string name(reinterpret_cast<const char *>(record + 33), name_len);
        const std::size_t semi = name.find(';');
        if (semi != std::string::npos) name.erase(semi);
        if (!safe_name(name)) continue;
        const std::string path = prefix + name;
        if (record[25] & 2) {
            walk_dir(layer, extent, extent_size, path + "/", depth + 1, seen);
        } else {
            entries_.push_back({path, (layer.base_sector + extent) * kSector, extent_size});
        }
    }
}

bool Iso9660::walk() {
    if (walked_) return error_.empty();
    walked_ = true;
    for (const Layer &layer : layers_) {
        std::uint32_t size = layer.root_size;
        if (size < 34) {
            // disc.py's repair: read the root record's own size fields.
            std::uint8_t sec[kSector];
            if (read_sector(layer.base_sector + layer.root_lba, sec) && sec[0] >= 34 &&
                le32(sec + 2) == layer.root_lba)
                size = le32(sec + 10);
        }
        std::vector<std::uint64_t> seen;
        walk_dir(layer, layer.root_lba, size, "", 0, seen);
        if (!error_.empty()) return false;
    }
    return true;
}

bool Iso9660::find(const char *path, IsoEntry &out) {
    if (!walk()) return false;
    const std::string wanted = upper(path);
    for (const IsoEntry &entry : entries_) {
        std::string have = entry.path;
        // disc.py compares with backslashes folded to slashes.
        for (char &c : have)
            if (c == '\\') c = '/';
        if (upper(have) == wanted) {
            out = entry;
            return true;
        }
    }
    return fail(std::string("file not found in the image: ") + path);
}

bool Iso9660::read_all(const IsoEntry &entry, std::vector<std::uint8_t> &out) {
    if (entry.size > (256u << 20)) return fail("file too large to read whole: " + entry.path);
    out.assign(entry.size, 0);
    if (std::fseek(file_, long(entry.offset), SEEK_SET) != 0) return fail("seek failed in the image");
    if (entry.size && std::fread(out.data(), 1, entry.size, file_) != entry.size)
        return fail("the disc image ends early (truncated rip or copy?) in " + entry.path);
    return true;
}

bool Iso9660::copy_to(const IsoEntry &entry, std::FILE *out,
                      const std::function<void(std::uint64_t, std::uint64_t)> &progress) {
    if (std::fseek(file_, long(entry.offset), SEEK_SET) != 0) return fail("seek failed in the image");
    std::vector<std::uint8_t> chunk(std::size_t(1) << 22);  // 4 MiB: on the heap, not the thread's stack
    std::uint64_t left = entry.size, done = 0;
    while (left) {
        const std::size_t want = left < chunk.size() ? std::size_t(left) : chunk.size();
        const std::size_t got = std::fread(chunk.data(), 1, want, file_);
        if (!got) return fail("the disc image ends early (truncated rip or copy?) in " + entry.path);
        if (std::fwrite(chunk.data(), 1, got, out) != got) return fail("write failed (card full?)");
        left -= got;
        done += got;
        if (progress) progress(done, entry.size);
    }
    return true;
}

bool Iso9660::copy_image_to(std::FILE *out,
                            const std::function<void(std::uint64_t, std::uint64_t)> &progress) {
    if (std::fseek(file_, 0, SEEK_SET) != 0) return fail("seek failed in the image");
    std::vector<std::uint8_t> chunk(std::size_t(1) << 22);  // 4 MiB: on the heap, not the thread's stack
    std::uint64_t left = size_, done = 0;
    while (left) {
        const std::size_t want = left < chunk.size() ? std::size_t(left) : chunk.size();
        const std::size_t got = std::fread(chunk.data(), 1, want, file_);
        if (!got) return fail("the disc image ends early (truncated rip or copy?)");
        if (std::fwrite(chunk.data(), 1, got, out) != got) return fail("write failed (card full?)");
        left -= got;
        done += got;
        if (progress) progress(done, size_);
    }
    return true;
}

std::string boot_program(const std::string &system_cnf) {
    // boot2.awk's reading: find the BOOT2 line, take what follows the
    // ':', drop leading slashes and the ";1" version suffix.
    std::size_t at = system_cnf.find("BOOT2");
    if (at == std::string::npos) return "";
    at = system_cnf.find('=', at);
    if (at == std::string::npos) return "";
    std::string rest = system_cnf.substr(at + 1);
    const std::size_t eol = rest.find_first_of("\r\n");
    if (eol != std::string::npos) rest.erase(eol);
    const std::size_t colon = rest.find(':');
    if (colon != std::string::npos) rest = rest.substr(colon + 1);
    std::size_t begin = 0;
    while (begin < rest.size() && (rest[begin] == '\\' || rest[begin] == '/' || rest[begin] == ' ' ||
                                   rest[begin] == '\t'))
        ++begin;
    rest = rest.substr(begin);
    const std::size_t semi = rest.find(';');
    if (semi != std::string::npos) rest.erase(semi);
    while (!rest.empty() && (rest.back() == ' ' || rest.back() == '\t')) rest.pop_back();
    return rest;
}
