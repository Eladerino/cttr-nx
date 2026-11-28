// Entry point: hw_store_z (hwdraw_sync.wgsl): the depth back into the depth buffer's memory (24 bits: the low bits of each word, the top
// byte stays; 16 bits: the format's mask keeps the neighbour; 32 bits: depth * 2^32).
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D depth_in;
void main() {
    uvec3 gid = gl_GlobalInvocationID;
    if (gid.x >= prm(3u) || gid.y >= prm(4u)) return;
    uint x = prm(1u) + gid.x;
    uint y = prm(2u) + gid.y;
    float d = texelFetch(depth_in, ivec2(int(x), int(y)), 0).x;
    uint v;
    if (data[prm(0u) + 6u] == 0x30u) {
        v = uint(clamp(d, 0.0, 0.99999994) * 4294967296.0);
    } else {
        v = uint(clamp(d * 16777216.0, 0.0, 16777215.0));
    }
    store(addr(fmt_at(prm(0u) + 35u), x, y), 0u, v);
}
