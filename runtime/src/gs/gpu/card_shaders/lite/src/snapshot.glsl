
// Entry point: snapshot (gs.wgsl)
layout(local_size_x = 64) in;
void main() {
    uint i = gl_GlobalInvocationID.x + gl_GlobalInvocationID.y * 64u * 1024u;
    if (i >= prm(1u)) {
        return;
    }
    scratch[i] = vram_load(prm(0u) * SCALE * SCALE + i);
}
