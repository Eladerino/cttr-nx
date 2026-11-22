
// Entry point: upload (gs.wgsl)
layout(local_size_x = 64) in;
void main() {
    uint i = gl_GlobalInvocationID.x + gl_GlobalInvocationID.y * 64u * 1024u;
    if (i >= prm(2u)) {
        return;
    }
    uint records = prm(0u);
    uint lo = 0u;
    uint hi = prm(1u);
    while (hi - lo > 1u) {
        uint mid = (lo + hi) / 2u;
        if (data[records + mid * 12u + 11u] <= i) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    uint r = records + lo * 12u;
    uint k = i - data[r + 11u];
    uint rrw = data[r + 5u];
    uint p = data[r + 6u] + k;
    // D2 round 25: remainder in float from the UDIV quotient, never
    // uint % (the F2I-neg -> IMAD lowering hazard, D2-ROUND25-DESK.md).
    uint q = p / rrw;
    uint rem = uint(float(p) - float(q) * float(rrw));
    uint x = (data[r + 3u] + rem) & 0x7FFu;
    uint y = (data[r + 4u] + q) & 0x7FFu;
    uint bpp = data[r + 10u] & 0xFFu;
    uint v = 0u;
    if ((data[r + 10u] & 0x80000000u) != 0u) {
        v = cache_bits_at(data[r + 8u], data[r + 9u] + k * bpp, bpp);
    } else {
        v = bits_at(data[r + 8u], data[r + 9u] + k * bpp, bpp);
    }
    uint psm = data[r + 2u];
    // A depth buffer that is put back as it was read (Digital Devil Saga reads its depth and writes it back in every frame)
    // keeps its finer samples: a read gives the first sample of each pixel, and a write of that same value would otherwise
    // replace the finer depth of a scaled picture with one value per pixel, and the shapes drawn against it afterwards (lights
    // a hair in front of a slanted ceiling) would fail in stripes. A changed value is written to every sample as before.
    if (SCALE > 1u && (psm == 0x30u || psm == 0x31u || psm == 0x32u || psm == 0x3Au)) {
        Loc l = locate(psm, data[r], data[r + 1u], x, y);
        if (((vram_load(l.word * SCALE * SCALE) >> l.shift) & l.mask) == (v & l.mask)) {
            return;
        }
    }
    write_pixel(psm, data[r], data[r + 1u], x, y, v);
}
