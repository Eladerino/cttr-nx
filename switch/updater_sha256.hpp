// Self-contained SHA-256 (FIPS 180-4) for payload verification, so the
// updater's hash check never depends on the TLS library's internals.
// QOL-UPDATE-DESIGN.md section 3.
#pragma once

#include <cstdint>
#include <string>

namespace cttr::update {

class Sha256 {
public:
    Sha256();
    void update(const void *data, size_t len);
    // 64 lowercase hex chars. Finalises the context.
    std::string hex_digest();

private:
    uint32_t h_[8];
    uint64_t total_ = 0;
    uint8_t block_[64];
    size_t block_len_ = 0;
    void compress(const uint8_t *p);
};

// One-shot file hash; "" on any read error.
std::string sha256_file(const std::string &path);

} // namespace cttr::update
