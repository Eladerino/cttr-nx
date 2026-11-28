// After a wrap-around add batch: the colours before it (the shadow copy, src_tex) plus the sums modulo 256 (32 for a 16-bit picture) where a shape drew,
// the batch's alpha there (setup word 43 bit 8: written, bits 0-7 the value); the sum picture goes back to zero. view.z: the batch's first wrap setup.
layout(binding = 1) uniform sampler2D acc_tex;
layout(location = 0) out vec4 o_c;
layout(location = 1) out vec4 o_acc;
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 d = texelFetch(src_tex, p, 0);
    vec4 acc = texelFetch(acc_tex, p, 0);
    o_acc = vec4(0.0);
    if (acc.a < 0.5) {
        o_c = d;
        return;
    }
    uint b = uint(view.z + 0.5) * STRIDE;
    uint fpsm = setups[b + 3u];
    uvec3 d8 = uvec3(d.rgb * 255.0 + vec3(0.5));
    uvec3 a = uvec3(acc.rgb + vec3(0.5));
    uvec3 r;
    if (fpsm == 0x02u || fpsm == 0x0Au) r = (((d8 >> 3u) + a) & uvec3(31u)) << 3u;
    else r = (d8 + a) & uvec3(255u);
    uint w = setups[b + 43u];
    float al = (w & 0x100u) != 0u ? float(w & 255u) / 255.0 : d.a;
    o_c = vec4(vec3(r) / 255.0, al);
}
