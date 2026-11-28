// Desk test for texswap.hpp: read an archive in random-sized chunks at random alignments (sequential, plus random re-reads),
// apply the swap, and check the result against one whole-file pass and against the expected swap count.
// g++ -O2 -std=c++20 -I../runtime/src texswap_test.cpp -o texswap_test && ./texswap_test ../assets/prompts/prompts.bin FILE.RCF [expected_swaps]
// FILE.RCF comes from your own disc (for example COMMON/FRONTEND.RCF: 11 swaps). Nothing of the game is in this repository.
#include "texswap.hpp"
#include <random>
#include <string>

int main(int argc, char **argv) {
    using namespace ps2::texswap;
    std::FILE *sf = std::fopen(argv[1], "rb");
    if (load(sf) == 0) { std::puts("load failed"); return 1; }
    std::fclose(sf);
    std::FILE *f = std::fopen(argv[2], "rb");
    std::vector<std::uint8_t> disc;
    { std::fseek(f, 0, SEEK_END); disc.resize(std::ftell(f)); std::fseek(f, 0, SEEK_SET); if (std::fread(disc.data(), 1, disc.size(), f) != disc.size()) return 1; }
    std::fclose(f);
    RawReader raw = [&](std::uint64_t off, void *out, std::size_t n) -> std::size_t {
        if (off >= disc.size()) return 0;
        const std::size_t m = std::min<std::size_t>(n, disc.size() - off);
        std::memcpy(out, disc.data() + off, m);
        return m;
    };
    g_log = false;
    g_layout = 0;
    // reference: one pass over the whole file
    std::vector<std::uint8_t> ref = disc;
    apply(0, ref.data(), ref.size(), raw);
    const std::uint32_t ref_swaps = g_swapped;
    std::size_t changed = 0;
    for (std::size_t i = 0; i < ref.size(); ++i) changed += ref[i] != disc[i];
    std::printf("reference: %u swaps, %zu bytes changed\n", ref_swaps, changed);
    if (argc > 3 && ref_swaps != std::stoul(argv[3])) { std::puts("FAIL swap count"); return 1; }
    int fails = 0;
    for (int trial = 0; trial < 6; ++trial) {
        reset();
        g_swapped = 0;
        std::mt19937_64 rng(trial * 7919 + 1);
        std::vector<std::uint8_t> got(disc.size());
        const std::size_t sector = (trial % 2) ? 2048 : 1;  // sector-aligned trials and byte-granular ones
        std::size_t pos = 0;
        while (pos < disc.size()) {
            std::size_t n = (1 + rng() % 40) * sector * ((trial % 3 == 2) ? 1 : 16);
            n = std::min(n, disc.size() - pos);
            std::vector<std::uint8_t> buf(disc.begin() + pos, disc.begin() + pos + n);
            apply(pos, buf.data(), n, raw);
            std::memcpy(got.data() + pos, buf.data(), n);
            pos += n;
        }
        const bool ok = got == ref;
        // random re-reads anywhere (after the sequential pass has seen everything)
        bool reok = true;
        for (int k = 0; k < 2000; ++k) {
            const std::size_t a = rng() % disc.size(), n = std::min<std::size_t>(1 + rng() % 9000, disc.size() - a);
            std::vector<std::uint8_t> buf(disc.begin() + a, disc.begin() + a + n);
            apply(a, buf.data(), n, raw);
            if (std::memcmp(buf.data(), ref.data() + a, n) != 0) { reok = false; break; }
        }
        std::printf("trial %d: sequential %s, re-reads %s, known %zu\n", trial, ok ? "OK" : "MISMATCH", reok ? "OK" : "MISMATCH", g_known.size());
        fails += !ok + !reok;
    }
    // layouts: a whole-file pass in layout 1, against the layout-0 result rewritten in memory by set_layout(1)
    {
        g_layout = 0;
        reset();
        std::vector<std::uint8_t> ref1 = disc;
        g_layout = 1;
        apply(0, ref1.data(), ref1.size(), raw);
        g_layout = 0;
        std::vector<std::uint8_t> mem = ref;
        const int n1 = set_layout(1, mem.data(), mem.size());
        const bool l1 = mem == ref1;
        const int n0 = set_layout(0, mem.data(), mem.size());
        const bool l0 = mem == ref;
        std::printf("layouts: 0->1 rewrote %d (%s), 1->0 rewrote %d (%s)\n", n1, l1 ? "OK" : "MISMATCH", n0, l0 ? "OK" : "MISMATCH");
        fails += !l1 + !l0;
    }
    std::puts(fails ? "TEXSWAP_TEST_FAIL" : "TEXSWAP_TEST_PASS");
    return fails != 0;
}
