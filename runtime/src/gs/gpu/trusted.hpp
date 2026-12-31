#pragma once
// Whether the built-in draw program is created without wgpu's run-time checks (see gpu.cpp, PS2_GPU_TRUSTED).
// Default: on for Intel graphics (PCI vendor id 0x8086) in a Windows build and on Android (Dawn, dawn_switches below), off everywhere
// else. The variable overrides on any platform: "1" on, "0" off, anything else (or not set) keeps the default.
#include <cstddef>
#include <cstdint>
#include <string>

namespace ps2::gs::gpu {

inline bool trusted_shader(std::uint32_t vendor_id, bool is_windows, const std::string &env_value, const char **why = nullptr) {
    auto say = [&](const char *text) { if (why) *why = text; };
    if (env_value == "1") { say("PS2_GPU_TRUSTED=1"); return true; }
    if (env_value == "0") { say("PS2_GPU_TRUSTED=0"); return false; }
    if (is_windows && vendor_id == 0x8086) { say("Intel graphics on Windows; PS2_GPU_TRUSTED=0 turns it off"); return true; }
    say("");
    return false;
}

// Dawn, the graphics library of the Android build, takes such choices as named switches when the device is made, for everything the device
// runs. As it comes it clamps every index of every shader (gs.wgsl reads memory about forty times for one pixel of one shape), asks the
// driver for its own bounds checks as well, and checks every call again on the processor. SPM's Android build runs without either, on the same Dawn.
//   disable_robustness  no index clamps; gs.wgsl keeps its indices inside its buffers itself. PS2_GPU_TRUSTED=0 keeps them.
//   skip_validation     no checks of the calls. PS2_GPU_VALIDATE=1 keeps them, and with them the "[gpu] error" lines.
struct DawnSwitches {
    const char *on[2] = {};
    std::size_t count = 0;
};
inline DawnSwitches dawn_switches(const std::string &trusted, const std::string &validate) {
    DawnSwitches s;
    if (trusted != "0") s.on[s.count++] = "disable_robustness";
    if (validate != "1") s.on[s.count++] = "skip_validation";
    return s;
}

}  // namespace ps2::gs::gpu
