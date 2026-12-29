#version 460
#define PAL_ONLY true
#define POINT_ONLY true
// Card path (hardware draw) shaders for deko3d: GLSL port of hwdraw.wgsl. Shared chunk of the render-pipeline programs.
// The WGSL overrides (ALPHA_ONLY, DIRECT, BMODE, BFAC, BINV, RND, DEPTH_ONLY) are per-draw uniforms here (deko3d state is dynamic,
// so a draw changes them with a push-constant write instead of switching pipelines). The decoded-texture path is not ported:
// the live path always reads textures from graphics memory (DIRECT).

layout(std430, binding = 0) readonly buffer SetupsBuf { uint setups[]; };
layout(std430, binding = 1) readonly buffer VramBuf { uint vram[]; };
layout(std430, binding = 2) readonly buffer TablesBuf { uint tables[]; };
layout(std430, binding = 3) readonly buffer ClutBuf { uint clut[]; };
layout(std430, binding = 4) readonly buffer DecodedBuf { uint decoded[]; };  // the painter's decoded textures (setup word 24: where this one starts, ~0 none)

// view: target width, height, the setup record for the depth load (a float), RND. mode.x: bit 0 ALPHA_ONLY, bit 1 DEPTH_ONLY,
// bits 2-3 BMODE, bit 4 BFAC, bit 5 BINV.
layout(std140, binding = 0) uniform View {
    vec4 view;
    uvec4 mode;
};

layout(binding = 0) uniform sampler2D src_tex;

#ifndef POINT_ONLY
#define POINT_ONLY false
#endif
#ifndef BILIN_ONLY
#define BILIN_ONLY false
#endif
#ifndef PAL_ONLY
#define PAL_ONLY false
#endif
const uint STRIDE = 48u;
const uint F_TME = 2u;
const uint F_FGE = 4u;
const uint F_FST = 16u;
const uint F_ATE = 64u;
const uint F_TCC = 8192u;
const uint F_BILINEAR = 16384u;
const uint F_AEM = 32768u;
const uint F_FBA = 4096u;
const uint CLUT_ENTRIES = 512u;

bool m_alpha_only() { return (mode.x & 1u) != 0u; }
bool m_depth_only() { return (mode.x & 2u) != 0u; }
uint m_bmode() { return (mode.x >> 2u) & 3u; }
uint m_bfac() { return (mode.x >> 4u) & 1u; }
bool m_binv() { return (mode.x & 32u) != 0u; }

int wrap_coord(int v, int size, uint m, uint mn, uint mx) {
    if (m == 0u) return v & (size - 1);
    if (m == 1u) return clamp(v, 0, size - 1);
    if (m == 2u) return clamp(v, int(mn), int(mx));
    return int((uint(v) & mn) | mx);
}

vec4 unpack(uint c) {
    return vec4(uvec4(c & 0xFFu, (c >> 8u) & 0xFFu, (c >> 16u) & 0xFFu, c >> 24u));
}

struct Fmt {
    uint base;
    uint per_row;
    uint table;
    uint bits;
    uint mask;
};

struct Tex {
    Fmt tf;
    uint tpsm;
    uint cpsm;
    uint csa;
    uint cbase;
    uint ta0;
    uint ta1;
    bool aem;
};

Tex load_tex(uint b) {
    Tex t;
    t.tf = Fmt(setups[b + 25u], setups[b + 26u], setups[b + 27u], setups[b + 28u], setups[b + 29u]);
    t.tpsm = setups[b + 14u];
    t.cpsm = setups[b + 16u];
    t.csa = setups[b + 17u];
    t.cbase = setups[b + 22u] * CLUT_ENTRIES;
    if (t.tpsm == 0x14u || t.tpsm == 0x24u || t.tpsm == 0x2Cu) {
        t.cbase += (t.csa & 15u) * 16u;
    }
    t.ta0 = setups[b + 20u] & 0xFFu;
    t.ta1 = (setups[b + 20u] >> 8u) & 0xFFu;
    t.aem = (setups[b] & F_AEM) != 0u;
    return t;
}

struct Axis {
    uint lo;
    uint page;
};

Axis axis_x(Tex t, uint x) {
    uint pws = t.tf.bits & 15u;
    return Axis(x & ((1u << pws) - 1u), (x >> pws) * 8192u);
}

Axis axis_y(Tex t, uint y) {
    uint pws = t.tf.bits & 15u;
    uint phs = (t.tf.bits >> 4u) & 15u;
    return Axis((y & ((1u << phs) - 1u)) << pws, t.tf.base + (y >> phs) * t.tf.per_row * 8192u);
}

