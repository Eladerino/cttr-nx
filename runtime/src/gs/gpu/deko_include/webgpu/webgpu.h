#pragma once
// Type-only stand-ins for the WebGPU C API, used solely by the PS2_DEKO
// build of gpu.cpp (see deko_include/ in the build script).
//
// gpu.cpp's portable logic and the hw/hwdraw headers name wgpu handle types
// in declarations that stay compiled under PS2_DEKO (struct fields, function
// signatures, the post:: job record). The deko backend never calls a wgpu
// function: every mechanics body that would is replaced under the define.
// These aliases exist so those declarations parse unchanged. Handles are
// opaque pointers; the few value types carry only what the compiled code
// reads (WGPUStringView's data/length, the map status constant, the buffer
// usage flags passed to the deko make_buffer, which ignores them).

#include <cstddef>
#include <cstdint>

using WGPUInstance = void *;
using WGPUAdapter = void *;
using WGPUSurface = void *;
using WGPUDevice = void *;
using WGPUQueue = void *;
using WGPUBuffer = void *;
using WGPUBindGroup = void *;
using WGPUBindGroupLayout = void *;
using WGPUPipelineLayout = void *;
using WGPUComputePipeline = void *;
using WGPURenderPipeline = void *;
using WGPUTexture = void *;
using WGPUTextureView = void *;
using WGPUQuerySet = void *;
using WGPUCommandEncoder = void *;
using WGPUCommandBuffer = void *;
using WGPUComputePassEncoder = void *;
using WGPURenderPassEncoder = void *;
using WGPUShaderModule = void *;

using WGPUTextureFormat = std::uint32_t;
constexpr WGPUTextureFormat WGPUTextureFormat_Undefined = 0;

using WGPUErrorType = std::uint32_t;
using WGPUMapAsyncStatus = std::uint32_t;
constexpr WGPUMapAsyncStatus WGPUMapAsyncStatus_Success = 1;

using WGPUBufferUsage = std::uint64_t;
constexpr WGPUBufferUsage WGPUBufferUsage_MapRead = 0x0001;
constexpr WGPUBufferUsage WGPUBufferUsage_MapWrite = 0x0002;
constexpr WGPUBufferUsage WGPUBufferUsage_CopySrc = 0x0004;
constexpr WGPUBufferUsage WGPUBufferUsage_CopyDst = 0x0008;
constexpr WGPUBufferUsage WGPUBufferUsage_Index = 0x0010;
constexpr WGPUBufferUsage WGPUBufferUsage_Vertex = 0x0020;
constexpr WGPUBufferUsage WGPUBufferUsage_Uniform = 0x0040;
constexpr WGPUBufferUsage WGPUBufferUsage_Storage = 0x0080;
constexpr WGPUBufferUsage WGPUBufferUsage_Indirect = 0x0100;
constexpr WGPUBufferUsage WGPUBufferUsage_QueryResolve = 0x0200;

struct WGPUStringView {
    const char *data = nullptr;
    std::size_t length = 0;
};
#define WGPU_STRLEN ((std::size_t)-1)
