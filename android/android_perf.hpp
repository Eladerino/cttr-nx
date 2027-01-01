#pragma once

// Tells Android how long a refresh of the game really takes (its performance hints, NDK APerformanceHint, Android 13 and up).
//
// Why: a phone sets its clocks, and picks fast or slow cores, by how busy each thread looks. This runtime's three threads hand work to
// each other and wait in between, so each of them looks half idle while the game as a whole is late, and light scenes have run slower
// than heavy ones on the phone (Sheet rows 1811 and 1941). A session names the three threads as one piece of work with 1/60 s to do it
// in, and every refresh says how long it took. The phone decides what to do with that; nothing here raises a clock itself.
//
// On by itself where the phone has it. PS2_PERF_HINT=0 in config.txt leaves it off, to compare.

namespace android_perf {

void join();                     // the calling thread is one of the game's (once per thread, before the first refresh)
void refresh(double work_ms);    // the game thread, once per refresh: how long the work of it took, waits for the clock left out

}  // namespace android_perf
