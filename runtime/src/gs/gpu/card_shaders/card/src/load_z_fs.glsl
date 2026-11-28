// The depth the chip's memory holds as the card's float. view.z: the setup record with the depth buffer's format words [35..39] and its
// PSM [6]: 24 and 16 bits are exact (depth / 2^24); 32 bits are depth / 2^32 (the low bits of large depths are rounded).
void main() {
    uint b = uint(view.z + 0.5) * STRIDE;
    Tex t;
    t.tf = Fmt(setups[b + 35u], setups[b + 36u], setups[b + 37u], setups[b + 38u], setups[b + 39u]);
    uint raw = raw_axes(t, axis_x(t, uint(gl_FragCoord.x)), axis_y(t, uint(gl_FragCoord.y)));
    if (setups[b + 6u] == 0x30u) {
        gl_FragDepth = float(raw) / 4294967296.0;
    } else {
        gl_FragDepth = float(raw & 0xFFFFFFu) / 16777216.0;
    }
}
