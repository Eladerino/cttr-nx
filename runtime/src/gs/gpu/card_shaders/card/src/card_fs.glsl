layout(location = 0) out vec4 o_c;
// A 16-bit picture with a partial frame mask (setup word 41 bit 2): the pixel is what the chip's write_frame leaves, the new colour
// in the unmasked bits and the old one (the picture's copy taken before the batch, bound as src_tex) in the masked bits of word 42.
vec4 merge16(vec4 c, uint m) {
    uvec4 s8 = uvec4(clamp(c * 255.0 + vec4(0.5), vec4(0.0), vec4(255.0)));
    uvec4 d8 = uvec4(clamp(texelFetch(src_tex, ivec2(gl_FragCoord.xy), 0) * 255.0 + vec4(0.5), vec4(0.0), vec4(255.0)));
    uint s16 = (s8.x >> 3u) | ((s8.y >> 3u) << 5u) | ((s8.z >> 3u) << 10u) | ((s8.w >> 7u) << 15u);
    uint d16 = (d8.x >> 3u) | ((d8.y >> 3u) << 5u) | ((d8.z >> 3u) << 10u) | ((d8.w >> 7u) << 15u);
    uint r = (s16 & ~m) | (d16 & m);
    return vec4(float((r & 31u) << 3u), float(((r >> 5u) & 31u) << 3u), float(((r >> 10u) & 31u) << 3u), (r & 0x8000u) != 0u ? 128.0 : 0.0) / 255.0;
}
void main() {
    Shaded s = shade();
    float out_a = s.alpha;
    uint b = v_si * STRIDE;
    if ((setups[b + 40u] & 1u) != 0u && !m_alpha_only()) {
        out_a = s.factor;
    }
    o_c = vec4(s.rgb, out_a);
    if ((setups[b + 41u] & 4u) != 0u) o_c = merge16(o_c, setups[b + 42u]);
}
