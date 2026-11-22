
// Entry point: copy_read (gs.wgsl)
layout(local_size_x = 64) in;
void main() {
    uint i = gl_GlobalInvocationID.x + gl_GlobalInvocationID.y * 64u * 1024u;
    uint w = prm(5u);
    uint n = SCALE * SCALE;
    if (i >= w * prm(6u) * n) {
        return;
    }
    uint pixel = i / n;
    uint x = (prm(3u) + pixel % w) & 0x7FFu;
    uint y = (prm(4u) + pixel / w) & 0x7FFu;
    // TRXREG allows up to 4095 x 4095 pixels, more than the copy area of `scratch` holds: such a copy keeps what fits (an explicit
    // bound, so the draw program needs no run-time checks from wgpu, gpu.cpp PS2_GPU_TRUSTED)
    if (i >= uint(scratch.length())) {
        return;
    }
    scratch[i] = read_sample(prm(2u), prm(0u), prm(1u), x, y, i % n);
}
