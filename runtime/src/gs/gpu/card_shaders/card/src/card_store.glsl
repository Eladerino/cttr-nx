// Entry point: hw_store (hwdraw_sync.wgsl). prm(0) = word offset of a setup whose frame format is the target's, prm(1..4) = rectangle.
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D color_in;
void main() {
    uvec3 gid = gl_GlobalInvocationID;
    if (gid.x >= prm(3u) || gid.y >= prm(4u)) return;
    uint x = prm(1u) + gid.x;
    uint y = prm(2u) + gid.y;
    Setup s;
    s.fpsm = data[prm(0u) + 3u];
    vec4 t = texelFetch(color_in, ivec2(int(x), int(y)), 0);
    uvec4 o = uvec4(clamp(t * 255.0 + vec4(0.5), vec4(0.0), vec4(255.0)));
    write_frame(s, addr(fmt_at(prm(0u) + 30u), x, y), 0u, o.x | (o.y << 8u) | (o.z << 16u) | (o.w << 24u), 0u);
}
