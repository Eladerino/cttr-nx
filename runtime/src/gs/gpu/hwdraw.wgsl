// Hardware drawing trial: the graphics chip's triangles and sprites drawn by the card's fixed-function rasterizer.
// The vertex stage places the corners (GS pixel x,y is the centre of pixel x,y here, hence the + 0.5), the fixed-function part covers the pixels
// and interpolates colour, texture coordinates, fog and depth linearly in screen space (the chip does the same, w is 1 everywhere), and the
// fragment stage does what the chip does to ONE pixel after that (gs.wgsl, plot()): texture read, texture function, fog, alpha test.
// Blending, the depth test and the colour write mask are the card's own (render pipeline state), chosen per run by hw.cpp from the
// chip's ALPHA/TEST/ZBUF/FRAME registers. Textures come from the decoded copy (`decode` in gs.wgsl) in `decoded`, or, with DIRECT, are read
// straight from graphics memory by this shader (the same swizzle and palette rules as gs.wgsl: addr, convert, expand16).
// Rules used are the ones in gs.wgsl; nothing here comes from another emulator.

struct VIn {
    @location(0) pos: vec2<f32>,
    @location(1) z: f32,
    @location(2) col: vec4<f32>,
    @location(3) st: vec3<f32>,
    @location(4) fog: f32,
    @location(5) si: u32,
    @location(6) box: vec2<u32>,
}

struct VOut {
    @builtin(position) pos: vec4<f32>,
    @location(0) col: vec4<f32>,
    @location(1) st: vec3<f32>,
    @location(2) fog: f32,
    @location(3) @interpolate(flat) si: u32,
    @location(4) @interpolate(flat) box: vec2<u32>,  // above scale 1: see place_texel
}

@group(0) @binding(0) var<storage, read> setups: array<u32>;
@group(0) @binding(1) var<storage, read> decoded: array<u32>;
@group(0) @binding(2) var<uniform> view: vec4<f32>;  // target width and height in pixels
@group(0) @binding(3) var<storage, read> vram: array<u32>;  // graphics memory (the render passes never write it)
@group(0) @binding(4) var<storage, read> tables: array<u32>;  // the swizzle tables of gs.wgsl
@group(0) @binding(5) var<storage, read> clut: array<u32>;  // the palettes, 512 entries per slot
@group(0) @binding(6) var src_tex: texture_2d<f32>;  // the picture another target holds, when a shape's texture IS that picture (setup word 41 bit 0)

@group(0) @binding(7) var own_tex: texture_2d<f32>;  // the picture drawn on as it was before the batch, for a partial frame mask (setup word 41 bit 2)

override SCALE: u32 = 1u;  // samples of a pixel each way; a picture of the card holds them side by side, memory one after the other (gs.wgsl)
override SHARP: u32 = 0u;  // PS2_SHARP_2D, as in gs.wgsl
override SUMS16: bool = false;  // fs_sums_in and fs_sums_out: a 16-bit picture
override ALPHA_ONLY: bool = false;  // the draw that writes only the alpha channel (raw alpha), for shapes that blend with their alpha as the factor
override PROBE: u32 = 0u;  // PS2_GPU_HW_PROBE (measuring aid, wrong picture): 1 = nearest sampling only
override DIRECT: bool = false;  // textures are read from graphics memory here instead of from `decoded`
override BMODE: u32 = 0u;  // 0 the card blends the colour as it is, 1 the colour is moved down by whole levels (rounding), 2 / 3 the colour is the product floor / ceil(Cs * C)
override BFAC: u32 = 0u;  // the chip's factor C: 0 the shape's alpha, 1 FIX (setup word 9); both count 0x80 as 1.0 and may be larger
override BINV: bool = false;  // BMODE 1: the card's factor for the colour is one minus the blend factor
override RND: f32 = 0.0;  // BMODE 1: the shift, in levels of the result (PS2_GPU_HW_ROUND, 0 = off)
override DEPTH_ONLY: bool = false;  // the second draw of a shape whose depth write depends on its alpha test: depth only, discards what failed

const STRIDE: u32 = 48u;
const F_TME: u32 = 2u;
const F_FGE: u32 = 4u;
const F_FST: u32 = 16u;
const F_ATE: u32 = 64u;
const F_TCC: u32 = 8192u;
const F_BILINEAR: u32 = 16384u;
const F_AEM: u32 = 32768u;
const F_FBA: u32 = 4096u;
const CLUT_ENTRIES: u32 = 512u;

@vertex
fn vs(v: VIn) -> VOut {
    var o: VOut;
    let half = 0.5 / f32(SCALE);  // the chip samples a pixel at its corner, the card in the middle
    o.pos = vec4<f32>((v.pos.x + half) / view.x * 2.0 - 1.0, 1.0 - (v.pos.y + half) / view.y * 2.0, v.z, 1.0);
    o.col = v.col;
    o.st = v.st;
    o.fog = v.fog;
    o.si = v.si;
    o.box = v.box;
    return o;
}

fn wrap_coord(v: i32, size: i32, m: u32, mn: u32, mx: u32) -> i32 {
    switch m {
        case 0u {
            return v & (size - 1);
        }
        case 1u {
            return clamp(v, 0, size - 1);
        }
        case 2u {
            return clamp(v, i32(mn), i32(mx));
        }
        default {
            return i32((u32(v) & mn) | mx);
        }
    }
}

fn unpack(c: u32) -> vec4<f32> {
    return vec4<f32>(vec4<u32>(c & 0xFFu, (c >> 8u) & 0xFFu, (c >> 16u) & 0xFFu, c >> 24u));
}


// ---- Reading a texel straight from graphics memory (the rules of gs.wgsl: addr, convert, expand16). Everything about a texture sits in the
// setup: the format words of the texture at [25..29] (base, pages per row, table, bits, mask), PSM [14], palette format [16], palette offset
// [17], alpha values [20], palette slot [22].
struct Fmt {
    base: u32,
    per_row: u32,
    table: u32,
    bits: u32,
    mask: u32,
}

struct Loc {
    word: u32,
    shift: u32,
    mask: u32,
}

struct Tex {
    tf: Fmt,
    tpsm: u32,
    cpsm: u32,
    csa: u32,
    cbase: u32,  // first palette entry of this texture: 512 per slot, plus 16 per palette offset for 4-bit textures
    ta0: u32,
    ta1: u32,
    aem: bool,
}

