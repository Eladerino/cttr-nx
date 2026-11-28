// upload_flat: PROBE-ONLY A/B variant of upload (D2 round 7).
//
// Byte-for-byte the production upload.glsl except the per-lane
// record resolution: the binary search over the records' cumulative
// counts is replaced by its exact unrolling for dispatches of one
// or two records (every probe dispatch has at most two). Same
// helpers, same payload path, same locate(), same atomic store.
//
// WARNING: this program is WRONG for dispatches of three or more
// records. It is never referenced by the backend (kUpload loads
// "upload"); it exists so a boot can stage it OVER upload.dksh and
// re-run the probe suite against a search-free prologue. Such a
// boot is a probe-verdict boot only: close it after init whatever
// the verdict, and never read gameplay or first-frame behaviour
// under it. See D2-ROUND7-DIAGNOSIS.md.
layout(local_size_x = 64) in;
void main() {
    uint i = gl_GlobalInvocationID.x + gl_GlobalInvocationID.y * 64u * 1024u;
    if (i >= prm(2u)) {
        return;
    }
    uint records = prm(0u);
    uint lo = 0u;
    if (prm(1u) > 1u && data[records + 12u + 11u] <= i) {
        lo = 1u;
    }
    uint r = records + lo * 12u;
    uint k = i - data[r + 11u];
    uint rrw = data[r + 5u];
    uint p = data[r + 6u] + k;
    uint x = (data[r + 3u] + p % rrw) & 0x7FFu;
    uint y = (data[r + 4u] + p / rrw) & 0x7FFu;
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
