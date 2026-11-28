// gs.wgsl translated to GLSL for uam/deko3d (D0 spike, DEKO-PLAN.md).
// Shared chunk: assemble.py prepends the #version line and the baked
// defines (SCALE, TILE, SHARP, EXPLICIT_FMA, HAS_MIP), then this chunk,
// then one entry-point body. Comments from the WGSL are kept verbatim.

#ifndef LITE
#define LITE false
#endif
#ifndef TCACHE
#define TCACHE false
#endif
// LITE (raster_lite): frame PSMCT32 only; DATE, DATM, ATE, PABE, FBA, AEM never set (gpu.cpp picks it per batch).
const uint LITE_OFF = 0x95C0u;

// The eight painter buffers, same slots as the WGSL group (Strand A 2.1).
// Unnamed blocks: the member names are the WGSL names.
layout(std430, binding = 0) coherent buffer VramBuf { uint vram[]; };
layout(std430, binding = 1) readonly buffer TablesBuf { uint tables[]; };
layout(std430, binding = 2) readonly buffer ParamsBuf { uint params_words[]; };
layout(std430, binding = 3) readonly buffer DataBuf { uint data[]; };
layout(std430, binding = 4) buffer ClutBuf { uint clut[]; };
layout(std430, binding = 5) buffer ScratchBuf { uint scratch[]; };
layout(std430, binding = 6) readonly buffer CacheBuf { uint cache[]; };
layout(std430, binding = 7) buffer DecodedBuf { uint decoded[]; };

// The params record index for this dispatch (plan Decision 3: the WGSL
// dynamic uniform offset becomes an indexed SSBO plus this uniform).
layout(std140, binding = 0) uniform Dispatch { uint param_index; };

uint prm(uint i) {
    return params_words[param_index * 64u + i];
}

// GLSL has no atomicLoad/atomicStore builtins; these keep every vram
// access atomic, as in the WGSL (Strand A 4.2.1).
uint vram_load(uint i) { return vram[i]; }  // na: coherent plain load (was atomicAdd(.., 0))
void vram_store(uint i, uint v) { vram[i] = v; }  // na: coherent plain store (was atomicExchange)
// TCACHE: one frame word and one depth word per invocation, written back by tc_flush() (end of the tile walk).
uint fc_w = 0xFFFFFFFFu, fc_v = 0u, zc_w = 0xFFFFFFFFu, zc_v = 0u;
bool fc_d = false, zc_d = false;
void fc_flush() { if (fc_d) { vram_store(fc_w, fc_v); fc_d = false; } }
void zc_flush() { if (zc_d) { vram_store(zc_w, zc_v); zc_d = false; } }
uint fc_load(uint w) { if (w != fc_w) { fc_flush(); fc_w = w; fc_v = vram_load(w); } return fc_v; }
uint zc_load(uint w) { if (w != zc_w) { zc_flush(); zc_w = w; zc_v = vram_load(w); } return zc_v; }
void tc_flush() { fc_flush(); zc_flush(); }

struct Loc {
    uint word;
    uint shift;
    uint mask;
};

struct Fmt {
    uint base;
    uint per_row;
    uint table;
    uint bits;
    uint mask;
};

struct Setup {
    uint flags;
    uint fbp;
    uint fbw;
    uint fpsm;
    uint fbmsk;
    uint zbp;
    uint zpsm;
    uint modes;
    uint aref;
    uint fix;
    int scax0;
    int scax1;
    int scay0;
    int scay1;
    uint tbp;
    uint tbw;
    uint tpsm;
    uint tw;
    uint th;
    uint cpsm;
    uint csa;
    uint minu;
    uint maxu;
    uint minv;
    uint maxv;
    uint ta0;
    uint ta1;
    uint fogcol;
    uint clut;
    uint zmax;
    uint dec;
    Fmt tf;
    Fmt ff;
    Fmt zf;
    // Mipmapping (make_mip in gpu.cpp, docs/mipmap.md): 0 when the texture is sampled as before, else TEX1's fields; `mip_at` is where the
    // setup's table entry starts (word 0 is `mip`, words 1 to 6 the base pointer and buffer width of levels 1 to 6).
    uint mip;
    uint mip_at;
};

struct Attr {
    float r;
    float g;
    float b;
    float a;
    float s;
    float t;
    float q;
    float f;
    uint z;
};

struct Pick {
    uint level;
    float frac;
    uint linear;
};

// The WGSL var<private> globals, hoisted (GLSL needs declarations before
// use; WGSL does not care about order).
uint snapshot_lo = 0u;
uint snapshot_hi = 0u;
// A sprite that copies a rendered picture (a colour or depth format) at almost 1:1 but not exactly, with a slight zoom or a
// fractional offset, reads it on the inner-resolution grid (rt_copy, set per pixel in shade_at): texel X / SCALE and sub-sample
// X % SCALE on each axis. Read on the console's grid with the output pixel's own sub-sample, such a copy lands up to one console
// pixel off at SCALE > 1, and the picture blended over the frame draws a blocky fringe around everything with contrast. Digital
// Devil Saga blends the last frame, 0.2 % larger and half a pixel off, over each new one (an afterimage glow); exact 1:1 copies
// are unchanged.
// D4 shader-source port, L5: the three sampling bools ride in one flags word (the ca2_sflags pattern), so one
// register instead of three spans the texture peak's front edge. Same values, set and read at the same points.
// (WGSL port: the same g_smpflags word with select() set/clear and the same accessor names.)
uint g_smpflags = 0u;
const uint SF_RTCOPY = 1u;
const uint SF_SHARP = 2u;
const uint SF_UPSCALED = 4u;
bool rt_copy() { return (g_smpflags & SF_RTCOPY) != 0u; }
bool sharp_sprite() { return (g_smpflags & SF_SHARP) != 0u; }
bool upscaled_source() { return (g_smpflags & SF_UPSCALED) != 0u; }
// D4 shader-source port, L3: no carried pixel places. The frame and depth places are derived in plot() at their
// use clusters from the staged record's format words (R_ff / R_zf below) instead of being worked out in the
// walk at a set-up change and carried across the whole span; addr() is deterministic integer arithmetic on
// the same words, so every derived place is bit-identical to the carried one. (WGSL port: addr(s.ff, ...) /
// addr(s.zf, ...) at the same sites; the register saving is a property of this layer.)

// S7 C-A (D4-S7-DESIGN.md section 4): the register diet. The set-up's word offset in the data buffer, worked out when the set-up
// changes (the walk keeps it beside the hot struct below); the cold fields of the record are read through it at the point of use.
// The current set-up's mipmap table place likewise (0xFFFFFFFF when the batch carries no table for it): the mip words are cold
// too, and mip_word() below reads the first of them where it is wanted instead of carrying it in the set-up struct.
uint cur_mip_at = 0xFFFFFFFFu;

// The hot half of Setup: the fields every step of the walk touches (flags, modes, zmax, fbmsk, the scissor, the texture format's
// five words, tw/th, tpsm, dec, the wrap region, the clut base -- 22 words where Setup carries 47). It goes by value where Setup
// went before; the rest of the record stays in the data buffer. Every value in it is the same word load_setup read, from the
// same record word, with the same unpacking: only where the value lives changes, which no arithmetic below can observe.
struct Hot {
    uint flags;
    uint modes;
    uint zmax;
    uint fbmsk;
    int scax0;
    int scax1;
    int scay0;
    int scay1;
    Fmt tf;
    uint tw;
    uint th;
    uint tpsm;
    uint dec;
    uint minu;
    uint maxu;
    uint minv;
    uint maxv;
    uint clut;
};

// The cold fields, loaded at the point of use from the set-up's record (the word offsets are load_setup's).
uint fpsm_of(uint soff) { return data[soff + 3u]; }
uint aref_of(uint soff) { return data[soff + 8u]; }
uint fix_of(uint soff) { return data[soff + 9u]; }
uint cpsm_of(uint soff) { return data[soff + 16u]; }
uint csa_of(uint soff) { return data[soff + 17u]; }
uint ta0_of(uint soff) { return data[soff + 20u] & 0xFFu; }
uint ta1_of(uint soff) { return (data[soff + 20u] >> 8u) & 0xFFu; }
uint fogcol_of(uint soff) { return data[soff + 21u]; }

// The current set-up's first mipmap word (make_mip's word 0), or 0 when the batch carries no mipmap table for it: what the walk
// used to store in the set-up struct, read at the point of use instead.
uint mip_word() {
    return cur_mip_at != 0xFFFFFFFFu ? data[cur_mip_at] : 0u;
}

