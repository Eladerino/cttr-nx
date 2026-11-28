
// Entry point: copy_write (gs.wgsl)
layout(local_size_x = 64) in;
void main() {
    uint i = gl_GlobalInvocationID.x + gl_GlobalInvocationID.y * 64u * 1024u;
    uint w = prm(5u);
    uint h = prm(6u);
    uint n = SCALE * SCALE;
    if (i >= w * h * n) {
        return;
    }
    uint dir = prm(7u);
    // D2 round 25: both remainders are formed in float from UDIV
    // quotients, never with uint % (the F2I-neg -> IMAD lowering
    // hazard, D2-ROUND25-DESK.md). Every intermediate stays far
    // under 2^24, so the float forms are exact.
    uint qn = i / n;
    uint k = uint(float(i) - float(qn) * float(n));
    uint qw = qn / w;
    uint x = uint(float(qn) - float(qw) * float(w));
    uint y = qw;
    uint sx = x;
    uint sy = y;
    if ((dir & 1u) != 0u) {
        sx = w - 1u - x;
    }
    if ((dir & 2u) != 0u) {
        sy = h - 1u - y;
    }
    uint src_at = (sy * w + sx) * n + k;
    if (src_at >= uint(scratch.length())) {
        return;
    }
    write_sample(prm(2u), prm(0u), prm(1u), (prm(3u) + x) & 0x7FFu, (prm(4u) + y) & 0x7FFu, k, scratch[src_at]);
}
