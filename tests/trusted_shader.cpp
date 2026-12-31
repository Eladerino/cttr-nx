// No game data, no graphics: the default of PS2_GPU_TRUSTED per platform and graphics vendor.
#include "gs/gpu/trusted.hpp"

#include <cstdio>
#include <string>

using ps2::gs::gpu::trusted_shader;

static int failed = 0;
static void check(bool got, bool want, const char *what) {
    if (got != want) { std::printf("FAIL %s\n", what); ++failed; }
}

int main() {
    check(trusted_shader(0x8086, true, ""), true, "Intel on Windows defaults on");
    check(trusted_shader(0x8086, false, ""), false, "Intel on Linux defaults off");
    check(trusted_shader(0x10de, true, ""), false, "NVIDIA on Windows defaults off");
    check(trusted_shader(0x1002, true, ""), false, "AMD on Windows defaults off");
    check(trusted_shader(0, true, ""), false, "unknown vendor defaults off");
    check(trusted_shader(0x8086, true, "0"), false, "0 turns Intel on Windows off");
    check(trusted_shader(0x10de, false, "1"), true, "1 turns NVIDIA on Linux on");
    check(trusted_shader(0x8086, false, "1"), true, "1 turns Intel on Linux on");
    check(trusted_shader(0x8086, true, "yes"), true, "other text keeps the default (on)");
    check(trusted_shader(0x10de, true, "yes"), false, "other text keeps the default (off)");
    // Android's Dawn (dawn_switches): both checks off unless asked for
    const auto names = [](const char *trusted, const char *validate) {
        const auto d = ps2::gs::gpu::dawn_switches(trusted, validate);
        std::string all;
        for (std::size_t i = 0; i < d.count; ++i) all += std::string(d.on[i]) + ";";
        return all;
    };
    check(names("", "") == "disable_robustness;skip_validation;", true, "Dawn runs without its checks");
    check(names("0", "") == "skip_validation;", true, "0 keeps the index checks");
    check(names("", "1") == "disable_robustness;", true, "PS2_GPU_VALIDATE=1 keeps the call checks");
    check(names("0", "1").empty(), true, "both kept");
    std::printf(failed ? "trusted_shader: %d failed\n" : "trusted_shader: all passed\n", failed);
    return failed != 0;
}