// S7 C-A iteration 2 (D4-S7-CA2-BUILD.md): iteration 1's point-of-use loads from the data buffer were re-hoisted by the
// compiler into the very live ranges the diet removed (its compiled code carries twice production's load count), so below
// plot() the set-up stops travelling in registers at all. The walk stages the whole record -- and the mipmap table's
// words -- into workgroup shared memory when the set-up changes (the set-up sequence is the same for the whole
// workgroup: every thread in a tile walks the same list), and plot() and everything it calls read each field from the
// shared copy at the point of use, through the R_ accessors below: the same record words and unpacking load_setup used,
// but a shared load exists in a register only from its use cluster to its last use, and the compiler cannot promote it
// across the barrier that guards the next set-up change. shade_at and the walk keep iteration 1's (soff, Hot) plumbing:
// the ablation table priced the span above plot() at nothing, so it is not re-plumbed.
shared uint ca2_rec[48];

// S7 C-A3 (D4-S7-CA3-BUILD.md): the addressing-geometry words -- the frame format (word 3), the decoded-place
// word (24) and the texture format's five words (25-29) -- are the one class the staged copy is not trusted
// with: on hardware they reached plot wrong for the single-setup present blit while every other field the
// copy serves rendered correctly, and in production and iteration 1, both clean on that class, these words
// reached plot from the data buffer. So the walk loads them from the record itself at a set-up change, into
// registers it carries beside the Hot, and the accessors for these words read Geo. The staged copy still
// serves the other 33 words at the point of use, exactly as C-A2 left them.
struct Geo {
    uint fpsm;
    uint dec;
    Fmt tf;
};

Geo g_geo;

Geo load_geo(uint soff) {
    Geo g;
    g.fpsm = data[soff + 3u];
    g.dec = data[soff + 24u];
    g.tf = Fmt(data[soff + 25u], data[soff + 26u], data[soff + 27u], data[soff + 28u], data[soff + 29u]);
    return g;
}

// The record's fields, read from the shared copy (the word offsets are load_setup's).
uint R_flags() { return ca2_rec[0]; }
uint R_fpsm() { return LITE ? 0u : g_geo.fpsm; }
uint R_fbmsk() { return ca2_rec[4]; }
uint R_aref() { return ca2_rec[8]; }
uint R_fix() { return ca2_rec[9]; }
int R_scax0() { return int(ca2_rec[10] & 0xFFFFu); }
int R_scax1() { return int(ca2_rec[10] >> 16u); }
int R_scay0() { return int(ca2_rec[11] & 0xFFFFu); }
int R_scay1() { return int(ca2_rec[11] >> 16u); }
uint R_tpsm() { return ca2_rec[14]; }
uint R_tw() { return ca2_rec[15] & 0xFFu; }
uint R_th() { return ca2_rec[15] >> 8u; }
uint R_cpsm() { return ca2_rec[16]; }
uint R_csa() { return ca2_rec[17]; }
uint R_minu() { return ca2_rec[18] & 0xFFFFu; }
uint R_maxu() { return ca2_rec[18] >> 16u; }
uint R_minv() { return ca2_rec[19] & 0xFFFFu; }
uint R_maxv() { return ca2_rec[19] >> 16u; }
uint R_ta0() { return ca2_rec[20] & 0xFFu; }
uint R_ta1() { return (ca2_rec[20] >> 8u) & 0xFFu; }
uint R_fogcol() { return ca2_rec[21]; }
uint R_clut() { return ca2_rec[22]; }
uint R_zmax() { return ca2_rec[23]; }
uint R_dec() { return g_geo.dec; }
uint R_tfbase() { return g_geo.tf.base; }
uint R_tfperrow() { return g_geo.tf.per_row; }
uint R_tfbits() { return g_geo.tf.bits; }
uint R_tfmask() { return g_geo.tf.mask; }
Fmt R_tf() { return g_geo.tf; }
Fmt R_ff() { return Fmt(ca2_rec[30], ca2_rec[31], ca2_rec[32], ca2_rec[33], ca2_rec[34]); }
Fmt R_zf() { return Fmt(ca2_rec[35], ca2_rec[36], ca2_rec[37], ca2_rec[38], ca2_rec[39]); }

bool hasR(uint f) {
    if (LITE && (f & LITE_OFF) != 0u) return false;
    return (ca2_rec[0] & f) != 0u;
}

uint modeR(uint shift, uint bits) {
    return (ca2_rec[7] >> shift) & ((1u << bits) - 1u);
}

// The flags the texture subtree sees while sampling. Production's level loop mutates a copy of the set-up (base.flags)
// for the bilinear override the pick implies, and only sample_tex/sample_scaled observe the copy; plot() therefore sets
// this global from the record before its level loop, with the override applied, and the two sampling readers test it.
uint ca2_sflags = 0u;

bool hasS(uint f) {
    return (ca2_sflags & f) != 0u;
}

// A mip level's difference from its base set-up (level_setup): the fields that vary by level, held in registers only
// while that level is sampled. dec is not among them: a level is never the decoded copy, so the level readers take the
// sentinel for it (X_dec below).
struct Lev {
    bool on;
    uint tf_base;
    uint tf_per_row;
    uint tw;
    uint th;
    uint minu;
    uint maxu;
    uint minv;
    uint maxv;
};

Lev g_lev = Lev(false, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u);

// The level-sensitive fields: the level's value while a level above 0 is sampled, the shared record's otherwise.
uint X_tw() { return g_lev.on ? g_lev.tw : R_tw(); }
uint X_th() { return g_lev.on ? g_lev.th : R_th(); }
uint X_minu() { return g_lev.on ? g_lev.minu : R_minu(); }
uint X_maxu() { return g_lev.on ? g_lev.maxu : R_maxu(); }
uint X_minv() { return g_lev.on ? g_lev.minv : R_minv(); }
uint X_maxv() { return g_lev.on ? g_lev.maxv : R_maxv(); }
uint X_dec() { return g_lev.on ? 0xFFFFFFFFu : R_dec(); }
uint X_tfbase() { return g_lev.on ? g_lev.tf_base : R_tfbase(); }
uint X_tfperrow() { return g_lev.on ? g_lev.tf_per_row : R_tfperrow(); }

// load_hot's twin, reading the shared copy the walk staged: the Hot the walk and shade_at carry is built from the same
// words either way.
Hot load_hot_sh() {
    Hot s;
    s.flags = ca2_rec[0];
    s.fbmsk = ca2_rec[4];
    s.modes = ca2_rec[7];
    s.scax0 = int(ca2_rec[10] & 0xFFFFu);
    s.scax1 = int(ca2_rec[10] >> 16u);
    s.scay0 = int(ca2_rec[11] & 0xFFFFu);
    s.scay1 = int(ca2_rec[11] >> 16u);
    s.tpsm = ca2_rec[14];
    s.tw = ca2_rec[15] & 0xFFu;
    s.th = ca2_rec[15] >> 8u;
    s.minu = ca2_rec[18] & 0xFFFFu;
    s.maxu = ca2_rec[18] >> 16u;
    s.minv = ca2_rec[19] & 0xFFFFu;
    s.maxv = ca2_rec[19] >> 16u;
    s.clut = ca2_rec[22];
    s.zmax = ca2_rec[23];
    s.dec = ca2_rec[24];
    s.tf = Fmt(ca2_rec[25], ca2_rec[26], ca2_rec[27], ca2_rec[28], ca2_rec[29]);
    return s;
}

// Forward declarations for the definitions the WGSL orders after their
// first use (WGSL has no declaration order; GLSL does).
uint fetch(int xi, int yi, uint k);
uint fetch_at(uint x, uint y, uint k);
uint convert(uint raw);
uint blend4(uint c00, uint c10, uint c01, uint c11, float fx, float fy);

// Mipmap levels (docs/mipmap.md). The program that reads them takes about twice as long to translate on FXC (Direct3D 12 without DXC), so
// the host builds the draw program twice: HAS_MIP = false (plain, the one every draw without mipmap words uses, built at start) and
// HAS_MIP = true (built in the background, used by the batches that carry a mipmap table). With false every use below folds away.

// Where a*b+c is fused into one rounding differs between shader compilers: FXC and the graphics drivers fuse their own way and
// Microsoft's DXC another, which moved a colour or a texel position by the last bit on a few pixels (docs/speed.md, section DXC).
// With EXPLICIT_FMA the sums below are written as fma() in the order the other compilers' pictures show (checked by the memory
// fingerprint of two saved frames), so DXC draws the same picture. Without it the plain expressions stay as they always were.
float lerp1(float a, float b, float t) {
    if (EXPLICIT_FMA) {
        return fma(b - a, t, a);
    }
    return a + (b - a) * t;
}

vec4 lerp4(vec4 a, vec4 b, float t) {
    if (EXPLICIT_FMA) {
        return fma(b - a, vec4(t), a);
    }
    return a + (b - a) * t;
}

float bary1(float a, float b, float c, float w1, float w2) {
    if (EXPLICIT_FMA) {
        return fma(c - a, w2, fma(b - a, w1, a));
    }
    return a + (b - a) * w1 + (c - a) * w2;
}

vec4 bary4(vec4 a, vec4 b, vec4 c, float w1, float w2) {
    if (EXPLICIT_FMA) {
        return fma(c - a, vec4(w2), fma(b - a, vec4(w1), a));
    }
    return a + (b - a) * w1 + (c - a) * w2;
}

