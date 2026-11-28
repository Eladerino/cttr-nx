
// Entry point: load_clut (gs.wgsl)
// The palette loads of one command, records prm(0) on, prm(1) of them. Load n fills slot data[r + 1] with the slot before it (data[r]) and
// then its own 16 or 256 entries; the loads of a command use consecutive slots, each the one before's destination (gpu.cpp, load_clut), and
// no slot twice. One after another in one workgroup with a barrier between them, a command of a few hundred loads kept one part of the chip
// busy for most of a millisecond. Now every thread keeps two of the 512 entries in hand and writes them into each load's slot itself, so no
// load waits for the slot before it to land in memory, and the loads are cut into chunks of CLUT_CHUNK, one chunk per workgroup: a chunk's
// entries start from what the last earlier load that writes each entry read (looked for four loads at a time), else from the slot before the
// first load, which is what they held one by one. Graphics memory does not change during the command, so every read gives what it gave then.
layout(local_size_x = 256) in;
void main() {
    uint k = gl_LocalInvocationIndex;
    uint first = prm(0u);
    uint count = prm(1u);
    uint before = data[first] * CLUT_ENTRIES;
    uint j0 = k;
    uint j1 = k + 256u;
    for (uint c = gl_WorkGroupID.x * CLUT_CHUNK; c < count; c = c + gl_NumWorkGroups.x * CLUT_CHUNK) {
        uint m0 = CLUT_NONE;
        uint m1 = CLUT_NONE;
        uint e0 = 0u;
        uint e1 = 0u;
        uint m = c;
        while (m > 0u && (m0 == CLUT_NONE || m1 == CLUT_NONE)) {
            uvec4 d = uvec4(0u);  // 0: writes no entry
            d.x = data[first + (m - 1u) * 12u + 10u];
            if (m > 1u) {
                d.y = data[first + (m - 2u) * 12u + 10u];
            }
            if (m > 2u) {
                d.z = data[first + (m - 3u) * 12u + 10u];
            }
            if (m > 3u) {
                d.w = data[first + (m - 4u) * 12u + 10u];
            }
            for (uint i = 0u; i < 4u; i = i + 1u) {
                uint di = d[i];
                uint a = clut_entry(di, j0);
                uint b = clut_entry(di, j1);
                if (m0 == CLUT_NONE && a < (di >> 16u)) {
                    m0 = m - 1u - i;
                    e0 = a;
                }
                if (m1 == CLUT_NONE && b < (di >> 16u)) {
                    m1 = m - 1u - i;
                    e1 = b;
                }
            }
            m = m - min(m, 4u);
        }
        uint v0 = 0u;
        uint v1 = 0u;
        if (m0 != CLUT_NONE) {
            v0 = clut_read(first + m0 * 12u, e0);
        } else {
            v0 = clut[before + j0];
        }
        if (m1 != CLUT_NONE) {
            v1 = clut_read(first + m1 * 12u, e1);
        } else {
            v1 = clut[before + j1];
        }
        uint end = min(c + CLUT_CHUNK, count);
        for (uint n = c; n < end; n = n + 1u) {
            uint r = first + n * 12u;
            uint d = data[r + 10u];
            uint a = clut_entry(d, j0);
            uint b = clut_entry(d, j1);
            if (a < (d >> 16u)) {
                v0 = clut_read(r, a);
            }
            if (b < (d >> 16u)) {
                v1 = clut_read(r, b);
            }
            uint dst = data[r + 1u] * CLUT_ENTRIES;
            clut[dst + j0] = v0;
            clut[dst + j1] = v1;
        }
    }
}
