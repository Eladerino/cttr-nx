
// Entry point: resolve (gs.wgsl)
layout(local_size_x = 64) in;
void main() {
    uint i = prm(0u) + gl_GlobalInvocationID.x + gl_GlobalInvocationID.y * 64u * 1024u;
    if (i >= 1048576u) {
        return;
    }
    scratch[i] = vram_load(i * SCALE * SCALE);
}
