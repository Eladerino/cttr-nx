#pragma once
// The WebGPU C header, and the wait primitive, for the two native libraries the painter links.
// wgpu-native's <webgpu/wgpu.h> adds its own entry points to the standard header (wgpuDevicePoll,
// the trusted shader-module call); Dawn ships the standard header only, and its native library
// drives callbacks with wgpuInstanceProcessEvents instead of a poll. PS2_WGPU_DAWN is defined by the build
// when Dawn is the library (cmake/android_app.cmake); every other build includes wgpu.h exactly
// as before and this header changes nothing.
//
// Under Dawn a poll is spelt as wgpuInstanceProcessEvents, and a waiting poll as that and a short sleep. A device's tick alone is
// NOT enough: it moves the queue on, but a callback asked for with WGPUCallbackMode_AllowProcessEvents is handed over by the
// instance and by nothing else (EventManager::ProcessPollEvents), so a loop that only ticked never saw its flag set. That is how
// the card path stood still at the start on the phone. The instance ticks its devices first, so nothing else is needed.
// gpu.cpp names the instance (g_poll_instance) as soon as it has one. No caller waits inside the poll itself: pump() is only
// ever called in a loop over the caller's own flag (wait_until and the adapter/device requests in gpu.cpp), and the
// map waits in hwdraw.cpp and hwcache.cpp loop on their callback's flag the same way. The loop,
// not the poll, is what waits; the sleep keeps the loop from spinning while it does. It is a short one: the chip is done at any
// moment, and a millisecond's sleep, which Android stretches, would add up to that much to every wait.
#include <webgpu/webgpu.h>
#if defined(PS2_WGPU_DAWN)
#include <dawn/webgpu.h>  // wgpuDeviceTick

#include <chrono>
#include <cstdint>
#include <thread>

inline WGPUInstance g_poll_instance = nullptr;  // the painter's instance, or nullptr before it is made

inline void wgpuDevicePoll(WGPUDevice device, bool wait, const void *) {
    if (g_poll_instance) wgpuInstanceProcessEvents(g_poll_instance);
    else if (device) wgpuDeviceTick(device);
    if (wait) std::this_thread::sleep_for(std::chrono::microseconds(100));
}

// wgpu-native's hub report, which the card path's memory log reads for its wgpu counts
// (hwdraw.cpp's memlog_report). Dawn has neither the types nor wgpuGenerateReport, so the log
// reads these zeros there and prints the port's own tallies beside them.
struct WGPUDawnZeroReport {
    std::uint64_t numAllocated = 0, numKeptFromUser = 0;
};
struct WGPUHubReport {
    WGPUDawnZeroReport buffers, textures, textureViews, bindGroups, renderPipelines, computePipelines, commandBuffers, shaderModules, bindGroupLayouts, pipelineLayouts, querySets;
};
struct WGPUGlobalReport {
    WGPUHubReport hub;
};
#elif !defined(__EMSCRIPTEN__)
#include <webgpu/wgpu.h>
#endif