vec4 weighted4(vec4 a, vec4 b, vec4 c, float w0, float w1, float w2) {
    if (EXPLICIT_FMA) {
        return fma(c, vec4(w2), fma(a, vec4(w0), b * w1));
    }
    return a * w0 + b * w1 + c * w2;
}

vec4 weighted2(vec4 a, vec4 b, float t) {
    if (EXPLICIT_FMA) {
        return fma(b, vec4(t), a * (1.0 - t));
    }
    return a * (1.0 - t) + b * t;
}

float cross2(float a, float b, float c, float d) {
    if (EXPLICIT_FMA) {
        return fma(a, b, -(c * d));
    }
    return a * b - c * d;
}

float sum2(float a, float b, float w1, float w2) {
    if (EXPLICIT_FMA) {
        return fma(b, w2, a * w1);
    }
    return a * w1 + b * w2;
}

const uint PSMCT32 = 0x00u;
const uint PSMCT24 = 0x01u;
const uint PSMCT16 = 0x02u;
const uint PSMCT16S = 0x0Au;
const uint PSMT8 = 0x13u;
const uint PSMT4 = 0x14u;
const uint PSMT8H = 0x1Bu;
const uint PSMT4HL = 0x24u;
const uint PSMT4HH = 0x2Cu;
const uint PSMZ32 = 0x30u;
const uint PSMZ24 = 0x31u;
const uint PSMZ16 = 0x32u;
const uint PSMZ16S = 0x3Au;

const uint T_OFF32 = 0u;
const uint T_OFFZ32 = 2048u;
const uint T_OFF16 = 4096u;
const uint T_OFF16S = 8192u;
const uint T_OFFZ16 = 12288u;
const uint T_OFFZ16S = 16384u;
const uint T_OFF8 = 20480u;
const uint T_OFF4 = 28672u;

const uint CLUT_ENTRIES = 512u;

uint page_addr(uint bp, uint bw, uint x, uint y, uint pw, uint ph) {
    uint per_row = max(1u, bw * 64u / pw);
    return bp * 256u + ((x / pw) + (y / ph) * per_row) * 8192u;
}

Loc locate(uint psm, uint bp, uint bw, uint x, uint y) {
    uint a = 0u;
    uint shift = 0u;
    uint mask = 0xFFFFFFFFu;
    switch (psm) {
        case 0x30u: {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFFZ32 + (y & 31u) * 64u + (x & 63u)];
        } break;
        case 0x31u: {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFFZ32 + (y & 31u) * 64u + (x & 63u)];
            mask = 0xFFFFFFu;
        } break;
        case 0x01u: {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            mask = 0xFFFFFFu;
        } break;
        case 0x02u: {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFF16 + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        } break;
        case 0x0Au: {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFF16S + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        } break;
        case 0x32u: {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFFZ16 + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        } break;
        case 0x3Au: {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFFZ16S + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        } break;
        case 0x13u: {
            a = page_addr(bp, bw, x, y, 128u, 64u) + tables[T_OFF8 + (y & 63u) * 128u + (x & 127u)];
            shift = (a & 3u) * 8u;
            mask = 0xFFu;
        } break;
        case 0x14u: {
            uint n = tables[T_OFF4 + (y & 127u) * 128u + (x & 127u)];
            a = page_addr(bp, bw, x, y, 128u, 128u) + n / 2u;
            shift = (a & 3u) * 8u + (n & 1u) * 4u;
            mask = 0xFu;
        } break;
        case 0x1Bu: {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            shift = 24u;
            mask = 0xFFu;
        } break;
        case 0x24u: {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            shift = 24u;
            mask = 0xFu;
        } break;
        case 0x2Cu: {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            shift = 28u;
            mask = 0xFu;
        } break;
        default: {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
        } break;
    }
    return Loc((a & 0x3FFFFFu) >> 2u, shift, mask);
}

// The three formats of a setup (colour read by the texture, frame, depth) are worked out once per setup by the processor (fmt_words in gpu.cpp)
// and stored after the setup's 25 fields: worked out here they cost every tile pass the same long switch again.
Fmt fmt_at(uint at) {
    return Fmt(data[at], data[at + 1u], data[at + 2u], data[at + 3u], data[at + 4u]);
}

Loc addr(Fmt f, uint x, uint y) {
    uint pws = f.bits & 15u;
    uint phs = (f.bits >> 4u) & 15u;
    uint amask = (f.bits >> 8u) & 3u;
    uint nbit = (f.bits >> 10u) & 1u;
    uint n = tables[f.table + ((y & ((1u << phs) - 1u)) << pws) + (x & ((1u << pws) - 1u))];
    uint a = f.base + ((x >> pws) + (y >> phs) * f.per_row) * 8192u + (n >> nbit);
    return Loc((a & 0x3FFFFFu) >> 2u, (f.bits >> 11u) + (a & amask) * 8u + (n & nbit) * 4u, f.mask);
}

uint load_at(Loc l, uint k) {
    return (vram_load(l.word * SCALE * SCALE + k) >> l.shift) & l.mask;
}

uint read_sample(uint psm, uint bp, uint bw, uint x, uint y, uint k) {
    Loc l = locate(psm, bp, bw, x, y);
    return (vram_load(l.word * SCALE * SCALE + k) >> l.shift) & l.mask;
}

uint read_pixel(uint psm, uint bp, uint bw, uint x, uint y) {
    return read_sample(psm, bp, bw, x, y, 0u);
}

// Changes the bits of one pixel that is only part of a word (16-bit and 24-bit formats, 8- and 4-bit uploads) while the threads
// of its neighbours change theirs: `old` is what the pixel's bits are now (shifted down, as load_at gives them), `value` what they
// become. One atomic XOR flips exactly the bits that differ, whatever the neighbours do to their own bits in the meantime; the
// earlier atomic AND followed by an atomic OR cost two read-modify-write trips to memory (lane glow, docs/speed.md). Nothing is
// written when nothing changes.
void store_diff(Loc l, uint k, uint old, uint value) {
    uint flip = (old ^ value) & l.mask;
    if (flip != 0u) {
        atomicXor(vram[l.word * SCALE * SCALE + k], flip << l.shift);
    }
}

void store(Loc l, uint k, uint value) {
    uint w = l.word * SCALE * SCALE + k;
    if (l.mask == 0xFFFFFFFFu) {
        vram_store(w, value);
        return;
    }
    store_diff(l, k, (vram_load(w) >> l.shift) & l.mask, value);
}

void write_sample(uint psm, uint bp, uint bw, uint x, uint y, uint k, uint value) {
    store(locate(psm, bp, bw, x, y), k, value);
}

void write_pixel(uint psm, uint bp, uint bw, uint x, uint y, uint value) {
    Loc l = locate(psm, bp, bw, x, y);
    for (uint k = 0u; k < SCALE * SCALE; k = k + 1u) {
        store(l, k, value);
    }
}

uint bits_at(uint offset, uint bit, uint count) {
    uint w = offset + bit / 32u;
    uint s = bit % 32u;
    uint v = data[w] >> s;
    if (s + count > 32u) {
        v = v | (data[w + 1u] << (32u - s));
    }
    if (count == 32u) {
        return v;
    }
    return v & ((1u << count) - 1u);
}

uint cache_bits_at(uint offset, uint bit, uint count) {
    uint w = offset + bit / 32u;
    uint s = bit % 32u;
    uint v = cache[w] >> s;
    if (s + count > 32u) {
        v = v | (cache[w + 1u] << (32u - s));
    }
    if (count == 32u) {
        return v;
    }
    return v & ((1u << count) - 1u);
}

// The colour palette load `k` of record `r` reads from graphics memory.
uint clut_read(uint r, uint k) {
    uint cbp = data[r + 2u];
    uint cpsm = data[r + 3u];
    if (data[r + 4u] != 0u) {
        return read_pixel(cpsm, cbp, data[r + 7u], data[r + 8u] * 16u + k, data[r + 9u]);
    }
    uint x = k & 7u;
    uint y = k >> 3u;
    if (data[r + 6u] != 0u) {
        uint j = (k & ~0x18u) | ((k & 0x08u) << 1u) | ((k & 0x10u) >> 1u);
        x = j & 15u;
        y = j >> 4u;
    }
    return read_pixel(cpsm, cbp, 1u, x, y);
}

// Which of its own entries a palette load with the slot entries `d` writes into slot entry j: 0 .. d >> 16 - 1, else d >> 16 or more. `d` is
// record word 10 (gpu.cpp, load_clut): the first slot entry it writes in the low half (CSA * 16 with CSM2, CSA's 16 of the low 256 with CSM1,
// 0 for 8-bit indices with CSM1) and how many it writes in the high half (16 for 4-bit indices, 256 for 8-bit); the entries wrap at 512.
uint clut_entry(uint d, uint j) {
    return (j - (d & 0xFFFFu)) & 511u;
}

const uint CLUT_CHUNK = 16u;
const uint CLUT_NONE = 0xFFFFFFFFu;

