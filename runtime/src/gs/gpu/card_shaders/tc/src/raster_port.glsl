
// Entry point: raster (gs.wgsl); assembled twice, HAS_MIP false and true.
// S7 C-A variant entry: the walk carries the set-up's hot half (Hot) plus its word offset, where production carries the whole
// set-up; the frame and depth formats are read from the record at the offsets load_setup used, when the walk works out the
// pixel's frame and depth places at a set-up change, and the mipmap table place is the cur_mip_at global.
layout(local_size_x = TILE, local_size_y = TILE) in;
void main() {
    uint index = gl_WorkGroupID.x + gl_WorkGroupID.y * 1024u;
    if (index >= prm(3u)) {
        return;
    }
    uint tile = prm(0u) + index * 2u;
    uint origin = data[tile];
    uint sx = (origin & 0xFFFFu) * TILE + gl_LocalInvocationID.x;
    uint sy = (origin >> 16u) * TILE + gl_LocalInvocationID.y;
    int x = int(sx / SCALE);
    int y = int(sy / SCALE);
    uint k = (sy % SCALE) * SCALE + sx % SCALE;
    float px = float(x) + float(sx % SCALE) / float(SCALE);
    float py = float(y) + float(sy % SCALE) / float(SCALE);
    uint first = data[tile + 1u];
    uint count = data[tile + 3u] - first;
    uint lists = prm(4u);
    uint prims = prm(1u);
    uint setups = prm(2u);
    snapshot_lo = prm(5u);
    snapshot_hi = prm(6u);
    uint mips = prm(9u);  // words 7 and 8 are not used here
    uint last_setup = 0xFFFFFFFFu;
    Hot s;
    Geo geo;
    uint soff = 0u;
    for (uint i = 0u; i < count; i = i + 1u) {
        uint h = first + i;
        uint p = prims + ((data[lists + (h >> 1u)] >> ((h & 1u) * 16u)) & 0xFFFFu) * PRIM_WORDS;
        uint si = data[p];
        if (si != last_setup) {
            // S7 C-A2: stage the set-up's record and its mipmap table words into the shared copy plot() reads,
            // before anyone reads the new set-up; the barrier before the staging keeps a slower thread's reads of
            // the previous copy safe, and si/last_setup are the same for the whole workgroup, so both barriers are
            // uniform. The Hot the walk and shade_at carry is then built from the staged copy. S7 C-A3: the addressing-geometry words are the
            // exception -- geo is loaded from the record itself beside the Hot, and plot's addressing reads
            // geo, never the staged copy (D4-S7-CA3-BUILD.md).
            barrier();
            soff = setups + si * SETUP_WORDS;
            uint tid = gl_LocalInvocationID.y * TILE + gl_LocalInvocationID.x;
            if (tid < SETUP_WORDS) {
                ca2_rec[tid] = data[soff + tid];
            }
            if (tid == SETUP_WORDS) {
                ca2_rec[SETUP_WORDS] = (HAS_MIP && mips != 0xFFFFFFFFu) ? data[mips + si * MIP_WORDS] : 0u;
            }
            if (tid > SETUP_WORDS && tid < SETUP_WORDS + MIP_WORDS) {
                ca2_rec[tid] = (HAS_MIP && mips != 0xFFFFFFFFu) ? data[mips + si * MIP_WORDS + (tid - SETUP_WORDS)] : 0u;
            }
            barrier();
            s = load_hot_sh();
            geo = load_geo(soff);
            cur_mip_at = 0xFFFFFFFFu;
            if (HAS_MIP && mips != 0xFFFFFFFFu) {
                cur_mip_at = mips + si * MIP_WORDS;
            }
            // D4 shader-source port, L3: the pixel places are not worked out here; plot derives them at their use
            // clusters from the staged copy's format words (R_ff / R_zf).
            last_setup = si;
        }
        uint lo = data[p + 2u];
        uint hi = data[p + 3u];
        if (x < int(lo & 0xFFFFu) || y < int(lo >> 16u) || x > int(hi & 0xFFFFu) || y > int(hi >> 16u)) {
            continue;
        }
        shade_at(p, soff, s, geo, x, y, k, px, py);
    }
    if (TCACHE) {
        tc_flush();
    }
}
