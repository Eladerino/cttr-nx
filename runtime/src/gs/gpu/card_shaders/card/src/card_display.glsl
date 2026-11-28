// Entry point: hw_display (hwdraw_sync.wgsl): the display kernel reading a target's picture. Same parameters as display (prm 0..8).
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D color_in;
void main() {
    uvec3 gid = gl_GlobalInvocationID;
    uint w = prm(5u);
    uint h = prm(6u);
    if (gid.x >= w || gid.y >= h) return;
    uint sy = gid.y;
    if (prm(7u) != 0u) sy = gid.y / 2u;
    vec4 t = texelFetch(color_in, ivec2(int(prm(3u) + gid.x), int(prm(4u) + sy)), 0);
    uvec4 o = uvec4(clamp(t * 255.0 + vec4(0.5), vec4(0.0), vec4(255.0)));
    if (prm(2u) == 0x02u || prm(2u) == 0x0Au) o = (o >> uvec4(3u)) << uvec4(3u);  // 16-bit: what memory holds (5 bits a channel), as the painter's display expands it
    uint at = prm(8u) + gid.y * w + gid.x;
    if (at < uint(scratch.length())) scratch[at] = o.x | (o.y << 8u) | (o.z << 16u) | 0xFF000000u;
}