const uint F_IIP = 1u;
const uint F_TME = 2u;
const uint F_FGE = 4u;
const uint F_ABE = 8u;
const uint F_FST = 16u;
const uint F_ZMSK = 32u;
const uint F_ATE = 64u;
const uint F_DATE = 128u;
const uint F_DATM = 256u;
const uint F_ZTE = 512u;
const uint F_PABE = 1024u;
const uint F_COLCLAMP = 2048u;
const uint F_FBA = 4096u;
const uint F_TCC = 8192u;
const uint F_BILINEAR = 16384u;
const uint F_AEM = 32768u;

// S7 C-A: load_setup's hot half -- the same record words, the same unpacking, for the fields of Hot. The cold fields are not
// loaded here at all; their readers take them from the record at the point of use (the *_of accessors above), and the frame and
// depth formats are read by the walk itself when it works out pix_fl and pix_zl at a set-up change.
Hot load_hot(uint at) {
    Hot s;
    s.flags = data[at];
    s.fbmsk = data[at + 4u];
    s.modes = data[at + 7u];
    s.scax0 = int(data[at + 10u] & 0xFFFFu);
    s.scax1 = int(data[at + 10u] >> 16u);
    s.scay0 = int(data[at + 11u] & 0xFFFFu);
    s.scay1 = int(data[at + 11u] >> 16u);
    s.tpsm = data[at + 14u];
    s.tw = data[at + 15u] & 0xFFu;
    s.th = data[at + 15u] >> 8u;
    s.minu = data[at + 18u] & 0xFFFFu;
    s.maxu = data[at + 18u] >> 16u;
    s.minv = data[at + 19u] & 0xFFFFu;
    s.maxv = data[at + 19u] >> 16u;
    s.clut = data[at + 22u];
    s.zmax = data[at + 23u];
    s.dec = data[at + 24u];
    s.tf = fmt_at(at + 25u);
    return s;
}

bool has(Hot s, uint f) {
    if (LITE && (f & LITE_OFF) != 0u) return false;
    return (s.flags & f) != 0u;
}

uint mode(Hot s, uint shift, uint bits) {
    return (s.modes >> shift) & ((1u << bits) - 1u);
}

int clamp255(int v) {
    return clamp(v, 0, 255);
}

uint expand16(uint c) {
    uint r = (c & 0x1Fu) << 3u;
    uint g = ((c >> 5u) & 0x1Fu) << 3u;
    uint b = ((c >> 10u) & 0x1Fu) << 3u;
    uint a = R_ta0();
    if ((c & 0x8000u) != 0u) {
        a = R_ta1();
    } else if (hasR(F_AEM) && (c & 0x7FFFu) == 0u) {
        a = 0u;
    }
    return r | (g << 8u) | (b << 16u) | (a << 24u);
}

int wrap_coord(int v, int size, uint m, uint mn, uint mx) {
    switch (m) {
        case 0u: {
            return v & (size - 1);
        }
        case 1u: {
            return clamp(v, 0, size - 1);
        }
        case 2u: {
            return clamp(v, int(mn), int(mx));
        }
        default: {
            return int((uint(v) & mn) | mx);
        }
    }
    return 0;
}

uint texel_x(int xi) {
    return uint(wrap_coord(xi, 1 << X_tw(), modeR(24u, 2u), X_minu(), X_maxu()));
}

uint texel_y(int yi) {
    return uint(wrap_coord(yi, 1 << X_th(), modeR(26u, 2u), X_minv(), X_maxv()));
}

uint load_texel(Loc l, uint k) {
    if (l.word >= snapshot_lo && l.word < snapshot_hi) {
        return (scratch[(l.word - snapshot_lo) * SCALE * SCALE + k] >> l.shift) & l.mask;
    }
    return load_at(l, k);
}

uint fetch_sub(int xs, int ys) {
    int n = int(SCALE);
    int tx = (xs < 0) ? (xs - n + 1) / n : xs / n;
    int ty = (ys < 0) ? (ys - n + 1) / n : ys / n;
    return fetch(tx, ty, uint(ys - ty * n) * SCALE + uint(xs - tx * n));
}

vec4 unpack4(uint c) {
    return vec4(uvec4(c & 0xFFu, (c >> 8u) & 0xFFu, (c >> 16u) & 0xFFu, c >> 24u));
}

// A bilinear read on the inner-resolution grid (u, v in inner texels, the half-texel shift already taken off).
vec4 bilinear_sub(float u, float v) {
    int x0 = int(floor(u));
    int y0 = int(floor(v));
    float fx = u - float(x0);
    float fy = v - float(y0);
    vec4 top = lerp4(unpack4(fetch_sub(x0, y0)), unpack4(fetch_sub(x0 + 1, y0)), fx);
    vec4 bottom = lerp4(unpack4(fetch_sub(x0, y0 + 1)), unpack4(fetch_sub(x0 + 1, y0 + 1)), fx);
    return lerp4(top, bottom, fy);
}

// The console's bilinear filter spreads over one console texel each way (a tent of half-width 1); on the inner grid that tent is
// exactly the sum of inner-grid bilinear reads at offsets m = -(SCALE-1)..SCALE-1 inner texels, weighted (SCALE - |m|) per axis
// (the tent is linear between multiples of 1/SCALE). So the copy keeps the inner resolution and the blur the game asked for: a
// narrower blur showed the previous frame's fine stripes crisp next to the current ones (flickering lines on striped lights).
uint sample_scaled(float uin, float vin) {
    float nf = float(SCALE);
    if (!hasS(F_BILINEAR)) {
        return fetch_sub(int(floor(uin * nf)), int(floor(vin * nf)));
    }
    float u = uin * nf - 0.5;
    float v = vin * nf - 0.5;
    int n = int(SCALE);
    vec4 acc = vec4(0.0);
    for (int my = 1 - n; my < n; my = my + 1) {
        for (int mx = 1 - n; mx < n; mx = mx + 1) {
            float w = float((n - abs(mx)) * (n - abs(my)));
            acc = acc + w * bilinear_sub(u + float(mx), v + float(my));
        }
    }
    uvec4 o = uvec4(clamp(acc / float(n * n * n * n) + vec4(0.5), vec4(0.0), vec4(255.0)));
    return o.x | (o.y << 8u) | (o.z << 16u) | (o.w << 24u);
}

uint fetch(int xi, int yi, uint k) {
    return fetch_at(texel_x(xi), texel_y(yi), k);
}

uint fetch_at(uint x, uint y, uint k) {
    uint dec = X_dec();
    if (dec != 0xFFFFFFFFu) {
        // plan_decodes (gpu.cpp) gives a decoded texture only to a setup whose clamp or repeat region lies inside it, so x and y stay inside the
        // texture; the bound keeps the index inside the buffer in any case (in place of wgpu's run-time check, PS2_GPU_TRUSTED)
        return decoded[min(dec + (y << X_tw()) + x, uint(decoded.length()) - 1u)];
    }
    Fmt f = R_tf();
    if (g_lev.on) {
        f.base = g_lev.tf_base;
        f.per_row = g_lev.tf_per_row;
    }
    return convert(load_texel(addr(f, x, y), k));
}

// D4 shader-source port, L4: fetch_at with the sample state (dec, tw) hoisted by the caller: sample_tex's
// bilinear burst evaluates X_dec() and X_tw() once and passes them down, instead of each of the four
// fetch_at calls re-evaluating the accessors (the g_lev predicate and, for tw, a shared load) across the
// load burst. Same values, same index arithmetic; fetch_at below keeps the unhoisted form for its other
// callers. (WGSL port: fetch_at_h(s, x, y, k, dec, tw), hoisted from s.dec / s.tw in sample().)
uint fetch_at_h(uint x, uint y, uint k, uint dec, uint tw) {
    if (dec != 0xFFFFFFFFu) {
        return decoded[min(dec + (y << tw) + x, uint(decoded.length()) - 1u)];
    }
    Fmt f = R_tf();
    if (g_lev.on) {
        f.base = g_lev.tf_base;
        f.per_row = g_lev.tf_per_row;
    }
    return convert(load_texel(addr(f, x, y), k));
}

uint convert(uint raw) {
    switch (R_tpsm()) {
        case 0x00u: case 0x30u: {
            return raw;
        }
        case 0x01u: case 0x31u: {
            uint a = R_ta0();
            if (hasR(F_AEM) && (raw & 0xFFFFFFu) == 0u) {
                a = 0u;
            }
            return (raw & 0xFFFFFFu) | (a << 24u);
        }
        case 0x02u: case 0x0Au: case 0x32u: case 0x3Au: {
            return expand16(raw);
        }
        case 0x13u: case 0x1Bu: {
            uint e = clut[R_clut() * CLUT_ENTRIES + (raw & 255u)];
            if (R_cpsm() == PSMCT32 || R_cpsm() == PSMCT24) {
                return e;
            }
            return expand16(e);
        }
        case 0x14u: case 0x24u: case 0x2Cu: {
            uint e = clut[R_clut() * CLUT_ENTRIES + (((R_csa() & 15u) * 16u + (raw & 15u)) & 511u)];
            if (R_cpsm() == PSMCT32 || R_cpsm() == PSMCT24) {
                return e;
            }
            return expand16(e);
        }
        default: {
            return raw;
        }
    }
    return raw;
}

