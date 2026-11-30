// After a wrap-around add batch: the colours before it (the picture itself, src_tex -- C1: no shadow copy) plus the sums modulo 256 (32 for a 16-bit picture) where a shape drew,
// the texel's alpha there (the sum picture's alpha: (a+1)/256 from the last shape that wrote alpha, 0 where no alpha-writing shape drew); the sum picture goes back to zero. view.z: the batch's first wrap setup.
layout(binding = 1) uniform sampler2D acc_tex;
layout(location = 0) out vec4 o_c;
layout(location = 1) out vec4 o_acc;
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 d = texelFetch(src_tex, p, 0);
    vec4 acc = texelFetch(acc_tex, p, 0);
    o_acc = vec4(0.0);
    if (acc.a < 0.001 && acc.r + acc.g + acc.b < 0.5) {  // C1b: nothing drew -- no alpha-writing shape (acc.a == 0) and no colour term (a mask-7-only texel has a colour sum but acc.a == 0, so the sum alone also counts as drawn)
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
    float al = acc.a >= 0.001 ? (acc.a * 256.0 - 1.0) / 255.0 : d.a;  // C1b: the last alpha-writing shape's alpha, per texel; no alpha-writing shape drew here, keep the picture's alpha
    o_c = vec4(vec3(r) / 255.0, al);
}
