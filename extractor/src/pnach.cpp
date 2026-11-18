// pnach parse + apply — see pnach.hpp. Translated from scripts/pnach.py
// in the engine tree (Miguel0827/ps2-native-recomp @ 5d1ebbc); function
// names follow the Python so the two can be diffed line by line.
#include "pnach.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

namespace {

std::uint32_t le32(const std::uint8_t *p) {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) |
           (std::uint32_t(p[3]) << 24);
}
std::uint16_t le16(const std::uint8_t *p) { return std::uint16_t(p[0]) | (std::uint16_t(p[1]) << 8); }
void put_le32(std::uint8_t *p, std::uint32_t v) {
    p[0] = std::uint8_t(v);
    p[1] = std::uint8_t(v >> 8);
    p[2] = std::uint8_t(v >> 16);
    p[3] = std::uint8_t(v >> 24);
}
void put_le16(std::uint8_t *p, std::uint16_t v) {
    p[0] = std::uint8_t(v);
    p[1] = std::uint8_t(v >> 8);
}

std::string trim(const std::string &s) {
    std::size_t a = 0, b = s.size();
    while (a < b && std::isspace(std::uint8_t(s[a]))) ++a;
    while (b > a && std::isspace(std::uint8_t(s[b - 1]))) --b;
    return s.substr(a, b - a);
}
std::string lower(std::string s) {
    for (char &c : s) c = char(std::tolower(std::uint8_t(c)));
    return s;
}
bool starts_with(const std::string &s, const char *prefix) {
    const std::size_t n = std::strlen(prefix);
    return s.size() >= n && s.compare(0, n, prefix) == 0;
}

// pnach.py's physical(): kseg0/kseg1 and the uncached mirrors land in RAM.
std::uint32_t physical(std::uint32_t address) {
    if (address >= 0x80000000 && address < 0xC0000000) return address & 0x1FFFFFFF;
    if ((address >> 28) == 2 || (address >> 28) == 3) return address & 0x0FFFFFFF;
    return address;
}

int kind_size(const std::string &kind) {
    if (kind == "byte") return 1;
    if (kind == "short" || kind == "beshort") return 2;
    if (kind == "word" || kind == "beword") return 4;
    if (kind == "double" || kind == "bedouble") return 8;
    return 0;
}

bool parse_hex(const std::string &s, std::uint64_t &out) {
    if (s.empty()) return false;
    std::uint64_t v = 0;
    for (char c : s) {
        v <<= 4;
        if (c >= '0' && c <= '9') v |= std::uint64_t(c - '0');
        else if (c >= 'a' && c <= 'f') v |= std::uint64_t(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= std::uint64_t(c - 'A' + 10);
        else return false;
    }
    out = v;
    return true;
}

}  // namespace

std::uint32_t elf_crc(const std::uint8_t *data, std::size_t size) {
    std::uint32_t value = 0;
    const std::size_t words = size / 4;
    for (std::size_t i = 0; i < words; ++i) value ^= le32(data + 4 * i);
    return value;
}

