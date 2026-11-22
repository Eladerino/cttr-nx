
// Entry point: display (gs.wgsl)
layout(local_size_x = 8, local_size_y = 8) in;
void main() {
    uint gx = gl_GlobalInvocationID.x;
    uint gy = gl_GlobalInvocationID.y;
    uint w = prm(5u) * SCALE;
    uint h = prm(6u) * SCALE;
    if (gx >= w || gy >= h) {
        return;
    }
    uint psm = prm(2u);
    uint sy = gy;
    if (prm(7u) != 0u) {
        sy = gy / 2u;
    }
    uint c = read_sample(psm, prm(0u), prm(1u), prm(3u) + gx / SCALE, prm(4u) + sy / SCALE, (sy % SCALE) * SCALE + gx % SCALE);
    if (psm == PSMCT16 || psm == PSMCT16S) {
        c = ((c & 0x1Fu) << 3u) | ((c & 0x3E0u) << 6u) | ((c & 0x7C00u) << 9u);
    }
    c = c | 0xFF000000u;
    // The second read circuit (prm 9..18): its rectangle goes over the picture of the main one (PMODE ALP is 0xFF, all of it shows).
    if (prm(9u) != 0u) {
        int lx = int(gx) - int(prm(15u)) * int(SCALE);
        int ly = int(gy) - int(prm(16u)) * int(SCALE);
        if (lx >= 0 && ly >= 0 && uint(lx) < prm(17u) * SCALE && uint(ly) < prm(18u) * SCALE) {
            uint oy = uint(ly);
            if (prm(7u) != 0u) {
                oy = oy / 2u;
            }
            uint opsm = prm(12u);
            uint o = read_sample(opsm, prm(10u), prm(11u), prm(13u) + uint(lx) / SCALE, prm(14u) + oy / SCALE, (oy % SCALE) * SCALE + uint(lx) % SCALE);
            if (opsm == PSMCT16 || opsm == PSMCT16S) {
                o = ((o & 0x1Fu) << 3u) | ((o & 0x3E0u) << 6u) | ((o & 0x7C00u) << 9u);
            }
            c = o | 0xFF000000u;
        }
    }
    // DISPLAY allows pictures up to 2048 x 2048, more than a field's area of `scratch` holds: never write past its end
    uint at = prm(8u) + gy * w + gx;
    if (at < uint(scratch.length())) {
        scratch[at] = c;
    }
}
