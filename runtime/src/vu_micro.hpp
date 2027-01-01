#pragma once

#include "ps2/cpu.hpp"

#include <cstdint>
#include <string>

namespace ps2::state {
class Stream;
}

namespace ps2::vu {

void state(ps2::state::Stream &s);

void reset();
void run(int unit, std::uint32_t address);
std::uint32_t tpc(int unit);
void set_tops(std::uint32_t top, std::uint32_t itop);
void code_changed(int unit);
Vu0Regs &regs(int unit);
std::uint64_t interpreted_calls();
// PS2_FRAME_TIMER: one line on the VU1 programs the interpreter ran since the last call, or nothing ("" too while the timer is off).
std::string miss_report(double refreshes);
// r102: interpreted instructions executed by VU1 (per-unit hoist of run_fast's `total`).
std::uint64_t vu1_instruction_total();
// vuprof: per-program VU1 table report (one [vuprog] line per 300 presents, called from the VU thread at the [vuphase] window boundary).
void prof_report(unsigned presents);
// XGKICK packets that did not end within VU1's data memory (see gif::end_runaway_kick), and the end-of-run line of which program sent them.
std::uint64_t runaway_kicks();
void runaway_summary();
// The GIF tags a kick at `address` walks through, one line each (what the report of the first such packet shows).
std::string describe_packet(std::uint32_t address);

}
