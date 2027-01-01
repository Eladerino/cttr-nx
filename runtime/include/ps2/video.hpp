#pragma once
#include <cstdint>

namespace ps2 {
// Display-only options, independent of emulated GS state and save states.
// bit 0: edge antialiasing.
// bit 2: sharp enlargement (cubic plus light contrast-adaptive sharpening), the other two bits are not used with it.
// bit 1: soft enlargement (a smooth blend everywhere) instead of the sharp one (hard pixels, only their borders blend).
void set_video_options(std::uint32_t options);
std::uint32_t video_options();
// How the picture sits in a window of another shape (the WebGPU presenter; the Android menu's Picture size): 0 the whole picture with
// bars, 1 stretched to the edges, 2 grown until the window is full, so that what sticks out is lost. Any thread; the next picture has it.
void set_picture_fill(int how);
int picture_fill();
}