fn load_tex(b: u32) -> Tex {
    var t: Tex;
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

// The chip's address of a texel is a sum of three parts: the page of the x part, the page of the y part, and the position inside the page from a
// table (gs.wgsl, addr()). The two page parts and the table row depend on x or y alone, so a bilinear sample works them out twice, not four times.
struct Axis {
    lo: u32,    // x: position inside the page (column); y: the table row, already shifted by the page width
    page: u32,  // x: byte offset of the page column; y: the memory base plus the byte offset of the page row
}

fn axis_x(t: Tex, x: u32) -> Axis {
    let pws = t.tf.bits & 15u;
    return Axis(x & ((1u << pws) - 1u), (x >> pws) * 8192u);
}

fn axis_y(t: Tex, y: u32) -> Axis {
    let pws = t.tf.bits & 15u;
    let phs = (t.tf.bits >> 4u) & 15u;
    return Axis((y & ((1u << phs) - 1u)) << pws, t.tf.base + (y >> phs) * t.tf.per_row * 8192u);
}

// the raw texel (palette index, 16-bit colour or 32-bit colour) at one position, no branches, so the four taps of a bilinear sample can be in flight together
var<private> sample_k: u32 = 0u;  // which sample of its pixel the fragment is (0 at scale 1): memory is read at the same one
fn raw_axes(t: Tex, ax: Axis, ay: Axis) -> u32 {
    let f = t.tf;
    let n = tables[f.table + ay.lo + ax.lo];
    let nbit = (f.bits >> 10u) & 1u;
    let a = ax.page + ay.page + (n >> nbit);
    let shift = (f.bits >> 11u) + (a & ((f.bits >> 8u) & 3u)) * 8u + (n & nbit) * 4u;
    return (vram[((a & 0x3FFFFFu) >> 2u) * SCALE * SCALE + sample_k] >> shift) & f.mask;
}

// A texel of a picture the card holds (hw.cpp: same base address, same width, a format whose texel can be rebuilt from the four channels). The channels are
// the raw texel as graphics memory would hold it: 32-bit colour as it is; 16-bit colour cut to 5/5/5/1 bits (what the chip stores, so a picture that was
// blended in 8 bits reads as the chip would read it); then the usual convert() of the texture's own format (24-bit: texture alpha, 16-bit: expand16).
fn target_channels(x: i32, y: i32) -> vec4<u32> {
    let here = vec2<i32>(x, y) * i32(SCALE) + vec2<i32>(i32(sample_k % SCALE), i32(sample_k / SCALE));
    let p = min(here, vec2<i32>(textureDimensions(src_tex)) - vec2<i32>(1, 1));  // only reached past the edge with PS2_GPU_HW_OVERSHOOT=1
    return vec4<u32>(clamp(textureLoad(src_tex, p, 0) * 255.0 + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
}

fn target_raw(t: Tex, x: i32, y: i32) -> u32 {
    let c = target_channels(x, y);
    if (t.tpsm == 0x02u || t.tpsm == 0x0Au) {
        return ((c.x >> 3u) & 31u) | (((c.y >> 3u) & 31u) << 5u) | (((c.z >> 3u) & 31u) << 10u) | ((c.w >> 7u) << 15u);
    }
    // indices in the top byte of a 32-bit picture: its alpha channel (8 bits, the low or the high nibble), as raw_axes reads them from memory
    if (t.tpsm == 0x1Bu) {
        return c.w;
    }
    if (t.tpsm == 0x24u) {
        return c.w & 15u;
    }
    if (t.tpsm == 0x2Cu) {
        return c.w >> 4u;
    }
    return c.x | (c.y << 8u) | (c.z << 16u) | (c.w << 24u);
}

// The texel of a 16-bit picture with all the bits the card kept of it (setup word 41 bit 3, the player's choice): the chip kept 5 of each colour, which shows as steps in a sky
// or a glow. Alpha stays the chip's one bit.
var<private> full_colours: bool = false;
fn full_texel16(c: vec4<u32>, ta0: u32, ta1: u32, aem: bool) -> vec4<f32> {
    var a = ta0;
    if (c.a >= 128u) {
        a = ta1;
    } else if (aem && ((c.r | c.g | c.b) & 0xF8u) == 0u) {
        a = 0u;
    }
    return vec4<f32>(vec4<u32>(c.rgb, a));
}

// edge_mem (setup word 41 bit 1): a texel past the picture's edge is read from graphics memory (the card path made sure memory is current there), not clamped to the edge
fn target_inside(t: Tex, x: u32, y: u32) -> vec4<f32> {
    if (full_colours && (t.tpsm == 0x02u || t.tpsm == 0x0Au)) {
        return full_texel16(target_channels(i32(x), i32(y)), t.ta0, t.ta1, t.aem);
    }
    return unpack(convert(t, target_raw(t, i32(x), i32(y))));
}

fn target_texel(t: Tex, x: u32, y: u32, edge_mem: bool) -> vec4<f32> {
    let d = textureDimensions(src_tex) / SCALE;
    if (!edge_mem || (x < d.x && y < d.y)) {
        return target_inside(t, x, y);
    }
    // Right of the buffer's width the memory goes on with the same picture, one row of pages lower for every width (pick_source in hwdraw.cpp counts on this)
    let past = x / d.x;
    let below = y + past * select(32u, 64u, t.tpsm == 0x02u || t.tpsm == 0x0Au);
    if (below < d.y) {
        return target_inside(t, x - past * d.x, below);
    }
    return texel_axes(t, axis_x(t, x), axis_y(t, y));
}

fn texel_axes(t: Tex, ax: Axis, ay: Axis) -> vec4<f32> {
    return unpack(convert(t, raw_axes(t, ax, ay)));
}

// convert() for four raw texels at once: the palette reads of the four taps are issued together
fn convert4(t: Tex, r: vec4<u32>) -> vec4<u32> {
    switch t.tpsm {
        case 0x13u, 0x1Bu, 0x14u, 0x24u, 0x2Cu {
            var m = 255u;
            if (t.tpsm == 0x14u || t.tpsm == 0x24u || t.tpsm == 0x2Cu) {
                m = 15u;
            }
            let i = vec4<u32>(t.cbase) + (r & vec4<u32>(m));
            var e = vec4<u32>(clut[i.x], clut[i.y], clut[i.z], clut[i.w]);
            if (t.cpsm != 0u && t.cpsm != 1u) {
                e = vec4<u32>(expand16(e.x, t), expand16(e.y, t), expand16(e.z, t), expand16(e.w, t));
            }
            return e;
        }
        default {
            return vec4<u32>(convert(t, r.x), convert(t, r.y), convert(t, r.z), convert(t, r.w));
        }
    }
}

fn expand16(c: u32, t: Tex) -> u32 {
    let r = (c & 0x1Fu) << 3u;
    let g = ((c >> 5u) & 0x1Fu) << 3u;
    let b = ((c >> 10u) & 0x1Fu) << 3u;
    var a = t.ta0;
    if ((c & 0x8000u) != 0u) {
        a = t.ta1;
    } else if (t.aem && (c & 0x7FFFu) == 0u) {
        a = 0u;
    }
    return r | (g << 8u) | (b << 16u) | (a << 24u);
}

fn convert(t: Tex, raw: u32) -> u32 {
    switch t.tpsm {
        case 0x00u, 0x30u {
            return raw;
        }
        case 0x01u, 0x31u {
            var a = t.ta0;
            if (t.aem && (raw & 0xFFFFFFu) == 0u) {
                a = 0u;
            }
            return (raw & 0xFFFFFFu) | (a << 24u);
        }
        case 0x02u, 0x0Au, 0x32u, 0x3Au {
            return expand16(raw, t);
        }
        case 0x13u, 0x1Bu {
            let e = clut[t.cbase + (raw & 255u)];
            if (t.cpsm == 0u || t.cpsm == 1u) {
                return e;
            }
            return expand16(e, t);
        }
        case 0x14u, 0x24u, 0x2Cu {
            let e = clut[t.cbase + (raw & 15u)];
            if (t.cpsm == 0u || t.cpsm == 1u) {
                return e;
            }
            return expand16(e, t);
        }
        default {
            return raw;
        }
    }
}

// What the chip does to one pixel: colour (0..255 per channel, as floats), the raw alpha, and, for the dual-source draw, the card's blend factor
// (the shape alpha counted with 0x80 as 1.0, `factor`) and whether the alpha channel is written (`awrite`: 0 where a failed alpha test keeps the old alpha).
struct Shaded {
    rgb: vec3<f32>,
    alpha: f32,
    factor: f32,
    awrite: f32,
}

// ---- textures above scale 1, the rules of shade_at, sample, sample_upscaled and sample_scaled in gs.wgsl
var<private> upscaled_source: bool = false;  // the texture is a picture drawn at the scale
var<private> sharp_sprite: bool = false;
var<private> rt_copy: bool = false;

// Where a sprite's sample reads its texture: at its own place in the pixel, held inside the pixels the sprite covers, or for a copy of one texel to a pixel at the
// pixel's corner. `uv` is the coordinate at the sample, `step` what it changes by in a pixel of the console.
fn place_texel(in: VOut, uv: vec2<f32>, step: vec2<f32>, bilinear: bool, direct: bool) -> vec2<f32> {
    let n = vec2<u32>(in.pos.xy);
    let pixel = vec2<f32>(n / SCALE);
    let p = pixel + vec2<f32>(n % SCALE) / f32(SCALE);
    let lo = vec2<f32>(vec2<u32>(in.box.x & 0x7FFFu, in.box.y & 0x7FFFu));
    let hi = vec2<f32>(vec2<u32>((in.box.x >> 15u) & 0x7FFFu, (in.box.y >> 15u) & 0x7FFFu));
    let ratio = abs(step);
    let whole = ratio >= vec2<f32>(0.999);
    sharp_sprite = SHARP != 0u && all(abs(ratio - 1.0) <= vec2<f32>(0.02));
    rt_copy = direct && all(abs(ratio - 1.0) <= vec2<f32>(0.05)) && !all(whole);
    var at = p + vec2<f32>(0.5 / f32(SCALE) - 0.5);
    if (!bilinear || (direct && !upscaled_source)) {
        at = select(at, pixel, whole);
    }
    if (!upscaled_source) {
        at = clamp(at, lo, hi);
    }
    return uv + (at - p) * step;
}

fn sharpen(f: f32) -> f32 {
    return clamp((f - 0.5) * f32(SCALE) * 0.5 * f32(SHARP) + 0.5, 0.0, 1.0);
}

struct Wrap {
    size: vec2<i32>,
    mode: vec2<u32>,
    mn: vec2<u32>,
    mx: vec2<u32>,
}

// One sample of the texture by its position in samples.
fn tap(tex: Tex, w: Wrap, from_target: bool, edge_mem: bool, h: vec2<i32>) -> vec4<f32> {
    let n = i32(SCALE);
    let t = vec2<i32>(select(h.x / n, (h.x - n + 1) / n, h.x < 0), select(h.y / n, (h.y - n + 1) / n, h.y < 0));
    let was = sample_k;
    sample_k = u32((h.y - t.y * n) * n + h.x - t.x * n);
    let x = u32(wrap_coord(t.x, w.size.x, w.mode.x, w.mn.x, w.mx.x));
    let y = u32(wrap_coord(t.y, w.size.y, w.mode.y, w.mn.y, w.mx.y));
    var c: vec4<f32>;
    if (from_target) {
        c = target_texel(tex, x, y, edge_mem);
    } else {
        c = texel_axes(tex, axis_x(tex, x), axis_y(tex, y));
    }
    sample_k = was;
    return c;
}

fn between(tex: Tex, w: Wrap, from_target: bool, edge_mem: bool, uv: vec2<f32>) -> vec4<f32> {
    let h = vec2<i32>(floor(uv));
    let fr = uv - vec2<f32>(h);
    let top = mix(tap(tex, w, from_target, edge_mem, h), tap(tex, w, from_target, edge_mem, h + vec2<i32>(1, 0)), fr.x);
    let bottom = mix(tap(tex, w, from_target, edge_mem, h + vec2<i32>(0, 1)), tap(tex, w, from_target, edge_mem, h + vec2<i32>(1, 1)), fr.x);
    return mix(top, bottom, fr.y);
}

fn copy_weight(k: i32, f: f32) -> f32 {
    let n = i32(SCALE);
    return f32(max(n - abs(k), 0)) * (1.0 - f) + f32(max(n - abs(k - 1), 0)) * f;
}

// A copy of a picture at almost one to one: on the picture's own samples, with the console's filter as wide as it is there.
fn copy_texel(tex: Tex, w: Wrap, from_target: bool, edge_mem: bool, uv: vec2<f32>, bilinear: bool) -> vec4<f32> {
    let n = i32(SCALE);
    if (!bilinear) {
        return tap(tex, w, from_target, edge_mem, vec2<i32>(floor(uv * f32(SCALE))));
    }
    // a tent over 2n - 1 samples of bilinear reads is 2n x 2n samples, each read once with its two weights
    let at = uv * f32(SCALE) - 0.5;
    let h = vec2<i32>(floor(at));
    let fr = at - vec2<f32>(h);
    var acc = vec4<f32>(0.0);
    for (var j = 1 - n; j <= n; j = j + 1) {
        for (var i = 1 - n; i <= n; i = i + 1) {
            acc = acc + copy_weight(i, fr.x) * copy_weight(j, fr.y) * tap(tex, w, from_target, edge_mem, h + vec2<i32>(i, j));
        }
    }
    return floor(clamp(acc / f32(n * n * n * n) + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
}

// `dx`, `dy`: how the texture coordinates change from one sample to the next (the entry points take them before anything else: derivatives need that)
fn shade(in: VOut, dx: vec2<f32>, dy: vec2<f32>) -> Shaded {
    if (DEPTH_ONLY && PROBE == 3u) {  // measuring aid (wrong picture): the depth draw does nothing, so what is left is the cost of the triangles themselves
        var none: Shaded;
        return none;
    }
    if (SCALE > 1u) {
        let n = vec2<u32>(in.pos.xy) % SCALE;
        sample_k = n.y * SCALE + n.x;
        upscaled_source = (in.box.y >> 31u) != 0u;
    }
    let b = in.si * STRIDE;
    full_colours = (setups[b + 41u] & 8u) != 0u;
    let flags = setups[b];
    let modes = setups[b + 7u];
    var r = i32(in.col.x + 0.001);
    var g = i32(in.col.y + 0.001);
    var bl = i32(in.col.z + 0.001);
    var a = i32(in.col.w + 0.001);
    if ((flags & F_TME) != 0u && PROBE != 4u) {  // PROBE 4 (wrong picture): no texture at all, the cost of the rest
        let tw = setups[b + 15u] & 0xFFu;
        let th = setups[b + 15u] >> 8u;
        var u: f32;
        var vv: f32;
        if ((flags & F_FST) != 0u) {
            u = in.st.x / 16.0;
            vv = in.st.y / 16.0;
        } else {
            var q = in.st.z;
            if (q == 0.0) {
                q = 1.0;
            }
            u = in.st.x / q * f32(1u << tw);
            vv = in.st.y / q * f32(1u << th);
        }
        let dec = setups[b + 24u];
        let mu = (modes >> 24u) & 3u;
        let mv = (modes >> 26u) & 3u;
        let minu = setups[b + 18u] & 0xFFFFu;
        let maxu = setups[b + 18u] >> 16u;
        let minv = setups[b + 19u] & 0xFFFFu;
        let maxv = setups[b + 19u] >> 16u;
        let sw = i32(1u << tw);
        let sh = i32(1u << th);
        var tex: Tex;
        if (DIRECT) {
            tex = load_tex(b);
        }
        let from_target = DIRECT && (setups[b + 41u] & 1u) != 0u;
        let edge_mem = (setups[b + 41u] & 2u) != 0u;
        var t: vec4<f32>;
        let bilinear = (flags & F_BILINEAR) != 0u && PROBE != 1u;
        if (SCALE > 1u) {
            if ((in.box.x >> 31u) != 0u) {
                var step = vec2<f32>(dx.x, dy.y) * f32(SCALE);
                if ((flags & F_FST) != 0u) {
                    step = step / 16.0;
                } else {
                    step = step / select(in.st.z, 1.0, in.st.z == 0.0) * vec2<f32>(f32(1u << tw), f32(1u << th));
                }
                let psm = setups[b + 14u];
                let placed = place_texel(in, vec2<f32>(u, vv), step, bilinear, psm <= 2u || psm == 0x0Au || psm >= 0x30u);
                u = placed.x;
                vv = placed.y;
            }
        }
        let wraps = Wrap(vec2<i32>(sw, sh), vec2<u32>(mu, mv), vec2<u32>(minu, minv), vec2<u32>(maxu, maxv));
        if (SCALE > 1u && rt_copy) {
            t = copy_texel(tex, wraps, from_target, edge_mem, vec2<f32>(u, vv), bilinear);
        } else if (SCALE > 1u && bilinear && upscaled_source) {
            t = floor(clamp(between(tex, wraps, from_target, edge_mem, vec2<f32>(u, vv) * f32(SCALE) - 0.5) + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
        } else if (!bilinear) {
            // a texel's edge often lies exactly on a pixel (a sprite drawn 1:1): the card's interpolation may come out a hair below it
            let x = u32(wrap_coord(i32(floor(u + 0.0003)), sw, mu, minu, maxu));
            let y = u32(wrap_coord(i32(floor(vv + 0.0003)), sh, mv, minv, maxv));
            if (from_target) {
                t = target_texel(tex, x, y, edge_mem);
            } else if (DIRECT) {
                t = texel_axes(tex, axis_x(tex, x), axis_y(tex, y));
            } else {
                t = unpack(decoded[dec + (y << tw) + x]);
            }
        } else {
            let uu = u - 0.5;
            let vf = vv - 0.5;
            let x0 = i32(floor(uu));
            let y0 = i32(floor(vf));
            let xa = u32(wrap_coord(x0, sw, mu, minu, maxu));
            let xb = u32(wrap_coord(x0 + 1, sw, mu, minu, maxu));
            let ya = u32(wrap_coord(y0, sh, mv, minv, maxv));
            let yb = u32(wrap_coord(y0 + 1, sh, mv, minv, maxv));
            var fx = uu - f32(x0);
            var fy = vf - f32(y0);
            if (SCALE > 1u && sharp_sprite) {
                fx = sharpen(fx);
                fy = sharpen(fy);
            }
            var t00: vec4<f32>;
            var t10: vec4<f32>;
            var t01: vec4<f32>;
            var t11: vec4<f32>;
            if (from_target) {
                t00 = target_texel(tex, xa, ya, edge_mem);
                t10 = target_texel(tex, xb, ya, edge_mem);
                t01 = target_texel(tex, xa, yb, edge_mem);
                t11 = target_texel(tex, xb, yb, edge_mem);
            } else if (DIRECT) {
                let axa = axis_x(tex, xa);
                let axb = axis_x(tex, xb);
                let aya = axis_y(tex, ya);
                let ayb = axis_y(tex, yb);
                let c = convert4(tex, vec4<u32>(raw_axes(tex, axa, aya), raw_axes(tex, axb, aya), raw_axes(tex, axa, ayb), raw_axes(tex, axb, ayb)));
                t00 = unpack(c.x);
                t10 = unpack(c.y);
                t01 = unpack(c.z);
                t11 = unpack(c.w);
            } else {
                t00 = unpack(decoded[dec + (ya << tw) + xa]);
                t10 = unpack(decoded[dec + (ya << tw) + xb]);
                t01 = unpack(decoded[dec + (yb << tw) + xa]);
                t11 = unpack(decoded[dec + (yb << tw) + xb]);
            }
            let top = mix(t00, t10, fx);
            let bottom = mix(t01, t11, fx);
            t = floor(clamp(mix(top, bottom, fy) + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
        }
        let tr = i32(t.x);
        let tg = i32(t.y);
        let tb = i32(t.z);
        let ta = i32(t.w);
        let tcc = (flags & F_TCC) != 0u;
        switch ((modes >> 20u) & 3u) {
            case 0u {
                r = clamp((tr * r) >> 7u, 0, 255);
                g = clamp((tg * g) >> 7u, 0, 255);
                bl = clamp((tb * bl) >> 7u, 0, 255);
                if (tcc) {
                    a = clamp((ta * a) >> 7u, 0, 255);
                }
            }
            case 1u {
                r = tr;
                g = tg;
                bl = tb;
                if (tcc) {
                    a = ta;
                }
            }
            case 2u {
                r = clamp(((tr * r) >> 7u) + a, 0, 255);
                g = clamp(((tg * g) >> 7u) + a, 0, 255);
                bl = clamp(((tb * bl) >> 7u) + a, 0, 255);
                if (tcc) {
                    a = clamp(ta + a, 0, 255);
                }
            }
            default {
                r = clamp(((tr * r) >> 7u) + a, 0, 255);
                g = clamp(((tg * g) >> 7u) + a, 0, 255);
                bl = clamp(((tb * bl) >> 7u) + a, 0, 255);
                if (tcc) {
                    a = ta;
                }
            }
        }
    }
    if ((flags & F_FGE) != 0u) {
        let f = i32(in.fog + 0.001);
        let fc = setups[b + 21u];
        r = (f * r + (255 - f) * i32(fc & 0xFFu)) >> 8u;
        g = (f * g + (255 - f) * i32((fc >> 8u) & 0xFFu)) >> 8u;
        bl = (f * bl + (255 - f) * i32((fc >> 16u) & 0xFFu)) >> 8u;
    }
    var keep_alpha = false;
    if ((flags & F_ATE) != 0u) {
        let av = u32(a);
        let aref = setups[b + 8u];
        var ok = false;
        switch (modes & 7u) {
            case 0u {
                ok = false;
            }
            case 1u {
                ok = true;
            }
            case 2u {
                ok = av < aref;
            }
            case 3u {
                ok = av <= aref;
            }
            case 4u {
                ok = av == aref;
            }
            case 5u {
                ok = av >= aref;
            }
            case 6u {
                ok = av > aref;
            }
            default {
                ok = av != aref;
            }
        }
        // what a failed test does is the chip's AFAIL: 0 keep (nothing written), 1 frame only, 2 depth only, 3 colour only.
        // The first draw (colour) drops the pixel for 0 and 2; the depth-only draw drops it for everything but 2.
        let fail = (modes >> 4u) & 3u;
        if (!ok && fail == 3u) {
            keep_alpha = true;
        }
        if (!ok) {
            if (DEPTH_ONLY) {
                if (fail != 2u) {
                    discard;
                }
            } else if (ALPHA_ONLY) {
                if (fail != 1u) {
                    discard;
                }
            } else if (fail == 0u || (fail == 2u && (modes & 7u) != 0u)) {  // (a test that never passes with "depth only on failure" is one draw with the colour mask off: classify() in hwdraw.cpp, the depth must be written)
                discard;
            }
        }
    }
    return finish(r, g, bl, a, i32(setups[b + 9u]), (flags & F_FBA) != 0u, keep_alpha);
}

// The end of a pixel: the colour as the card's blender needs it, the stored alpha and the blend factor.
fn finish(r: i32, g: i32, bl: i32, a: i32, fix: i32, fba: bool, keep_alpha: bool) -> Shaded {
    var s: Shaded;
    var levels = vec3<f32>(f32(r & 255), f32(g & 255), f32(bl & 255));
    s.factor = f32(min(a, 128)) / 128.0;
    if (BMODE != 0u) {
        let cf = select(a, fix, BFAC == 1u);  // the chip's factor, 0x80 = 1.0
        if (BMODE >= 2u) {
            // The forms Cs * C added to or taken from the target: the product is computed here as the chip does ((Cs * C) >> 7, taken from below or above) and the card only
            // adds it (its factors are one), so nothing is rounded by the card. A product over 255 saturates the same way in the card.
            let m = vec3<i32>(r & 255, g & 255, bl & 255) * cf + vec3<i32>(select(0, 127, BMODE == 3u));
            levels = vec3<f32>(min(m >> vec3<u32>(7u), vec3<i32>(255)));
        } else if (cf > 0) {
            // The card's blender takes the colour and the factor in 8 bits and rounds to nearest; the chip cuts down. The blend adds Cs * F (F = n / 255), so moving the colour
            // down by RND / F levels (a whole number: the card keeps no fraction of it) moves the result down by about RND, just under half a step.
            let n = floor(f32(min(cf, 128)) * 255.0 / 128.0 + 0.5);
            let fq = select(n, 255.0 - n, BINV) / 255.0;
            if (fq > 0.0) {
                levels = clamp(floor(levels - RND / fq + 0.5), vec3<f32>(0.0), vec3<f32>(255.0));
            }
        }
    }
    s.rgb = levels / 255.0;
    s.alpha = f32((a & 255) | select(0, 128, fba)) / 255.0;  // FBA forces the stored alpha's top bit
    s.awrite = select(1.0, 0.0, keep_alpha);
    return s;
}

@fragment
fn fs(in: VOut) -> @location(0) vec4<f32> {
    // the output alpha: the card's blend factor when the draw blends with the shape's alpha (the chip counts 0x80 as 1.0), else the alpha itself
    let s = shade(in, dpdx(in.st.xy), dpdy(in.st.xy));
    var out_a = s.alpha;
    if ((setups[in.si * STRIDE + 40u] & 1u) != 0u && !ALPHA_ONLY) {
        out_a = s.factor;
    }
    if ((setups[in.si * STRIDE + 41u] & 4u) != 0u) {
        return keep_masked(in, vec4<f32>(s.rgb, out_a));
    }
    return vec4<f32>(s.rgb, out_a);
}

// A frame mask that splits a channel: the new bits where it is clear, the picture's old ones where it is set (write_frame of gs.wgsl; a 16-bit picture keeps the
// top 5 bits of a colour and the top one of alpha).
fn keep_masked(in: VOut, c: vec4<f32>) -> vec4<f32> {
    let b = in.si * STRIDE;
    let m = setups[b + 4u];
    let fpsm = setups[b + 3u];
    return merge_masked(in.pos.xy, c, m, (fpsm == 0x02u || fpsm == 0x0Au) && !full_colours);
}

fn merge_masked(pos: vec2<f32>, c: vec4<f32>, m: u32, sixteen: bool) -> vec4<f32> {  // (`sixteen`: cut to what a 16-bit picture stores)
    var mask = vec4<u32>(m & 0xFFu, (m >> 8u) & 0xFFu, (m >> 16u) & 0xFFu, m >> 24u);
    var keep = vec4<u32>(255u);
    if (sixteen) {
        keep = vec4<u32>(0xF8u, 0xF8u, 0xF8u, 0x80u);
    }
    let new8 = vec4<u32>(clamp(c * 255.0 + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
    let old8 = vec4<u32>(clamp(textureLoad(own_tex, vec2<i32>(pos), 0) * 255.0 + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
    return vec4<f32>(((new8 & ~mask) | (old8 & mask)) & keep) / 255.0;
}

// ---- Cd + (Cs * C >> 7) and Cd + (-Cs * C >> 7) with the clamp off. The chip keeps the low 8 bits of each step, and a sum modulo 256 does not depend on the order.
// So the colours go into a picture of half floats (fs_sums_in), the card's blender adds every shape's term (fs_wrap), and fs_sums_out writes the sums back modulo 256. A 16-bit
// picture holds its colours in steps of 8, and (8 d + v) >> 3 = d + (v >> 3), so there everything is counted in steps, modulo 32. Alpha: the last shape's own.
@fragment
fn fs_wrap(in: VOut) -> @location(0) vec4<f32> {
    let s = shade(in, dpdx(in.st.xy), dpdy(in.st.xy));
    let b = in.si * STRIDE;
    let modes = setups[b + 7u];
    let a = i32(s.alpha * 255.0 + 0.5);
    let c = select(a, i32(setups[b + 9u]), ((modes >> 16u) & 3u) == 2u);
    var v = vec3<i32>(s.rgb * 255.0 + vec3<f32>(0.5)) * c;
    if (((modes >> 12u) & 3u) == 2u) {
        v = -v;
    }
    v = v >> vec3<u32>(7u);
    let fpsm = setups[b + 3u];
    if (fpsm == 0x02u || fpsm == 0x0Au) {
        v = (v >> vec3<u32>(3u)) & vec3<i32>(31);
    } else {
        v = v & vec3<i32>(255);
    }
    return vec4<f32>(vec3<f32>(v), f32(a));
}

@fragment
fn fs_sums_in(@builtin(position) pos: vec4<f32>) -> @location(0) vec4<f32> {
    let c = floor(textureLoad(src_tex, vec2<i32>(pos.xy), 0) * 255.0 + vec4<f32>(0.5));
    return vec4<f32>(select(c.rgb, floor(c.rgb / 8.0), SUMS16), c.a);
}

@fragment
fn fs_sums_out(@builtin(position) pos: vec4<f32>) -> @location(0) vec4<f32> {
    let t = vec4<u32>(textureLoad(src_tex, vec2<i32>(pos.xy), 0) + vec4<f32>(0.5));
    let c = select(t.rgb & vec3<u32>(255u), (t.rgb & vec3<u32>(31u)) << vec3<u32>(3u), SUMS16);
    return vec4<f32>(vec3<f32>(c), f32(t.a & 255u)) / 255.0;
}

// ---- The lean programs. One pipeline per combination of what a shape's setup turns on: everything fs() asks the setup at run time is a constant here (LEAN_*, feat_of in
// hwdraw.cpp), the few numbers left come with the vertices (vs_lean) and not from `setups` for every pixel, and a texel's place in its page is worked out instead of looked
// up. The arithmetic is that of shade(), to the bit. Wrap-around sums stay with the full program. (The idea is celosia-nx's lean shaders; the code is not.)
override LEAN_FLAGS: u32 = 0u;  // setup word 0: F_TME, F_FGE, F_FST, F_ATE, F_TCC, F_BILINEAR, F_AEM
override LEAN_PSM: u32 = 0u;  // the texture's format: 00 01 02 0A 13 14 1B 24 2C
override LEAN_CLUT16: bool = false;  // its palette holds 16-bit colours
override LEAN_WRAP_U: u32 = 0u;
override LEAN_WRAP_V: u32 = 0u;
override LEAN_TFX: u32 = 0u;
override LEAN_ATST: u32 = 0u;
override LEAN_AFAIL: u32 = 0u;
override LEAN_SPRITE: bool = false;  // above scale 1: the texture coordinates follow place_texel
override LEAN_PICTURE: bool = false;  // the texture is the picture bound as src_tex; texels past its edge come from memory
override LEAN_UPSCALED: bool = false;  // above scale 1: it was drawn at the scale
override LEAN_COPY: bool = false;  // above scale 1: a sprite that may be a copy at almost one to one (place_texel decides)
override LEAN_MERGE: bool = false;  // a partial frame mask
override LEAN_FRAME16: bool = false;  // LEAN_MERGE: on a 16-bit picture

struct LOut {
    @builtin(position) pos: vec4<f32>,
    @location(0) col: vec4<f32>,
    @location(1) st: vec4<f32>,  // s, t, q, fog
    @location(2) @interpolate(flat) tex: vec4<u32>,  // memory base; pages per row, log2 width << 8, log2 height << 12, alpha output << 16, full colours << 17; first palette entry; TA0, TA1, AREF, FIX
    @location(3) @interpolate(flat) more: vec4<u32>,  // region words 18 and 19, fog colour, frame mask
    @location(4) @interpolate(flat) box: vec2<u32>,
}

@vertex
fn vs_lean(v: VIn) -> LOut {
    var o: LOut;
    let half = 0.5 / f32(SCALE);
    o.pos = vec4<f32>((v.pos.x + half) / view.x * 2.0 - 1.0, 1.0 - (v.pos.y + half) / view.y * 2.0, v.z, 1.0);
    o.col = v.col;
    o.st = vec4<f32>(v.st, v.fog);
    o.box = v.box;
    let b = v.si * STRIDE;
    let psm = setups[b + 14u];
    var cbase = setups[b + 22u] * CLUT_ENTRIES;
    if (psm == 0x14u || psm == 0x24u || psm == 0x2Cu) {
        cbase += (setups[b + 17u] & 15u) * 16u;
    }
    o.tex = vec4<u32>(setups[b + 25u], setups[b + 26u] | ((setups[b + 15u] & 0xFu) << 8u) | (((setups[b + 15u] >> 8u) & 0xFu) << 12u) | ((setups[b + 40u] & 1u) << 16u) | (((setups[b + 41u] >> 3u) & 1u) << 17u), cbase,
                      (setups[b + 20u] & 0xFFFFu) | ((setups[b + 8u] & 0xFFu) << 16u) | ((setups[b + 9u] & 0xFFu) << 24u));
    o.more = vec4<u32>(setups[b + 18u], setups[b + 19u], setups[b + 21u], setups[b + 4u]);
    return o;
}

// The place of a texel in its page (bytes; half bytes for format 14) is the exclusive or of a part that depends on x and one that depends on y: the tables of gs.cpp, bit by bit.
fn lean_column(x: u32) -> u32 {
    if (LEAN_PSM == 0x13u) {
        return ((x & 0x8u) >> 2u) ^ ((x & 0x1u) << 2u) ^ ((x & 0x6u) << 3u) ^ ((x & 0x10u) << 4u) ^ ((x & 0x20u) << 5u) ^ ((x & 0x40u) << 6u);
    }
    if (LEAN_PSM == 0x14u) {
        return ((x & 0x18u) >> 2u) ^ ((x & 0x1u) << 3u) ^ ((x & 0x6u) << 4u) ^ ((x & 0x20u) << 5u) ^ ((x & 0x40u) << 6u);
    }
    if (LEAN_PSM == 0x02u) {
        return ((x & 0x8u) >> 2u) ^ ((x & 0x1u) << 2u) ^ ((x & 0x6u) << 3u) ^ ((x & 0x10u) << 5u) ^ ((x & 0x20u) << 6u);
    }
    if (LEAN_PSM == 0x0Au) {
        return ((x & 0x8u) >> 2u) ^ ((x & 0x1u) << 2u) ^ ((x & 0x6u) << 3u) ^ ((x & 0x10u) << 5u) ^ ((x & 0x20u) << 7u);
    }
    return ((x & 0x1u) << 2u) ^ ((x & 0x6u) << 3u) ^ ((x & 0x8u) << 5u) ^ ((x & 0x10u) << 6u) ^ ((x & 0x20u) << 7u);
}

fn lean_row(y: u32) -> u32 {
    if (LEAN_PSM == 0x13u) {
        return ((y & 0x2u) >> 1u) ^ ((y & 0x5u) << 3u) ^ ((y & 0xeu) << 4u) ^ ((y & 0x10u) << 5u) ^ ((y & 0x20u) << 6u);
    }
    if (LEAN_PSM == 0x14u) {
        return ((y & 0x2u) >> 1u) ^ ((y & 0x5u) << 4u) ^ ((y & 0x1eu) << 5u) ^ ((y & 0x20u) << 6u) ^ ((y & 0x40u) << 7u);
    }
    if (LEAN_PSM == 0x02u) {
        return ((y & 0x1u) << 3u) ^ ((y & 0xeu) << 5u) ^ ((y & 0x10u) << 6u) ^ ((y & 0x20u) << 7u);
    }
    if (LEAN_PSM == 0x0Au) {
        return ((y & 0x1u) << 3u) ^ ((y & 0x2eu) << 5u) ^ ((y & 0x10u) << 7u);
    }
    return ((y & 0x1u) << 3u) ^ ((y & 0x6u) << 5u) ^ ((y & 0x8u) << 6u) ^ ((y & 0x10u) << 7u);
}

fn lean_page_x(x: u32) -> u32 {
    if (LEAN_PSM == 0x13u || LEAN_PSM == 0x14u) {
        return (x >> 7u) * 8192u;
    }
    return (x >> 6u) * 8192u;
}

fn lean_page_y(in: LOut, y: u32) -> u32 {
    var phs = 5u;
    if (LEAN_PSM == 0x14u) {
        phs = 7u;
    } else if (LEAN_PSM == 0x02u || LEAN_PSM == 0x0Au || LEAN_PSM == 0x13u) {
        phs = 6u;
    }
    return in.tex.x + (y >> phs) * (in.tex.y & 0xFFu) * 8192u;
}

fn lean_raw(page: u32, n: u32) -> u32 {
    if (LEAN_PSM == 0x14u) {
        let a = page + (n >> 1u);
        return (vram[((a & 0x3FFFFFu) >> 2u) * SCALE * SCALE + sample_k] >> ((a & 3u) * 8u + (n & 1u) * 4u)) & 0xFu;
    }
    let a = page + n;
    let w = vram[((a & 0x3FFFFFu) >> 2u) * SCALE * SCALE + sample_k];
    if (LEAN_PSM == 0x13u) {
        return (w >> ((a & 3u) * 8u)) & 0xFFu;
    }
    if (LEAN_PSM == 0x02u || LEAN_PSM == 0x0Au) {
        return (w >> ((a & 2u) * 8u)) & 0xFFFFu;
    }
    if (LEAN_PSM == 0x1Bu) {
        return w >> 24u;
    }
    if (LEAN_PSM == 0x24u) {
        return (w >> 24u) & 0xFu;
    }
    if (LEAN_PSM == 0x2Cu) {
        return w >> 28u;
    }
    return w;
}

fn lean_expand16(c: u32, in: LOut) -> u32 {
    var a = in.tex.w & 0xFFu;
    if ((c & 0x8000u) != 0u) {
        a = (in.tex.w >> 8u) & 0xFFu;
    } else if ((LEAN_FLAGS & F_AEM) != 0u && (c & 0x7FFFu) == 0u) {
        a = 0u;
    }
    return ((c & 0x1Fu) << 3u) | ((c & 0x3E0u) << 6u) | ((c & 0x7C00u) << 9u) | (a << 24u);
}

fn lean_colour(raw: u32, in: LOut) -> vec4<f32> {
    var c = raw;
    if (LEAN_PSM >= 0x13u) {
        c = clut[in.tex.z + raw];
        if (LEAN_CLUT16) {
            c = lean_expand16(c, in);
        }
    } else if (LEAN_PSM == 0x02u || LEAN_PSM == 0x0Au) {
        c = lean_expand16(raw, in);
    } else if (LEAN_PSM == 0x01u) {
        var a = in.tex.w & 0xFFu;
        if ((LEAN_FLAGS & F_AEM) != 0u && (raw & 0xFFFFFFu) == 0u) {
            a = 0u;
        }
        c = (raw & 0xFFFFFFu) | (a << 24u);
    }
    return unpack(c);
}

// A texel of the picture bound as src_tex, from its four channels (target_raw and convert in one).
fn lean_picture(at: vec2<u32>, in: LOut) -> vec4<f32> {
    let c = vec4<u32>(textureLoad(src_tex, vec2<i32>(at), 0) * 255.0 + vec4<f32>(0.5));
    if (LEAN_PSM == 0x02u || LEAN_PSM == 0x0Au) {
        if (full_colours) {
            return full_texel16(c, in.tex.w & 0xFFu, (in.tex.w >> 8u) & 0xFFu, (LEAN_FLAGS & F_AEM) != 0u);
        }
        let rgb = c.rgb & vec3<u32>(0xF8u);
        var a = in.tex.w & 0xFFu;
        if (c.a >= 128u) {
            a = (in.tex.w >> 8u) & 0xFFu;
        } else if ((LEAN_FLAGS & F_AEM) != 0u && (rgb.r | rgb.g | rgb.b) == 0u) {
            a = 0u;
        }
        return vec4<f32>(vec4<u32>(rgb, a));
    }
    if (LEAN_PSM == 0x01u) {
        var a = in.tex.w & 0xFFu;
        if ((LEAN_FLAGS & F_AEM) != 0u && (c.r | c.g | c.b) == 0u) {
            a = 0u;
        }
        return vec4<f32>(vec4<u32>(c.rgb, a));
    }
    if (LEAN_PSM == 0x1Bu) {
        return lean_colour(c.a, in);
    }
    if (LEAN_PSM == 0x24u) {
        return lean_colour(c.a & 15u, in);
    }
    if (LEAN_PSM == 0x2Cu) {
        return lean_colour(c.a >> 4u, in);
    }
    return vec4<f32>(c);
}

// The texel x, y at sample k of its pixel: from the picture (as target_texel), or from memory.
fn lean_at(in: LOut, x: u32, y: u32, k: u32) -> vec4<f32> {
    if (LEAN_PICTURE) {
        let d = textureDimensions(src_tex) / SCALE;
        var p = vec2<u32>(x, y);
        if (x >= d.x) {
            let past = x / d.x;
            p = vec2<u32>(x - past * d.x, y + past * select(32u, 64u, LEAN_PSM == 0x02u || LEAN_PSM == 0x0Au));
        }
        if (p.y < d.y) {
            return lean_picture(p * SCALE + vec2<u32>(k % SCALE, k / SCALE), in);
        }
    }
    let was = sample_k;
    sample_k = k;
    let raw = lean_raw(lean_page_x(x) + lean_page_y(in, y), lean_column(x) ^ lean_row(y));
    sample_k = was;
    return lean_colour(raw, in);
}

// The texel and the sample of it at a position in samples, on one axis.
fn lean_sample(h: i32, size: i32, m: u32, mn: u32, mx: u32) -> vec2<u32> {
    let n = i32(SCALE);
    let t = select(h / n, (h - n + 1) / n, h < 0);
    return vec2<u32>(u32(wrap_coord(t, size, m, mn, mx)), u32(h - t * n));
}

fn lean_tap(in: LOut, size: vec2<i32>, mn: vec2<u32>, mx: vec2<u32>, h: vec2<i32>) -> vec4<f32> {
    let x = lean_sample(h.x, size.x, LEAN_WRAP_U, mn.x, mx.x);
    let y = lean_sample(h.y, size.y, LEAN_WRAP_V, mn.y, mx.y);
    return lean_at(in, x.x, y.x, y.y * SCALE + x.y);
}

fn lean_texel(in: LOut, uv_in: vec2<f32>) -> vec4<f32> {
    let uv = uv_in;
    let size = vec2<i32>(i32(1u << ((in.tex.y >> 8u) & 0xFu)), i32(1u << ((in.tex.y >> 12u) & 0xFu)));
    let mn = vec2<u32>(in.more.x & 0xFFFFu, in.more.y & 0xFFFFu);
    let mx = vec2<u32>(in.more.x >> 16u, in.more.y >> 16u);
    if (SCALE > 1u && LEAN_COPY && rt_copy) {  // copy_texel
        if ((LEAN_FLAGS & F_BILINEAR) == 0u) {
            return lean_tap(in, size, mn, mx, vec2<i32>(floor(uv * f32(SCALE))));
        }
        let n = i32(SCALE);
        let at = uv * f32(SCALE) - 0.5;
        let h = vec2<i32>(floor(at));
        let fr = at - vec2<f32>(h);
        var acc = vec4<f32>(0.0);
        for (var j = 1 - n; j <= n; j = j + 1) {
            for (var i = 1 - n; i <= n; i = i + 1) {
                acc = acc + copy_weight(i, fr.x) * copy_weight(j, fr.y) * lean_tap(in, size, mn, mx, h + vec2<i32>(i, j));
            }
        }
        return floor(clamp(acc / f32(n * n * n * n) + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
    }
    if (SCALE > 1u && LEAN_UPSCALED && (LEAN_FLAGS & F_BILINEAR) != 0u) {  // between the picture's own samples
        let at = uv * f32(SCALE) - 0.5;
        let h = vec2<i32>(floor(at));
        let fr = at - vec2<f32>(h);
        let top = mix(lean_tap(in, size, mn, mx, h), lean_tap(in, size, mn, mx, h + vec2<i32>(1, 0)), fr.x);
        let bottom = mix(lean_tap(in, size, mn, mx, h + vec2<i32>(0, 1)), lean_tap(in, size, mn, mx, h + vec2<i32>(1, 1)), fr.x);
        return floor(clamp(mix(top, bottom, fr.y) + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
    }
    if ((LEAN_FLAGS & F_BILINEAR) == 0u) {
        let x = u32(wrap_coord(i32(floor(uv.x + 0.0003)), size.x, LEAN_WRAP_U, mn.x, mx.x));
        let y = u32(wrap_coord(i32(floor(uv.y + 0.0003)), size.y, LEAN_WRAP_V, mn.y, mx.y));
        return lean_at(in, x, y, sample_k);
    }
    let at = uv - vec2<f32>(0.5);
    let c0 = vec2<i32>(floor(at));
    let xa = u32(wrap_coord(c0.x, size.x, LEAN_WRAP_U, mn.x, mx.x));
    let xb = u32(wrap_coord(c0.x + 1, size.x, LEAN_WRAP_U, mn.x, mx.x));
    let ya = u32(wrap_coord(c0.y, size.y, LEAN_WRAP_V, mn.y, mx.y));
    let yb = u32(wrap_coord(c0.y + 1, size.y, LEAN_WRAP_V, mn.y, mx.y));
    var fr = at - vec2<f32>(c0);
    if (SCALE > 1u && LEAN_SPRITE && sharp_sprite) {
        fr = vec2<f32>(sharpen(fr.x), sharpen(fr.y));
    }
    if (LEAN_PICTURE) {
        let over = mix(lean_at(in, xa, ya, sample_k), lean_at(in, xb, ya, sample_k), fr.x);
        let under = mix(lean_at(in, xa, yb, sample_k), lean_at(in, xb, yb, sample_k), fr.x);
        return floor(clamp(mix(over, under, fr.y) + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
    }
    let pxa = lean_page_x(xa);
    let pxb = lean_page_x(xb);
    let pya = lean_page_y(in, ya);
    let pyb = lean_page_y(in, yb);
    let cxa = lean_column(xa);
    let cxb = lean_column(xb);
    let rya = lean_row(ya);
    let ryb = lean_row(yb);
    let r00 = lean_raw(pxa + pya, cxa ^ rya);
    let r10 = lean_raw(pxb + pya, cxb ^ rya);
    let r01 = lean_raw(pxa + pyb, cxa ^ ryb);
    let r11 = lean_raw(pxb + pyb, cxb ^ ryb);
    let top = mix(lean_colour(r00, in), lean_colour(r10, in), fr.x);
    let bottom = mix(lean_colour(r01, in), lean_colour(r11, in), fr.x);
    return floor(clamp(mix(top, bottom, fr.y) + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
}

fn lean_shade(in: LOut, dx: vec2<f32>, dy: vec2<f32>) -> Shaded {
    full_colours = ((in.tex.y >> 17u) & 1u) != 0u;
    if (SCALE > 1u) {
        let n = vec2<u32>(in.pos.xy) % SCALE;
        sample_k = n.y * SCALE + n.x;
        upscaled_source = LEAN_UPSCALED;
    }
    var c = vec4<i32>(in.col + vec4<f32>(0.001));
    if ((LEAN_FLAGS & F_TME) != 0u) {
        let size = vec2<f32>(f32(1u << ((in.tex.y >> 8u) & 0xFu)), f32(1u << ((in.tex.y >> 12u) & 0xFu)));
        var uv: vec2<f32>;
        var q = 1.0;
        if ((LEAN_FLAGS & F_FST) != 0u) {
            uv = in.st.xy / 16.0;
        } else {
            q = select(in.st.z, 1.0, in.st.z == 0.0);
            uv = in.st.xy / q * size;
        }
        if (SCALE > 1u && LEAN_SPRITE) {
            var step = vec2<f32>(dx.x, dy.y) * f32(SCALE);
            if ((LEAN_FLAGS & F_FST) != 0u) {
                step = step / 16.0;
            } else {
                step = step / q * size;
            }
            var v: VOut;
            v.pos = in.pos;
            v.box = in.box;
            uv = place_texel(v, uv, step, (LEAN_FLAGS & F_BILINEAR) != 0u, LEAN_PSM <= 2u || LEAN_PSM == 0x0Au);
        }
        let t = vec4<i32>(lean_texel(in, uv));
        let tcc = (LEAN_FLAGS & F_TCC) != 0u;
        if (LEAN_TFX == 1u) {
            c = vec4<i32>(t.rgb, select(c.a, t.a, tcc));
        } else {
            var rgb = (t.rgb * c.rgb) >> vec3<u32>(7u);
            var a = c.a;
            if (LEAN_TFX == 0u) {
                if (tcc) {
                    a = clamp((t.a * c.a) >> 7u, 0, 255);
                }
            } else {
                rgb = rgb + vec3<i32>(c.a);
                if (tcc) {
                    a = select(t.a, clamp(t.a + c.a, 0, 255), LEAN_TFX == 2u);
                }
            }
            c = vec4<i32>(clamp(rgb, vec3<i32>(0), vec3<i32>(255)), a);
        }
    }
    if ((LEAN_FLAGS & F_FGE) != 0u) {
        let f = i32(in.st.w + 0.001);
        let fc = vec3<i32>(vec3<u32>(in.more.z & 0xFFu, (in.more.z >> 8u) & 0xFFu, (in.more.z >> 16u) & 0xFFu));
        c = vec4<i32>((f * c.rgb + (255 - f) * fc) >> vec3<u32>(8u), c.a);
    }
    let a = c.a;
    var keep_alpha = false;
    if ((LEAN_FLAGS & F_ATE) != 0u) {
        let aref = i32((in.tex.w >> 16u) & 0xFFu);
        var ok = a != aref;
        if (LEAN_ATST == 0u) {
            ok = false;
        } else if (LEAN_ATST == 1u) {
            ok = true;
        } else if (LEAN_ATST == 2u) {
            ok = a < aref;
        } else if (LEAN_ATST == 3u) {
            ok = a <= aref;
        } else if (LEAN_ATST == 4u) {
            ok = a == aref;
        } else if (LEAN_ATST == 5u) {
            ok = a >= aref;
        } else if (LEAN_ATST == 6u) {
            ok = a > aref;
        }
        if (!ok) {
            keep_alpha = LEAN_AFAIL == 3u;
            if (DEPTH_ONLY) {
                if (LEAN_AFAIL != 2u) {
                    discard;
                }
            } else if (ALPHA_ONLY) {
                if (LEAN_AFAIL != 1u) {
                    discard;
                }
            } else if (LEAN_AFAIL == 0u || (LEAN_AFAIL == 2u && LEAN_ATST != 0u)) {
                discard;
            }
        }
    }
    return finish(c.r, c.g, c.b, a, i32(in.tex.w >> 24u), false, keep_alpha);
}

@fragment
fn fs_lean(in: LOut) -> @location(0) vec4<f32> {
    let s = lean_shade(in, dpdx(in.st.xy), dpdy(in.st.xy));
    let c = vec4<f32>(s.rgb, select(s.alpha, s.factor, ((in.tex.y >> 16u) & 1u) != 0u && !ALPHA_ONLY));
    if (LEAN_MERGE) {
        return merge_masked(in.pos.xy, c, in.more.w, LEAN_FRAME16 && !full_colours);
    }
    return c;
}

//DUAL_BEGIN
// Dual-source blending: output 0 is colour and the RAW alpha, output 1 is the card's blend factor in its three colour channels and the
// "alpha is written" factor in its alpha channel (1 = new alpha, 0 = keep the old one: a pixel that failed an alpha test whose failure mode keeps the alpha).
// The pipeline blends colour with Src1 / OneMinusSrc1 and alpha with Src1Alpha / OneMinusSrc1Alpha, so one draw does what the fallback needs two for.
struct DualOut {
    @location(0) @blend_src(0) c: vec4<f32>,
    @location(0) @blend_src(1) f: vec4<f32>,
}

@fragment
fn fs_dual(in: VOut) -> DualOut {
    let s = shade(in, dpdx(in.st.xy), dpdy(in.st.xy));
    var o: DualOut;
    o.c = vec4<f32>(s.rgb, s.alpha);
    o.f = vec4<f32>(s.factor, s.factor, s.factor, s.awrite);
    return o;
}

@fragment
fn fs_lean_dual(in: LOut) -> DualOut {
    let s = lean_shade(in, dpdx(in.st.xy), dpdy(in.st.xy));
    var o: DualOut;
    o.c = vec4<f32>(s.rgb, s.alpha);
    o.f = vec4<f32>(s.factor, s.factor, s.factor, s.awrite);
    return o;
}
//DUAL_END

// ---- the depth of a target loaded from graphics memory. A depth texture cannot be written by a compute shader, so a full-screen
// triangle (cut to the wanted rectangle by the scissor) writes the depth the chip's memory holds, 24 bits as the card's float (exact: 24 bits fit in a float).
// The format words of the depth buffer (base, pages per row, table, bits, mask) are in the setup record whose number is in view.z (a float, exact below 2^24).
@vertex
fn vs_full(@builtin(vertex_index) i: u32) -> @builtin(position) vec4<f32> {
    let p = vec2<f32>(f32((i << 1u) & 2u), f32(i & 2u));
    return vec4<f32>(p * 2.0 - vec2<f32>(1.0, 1.0), 0.0, 1.0);
}

@fragment
fn fs_load_z(@builtin(position) pos: vec4<f32>) -> @builtin(frag_depth) f32 {
    let b = u32(view.z + 0.5) * STRIDE;
    var t: Tex;
    t.tf = Fmt(setups[b + 35u], setups[b + 36u], setups[b + 37u], setups[b + 38u], setups[b + 39u]);
    let at = vec2<u32>(pos.xy);
    sample_k = (at.y % SCALE) * SCALE + at.x % SCALE;
    let raw = raw_axes(t, axis_x(t, at.x / SCALE), axis_y(t, at.y / SCALE));
    if (setups[b + 6u] == 0x30u) {
        return f32(raw) / 4294967296.0;  // the low bits of large depths are rounded
    }
    return f32(raw & 0xFFFFFFu) / 16777216.0;
}
