
// Entry point: decode (gs.wgsl)
layout(local_size_x = 64) in;
void main() {
    uint i = gl_GlobalInvocationID.x + gl_GlobalInvocationID.y * 64u * 1024u;
    if (i >= prm(2u)) {
        return;
    }
    Setup s = load_setup(prm(0u));
    uint x = i & ((1u << s.tw) - 1u);
    uint y = i >> s.tw;
    decoded[prm(1u) + i] = convert(s, load_at(addr(s.tf, x, y), 0u));
}