uint raw_axes(Tex t, Axis ax, Axis ay) {
    Fmt f = t.tf;
    uint n = tables[f.table + ay.lo + ax.lo];
    uint nbit = (f.bits >> 10u) & 1u;
    uint a = ax.page + ay.page + (n >> nbit);
    uint shift = (f.bits >> 11u) + (a & ((f.bits >> 8u) & 3u)) * 8u + (n & nbit) * 4u;
    return (vram[(a & 0x3FFFFFu) >> 2u] >> shift) & f.mask;
}

uint expand16(uint c, Tex t) {
    uint r = (c & 0x1Fu) << 3u;
    uint g = ((c >> 5u) & 0x1Fu) << 3u;
    uint b = ((c >> 10u) & 0x1Fu) << 3u;
    uint a = t.ta0;
    if ((c & 0x8000u) != 0u) {
        a = t.ta1;
    } else if (t.aem && (c & 0x7FFFu) == 0u) {
        a = 0u;
    }
    return r | (g << 8u) | (b << 16u) | (a << 24u);
}

uint convert(Tex t, uint raw) {
    if (PAL_ONLY) {
        uint e = (t.tpsm == 0x13u || t.tpsm == 0x1Bu) ? clut[t.cbase + (raw & 255u)] : clut[t.cbase + (raw & 15u)];
        if (t.cpsm == 0u || t.cpsm == 1u) return e;
        return expand16(e, t);
    }
    switch (t.tpsm) {
        case 0x00u: case 0x30u:
            return raw;
        case 0x01u: case 0x31u: {
            uint a = t.ta0;
            if (t.aem && (raw & 0xFFFFFFu) == 0u) a = 0u;
            return (raw & 0xFFFFFFu) | (a << 24u);
        }
        case 0x02u: case 0x0Au: case 0x32u: case 0x3Au:
            return expand16(raw, t);
        case 0x13u: case 0x1Bu: {
            uint e = clut[t.cbase + (raw & 255u)];
            if (t.cpsm == 0u || t.cpsm == 1u) return e;
            return expand16(e, t);
        }
        case 0x14u: case 0x24u: case 0x2Cu: {
            uint e = clut[t.cbase + (raw & 15u)];
            if (t.cpsm == 0u || t.cpsm == 1u) return e;
            return expand16(e, t);
        }
        default:
            return raw;
    }
}

uvec4 convert4(Tex t, uvec4 r) {
    if (PAL_ONLY || t.tpsm == 0x13u || t.tpsm == 0x1Bu || t.tpsm == 0x14u || t.tpsm == 0x24u || t.tpsm == 0x2Cu) {
        uint m = 255u;
        if (t.tpsm == 0x14u || t.tpsm == 0x24u || t.tpsm == 0x2Cu) m = 15u;
        uvec4 i = uvec4(t.cbase) + (r & uvec4(m));
        uvec4 e = uvec4(clut[i.x], clut[i.y], clut[i.z], clut[i.w]);
        if (t.cpsm != 0u && t.cpsm != 1u) {
            e = uvec4(expand16(e.x, t), expand16(e.y, t), expand16(e.z, t), expand16(e.w, t));
        }
        return e;
    }
    return uvec4(convert(t, r.x), convert(t, r.y), convert(t, r.z), convert(t, r.w));
}

vec4 texel_axes(Tex t, Axis ax, Axis ay) {
    return unpack(convert(t, raw_axes(t, ax, ay)));
}

uint target_raw(Tex t, int x, int y) {
    ivec2 p = min(ivec2(x, y), textureSize(src_tex, 0) - ivec2(1, 1));
    uvec4 c = uvec4(clamp(texelFetch(src_tex, p, 0) * 255.0 + vec4(0.5), vec4(0.0), vec4(255.0)));
    if (t.tpsm == 0x02u || t.tpsm == 0x0Au) {
        return ((c.x >> 3u) & 31u) | (((c.y >> 3u) & 31u) << 5u) | (((c.z >> 3u) & 31u) << 10u) | ((c.w >> 7u) << 15u);
    }
    if (t.tpsm == 0x1Bu) return c.w;
    if (t.tpsm == 0x24u) return c.w & 15u;
    if (t.tpsm == 0x2Cu) return c.w >> 4u;
    return c.x | (c.y << 8u) | (c.z << 16u) | (c.w << 24u);
}

