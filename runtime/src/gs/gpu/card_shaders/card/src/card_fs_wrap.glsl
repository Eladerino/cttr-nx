// A wrap-around add (the chip's ((Cs - 0) * C >> 7) + Cd with the clamp off): this shape's term, summed by the blender in the sum picture.
// Untextured shapes only, no alpha test (classify): the colour is the vertex colour (and fog), as card_common's shade() makes it, without its texture path.
// A 16-bit picture keeps 5 bits per step, and (x + v) >> 3 = x / 8 + (v >> 3) for x a multiple of 8, so its term is v >> 3. The sum is wanted modulo 256
// (32), so the term is cut to that first (the float sum stays exact for more shapes). Alpha is the shape's own, encoded (a+1)/256 so 0 still reads as drawn (the resolve: drawn or not, and whose alpha).
layout(location = 0) out vec4 o_c;
void main() {
    uint b = v_si * STRIDE;
    uint flags = setups[b];
    int r = int(v_col.x + 0.001);
    int g = int(v_col.y + 0.001);
    int bl = int(v_col.z + 0.001);
    int a = int(v_col.w + 0.001);
    if ((flags & F_FGE) != 0u) {
        int f = int(v_fog + 0.001);
        uint fc = setups[b + 21u];
        r = (f * r + (255 - f) * int(fc & 0xFFu)) >> 8;
        g = (f * g + (255 - f) * int((fc >> 8u) & 0xFFu)) >> 8;
        bl = (f * bl + (255 - f) * int((fc >> 16u) & 0xFFu)) >> 8;
    }
    uvec3 cs = uvec3(ivec3(r, g, bl) & ivec3(255));
    uint c = ((setups[b + 7u] >> 16u) & 3u) == 2u ? setups[b + 9u] : (uint(a) & 255u);
    uvec3 v = (cs * c) >> 7u;
    uint fpsm = setups[b + 3u];
    if (fpsm == 0x02u || fpsm == 0x0Au) v = (v >> 3u) & uvec3(31u);
    else v = v & uvec3(255u);
    o_c = vec4(vec3(v), float(a + 1) / 256.0);  // C1b: per-shape alpha in the sum picture (last shape wins; the resolve reads it back)
}
