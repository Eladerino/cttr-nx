#pragma once
#include <cstdint>

namespace ps2 {
// Display-only options, independent of emulated GS state and save states.
// bit 0: edge antialiasing.
// bit 2: sharp enlargement (cubic plus light contrast-adaptive sharpening), the other two bits are not used with it.
// bit 1: soft enlargement (a smooth blend everywhere) instead of the sharp one (hard pixels, only their borders blend).
// bit 3: strong edge antialiasing (blit.wgsl, strong_edges) in place of bit 0's light one.
// bit 4: 16-bit pictures keep the 8 bits a colour the card draws them with, where the card path holds them (gs/gpu/hwdraw.cpp).
constexpr std::uint32_t kStrongEdges = 8u, kFullColours = 16u;
void set_video_options(std::uint32_t options);
std::uint32_t video_options();
// How the picture sits in a window of another shape (the WebGPU presenter; the Android menu's Picture size): 0 the whole picture with
// bars, 1 stretched to the edges, 2 grown until the window is full, so that what sticks out is lost. Any thread; the next picture has it.
void set_picture_fill(int how);
int picture_fill();
}
