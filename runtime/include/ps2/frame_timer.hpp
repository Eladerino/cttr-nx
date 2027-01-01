#pragma once
// PS2_FRAME_TIMER=1: where a frame's time goes on each of the runner's three threads, WAITING told apart from WORKING, in the same
// lines on the desktop, the Switch and the phone, so that three logs of the same scene can be laid side by side.
//
// Why: raising every clock of a Switch barely changed the frame rate, and a phone many times faster is not many times quicker. Work
// gets shorter on a faster chip, a wait for another thread, the graphics chip, the screen or a timer does not. The older switches each
// look at one place (PS2_PRESENT_LOG, PS2_FRAME_SPLIT, PS2_QUEUE_STATS, PS2_DEKO_PRESENTLOG); this one accounts for all of a thread's
// time: every moment belongs to exactly one stage, so a thread's stages add up to the wall clock.
//
// Off unless set ("0" is off), read from the environment or config.txt when the window run starts. Off, a hook costs one test of a bool.
#include <atomic>
#include <cstdint>

namespace ps2::frame_timer {

// What a thread is doing. kWork is whatever is not one of the others: the game's code on the game thread, the vector programs on the
// vector thread, drawing on the window thread.
enum Stage : std::uint32_t {
    // working
    kWork,
    kSoundSide,   // game thread: the I/O processor and the sound chip
    kPicture,     // window thread: finishing a picture and handing it over
    kEvents,      // window thread: input, menu, window messages
    // waiting
    kWaitVector,  // game thread: until the vector thread has caught up (a fence)
    kWaitRoom,    // the queue to the next thread is full
    kWaitPicture, // game thread: the window thread is more than two pictures behind
    kWaitRead,    // game thread: a read of the graphics memory
    kWaitClock,   // game thread: done early, waiting for the next 1/60 s (the good kind)
    kWaitSound,   // game thread: too much sound is waiting
    kWaitMenu,    // game thread: the quick menu is open
    kWaitChip,    // window thread: the graphics chip has not finished
    kWaitScreen,  // window thread: the next picture of the swap chain (on the Switch the hand-over too)
    kWaitHandOver, // window thread: giving the finished picture to the screen
    kIdle,        // vector and window thread: nothing to do
    kStages
};
constexpr std::uint32_t kFirstWait = kWaitVector;

// Counted once per event; printed per refresh.
enum Count : std::uint32_t {
    kVif1Quadwords, kGifQuadwords,  // what the game sent to the vector and graphics side
    kNewPictures,                   // the shown buffer changed (a real new picture; refreshes without one show the last again)
    kLoneYields,                    // the game thread gave way with nobody to give way to (its draw-again loops do this)
    kVectorRuns,                    // vector programs started on the vector thread
    kSmallSlow,                     // programs of the small vector unit (VU0) run by the interpreter, on the game thread
    kShown,                         // refreshes that reached the window thread
    kRepeats,                       // of those, the ones whose picture the screen had already: not handed over (PS2_PRESENT_REPEATS)
    kReadBacks,                     // reads that had to wait for the graphics chip
    kCounts
};

extern bool g_on;  // set by start() before the threads exist, never after

void start();            // reads the switch; called once, by the window run, before it makes its threads
void refresh();          // the game thread, once per emulated vertical blank: prints when it is time
void enter(Stage stage, Stage &before);
void leave(Stage before);
void add(Count what, std::uint64_t n);
std::uint64_t idle_cycles();                      // console cycles the game had nothing to run
void note_idle_cycles(std::uint64_t cycles);

inline void count(Count what, std::uint64_t n = 1) {
    if (g_on) [[unlikely]] add(what, n);
}

// For as long as this object lives the calling thread is in `stage`; then it is back where it was. Spans nest.
class Span {
public:
    explicit Span(Stage stage) : on_(g_on) {
        if (on_) [[unlikely]] enter(stage, before_);
    }
    ~Span() {
        if (on_) [[unlikely]] leave(before_);
    }
    Span(const Span &) = delete;
    Span &operator=(const Span &) = delete;

private:
    bool on_;
    Stage before_ = kWork;
};

}  // namespace ps2::frame_timer
