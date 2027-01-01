#pragma once
// The calls in which the window thread stands still for the graphics chip, wrapped so that PS2_FRAME_TIMER (ps2/frame_timer.hpp) counts
// them as waiting. Included last, after the graphics library's own header: from here on the names below are the wrapped calls. With the
// timer off each is the plain call and one test of a bool.
#include "ps2/frame_timer.hpp"

#if !defined(PS2_DEKO) && !defined(__EMSCRIPTEN__)
#include "wgpu_compat.hpp"
#endif

namespace ps2::gs::gpu {

#if defined(PS2_DEKO)
inline DkResult timed_fence_wait(DkFence *fence, std::int64_t timeout_ns) {
    if (!timeout_ns) return dkFenceWait(fence, timeout_ns);  // only a look
    const frame_timer::Span span(frame_timer::kWaitChip);
    return dkFenceWait(fence, timeout_ns);
}
inline void timed_queue_idle(DkQueue queue) {
    const frame_timer::Span span(frame_timer::kWaitChip);
    dkQueueWaitIdle(queue);
}
#define dkFenceWait(fence, timeout) ::ps2::gs::gpu::timed_fence_wait(fence, timeout)
#define dkQueueWaitIdle(queue) ::ps2::gs::gpu::timed_queue_idle(queue)
#elif !defined(__EMSCRIPTEN__)
inline void timed_poll(WGPUDevice device, bool wait) {
    if (!wait) {
        wgpuDevicePoll(device, false, nullptr);
        return;
    }
    const frame_timer::Span span(frame_timer::kWaitChip);
    wgpuDevicePoll(device, true, nullptr);
}
#define wgpuDevicePoll(device, wait, index) ::ps2::gs::gpu::timed_poll(device, wait)
#endif

}  // namespace ps2::gs::gpu
