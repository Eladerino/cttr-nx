#pragma once

// A swipe on glass for a game whose camera is turned by a stick (window.cpp, the Android pad's Touch camera: Swipe). Plain arithmetic, no
// Android and no game: tests/android/swipe_turn.cpp.
//
// A swipe is a distance and a stick is a speed. The first version made the push from how far the finger had moved since the last look at
// it, and the window looks many times for every once that the game reads its pad, so nearly all of the movement fell between two reads
// and what was left came as single twitches. Here the finger's travel is a debt, in refreshes of a full push, and it is paid with pushes
// that are held until the game has read them. What the finger moves is what the camera turns, however often either side looks.
#include <algorithm>
#include <cmath>
#include <cstdint>

class SwipeTurn {
public:
    // One screen height of finger travel is this many refreshes of a full push. (64 at first: "perhaps turns too little" on a phone.)
    static constexpr double kTurn = 96.0;
    // The game takes a new picture every second refresh and reads the pad once for it, so a push shorter than two could be missed.
    static constexpr std::uint64_t kHold = 2;
    // The debt is paid over about this many refreshes: short enough to stay under the thumb, long enough to be smooth.
    static constexpr double kOver = 3.0;
    // No more than this is ever owed (a stick has a top speed and a flick is faster), and this once the finger is off the glass: enough
    // that a quick short swipe, over before the stick could pay for it, still turns by nearly all of its length.
    static constexpr double kMost = 24.0, kMostAfter = 16.0;
    static constexpr double kNothing = 0.05;

    // The finger moved this far, in screen heights both ways. `speed` is the Swipe speed row's.
    void moved(double dx, double dy, double speed) {
        // Turning back answers at once: what is still owed the other way is dropped, not paid off first.
        if (dx * owed_x_ < 0) owed_x_ = 0;
        if (dy * owed_y_ < 0) owed_y_ = 0;
        asked_ += std::hypot(dx, dy) * kTurn * speed;
        owed_x_ += dx * kTurn * speed;
        owed_y_ += dy * kTurn * speed;
        keep(kMost);
    }

    void lifted() { keep(kMostAfter); }

    void stop() { owed_x_ = owed_y_ = x_ = y_ = 0; }

    // The push from now on, at refresh `now`. `least` is the smallest push the game answers to (its stick's dead zone).
    void push(std::uint64_t now, double least, double &x, double &y) {
        const std::uint64_t held = now - since_;
        if (x_ != 0 || y_ != 0) {
            if (held < kHold) {  // the game may not have seen it yet
                x = out_x_, y = out_y_;
                return;
            }
            owed_x_ = paid(owed_x_, x_ * static_cast<double>(held));
            owed_y_ = paid(owed_y_, y_ * static_cast<double>(held));
        }
        since_ = now;
        const double owed = std::hypot(owed_x_, owed_y_);
        if (owed < kNothing) {
            x_ = y_ = out_x_ = out_y_ = 0;
        } else {
            const double size = std::min(1.0, owed / kOver), ux = owed_x_ / owed, uy = owed_y_ / owed;
            x_ = ux * size, y_ = uy * size;
            const double shown = least + (1.0 - least) * size;  // what the game makes `size` of, once its dead zone is off
            out_x_ = ux * shown, out_y_ = uy * shown;
        }
        x = out_x_, y = out_y_;
    }

    double owed_x() const { return owed_x_; }
    double owed_y() const { return owed_y_; }
    // For the log: all the turning swipes have asked for, and how much of it was let go because the stick could not turn fast enough.
    double asked() const { return asked_; }
    double dropped() const { return dropped_; }

private:
    static double paid(double owed, double by) { return std::fabs(by) >= std::fabs(owed) || by * owed < 0 ? (by * owed < 0 ? owed : 0.0) : owed - by; }
    void keep(double most) {
        const double owed = std::hypot(owed_x_, owed_y_);
        if (owed > most) dropped_ += owed - most, owed_x_ *= most / owed, owed_y_ *= most / owed;
    }

    double owed_x_ = 0, owed_y_ = 0;  // refreshes of a full push still to come
    double x_ = 0, y_ = 0;            // the share of a full push being paid now
    double out_x_ = 0, out_y_ = 0;    // and the stick that asks the game for it
    std::uint64_t since_ = 0;         // the refresh it began at
    double asked_ = 0, dropped_ = 0;
};