uint spread_x(uint x) {
    return (x & 1u) | ((x & 6u) << 1u) | ((x & 8u) << 3u) | ((x & 16u) << 4u) | ((x & 32u) << 5u);
}

uint spread_y(uint y) {
    return ((y & 1u) << 1u) | ((y & 6u) << 3u) | ((y & 8u) << 4u) | ((y & 16u) << 5u);
}

uint tap32(uint page, uint n, uint k) {
    uint word = ((page + (n << 2u)) & 0x3FFFFFu) >> 2u;
    uint raw = 0u;
    if (word >= snapshot_lo && word < snapshot_hi) {
        raw = scratch[(word - snapshot_lo) * SCALE * SCALE + k];
    } else {
        raw = vram_load(word * SCALE * SCALE + k);
    }
    return convert(raw & R_tfmask());
}

// The 2D art of a game (text, icons, menus) is mostly sprites that map one texel to one pixel at the PS2's resolution. Upscaled,
// bilinear filtering spreads every texel edge over SCALE pixels and the text looks soft. With SHARP set (PS2_SHARP_2D), such a
// sprite narrows the blend between two texels to the middle of the step: 1 to two upscaled pixels, 2 to one. Inside a texel the
// colour is the texel's own and the edges stay smooth. A sprite that copies an upscaled picture one to one gets closer to the
// picture's own samples too (plain bilinear blends each with the same sample of the neighbouring pixel).
float sharpen(float f) {
    return clamp((f - 0.5) * float(SCALE) * 0.5 * float(SHARP) + 0.5, 0.0, 1.0);
}

// One sample of an upscaled texture by its position in samples (SCALE per texel each way): the texel, then the sample in it.
uint tap_upscaled(int hx, int hy) {
    int n = int(SCALE);
    int tx = (hx < 0) ? (hx - n + 1) / n : hx / n;
    int ty = (hy < 0) ? (hy - n + 1) / n : hy / n;
    return fetch(tx, ty, uint(hy - ty * n) * SCALE + uint(hx - tx * n));
}

// Bilinear filtering of a texture the GS drew at the upscaled size (upscaled_source): between its own samples. Filtering between whole
// texels, each read at the sample the target pixel has, put the native pixel grid into copies that are not one to one (Urban
// Reign's knockout trail, a slightly zoomed copy of the last picture laid over the next, showed a mesh of dots and lines).
uint sample_upscaled(float uin, float vin) {
    float u = uin * float(SCALE) - 0.5;
    float v = vin * float(SCALE) - 0.5;
    int x0 = int(floor(u));
    int y0 = int(floor(v));
    return blend4(tap_upscaled(x0, y0), tap_upscaled(x0 + 1, y0), tap_upscaled(x0, y0 + 1), tap_upscaled(x0 + 1, y0 + 1), u - float(x0), v - float(y0));
}

// WGSL name: sample (a reserved keyword in GLSL; renamed, see D0-RESULT).
uint sample_tex(float uin, float vin, uint k) {
    if (rt_copy()) {
        return sample_scaled(uin, vin);
    }
    if (!hasS(F_BILINEAR)) {
        return fetch(int(floor(uin)), int(floor(vin)), k);
    }
    if (SCALE > 1u && upscaled_source()) {
        return sample_upscaled(uin, vin);
    }
    float u = uin - 0.5;
    float v = vin - 0.5;
    int x0 = int(floor(u));
    int y0 = int(floor(v));
    float fx = u - float(x0);
    float fy = v - float(y0);
    if (sharp_sprite()) {
        fx = sharpen(fx);
        fy = sharpen(fy);
    }
    uint xa = texel_x(x0);
    uint xb = texel_x(x0 + 1);
    uint ya = texel_y(y0);
    uint yb = texel_y(y0 + 1);
    if (X_dec() == 0xFFFFFFFFu && R_tpsm() <= 1u) {
        // 32-bit colour: the page position and the position inside the page are separate sums of the x and the y part
        uint pxa = (xa >> 6u) * 8192u + X_tfbase();
        uint pxb = (xb >> 6u) * 8192u + X_tfbase();
        uint pya = (ya >> 5u) * X_tfperrow() * 8192u;
        uint pyb = (yb >> 5u) * X_tfperrow() * 8192u;
        uint nxa = spread_x(xa);
        uint nxb = spread_x(xb);
        uint nya = spread_y(ya);
        uint nyb = spread_y(yb);
        return blend4(tap32(pxa + pya, nxa | nya, k), tap32(pxb + pya, nxb | nya, k), tap32(pxa + pyb, nxa | nyb, k), tap32(pxb + pyb, nxb | nyb, k), fx, fy);
    }
    uint s_dec = X_dec();
    uint s_tw = X_tw();
    return blend4(fetch_at_h(xa, ya, k, s_dec, s_tw), fetch_at_h(xb, ya, k, s_dec, s_tw), fetch_at_h(xa, yb, k, s_dec, s_tw), fetch_at_h(xb, yb, k, s_dec, s_tw), fx, fy);
}

// Mip level n of the texture as a setup of its own (raster.cpp, level_setup): its base pointer and buffer width from the table, its size
// (TW and TH shifted by the level, at least one texel), the region of the clamp modes 2 and 3 shifted the same way, never the decoded copy.
// S7 C-A2: the level's varying fields go to g_lev, which the texture subtree's level-sensitive readers consult while
// the level is sampled; the table word comes from the shared copy the walk staged. The base pointer and buffer width
// (tbp/tbw) have no reader on this path beyond the two format words they make, so they are not carried either.
void level_lev(uint n) {
    uint w = ca2_rec[40u + n];
    uint bp = w & 0x3FFFu;
    uint bw = (w >> 14u) & 0x3Fu;
    g_lev.on = true;
    g_lev.tf_base = bp * 256u;
    g_lev.tf_per_row = max(1u, (bw * 64u) >> (R_tfbits() & 15u));
    g_lev.tw = (R_tw() > n) ? R_tw() - n : 0u;
    g_lev.th = (R_th() > n) ? R_th() - n : 0u;
    g_lev.minu = R_minu() >> n;
    g_lev.maxu = R_maxu() >> n;
    g_lev.minv = R_minv() >> n;
    g_lev.maxv = R_maxv() >> n;
}

uint blend_levels(uint a, uint b, float f) {
    vec4 x = vec4(uvec4(a & 0xFFu, (a >> 8u) & 0xFFu, (a >> 16u) & 0xFFu, a >> 24u));
    vec4 y = vec4(uvec4(b & 0xFFu, (b >> 8u) & 0xFFu, (b >> 16u) & 0xFFu, b >> 24u));
    uvec4 o = uvec4(clamp(x + (y - x) * f + vec4(0.5), vec4(0.0), vec4(255.0)));
    return o.x | (o.y << 8u) | (o.z << 16u) | (o.w << 24u);
}

// Whether a setup's pixels can read a mip level above 0 (as mip_top_of in gpu.cpp): MXL > 0, a *_MIPMAP_* reduction filter, and with LCM = 1 a
// K above 0. A setup whose mipmap words only give reduction a filter of its own (MMIN 0 or 1, or MXL 0) reads level 0 like any other, and
// sprites keep the console-centre sampling of `point` (shade_at): Digital Devil Saga squeezes a 384-line picture into 160 lines with LCM = 1,
// K = 0, MMAG bilinear, MMIN nearest (so always MMAG, level 0), and without that sampling the finer rows of the last line blended in texture
// row 384, memory past the picture (a line along the bottom of its movies at 2x and 3x).
bool mip_levels() {
    uint mip = mip_word();
    if (!HAS_MIP || mip == 0u) {
        return false;
    }
    uint mxl = (mip >> 1u) & 7u;
    uint mmin = (mip >> 5u) & 7u;
    if (mxl == 0u || mmin < 2u) {
        return false;
    }
    if ((mip & 1u) != 0u) {
        return int(((mip >> 16u) & 0xFFFu) << 20u) > 0;
    }
    return true;
}

