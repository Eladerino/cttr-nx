// The camera swipe (host/swipe_turn.hpp) against a game that reads its pad every second refresh, as this one does at its own 30
// pictures, and every refresh, with a window that looks at the finger more often or less often than either.
#include "swipe_turn.hpp"

#include <cstdio>
#include <string>

static int checks = 0, failed = 0;
static void check(bool ok, const std::string &what) {
    ++checks;
    if (ok) return;
    ++failed;
    std::printf("FAIL %s\n", what.c_str());
}

struct Run {
    double turned = 0;  // refreshes of a full push the game has seen
    int after = 0;      // refreshes it went on turning once the finger was still
    int still = 0;      // reads in the middle of the swipe that saw no push at all
};

// `heights` of travel in `refreshes`, the window looking `looks` times in a refresh (0: only every third one), the game reading every
// `every` refreshes, starting at `phase`, with a dead zone of `least`.
static Run swipe(double heights, int refreshes, int looks, int every, int phase, double least, bool lift) {
    SwipeTurn s;
    Run r;
    double x = 0, y = 0;
    const int per = looks ? looks : 1;
    double at = 0, seen = 0;
    for (int f = 0; f < refreshes + 120; ++f) {
        for (int l = 0; l < per; ++l) {
            if (f < refreshes) at += heights / refreshes / per;
            if (!looks && f % 3) continue;
            if (at != seen) s.moved(at - seen, 0, 1.0), seen = at;
            else if (lift && f >= refreshes) s.lifted();
            s.push(1000 + f, least, x, y);
        }
        if ((f + phase) % every) continue;
        const double size = std::fabs(x) <= least + 1e-9 ? 0 : (std::fabs(x) - least) / (1 - least) * (x < 0 ? -1 : 1);
        r.turned += size * every;
        if (f >= refreshes && size != 0) r.after = f - refreshes;
        if (f > 6 && f < refreshes && size == 0) ++r.still;
    }
    return r;
}

int main() {
    const auto near = [](double a, double b, double by) { return std::fabs(a - b) <= by; };
    for (const int every : {1, 2})
        for (int phase = 0; phase < every; ++phase)
            for (const int looks : {0, 1, 2, 7})
                for (const double least : {0.0, 0.25}) {
                    const std::string how = "read every " + std::to_string(every) + "+" + std::to_string(phase) + ", looked at " + std::to_string(looks) + " times, dead zone " + std::to_string(least);
                    const Run a = swipe(0.3, 45, looks, every, phase, least, false), b = swipe(0.3, 90, looks, every, phase, least, false), c = swipe(-0.15, 45, looks, every, phase, least, false);
                    const double want = 0.3 * SwipeTurn::kTurn;
                    check(near(a.turned, want, want * 0.12), "a swipe turns by its length: " + std::to_string(a.turned) + " of " + std::to_string(want) + ", " + how);
                    check(near(b.turned, want, want * 0.12), "a slower one by as much: " + std::to_string(b.turned) + ", " + how);
                    check(near(c.turned, -want / 2, want * 0.09), "half of it the other way by half: " + std::to_string(c.turned) + ", " + how);
                    check(a.still == 0 && b.still == 0, "with no gap in it, " + how);
                    check(a.after <= 24, "and is over soon after the finger rests: " + std::to_string(a.after) + ", " + how);
                }
    const Run flick = swipe(1.2, 8, 2, 2, 0, 0.25, true);
    check(flick.turned > 10 && flick.after <= 24, "a flick is a quick turn that ends: " + std::to_string(flick.turned) + " and " + std::to_string(flick.after));

    // A thumb's quick short swipe, a quarter of the screen's height in a fifth of a second, lifted at once.
    const Run quick = swipe(0.25, 12, 2, 2, 0, 0.25, true);
    check(quick.turned > 0.25 * SwipeTurn::kTurn * 0.85, "a quick swipe turns by nearly all of its length: " + std::to_string(quick.turned) + " of " + std::to_string(0.25 * SwipeTurn::kTurn));
    check(quick.after <= 20, "and ends a third of a second after the lift at most: " + std::to_string(quick.after));

    SwipeTurn s;
    double x = 0, y = 0;
    s.moved(0.3, 0, 1);
    s.push(10, 0.25, x, y);
    check(x > 0.9 && y == 0, "to the right");
    s.moved(-0.05, 0, 1);
    s.push(12, 0.25, x, y);
    check(x < 0, "turning back answers at once");
    s.stop();
    s.push(20, 0.25, x, y);
    check(x == 0 && y == 0, "stopped, it rests");
    s.moved(0.004, 0.004, 1);
    s.push(30, 0.25, x, y);
    check(x > 0.17 && near(x, y, 1e-9), "the smallest move is past the game's dead zone, in its own direction");
    s.moved(0.5, 0, 0.6);
    const double slow = s.owed_x();
    s.stop();
    s.moved(0.02, 0, 0.6);
    const double a = s.owed_x();
    s.stop();
    s.moved(0.02, 0, 2.4);
    check(slow <= SwipeTurn::kMost && near(s.owed_x() / a, 4, 1e-9), "the Swipe speed row");
    SwipeTurn t;
    t.moved(1.0, 0, 1);
    check(near(t.asked(), SwipeTurn::kTurn, 1e-9) && near(t.dropped(), SwipeTurn::kTurn - SwipeTurn::kMost, 1e-9), "what the stick cannot do is counted");
    std::printf("camera swipe: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
