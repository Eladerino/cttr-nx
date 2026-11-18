// SHA-256 (FIPS 180-4) — small self-contained implementation for the
// cttr-nx setup tool. Used to verify the extracted boot ELF and the
// patched ELF against the constants the shipping cttr-nx build was
// translated from. No external dependencies; host-testable.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

class Sha256 {
public:
    Sha256();
    void update(const void *data, std::size_t size);
    // Writes the 32-byte digest. The object must not be reused after.
    void finish(std::uint8_t out[32]);

private:
    std::uint32_t state_[8];
    std::uint64_t bits_;
    std::uint8_t block_[64];
    std::size_t used_;
    void compress(const std::uint8_t *block);
};

// Lowercase hex digest of a memory buffer.
std::string sha256_hex(const void *data, std::size_t size);