// The GS's level of detail (GS User's Manual, TEX1; raster.cpp, pick_level): LOD = K with LCM = 1, else (log2(1/|Q|) << L) + K, K a signed
// 7.4 number. LOD <= 0 magnifies (MMAG, level 0); LOD > 0 reduces (MMIN): *_MIPMAP_NEAREST take the level nearest to LOD, *_MIPMAP_LINEAR
// blend the two levels around it by its fraction, never past MXL; NEAREST_* / LINEAR_* is the filter inside a level. Only the choice: the
// sampling stays in one place in plot(), because every copy of sample() makes the program longer to translate (FXC took minutes with six).
Pick mip_pick(float q) {
    uint mip = mip_word();
    float lk = float(int(((mip >> 16u) & 0xFFFu) << 20u) >> 20) / 16.0;
    float lod = lk;
    if ((mip & 1u) == 0u) {
        lod = log2(1.0 / abs(q)) * float(1u << ((mip >> 8u) & 3u)) + lk;
    }
    uint mxl = (mip >> 1u) & 7u;
    uint mmin = (mip >> 5u) & 7u;
    if (!(lod > 0.0)) {
        return Pick(0u, 0.0, (mip >> 4u) & 1u);
    }
    if (mmin < 2u) {
        return Pick(0u, 0.0, mmin & 1u);
    }
    uint linear = (mmin >= 4u) ? 1u : 0u;
    if (mxl == 0u) {
        return Pick(0u, 0.0, linear);
    }
    if ((mmin & 1u) == 0u) {
        return Pick(uint(min(floor(lod + 0.5), float(mxl))), 0.0, linear);
    }
    float whole = floor(lod);
    if (whole >= float(mxl)) {
        return Pick(mxl, 0.0, linear);
    }
    return Pick(uint(whole), lod - whole, linear);
}

uint blend4(uint c00, uint c10, uint c01, uint c11, float fx, float fy) {
    vec4 a = vec4(uvec4(c00 & 0xFFu, (c00 >> 8u) & 0xFFu, (c00 >> 16u) & 0xFFu, c00 >> 24u));
    vec4 b = vec4(uvec4(c10 & 0xFFu, (c10 >> 8u) & 0xFFu, (c10 >> 16u) & 0xFFu, c10 >> 24u));
    vec4 c = vec4(uvec4(c01 & 0xFFu, (c01 >> 8u) & 0xFFu, (c01 >> 16u) & 0xFFu, c01 >> 24u));
    vec4 d = vec4(uvec4(c11 & 0xFFu, (c11 >> 8u) & 0xFFu, (c11 >> 16u) & 0xFFu, c11 >> 24u));
    vec4 top = lerp4(a, b, fx);
    vec4 bottom = lerp4(c, d, fx);
    uvec4 o = uvec4(clamp(lerp4(top, bottom, fy) + vec4(0.5), vec4(0.0), vec4(255.0)));
    return o.x | (o.y << 8u) | (o.z << 16u) | (o.w << 24u);
}

uint read_frame(Loc l, uint k) {
    uint raw = TCACHE ? ((fc_load(l.word * SCALE * SCALE + k) >> l.shift) & l.mask) : load_at(l, k);
    switch (R_fpsm()) {
        case 0x01u: {
            return raw | 0x80000000u;
        }
        case 0x02u: case 0x0Au: {
            uint a = 0u;
            if ((raw & 0x8000u) != 0u) {
                a = 0x80000000u;
            }
            return ((raw & 0x1Fu) << 3u) | (((raw >> 5u) & 0x1Fu) << 11u) | (((raw >> 10u) & 0x1Fu) << 19u) | a;
        }
        default: {
            return raw;
        }
    }
    return raw;
}

uint pack16(uint v) {
    uint a = 0u;
    if ((v & 0x80000000u) != 0u) {
        a = 0x8000u;
    }
    return ((v >> 3u) & 0x1Fu) | (((v >> 11u) & 0x1Fu) << 5u) | (((v >> 19u) & 0x1Fu) << 10u) | a;
}

void write_frame(Loc l, uint k, uint c, uint mask) {
    switch (R_fpsm()) {
        case 0x02u: case 0x0Au: {
            uint old = load_at(l, k);
            uint m16 = pack16(mask);
            if ((mask & 0x80000000u) != 0u) {
                m16 = m16 | 0x8000u;
            }
            store_diff(l, k, old, (pack16(c) & ~m16) | (old & m16));
        } break;
        case 0x01u: {
            Loc l32 = Loc(l.word, 0u, 0xFFFFFFFFu);
            uint old = load_at(l32, k);
            uint m = mask | 0xFF000000u;
            store(l32, k, (c & ~m) | (old & m));
        } break;
        default: {
            if (TCACHE) {
                uint w = l.word * SCALE * SCALE + k;
                uint old = fc_load(w);
                uint fm = l.mask << l.shift;
                uint cv = ((c & l.mask) << l.shift);
                uint keep = (mask & l.mask) << l.shift;
                fc_v = (old & ~fm) | (cv & ~keep) | (old & keep);
                fc_d = true;
                return;
            }
            if (l.mask != 0xFFFFFFFFu) {
                uint old = load_at(l, k);
                store_diff(l, k, old, (c & ~mask) | (old & mask));
                return;
            }
            uint v = c;
            if (mask != 0u) {
                uint old = load_at(l, k);
                v = (c & ~mask) | (old & mask);
            }
            store(l, k, v);
        } break;
    }
}

