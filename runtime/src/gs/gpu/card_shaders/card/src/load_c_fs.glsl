// The colour the chip's memory holds (hwdraw_sync.wgsl hw_load as a draw). view.z: the setup record whose frame format words [30..34] and PSM [3] are the target's.
layout(location = 0) out vec4 o_c;
void main() {
    uint b = uint(view.z + 0.5) * STRIDE;
    Tex t;
    t.tf = Fmt(setups[b + 30u], setups[b + 31u], setups[b + 32u], setups[b + 33u], setups[b + 34u]);
    uint raw = raw_axes(t, axis_x(t, uint(gl_FragCoord.x)), axis_y(t, uint(gl_FragCoord.y)));
    uint fpsm = setups[b + 3u];
    uint c = raw;
    if (fpsm == 0x01u) {
        c = raw | 0x80000000u;
    } else if (fpsm == 0x02u || fpsm == 0x0Au) {
        uint a = (raw & 0x8000u) != 0u ? 0x80000000u : 0u;
        c = ((raw & 0x1Fu) << 3u) | (((raw >> 5u) & 0x1Fu) << 11u) | (((raw >> 10u) & 0x1Fu) << 19u) | a;
    }
    o_c = unpack(c) / 255.0;
}