bool pnach_parse(const std::string &text, const std::vector<std::string> &wanted, PnachFile &out,
                 std::string &error) {
    out = PnachFile{};
    std::string section;       // "" = no section yet (lines always apply)
    bool have_section = false;
    int skip = 0;              // lines still consumed by an extended code
    bool pointer = false;      // previous line was a code-6 pointer write
    auto wanted_section = [&](const std::string &name) {
        for (const std::string &w : wanted)
            if (w == name) return true;
        return false;
    };
    auto note_section = [&](const std::string &name) {
        for (auto &s : out.sections)
            if (s.first == name) return;
        out.sections.push_back({name, wanted_section(name)});
    };

    std::size_t pos = 0;
    int number = 0;
    while (pos <= text.size()) {
        const std::size_t eol = text.find('\n', pos);
        std::string raw = text.substr(pos, eol == std::string::npos ? std::string::npos : eol - pos);
        pos = eol == std::string::npos ? text.size() + 1 : eol + 1;
        ++number;
        if (!raw.empty() && raw.back() == '\r') raw.pop_back();
        std::string line = trim(raw.substr(0, raw.find("//")));
        if (line.size() >= 2 && line.front() == '[' && line.back() == ']') {
            section = trim(line.substr(1, line.size() - 2));
            have_section = true;
            note_section(section);
            skip = 0;
            pointer = false;
            continue;
        }
        if (have_section && !wanted_section(section)) continue;
        if (!starts_with(lower(line), "patch=")) continue;
        // fields: place, cpu, address, kind, value
        std::vector<std::string> fields;
        std::size_t at = 6;
        while (true) {
            const std::size_t comma = line.find(',', at);
            fields.push_back(trim(line.substr(at, comma == std::string::npos ? comma : comma - at)));
            if (comma == std::string::npos) break;
            at = comma + 1;
        }
        if (fields.size() != 5) {
            out.skipped.push_back("line " + std::to_string(number) + " malformed");
            continue;
        }
        const std::string kind = lower(fields[3]);
        if (fields[1] != "EE" && fields[1] != "ee") {
            out.skipped.push_back("line " + std::to_string(number) + " " + fields[1] + " patch");
            continue;
        }
        std::uint64_t place_v = 0, address_v = 0, value_v = 0;
        std::vector<std::uint8_t> bytes;
        const bool is_bytes = kind == "bytes";
        if (!parse_hex(fields[0], place_v) || !parse_hex(fields[2], address_v) ||
            (!is_bytes && !parse_hex(fields[4], value_v))) {
            out.skipped.push_back("line " + std::to_string(number) + " malformed");
            continue;
        }
        if (is_bytes) {
            const std::string &hex = fields[4];
            if (hex.size() % 2) {
                out.skipped.push_back("line " + std::to_string(number) + " malformed");
                continue;
            }
            for (std::size_t i = 0; i < hex.size(); i += 2) {
                std::uint64_t byte = 0;
                if (!parse_hex(hex.substr(i, 2), byte)) {
                    bytes.clear();
                    break;
                }
                bytes.push_back(std::uint8_t(byte));
            }
            if (bytes.empty() && !hex.empty()) {
                out.skipped.push_back("line " + std::to_string(number) + " malformed");
                continue;
            }
        }
        const int place = int(place_v);
        std::uint32_t address = std::uint32_t(address_v);
        // The lines an extended code consumes are not patches of their own.
        if (pointer) {
            pointer = false;
            skip = int(((address & 0xFFFF) ? (address & 0xFFFF) : 1) / 2);
            continue;
        }
        if (skip) {
            --skip;
            continue;
        }
        int size = 0;
        if (kind == "extended") {
            const std::uint32_t code = address >> 28;
            if (code == 0 || code == 1 || code == 2) {
                size = code == 0 ? 1 : code == 1 ? 2 : 4;
                address &= 0x0FFFFFFF;
            } else if (code == 0xE && ((address >> 24) & 0xF) == 0 &&
                       (value_v >> 28) <= 1) {
                error = "line " + std::to_string(number) +
                        ": conditional (E-code) patches are not supported by the setup tool";
                return false;
            } else if (code == 0xD || code == 0xE) {
                out.skipped.push_back("line " + std::to_string(number) + " conditional code, applies without the condition");
                continue;
            } else {
                out.skipped.push_back("line " + std::to_string(number) + " extended code type " +
                                      std::to_string(code));
                pointer = code == 6;
                skip = (code == 4 || code == 5 ||
                        (code == 3 && (address >> 16) == 0x3040) ||
                        (code == 3 && (address >> 16) == 0x3050))
                           ? 1
                           : 0;
                continue;
            }
        } else if (is_bytes) {
            size = 1;
        } else {
            size = kind_size(kind);
            if (!size) {
                out.skipped.push_back("line " + std::to_string(number) + " " + kind + " patch");
                continue;
            }
        }
        std::uint64_t value = value_v & (size == 8 ? ~0ull : ((1ull << (8 * size)) - 1));
        if (kind == "beshort" || kind == "beword" || kind == "bedouble") {
            std::uint64_t swapped = 0;
            for (int i = 0; i < size; ++i) swapped = (swapped << 8) | ((value >> (8 * i)) & 0xFF);
            value = swapped;
        }
        std::vector<PnachPatch> pieces;
        if (is_bytes) {
            for (std::size_t k = 0; k < bytes.size(); ++k)
                pieces.push_back({place, physical(std::uint32_t(address + k)), 1, bytes[k]});
        } else {
            pieces.push_back({place, physical(address), size, value});
        }
        for (const PnachPatch &piece : pieces) {
            if (std::uint64_t(piece.address) + piece.size > 0x2000000) {
                out.skipped.push_back("line " + std::to_string(number) + " address outside the 32 MB of RAM");
                break;
            }
            out.patches.push_back(piece);
        }
    }
    return true;
}