void plot(int x, int y, uint k, Attr at) {
    g_lev.on = false;  // no level state survives a plot call
    if (x < R_scax0() || x > R_scax1() || y < R_scay0() || y > R_scay1()) {
        return;
    }
    uint scanmsk = modeR(28u, 2u);
    if (scanmsk == 2u && (y & 1) == 0) {
        return;
    }
    if (scanmsk == 3u && (y & 1) != 0) {
        return;
    }
    uint ux = uint(x);
    uint uy = uint(y);
    uint z = min(at.z, R_zmax());
    Loc zl = Loc(0u, 0u, 0u);

    uint dst = 0u;
    bool have_dst = false;
    if (hasR(F_DATE)) {
        dst = read_frame(addr(R_ff(), ux, uy), k);
        have_dst = true;
        if (((dst & 0x80000000u) != 0u) != hasR(F_DATM)) {
            return;
        }
    }

    // D4 shader-source port, L2R: the depth test is taken here, before the texture branch -- the CA3 base's own
    // order, parity-proven through r55-r57 -- with L3's derivation style: zl is derived inline at the compare and
    // again at the store, so it never spans the texture branch and the L2 register saving is kept. Fragments
    // failing the early test pay one cheap addr() evaluation and no texture. (WGSL port: the same inline
    // derivation at the head block, addr(s.zf, ux, uy); the block never moved in WGSL.)
    bool zte = hasR(F_ZTE);
    if (zte) {
        uint ztst = modeR(8u, 2u);
        if (ztst == 0u) {
            return;
        }
        if (ztst != 1u) {
            Loc zr = addr(R_zf(), ux, uy);
            uint old = (TCACHE ? ((zc_load(zr.word * SCALE * SCALE + k) >> zr.shift) & zr.mask) : load_at(zr, k)) & R_zmax();
            if ((ztst == 2u && z < old) || (ztst == 3u && z <= old)) {
                return;
            }
        }
    }

    int r = int(at.r);
    int g = int(at.g);
    int b = int(at.b);
    int a = int(at.a);
    if (hasR(F_TME)) {
        float u;
        float v;
        float q = 1.0;
        float nu = 0.0;
        float nv = 0.0;
        if (hasR(F_FST)) {
            u = at.s / 16.0;
            v = at.t / 16.0;
        } else {
            q = at.q;
            if (q == 0.0) {
                q = 1.0;
            }
            nu = at.s / q;
            nv = at.t / q;
            u = nu * float(1u << R_tw());
            v = nv * float(1u << R_th());
        }
        // One level (two when *_MIPMAP_LINEAR blends): without mipmap words that is level 0 with the setup as it is, as before.
        // S7 C-A2: the bilinear override the pick implies goes to the sample-flags global the texture subtree reads
        // (the record itself is shared and stays untouched), and a level above 0 is sampled with g_lev set.
        ca2_sflags = R_flags();
        Pick p = Pick(0u, 0.0, 0u);
        if (HAS_MIP && mip_word() != 0u) {
            p = mip_pick(q);
            if (p.linear != 0u) {
                ca2_sflags = ca2_sflags | F_BILINEAR;
            } else {
                ca2_sflags = ca2_sflags & ~F_BILINEAR;
            }
        }
        uint levels = (p.frac > 0.0) ? 2u : 1u;
        uint t = 0u;
        for (uint i = 0u; i < levels; i = i + 1u) {
            uint n = p.level + i;
            float lu = u;
            float lv = v;
            if (n != 0u) {
                level_lev(n);
                if (hasR(F_FST)) {
                    lu = u / float(1u << n);
                    lv = v / float(1u << n);
                } else {
                    lu = nu * float(1u << g_lev.tw);
                    lv = nv * float(1u << g_lev.th);
                }
            }
            uint c = sample_tex(lu, lv, k);
            if (i == 0u) {
                t = c;
            } else {
                t = blend_levels(t, c, p.frac);
            }
            g_lev.on = false;
        }
        int tr = int(t & 0xFFu);
        int tg = int((t >> 8u) & 0xFFu);
        int tb = int((t >> 16u) & 0xFFu);
        int ta = int(t >> 24u);
        bool tcc = hasR(F_TCC);
        switch (modeR(20u, 2u)) {
            case 0u: {
                r = clamp255((tr * r) >> 7);
                g = clamp255((tg * g) >> 7);
                b = clamp255((tb * b) >> 7);
                if (tcc) {
                    a = clamp255((ta * a) >> 7);
                }
            } break;
            case 1u: {
                r = tr;
                g = tg;
                b = tb;
                if (tcc) {
                    a = ta;
                }
            } break;
            case 2u: {
                r = clamp255(((tr * r) >> 7) + a);
                g = clamp255(((tg * g) >> 7) + a);
                b = clamp255(((tb * b) >> 7) + a);
                if (tcc) {
                    a = clamp255(ta + a);
                }
            } break;
            default: {
                r = clamp255(((tr * r) >> 7) + a);
                g = clamp255(((tg * g) >> 7) + a);
                b = clamp255(((tb * b) >> 7) + a);
                if (tcc) {
                    a = ta;
                }
            } break;
        }
    }
    if (hasR(F_FGE)) {
        int f = int(at.f);
        uint fogc = R_fogcol();
        int fr = int(fogc & 0xFFu);
        int fg = int((fogc >> 8u) & 0xFFu);
        int fb = int((fogc >> 16u) & 0xFFu);
        r = (f * r + (255 - f) * fr) >> 8;
        g = (f * g + (255 - f) * fg) >> 8;
        b = (f * b + (255 - f) * fb) >> 8;
    }

    bool write_fb = true;
    bool write_z = !hasR(F_ZMSK);
    bool write_alpha = true;
    if (hasR(F_ATE)) {
        uint av = uint(a);
        bool ok = false;
        switch (modeR(0u, 3u)) {
            case 0u: {
                ok = false;
            } break;
            case 1u: {
                ok = true;
            } break;
            case 2u: {
                ok = av < R_aref();
            } break;
            case 3u: {
                ok = av <= R_aref();
            } break;
            case 4u: {
                ok = av == R_aref();
            } break;
            case 5u: {
                ok = av >= R_aref();
            } break;
            case 6u: {
                ok = av > R_aref();
            } break;
            default: {
                ok = av != R_aref();
            } break;
        }
        if (!ok) {
            switch (modeR(4u, 2u)) {
                case 0u: {
                    return;
                }
                case 1u: {
                    write_z = false;
                } break;
                case 2u: {
                    write_fb = false;
                } break;
                default: {
                    write_z = false;
                    write_alpha = false;
                } break;
            }
        }
    }

    Loc fl = addr(R_ff(), ux, uy);
    if (write_fb) {
        bool colclamp = hasR(F_COLCLAMP);
        if (hasR(F_ABE) && (!hasR(F_PABE) || (a & 0x80) != 0)) {
            if (!have_dst) {
                dst = read_frame(fl, k);
            }
            ivec3 cd = ivec3(int(dst & 0xFFu), int((dst >> 8u) & 0xFFu), int((dst >> 16u) & 0xFFu));
            ivec3 cs = ivec3(r, g, b);
            int ad = int(dst >> 24u);
            uint ba = modeR(12u, 2u);
            uint bb = modeR(14u, 2u);
            uint bc = modeR(16u, 2u);
            uint bd = modeR(18u, 2u);
            int cc = int(R_fix());
            if (bc == 0u) {
                cc = a;
            } else if (bc == 1u) {
                cc = ad;
            }
            ivec3 av = ivec3(0);
            ivec3 bv = ivec3(0);
            ivec3 dv = ivec3(0);
            if (ba == 0u) {
                av = cs;
            } else if (ba == 1u) {
                av = cd;
            }
            if (bb == 0u) {
                bv = cs;
            } else if (bb == 1u) {
                bv = cd;
            }
            if (bd == 0u) {
                dv = cs;
            } else if (bd == 1u) {
                dv = cd;
            }
            ivec3 o = (((av - bv) * cc) >> uvec3(7u)) + dv;
            if (colclamp) {
                o = clamp(o, ivec3(0), ivec3(255));
            } else {
                o = o & ivec3(0xFF);
            }
            r = o.x;
            g = o.y;
            b = o.z;
        } else if (!colclamp) {
            r = r & 0xFF;
            g = g & 0xFF;
            b = b & 0xFF;
        }
        uint out_a = uint(a & 0xFF);
        if (hasR(F_FBA)) {
            out_a = out_a | 0x80u;
        }
        uint mask = R_fbmsk();
        if (!write_alpha) {
            mask = mask | 0xFF000000u;
        }
        write_frame(fl, k, uint(r) | (uint(g) << 8u) | (uint(b) << 16u) | (out_a << 24u), mask);
    }
    if (write_z && zte) {
        Loc zs = addr(R_zf(), ux, uy);
        if (TCACHE) {
            uint w = zs.word * SCALE * SCALE + k;
            uint old = zc_load(w);
            zc_v = (old & ~(zs.mask << zs.shift)) | ((z & zs.mask) << zs.shift);
            zc_d = true;
        } else {
            store(zs, k, z);
        }
    }
}

const uint PRIM_WORDS = 28u;
const uint SETUP_WORDS = 40u;
const uint MIP_WORDS = 8u;

float fat(uint i) {
    return uintBitsToFloat(data[i]);
}

vec4 vertex_attr(uint p, uint n) {
    uint c = data[p + 12u + n];
    return vec4(float(c & 0xFFu), float((c >> 8u) & 0xFFu), float((c >> 16u) & 0xFFu), float(c >> 24u));
}

vec4 vertex_tex(uint p, uint n) {
    return vec4(fat(p + 15u + n * 3u), fat(p + 16u + n * 3u), fat(p + 17u + n * 3u), float((data[p + 11u] >> (n * 8u)) & 0xFFu));
}

uint z_at(uint p, float d) {
    uint z0 = data[p + 24u];
    float step = floor(d);
    if (step >= 0.0) {
        return z0 + uint(min(step, float(0xFFFFFFFFu - z0)));
    }
    return z0 - uint(min(-step, float(z0)));
}

bool edge_in(float w, uint inclusive) {
    return w > 0.0 || (w == 0.0 && inclusive != 0u);
}

