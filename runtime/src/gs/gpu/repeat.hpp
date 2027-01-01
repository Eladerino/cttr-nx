#pragma once
// Which refreshes show a picture the screen already has. A game that draws 30 pictures a second still has 60 refreshes, and each one used to
// be handed to the screen: the second time nothing had changed. On a phone every hand-over waits 10 to 18 ms in the 3D scenes.
//
// Two things make a picture new: something wrote into the pages of graphics memory it is read from, or it is shown another way (another
// buffer, size, window, picture option or panel: `Look`). Writes are followed per page of 8 KB, a superset of what was really written,
// so a mistake can only be a hand-over too many. Any picture is handed over again after kAtMost refreshes at the latest.
#include <array>
#include <cstddef>
#include <cstdint>

namespace ps2::gs::gpu {

class Repeats {
public:
    static constexpr std::uint32_t kPages = 512;    // 4 MB in pages of 8 KB
    static constexpr std::uint32_t kAtMost = 30;    // refreshes
    using Look = std::array<std::uint32_t, 40>;

    // The bytes lo .. hi - 1 may have been written. Addresses go round at the end of the memory.
    void wrote(std::uint64_t lo, std::uint64_t hi) {
        if (hi <= lo) return;
        ++count_;
        for (std::uint64_t p = lo >> 13, end = (hi - 1) >> 13, n = 0; p <= end && n < kPages; ++p, ++n) page_[p % kPages] = count_;
    }
    // A picture read from these bytes, shown this way: does the screen have it already? `blends`: the screen shows the mean of this
    // picture and the one of the refresh before (fields), so the first refresh without a change still looks different.
    bool repeats(std::uint64_t lo, std::uint64_t hi, std::uint64_t lo2, std::uint64_t hi2, const Look &look, bool blends) {
        const bool same = shown_ && look == look_ && !touched(lo, hi) && !touched(lo2, hi2);
        const bool settled = same && (!blends || settled_);
        seen_ = count_;
        look_ = look;
        settled_ = same;
        shown_ = true;
        if (!settled || ++left_out_ >= kAtMost) {
            left_out_ = 0;
            return false;
        }
        return true;
    }
    // The last picture did not reach the screen, or the screen lost it.
    void lost() { shown_ = false; }

private:
    bool touched(std::uint64_t lo, std::uint64_t hi) const {
        if (hi <= lo) return false;
        for (std::uint64_t p = lo >> 13, end = (hi - 1) >> 13, n = 0; p <= end && n < kPages; ++p, ++n)
            if (page_[p % kPages] > seen_) return true;
        return false;
    }
    std::uint64_t page_[kPages] = {}, count_ = 0, seen_ = 0;
    Look look_{};
    bool shown_ = false, settled_ = false;
    std::uint32_t left_out_ = 0;
};

// What the graphics chip worked, from the start and the end of each submit's work. The chip writes a start as soon as it reads the submit,
// which can be while the submit before is still worked on, so only the time after that one's end counts. A submit that could not be
// measured counts as long as the next one that was.
class ChipTime {
public:
    void missed() { ++missed_; }
    void result(std::uint64_t start, std::uint64_t end) {
        const std::uint64_t from = start > last_ ? start : last_;
        const std::uint64_t ns = end > from ? end - from : 0;
        if (end > last_) last_ = end;
        busy_ += ns * (1 + missed_);
        missed_ = 0;
    }
    double ms() const { return static_cast<double>(busy_) / 1e6; }

private:
    std::uint64_t last_ = 0, busy_ = 0, missed_ = 0;
};

}  // namespace ps2::gs::gpu