namespace {

struct Segment {
    std::uint32_t vaddr;   // physical (vaddr & 0x1FFFFFFF, as segments() yields)
    std::uint32_t offset;
    std::uint32_t filesz;
    std::uint32_t memsz;
    std::uint32_t flags;   // phdr flags (grow() needs the executable bit)
    std::size_t phdr_at;   // file offset of this program header
};

bool load_segments(const std::vector<std::uint8_t> &elf, std::vector<Segment> &out, std::string &error) {
    if (elf.size() < 52 || std::memcmp(elf.data(), "\x7f""ELF", 4) != 0 || elf[4] != 1) {
        error = "not a 32-bit ELF";
        return false;
    }
    const std::uint32_t phoff = le32(elf.data() + 28);
    const std::uint16_t phentsize = le16(elf.data() + 42);
    const std::uint16_t phnum = le16(elf.data() + 44);
    if (phentsize < 32 || std::uint64_t(phoff) + std::uint64_t(phentsize) * phnum > elf.size()) {
        error = "ELF program headers run past the file";
        return false;
    }
    for (int i = 0; i < phnum; ++i) {
        const std::uint8_t *ph = elf.data() + phoff + std::size_t(i) * phentsize;
        if (le32(ph) != 1) continue;  // PT_LOAD only
        out.push_back({le32(ph + 8) & 0x1FFFFFFF, le32(ph + 4), le32(ph + 16), le32(ph + 20),
                       le32(ph + 24), phoff + std::size_t(i) * phentsize});
    }
    return true;
}

// pnach.py's grow(): a patch in an executable segment's zero-filled end
// moves the segment to the end of the file, contents reaching the patch.
bool grow(std::vector<std::uint8_t> &elf, const std::vector<PnachPatch> &patches,
          const std::vector<Segment> &segments, bool &grew, std::string &error) {
    grew = false;
    for (const Segment &seg : segments) {
        if (!(seg.flags & 1)) continue;
        std::uint32_t end = 0;
        for (const PnachPatch &p : patches) {
            if (std::uint64_t(seg.vaddr) + seg.filesz <= p.address &&
                std::uint64_t(p.address) + p.size <= std::uint64_t(seg.vaddr) + seg.memsz)
                end = std::max(end, p.address + std::uint32_t(p.size));
        }
        if (!end) continue;
        const std::size_t data_size = std::size_t(end - seg.vaddr);
        std::vector<std::uint8_t> data(data_size, 0);
        std::memcpy(data.data(), elf.data() + seg.offset, seg.filesz);
        while (elf.size() % 16) elf.push_back(0);
        put_le32(elf.data() + seg.phdr_at + 4, std::uint32_t(elf.size()));
        put_le32(elf.data() + seg.phdr_at + 16, std::uint32_t(data_size));
        elf.insert(elf.end(), data.begin(), data.end());
        grew = true;
    }
    (void)error;
    return true;
}

}  // namespace