void shade_at(uint p, uint soff, Hot s, Geo geo, int x, int y, uint k, float px, float py) {
    g_geo = geo;
    g_smpflags = g_smpflags & ~SF_RTCOPY;
    // word 1: the kind of shape in the low byte, bit 8 when the texture is an upscaled picture the GS drew (gpu.cpp, kUpscaledSource)
    uint kind = data[p + 1u] & 0xFFu;
    g_smpflags = ((data[p + 1u] & 0x100u) != 0u) ? (g_smpflags | SF_UPSCALED) : (g_smpflags & ~SF_UPSCALED);
    Attr at;
    g_smpflags = g_smpflags & ~SF_SHARP;
    switch (kind) {
        case 0u: {
            float x0 = fat(p + 4u);
            float y0 = fat(p + 5u);
            float x1 = fat(p + 6u);
            float y1 = fat(p + 7u);
            float x2 = fat(p + 8u);
            float y2 = fat(p + 9u);
            float inv = fat(p + 10u);
            float s0 = cross2(x1 - px, y2 - py, x2 - px, y1 - py) * inv;
            float s1 = cross2(x2 - px, y0 - py, x0 - px, y2 - py) * inv;
            float c2 = cross2(x0 - px, y1 - py, x1 - px, y0 - py) * inv;
            uint inclusive = data[p + 27u];
            // An edge that is exactly horizontal or vertical decides coverage at the console pixel's centre, as a sprite does
            // below: 2D pieces laid side by side for the console's grid (Digital Devil Saga's solar-noise dial is two
            // rectangles, x 27-56.5 and 57-86.5) leave a gap narrower than a pixel that covers no console pixel centre but
            // does cover the finer samples of a scaled picture (a seam). Slanted edges keep the finer samples.
            float cx = float(x);
            float cy = float(y);
            // Only for half of an upright rectangle (one horizontal and one vertical edge) at one depth, i.e. a 2D piece: its
            // other half shares the slanted edge and tests it the same way. A triangle with a single straight edge next to other
            // triangles' slanted edges would decide that line differently from its neighbours (specks along the dial's inner
            // fan, drawn untextured), and small 3D triangles often have straight edges by chance on the 1/16-pixel grid (specks
            // in hair). So: textured, one depth, one horizontal and one vertical edge.
            bool flat_edge = y0 == y1 || y1 == y2 || y2 == y0;
            bool upright = x0 == x1 || x1 == x2 || x2 == x0;
            bool level = fat(p + 25u) == 0.0 && fat(p + 26u) == 0.0;
            bool rect = SCALE > 1u && flat_edge && upright && level && has(s, F_TME);
            bool a0 = rect && (x1 == x2 || y1 == y2);
            bool a1 = rect && (x2 == x0 || y2 == y0);
            bool a2 = rect && (x0 == x1 || y0 == y1);
            float ce0 = cross2(x1 - cx, y2 - cy, x2 - cx, y1 - cy) * inv;
            float ce1 = cross2(x2 - cx, y0 - cy, x0 - cx, y2 - cy) * inv;
            float ce2 = cross2(x0 - cx, y1 - cy, x1 - cx, y0 - cy) * inv;
            bool in0 = edge_in(a0 ? ce0 : s0, inclusive & 1u);
            bool in1 = edge_in(a1 ? ce1 : s1, inclusive & 2u);
            bool in2 = edge_in(a2 ? ce2 : c2, inclusive & 4u);
            if (!in0 || !in1 || !in2) {
                return;
            }
            // A sample outside such an edge is covered only when its console pixel is, i.e. when the pixel's centre is inside
            // the whole triangle (as on the console); the slanted edges alone would let a sliver whose straight edge passes a
            // pixel centre spread into the rows beyond it (lines along the rain ripples). Such a sample takes its colour,
            // texture coordinates and depth from the pixel's centre, as the console's pixel does, not from beyond the shape.
            bool out0 = a0 && !edge_in(s0, inclusive & 1u);
            bool out1 = a1 && !edge_in(s1, inclusive & 2u);
            bool out2 = a2 && !edge_in(c2, inclusive & 4u);
            if ((out0 || out1 || out2) && !(edge_in(ce0, inclusive & 1u) && edge_in(ce1, inclusive & 2u) && edge_in(ce2, inclusive & 4u))) {
                return;
            }
            bool extended = out0 || out1 || out2;
            float qx = extended ? cx : px;
            float qy = extended ? cy : py;
            float w0 = cross2(x1 - qx, y2 - qy, x2 - qx, y1 - qy) * inv;
            float w1 = cross2(x2 - qx, y0 - qy, x0 - qx, y2 - qy) * inv;
            float w2 = 1.0 - w0 - w1;
            // Colour and fog as the first vertex's value plus weighted differences, like the depth: a value that is the same
            // at all vertices (flat shading) comes out exactly instead of a hair below, which truncation would turn into one
            // less (raster.cpp, lerp3).
            vec4 c0 = vertex_attr(p, 0u);
            vec4 c = bary4(c0, vertex_attr(p, 1u), vertex_attr(p, 2u), w1, w2);
            vec4 t0 = vertex_tex(p, 0u);
            vec4 t1 = vertex_tex(p, 1u);
            vec4 t2 = vertex_tex(p, 2u);
            vec4 t = weighted4(t0, t1, t2, w0, w1, w2);
            t.w = bary1(t0.w, t1.w, t2.w, w1, w2);
            at = Attr(c.x, c.y, c.z, c.w, t.x, t.y, t.z, t.w, z_at(p, sum2(fat(p + 25u), fat(p + 26u), w1, w2)));
        } break;
        case 1u: {
            float x0 = fat(p + 4u);
            float y0 = fat(p + 5u);
            float dx = fat(p + 6u);
            float dy = fat(p + 7u);
            vec4 a = vertex_tex(p, 0u);
            vec4 b = vertex_tex(p, 1u);
            float du = b.x - a.x;
            float dv = b.y - a.y;
            if (has(s, F_FST)) {
                du = du / 16.0;
                dv = dv / 16.0;
            } else {
                float q = b.z;
                if (q == 0.0) {
                    q = 1.0;
                }
                du = du / q * float(1u << s.tw);
                dv = dv / q * float(1u << s.th);
            }
            // one texel to one pixel at the PS2's resolution (within 2 %): 2D art drawn at its own size
            g_smpflags = (SHARP != 0u && SCALE > 1u && abs(abs(du) - abs(dx)) <= abs(dx) * 0.02 && abs(abs(dv) - abs(dy)) <= abs(dy) * 0.02) ? (g_smpflags | SF_SHARP) : (g_smpflags & ~SF_SHARP);
            // The GS samples a pixel at its top left corner, and 2D art is laid out for that: a sprite from x.5 with texels from u.5
            // puts every pixel on a texel centre. Upscaled, the samples x, x + 1/SCALE ... spread from that corner
            // across the pixel, so half of them fell between two texels and blended them: text was soft and half a pixel off. Each
            // sample stands for its own place in the pixel instead (its centre, less the half pixel the corner is from the middle).
            float centre = (SCALE > 1u) ? 0.5 / float(SCALE) - 0.5 : 0.0;
            float ux = px + centre;
            float uy = py + centre;
            bool direct = s.tpsm == 0x00u || s.tpsm == 0x01u || s.tpsm == 0x02u || s.tpsm == 0x0Au || s.tpsm >= 0x30u;
            // (a bilinear read of an upscaled picture is exact one to one by itself: snapped, all its samples would read the same spot)
            bool point = has(s, F_TME) && (!has(s, F_BILINEAR) || (direct && !upscaled_source())) && !mip_levels();
            bool near_x = abs(abs(du) - abs(dx)) <= abs(dx) * 0.05;
            bool near_y = abs(abs(dv) - abs(dy)) <= abs(dy) * 0.05;
            bool exact = abs(du) >= abs(dx) * 0.999 && abs(dv) >= abs(dy) * 0.999;
            g_smpflags = (SCALE > 1u && has(s, F_TME) && direct && s.dec == 0xFFFFFFFFu && near_x && near_y && !exact) ? (g_smpflags | SF_RTCOPY) : (g_smpflags & ~SF_RTCOPY);
            if (point && abs(du) >= abs(dx) * 0.999) {
                ux = float(x);
            }
            if (point && abs(dv) >= abs(dy) * 0.999) {
                uy = float(y);
            }
            float cx = float(x);
            float cy = float(y);
            if (SCALE > 1u && (cx < min(x0, x0 + dx) || cx >= max(x0, x0 + dx) || cy < min(y0, y0 + dy) || cy >= max(y0, y0 + dy))) {
                return;
            }
            // Upscaled, the extra samples of the last native pixel row and column sit past it (x + 1/3, x + 2/3 ...), so a bilinear
            // sprite reads up to most of a texel beyond the ones it covers at native size: the neighbour in the texture shows as a
            // line along that edge (button icons cut from a sheet get a dark line under them). Keep the sample within the native
            // pixels the sprite covers: inside it still blends smoothly, at its edges it ends on its own texels as at native size.
            // (An upscaled picture read by its own samples needs no such clamp: they lie inside the native pixels the sprite covers.)
            if (SCALE > 1u && !upscaled_source()) {
                float ax = ceil(min(x0, x0 + dx));
                float ay = ceil(min(y0, y0 + dy));
                ux = clamp(ux, ax, max(ax, ceil(max(x0, x0 + dx)) - 1.0));
                uy = clamp(uy, ay, max(ay, ceil(max(y0, y0 + dy)) - 1.0));
            }
            float tx = 0.0;
            float ty = 0.0;
            if (dx != 0.0) {
                tx = (ux - x0) / dx;
            }
            if (dy != 0.0) {
                ty = (uy - y0) / dy;
            }
            vec4 c = vertex_attr(p, 1u);
            at = Attr(c.x, c.y, c.z, c.w, lerp1(a.x, b.x, tx), lerp1(a.y, b.y, ty), b.z, b.w, data[p + 24u]);
        } break;
        case 2u: {
            float x0 = fat(p + 4u);
            float y0 = fat(p + 5u);
            float x1 = fat(p + 6u);
            float y1 = fat(p + 7u);
            int steps = int(data[p + 8u]);
            int count = max(steps, 1);
            int guess = 0;
            if (abs(x1 - x0) >= abs(y1 - y0)) {
                if (x1 != x0) {
                    guess = int(round((px - x0) / (x1 - x0) * float(steps)));
                }
            } else {
                guess = int(round((py - y0) / (y1 - y0) * float(steps)));
            }
            int hit = -1;
            for (int k = guess - 1; k <= guess + 1; k = k + 1) {
                if (k < 0 || k >= count || hit >= 0) {
                    continue;
                }
                float t = 0.0;
                if (steps != 0) {
                    t = float(k) / float(steps);
                }
                if (int(round(x0 + (x1 - x0) * t)) == x && int(round(y0 + (y1 - y0) * t)) == y) {
                    hit = k;
                }
            }
            if (hit < 0) {
                return;
            }
            float t = 0.0;
            if (steps != 0) {
                t = float(hit) / float(steps);
            }
            vec4 c0 = vertex_attr(p, 0u);
            vec4 c = lerp4(c0, vertex_attr(p, 1u), t);
            vec4 e0 = vertex_tex(p, 0u);
            vec4 e1 = vertex_tex(p, 1u);
            vec4 tex = weighted2(e0, e1, t);
            tex.w = lerp1(e0.w, e1.w, t);
            at = Attr(c.x, c.y, c.z, c.w, tex.x, tex.y, tex.z, tex.w, z_at(p, fat(p + 25u) * t));
        } break;
        default: {
            if (x != int(data[p + 4u]) || y != int(data[p + 5u])) {
                return;
            }
            vec4 c = vertex_attr(p, 0u);
            vec4 t = vertex_tex(p, 0u);
            at = Attr(c.x, c.y, c.z, c.w, t.x, t.y, t.z, t.w, data[p + 24u]);
        } break;
    }
    plot(x, y, k, at);
}
