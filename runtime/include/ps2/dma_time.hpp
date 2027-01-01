#pragma once
// How long a graphics transfer keeps the console busy (dmac.cpp). Our console hands a transfer's data over at once and ends it at once,
// so a game that draws, waits for a transfer to end and draws again until the refresh is over draws the same scene many times. On a PS2
// the time those transfers take holds it to about one. Off for every game that is not listed.
//
// The setting: PS2_DMA_TIME=<console cycles per VIF1 quadword>,<per GIF quadword> in the environment or config.txt; "0" switches a
// listed game's times off.
#include <cstdint>
#include <cstdlib>
#include <string>

namespace ps2::dma_time {

struct Costs {
    std::uint32_t vif1 = 0, gif = 0;
    bool on() const { return vif1 || gif; }
};

struct Listed {
    const char *serial;
    Costs costs;
};
// Crash Tag Team Racing drew its title and menus 18 times per refresh, 2 million GIF quadwords (NyxBorn, the PC version, which has run
// both discs with these times since its first release).
inline constexpr Listed kListed[] = {
    {"SLUS-21191", {120, 16}},
    {"SLES-53439", {120, 16}},
};

inline Costs parse(const std::string &setting) {
    Costs c;
    c.vif1 = static_cast<std::uint32_t>(std::strtoul(setting.c_str(), nullptr, 10));
    if (const std::size_t comma = setting.find(','); comma != std::string::npos) c.gif = static_cast<std::uint32_t>(std::strtoul(setting.c_str() + comma + 1, nullptr, 10));
    return c;
}

// The setting wins over the list in both directions.
inline Costs pick(const std::string &setting, const std::string &serial) {
    if (!setting.empty()) return parse(setting);
    for (const Listed &l : kListed)
        if (serial == l.serial) return l.costs;
    return {};
}

}  // namespace ps2::dma_time