vec4 target_texel(Tex t, uint x, uint y, bool edge_mem) {
    uvec2 d = uvec2(textureSize(src_tex, 0));
    if (edge_mem && (x >= d.x || y >= d.y)) {
        return texel_axes(t, axis_x(t, x), axis_y(t, y));
    }
    return unpack(convert(t, target_raw(t, int(x), int(y))));
}

struct Shaded {
    vec3 rgb;
    float alpha;
    float factor;
    float awrite;
};

layout(location = 0) in vec4 v_col;
layout(location = 1) in vec3 v_st;
layout(location = 2) in float v_fog;
layout(location = 3) flat in uint v_si;

Shaded shade() {
    uint b = v_si * STRIDE;
    uint flags = setups[b];
    uint modes = setups[b + 7u];
    int r = int(v_col.x + 0.001);
    int g = int(v_col.y + 0.001);
    int bl = int(v_col.z + 0.001);
    int a = int(v_col.w + 0.001);
    if ((flags & F_TME) != 0u) {
        uint tw = setups[b + 15u] & 0xFFu;
        uint th = setups[b + 15u] >> 8u;
        float u;
        float vv;
        if ((flags & F_FST) != 0u) {
            u = v_st.x / 16.0;
            vv = v_st.y / 16.0;
        } else {
            float q = v_st.z;
            if (q == 0.0) q = 1.0;
            u = v_st.x / q * float(1u << tw);
            vv = v_st.y / q * float(1u << th);
        }
        uint mu = (modes >> 24u) & 3u;
        uint mv = (modes >> 26u) & 3u;
        uint minu = setups[b + 18u] & 0xFFFFu;
        uint maxu = setups[b + 18u] >> 16u;
        uint minv = setups[b + 19u] & 0xFFFFu;
        uint maxv = setups[b + 19u] >> 16u;
        int sw = int(1u << tw);
        int sh = int(1u << th);
        Tex tex = load_tex(b);
        bool from_target = !PAL_ONLY && (setups[b + 41u] & 1u) != 0u;
        bool edge_mem = (setups[b + 41u] & 2u) != 0u;
        uint dec = setups[b + 24u];
        bool use_dec = !PAL_ONLY && !from_target && dec != 0xFFFFFFFFu;
        vec4 t;
        if (POINT_ONLY || (!BILIN_ONLY && (flags & F_BILINEAR) == 0u)) {
            uint x = uint(wrap_coord(int(floor(u)), sw, mu, minu, maxu));
            uint y = uint(wrap_coord(int(floor(vv)), sh, mv, minv, maxv));
            if (from_target) {
                t = target_texel(tex, x, y, edge_mem);
            } else if (use_dec) {
                t = unpack(decoded[dec + (y << tw) + x]);
            } else {
                t = texel_axes(tex, axis_x(tex, x), axis_y(tex, y));
            }
        } else {
            float uu = u - 0.5;
            float vf = vv - 0.5;
            int x0 = int(floor(uu));
            int y0 = int(floor(vf));
            uint xa = uint(wrap_coord(x0, sw, mu, minu, maxu));
            uint xb = uint(wrap_coord(x0 + 1, sw, mu, minu, maxu));
            uint ya = uint(wrap_coord(y0, sh, mv, minv, maxv));
            uint yb = uint(wrap_coord(y0 + 1, sh, mv, minv, maxv));
            float fx = uu - float(x0);
            float fy = vf - float(y0);
            vec4 t00;
            vec4 t10;
            vec4 t01;
            vec4 t11;
            if (from_target) {
                t00 = target_texel(tex, xa, ya, edge_mem);
                t10 = target_texel(tex, xb, ya, edge_mem);
                t01 = target_texel(tex, xa, yb, edge_mem);
                t11 = target_texel(tex, xb, yb, edge_mem);
            } else if (use_dec) {
                t00 = unpack(decoded[dec + (ya << tw) + xa]);
                t10 = unpack(decoded[dec + (ya << tw) + xb]);
                t01 = unpack(decoded[dec + (yb << tw) + xa]);
                t11 = unpack(decoded[dec + (yb << tw) + xb]);
            } else {
                Axis axa = axis_x(tex, xa);
                Axis axb = axis_x(tex, xb);
                Axis aya = axis_y(tex, ya);
                Axis ayb = axis_y(tex, yb);
                uvec4 c = convert4(tex, uvec4(raw_axes(tex, axa, aya), raw_axes(tex, axb, aya), raw_axes(tex, axa, ayb), raw_axes(tex, axb, ayb)));
                t00 = unpack(c.x);
                t10 = unpack(c.y);
                t01 = unpack(c.z);
                t11 = unpack(c.w);
            }
            vec4 top = mix(t00, t10, fx);
            vec4 bottom = mix(t01, t11, fx);
            t = floor(clamp(mix(top, bottom, fy) + vec4(0.5), vec4(0.0), vec4(255.0)));
        }
        int tr = int(t.x);
        int tg = int(t.y);
        int tb = int(t.z);
        int ta = int(t.w);
        bool tcc = (flags & F_TCC) != 0u;
        uint tfx = (modes >> 20u) & 3u;
        if (tfx == 0u) {
            r = clamp((tr * r) >> 7, 0, 255);
            g = clamp((tg * g) >> 7, 0, 255);
            bl = clamp((tb * bl) >> 7, 0, 255);
            if (tcc) a = clamp((ta * a) >> 7, 0, 255);
        } else if (tfx == 1u) {
            r = tr;
            g = tg;
            bl = tb;
            if (tcc) a = ta;
        } else if (tfx == 2u) {
            r = clamp(((tr * r) >> 7) + a, 0, 255);
            g = clamp(((tg * g) >> 7) + a, 0, 255);
            bl = clamp(((tb * bl) >> 7) + a, 0, 255);
            if (tcc) a = clamp(ta + a, 0, 255);
        } else {
            r = clamp(((tr * r) >> 7) + a, 0, 255);
            g = clamp(((tg * g) >> 7) + a, 0, 255);
            bl = clamp(((tb * bl) >> 7) + a, 0, 255);
            if (tcc) a = ta;
        }
    }
    if ((flags & F_FGE) != 0u) {
        int f = int(v_fog + 0.001);
        uint fc = setups[b + 21u];
        r = (f * r + (255 - f) * int(fc & 0xFFu)) >> 8;
        g = (f * g + (255 - f) * int((fc >> 8u) & 0xFFu)) >> 8;
        bl = (f * bl + (255 - f) * int((fc >> 16u) & 0xFFu)) >> 8;
    }
    bool keep_alpha = false;
    if ((flags & F_ATE) != 0u) {
        uint av = uint(a);
        uint aref = setups[b + 8u];
        bool ok = false;
        uint atst = modes & 7u;
        if (atst == 0u) ok = false;
        else if (atst == 1u) ok = true;
        else if (atst == 2u) ok = av < aref;
        else if (atst == 3u) ok = av <= aref;
        else if (atst == 4u) ok = av == aref;
        else if (atst == 5u) ok = av >= aref;
        else if (atst == 6u) ok = av > aref;
        else ok = av != aref;
        uint fail = (modes >> 4u) & 3u;
        if (!ok && fail == 3u) keep_alpha = true;
        if (!ok) {
            if (m_depth_only()) {
                if (fail != 2u) discard;
            } else if (m_alpha_only()) {
                if (fail != 1u) discard;
            } else if (fail == 0u || (fail == 2u && atst != 0u)) {
                discard;
            }
        }
    }
    Shaded s;
    vec3 levels = vec3(float(r & 255), float(g & 255), float(bl & 255));
    s.factor = float(min(a, 128)) / 128.0;
    uint bmode = m_bmode();
    if (bmode != 0u) {
        int cf = m_bfac() == 1u ? int(setups[b + 9u]) : a;
        if (bmode >= 2u) {
            ivec3 m = ivec3(r & 255, g & 255, bl & 255) * cf + ivec3(bmode == 3u ? 127 : 0);
            levels = vec3(min(m >> ivec3(7), ivec3(255)));
        } else if (cf > 0) {
            float n = floor(float(min(cf, 128)) * 255.0 / 128.0 + 0.5);
            float fq = (m_binv() ? 255.0 - n : n) / 255.0;
            if (fq > 0.0) {
                levels = clamp(floor(levels - view.w / fq + 0.5), vec3(0.0), vec3(255.0));
            }
        }
    }
    s.rgb = levels / 255.0;
    s.alpha = float((a & 255) | ((flags & F_FBA) != 0u ? 128 : 0)) / 255.0;
    s.awrite = keep_alpha ? 0.0 : 1.0;
    return s;
}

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
    if (!PAL_ONLY && (setups[b + 41u] & 4u) != 0u) o_c = merge16(o_c, setups[b + 42u]);
}

