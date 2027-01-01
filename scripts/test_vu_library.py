#!/usr/bin/env python3
"""The way a vector program the game library lacks gets into it, from end to end and without a disc.

    python3 scripts/test_vu_library.py <folder with libps2runtime.a> [c++ compiler]

1. The real runtime runs made-up programs it does not know: it has to record each of them (PS2_VU_RECORD) and name them in the
   speed log (PS2_FRAME_TIMER).
2. scripts/vu/library.py puts two folders of recordings together and has vurecomp make the C++.
3. The runtime, now linked with that, runs the same programs: same registers and memory, nothing interpreted, nothing to record.

Two to four minutes, most of it the compiler. CXXFLAGS=-msse4.1 compiles the programs with the late clean-up, which is the way they
are built for a phone or the Switch (ps2/vu_ops.hpp); EACH=1 prints every program's state."""
import os
import pathlib
import re
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
LIB = pathlib.Path(sys.argv[1]).resolve() / 'libps2runtime.a'
CXX = sys.argv[2] if len(sys.argv) > 2 else 'clang++'
CASES = re.search(r"CASES_H = r'''\n(.*?)'''", (ROOT / 'scripts/test_vu_codegen.py').read_text(), re.S)[1]

MAIN = r'''
#include "cases.h"
#include "ps2/frame_timer.hpp"
#include "hw.hpp"
#include "ps2/system.hpp"
#include "ps2/vu.hpp"
#include "vu_micro.hpp"
#include <chrono>
#include <cstdlib>
#ifndef FIRST
#define FIRST 0u
#endif
void register_generated_vu();
#ifndef WITH_LIBRARY
void register_generated_vu() {}
#endif
using namespace ps2;
int main(int argc, char **argv) {
    register_generated_vu();
    frame_timer::start();
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 1;
    std::uint64_t h = 0xCBF29CE484222325ull;
    const auto mix = [&](const void *p, std::size_t n) { for (std::size_t i = 0; i < n; ++i) h = (h ^ static_cast<const std::uint8_t *>(p)[i]) * 0x100000001B3ull; };
    double ms = 0;
    for (unsigned i = FIRST; i < FIRST + 300; ++i) {
        if (i >= 150 && i % 2 == 0) continue;  // the kinds whose compiled and interpreted state need not be the same to the bit (test_vu_codegen.py)
        const std::vector<tc::Pair> pairs = tc::random_program(i);
        std::memset(g_vu1_code, 0, sizeof g_vu1_code);
        for (std::size_t k = 0; k < pairs.size(); ++k) std::memcpy(g_vu1_code + k * 8, pairs[k].data(), 8);
        vu::code_changed(1);
        for (int r = 0; r < rounds; ++r) {
            std::memset(g_vu1_mem, 0, sizeof g_vu1_mem);
            tc::random_init(vu::regs(1), g_vu1_mem, i);
            const auto t = std::chrono::steady_clock::now();
            vu::run(1, 0);
            ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
        }
        const Vu0Regs &v = vu::regs(1);
        if (std::getenv("EACH")) std::printf("== %u\n%s\n", i, tc::describe(v, g_vu1_mem).c_str());
        mix(v.vf, sizeof v.vf), mix(v.vi, sizeof v.vi), mix(&v.acc, sizeof v.acc), mix(g_vu1_mem, sizeof g_vu1_mem);
    }
    std::printf("state %016llx interpreted %llu ms %.3f\n", static_cast<unsigned long long>(h), static_cast<unsigned long long>(vu::interpreted_calls()), ms);
    std::printf("log: [timer]   %s\n", vu::miss_report(1).c_str());
}
'''


def run(args, **kw):
    r = subprocess.run([str(a) for a in args], capture_output=True, text=True, **kw)
    if r.returncode:
        sys.exit(f'{args[0]} gave {r.returncode}\n{r.stdout[-3000:]}{r.stderr[-3000:]}')
    return r.stdout


with tempfile.TemporaryDirectory(prefix='vu-library-test-') as tmp:
    tmp = pathlib.Path(tmp)
    (tmp / 'cases.h').write_text(CASES)
    (tmp / 'main.cpp').write_text(MAIN)
    for d in ('phone', 'pc', 'vu0', 'generated'):
        (tmp / d).mkdir()
    base = [CXX, '-std=c++20', '-O2', '-w', f'-I{tmp}', f'-I{ROOT}/runtime/include', f'-I{ROOT}/runtime/src', f'-I{ROOT}/recomp', *os.environ.get('CXXFLAGS', '').split()]
    libs = [LIB, '-ldl', '-lpthread', *os.environ.get('LDLIBS', '').split()]
    run([*base, tmp / 'main.cpp', *libs, '-o', tmp / 'without'])
    run([*base, f'-I{ROOT}', ROOT / 'recomp/vurecomp.cpp', ROOT / 'recomp/vurecomp_gen.cpp', ROOT / 'runtime/src/os.cpp', '-o', tmp / 'vurecomp'])
    env = dict(os.environ, PS2_VU_RECORD=str(tmp / 'phone'), PS2_FRAME_TIMER='1')
    before = run([tmp / 'without'], env=env, cwd=tmp)
    recorded = sorted((tmp / 'phone').glob('*.bin'))
    print(before, end='')
    print(f'{len(recorded)} programs recorded')
    assert recorded and 'not in the game library:' in before
    (tmp / 'run.log').write_text(before)
    for f in recorded[::2]:  # the PC met half of them, and one file is no recording
        (tmp / 'pc' / f.name).write_bytes(f.read_bytes())
    (tmp / 'pc' / 'notes.bin').write_bytes(b'x')
    out = run([sys.executable, ROOT / 'scripts/vu/library.py', tmp / 'vurecomp', tmp / 'generated', '--vu1', tmp / 'pc', tmp / 'phone', '--vu0', tmp / 'vu0', '--log', tmp / 'run.log'])
    print(out, end='')
    run([*base, '-DWITH_LIBRARY', tmp / 'main.cpp', *sorted((tmp / 'generated').glob('vu1_*.cpp')), *libs, '-o', tmp / 'with'])
    (tmp / 'again').mkdir()
    after = run([tmp / 'with'], env=dict(env, PS2_VU_RECORD=str(tmp / 'again')), cwd=tmp)
    print(after, end='')
    state = [re.search(r'state (\w+) interpreted (\d+)', t) for t in (before, after)]
    assert state[0][1] == state[1][1], 'the library leaves another state than the interpreter'
    assert state[1][2] == '0' and not list((tmp / 'again').iterdir()), 'programs of the library were interpreted or recorded again'
    slow, fast = (float(re.search(r'ms ([\d.]+)', run([tmp / p, 200], cwd=tmp, env={k: v for k, v in env.items() if k not in ('PS2_VU_RECORD', 'PS2_FRAME_TIMER')}))[1]) for p in ('without', 'with'))
    print(f'200 rounds: {slow:.1f} ms interpreted, {fast:.1f} ms from the library, {slow / fast:.1f} times as fast')
    print('vector library test: ok')