bool pnach_apply(std::vector<std::uint8_t> &elf, const std::vector<PnachPatch> &patches,
                 PnachApply &out, std::string &error) {
    out = PnachApply{};
    std::vector<Segment> before;
    if (!load_segments(elf, before, error)) return false;
    bool grew = false;
    if (!grow(elf, patches, before, grew, error)) return false;
    out.grew = grew;
    std::vector<Segment> loads;
    if (!load_segments(elf, loads, error)) return false;

    // pnach.py's loop exactly: the first segment (in phdr order) whose
    // memsz holds the patch's start decides — written if the whole patch
    // fits its file range, otherwise counted runtime-only (bss).
    for (const PnachPatch &p : patches) {
        for (const Segment &seg : loads) {
            if (seg.vaddr <= p.address &&
                std::uint64_t(p.address) + p.size <= std::uint64_t(seg.vaddr) + seg.filesz) {
                const std::size_t at = seg.offset + (p.address - seg.vaddr);
                for (int i = 0; i < p.size; ++i)
                    elf[at + i] = std::uint8_t(p.value >> (8 * i));
                ++out.in_elf;
                break;
            }
            if (seg.vaddr <= p.address && p.address < std::uint64_t(seg.vaddr) + seg.memsz) {
                ++out.zeroed;
                break;
            }
        }
    }

    // caves(): bytes of patches outside every segment become new blocks.
    std::vector<std::pair<std::uint32_t, std::uint8_t>> image;  // sorted below
    for (const PnachPatch &p : patches) {
        bool overlaps = false;
        for (const Segment &seg : loads) {
            const std::uint64_t base = seg.vaddr, top = base + seg.memsz;
            if ((base <= p.address && p.address < top) ||
                (base < std::uint64_t(p.address) + p.size && std::uint64_t(p.address) + p.size <= top))
                overlaps = true;
        }
        if (overlaps) continue;
        for (int i = 0; i < p.size; ++i)
            image.push_back({p.address + std::uint32_t(i), std::uint8_t(p.value >> (8 * i))});
    }
    // pnach.py's image is a dict: at a repeated address the LAST patch
    // wins. Stable sort + keep-last reproduces that.
    std::stable_sort(image.begin(), image.end(),
                     [](const auto &a, const auto &b) { return a.first < b.first; });
    std::vector<std::pair<std::uint32_t, std::uint8_t>> deduped;
    for (const auto &kv : image) {
        if (!deduped.empty() && deduped.back().first == kv.first)
            deduped.back().second = kv.second;
        else
            deduped.push_back(kv);
    }
    image.swap(deduped);
    struct Block {
        std::uint32_t start;
        std::vector<std::uint8_t> data;
    };
    std::vector<Block> blocks;
    for (const auto &kv : image) {
        if (!blocks.empty() &&
            kv.first <= blocks.back().start + blocks.back().data.size() + 16) {
            Block &b = blocks.back();
            b.data.resize(kv.first - b.start, 0);
            b.data.push_back(kv.second);
        } else {
            blocks.push_back({kv.first, {kv.second}});
        }
    }
    if (!blocks.empty()) {
        // add_segments(): blocks are appended as new PT_LOAD segments and
        // the program header table is rewritten at the end of the file.
        const std::uint32_t phoff = le32(elf.data() + 28);
        const std::uint16_t phentsize = le16(elf.data() + 42);
        const std::uint16_t phnum = le16(elf.data() + 44);
        std::vector<std::uint8_t> table(elf.begin() + phoff, elf.begin() + phoff + phentsize * phnum);
        for (Block &b : blocks) {
            b.data.insert(b.data.end(), 16, 0);  // caves() pads each block by PAD
            while (elf.size() % 16) elf.push_back(0);
            const std::uint32_t offset = std::uint32_t(elf.size());
            elf.insert(elf.end(), b.data.begin(), b.data.end());
            std::uint8_t ph[32] = {};
            put_le32(ph + 0, 1);
            put_le32(ph + 4, offset);
            put_le32(ph + 8, b.start);
            put_le32(ph + 12, b.start);
            put_le32(ph + 16, std::uint32_t(b.data.size()));
            put_le32(ph + 20, std::uint32_t(b.data.size()));
            put_le32(ph + 24, 7);
            put_le32(ph + 28, 16);
            table.insert(table.end(), ph, ph + 32);
            table.insert(table.end(), phentsize - 32, 0);
        }
        while (elf.size() % 4) elf.push_back(0);
        put_le32(elf.data() + 28, std::uint32_t(elf.size()));
        put_le16(elf.data() + 44, std::uint16_t(phnum + blocks.size()));
        elf.insert(elf.end(), table.begin(), table.end());
        out.cave_blocks = int(blocks.size());
    }

    // The runtime list: every patch, in order, as pnach.py writes it.
    char line[64];
    for (const PnachPatch &p : patches) {
        std::snprintf(line, sizeof line, "%d %08X %d %llX\n", p.place, p.address, p.size,
                      (unsigned long long)p.value);
        out.list_text += line;
    }
    return true;
}
