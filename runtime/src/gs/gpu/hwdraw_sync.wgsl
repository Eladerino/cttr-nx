
// ---- Hardware drawing trial: appended to gs.wgsl, so it shares its memory layout code (addr, read_frame, write_frame).
// hw_load copies a rectangle of a frame buffer from graphics memory (swizzled) into the render target texture, hw_store copies it back.
// Each pixel has SCALE x SCALE samples, side by side in the texture. Parameters: prm(0) = word offset of a setup whose frame format is the target's, prm(1), prm(2) = x, y of the rectangle, prm(3), prm(4) = size.

@group(1) @binding(0) var color_out: texture_storage_2d<rgba8unorm, write>;
@group(1) @binding(0) var color_in: texture_2d<f32>;
@group(1) @binding(0) var depth_in: texture_depth_2d;

@compute @workgroup_size(8, 8)
fn hw_load(@builtin(global_invocation_id) gid: vec3<u32>) {
    if (gid.x >= prm(3u) * SCALE || gid.y >= prm(4u) * SCALE) {
        return;
    }
    let x = prm(1u) + gid.x / SCALE;  // the pixel, its sample k, and the sample's place in the texture
    let y = prm(2u) + gid.y / SCALE;
    let k = (gid.y % SCALE) * SCALE + gid.x % SCALE;
    let at = vec2<i32>(vec2<u32>(prm(1u), prm(2u)) * SCALE + gid.xy);
    var s: Setup;
    s.fpsm = data[prm(0u) + 3u];
    let c = read_frame(s, addr(setup_fmt(prm(0u), 30u), x, y), k);
    textureStore(color_out, at, vec4<f32>(vec4<u32>(c & 0xFFu, (c >> 8u) & 0xFFu, (c >> 16u) & 0xFFu, c >> 24u)) / 255.0);
}

@compute @workgroup_size(8, 8)
fn hw_store(@builtin(global_invocation_id) gid: vec3<u32>) {
    if (gid.x >= prm(3u) * SCALE || gid.y >= prm(4u) * SCALE) {
        return;
    }
    let x = prm(1u) + gid.x / SCALE;  // the pixel, its sample k, and the sample's place in the texture
    let y = prm(2u) + gid.y / SCALE;
    let k = (gid.y % SCALE) * SCALE + gid.x % SCALE;
    let at = vec2<i32>(vec2<u32>(prm(1u), prm(2u)) * SCALE + gid.xy);
    var s: Setup;
    s.fpsm = data[prm(0u) + 3u];
    let t = textureLoad(color_in, at, 0);
    let o = vec4<u32>(clamp(t * 255.0 + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
    write_frame(s, addr(setup_fmt(prm(0u), 30u), x, y), k, o.x | (o.y << 8u) | (o.z << 16u) | (o.w << 24u), 0u);
}

// hw_store_z writes the render target's depth back into the depth buffer's memory (24 bits: the low bits of each word, the top byte stays;
// 16 bits: the format's mask keeps the neighbour; 32 bits: depth * 2^32).
@compute @workgroup_size(8, 8)
fn hw_store_z(@builtin(global_invocation_id) gid: vec3<u32>) {
    if (gid.x >= prm(3u) * SCALE || gid.y >= prm(4u) * SCALE) {
        return;
    }
    let x = prm(1u) + gid.x / SCALE;  // the pixel, its sample k, and the sample's place in the texture
    let y = prm(2u) + gid.y / SCALE;
    let k = (gid.y % SCALE) * SCALE + gid.x % SCALE;
    let at = vec2<i32>(vec2<u32>(prm(1u), prm(2u)) * SCALE + gid.xy);
    let d = textureLoad(depth_in, at, 0);
    var v = 0u;
    if (data[prm(0u) + 6u] == 0x30u) {
        v = u32(clamp(d, 0.0, 0.99999994) * 4294967296.0);
    } else {
        v = u32(clamp(d * 16777216.0, 0.0, 16777215.0));
    }
    store(addr(setup_fmt(prm(0u), 35u), x, y), k, v);
}

// hw_display: the display kernel of gs.wgsl, reading a target's picture instead of graphics memory. Same parameters as `display` (prm 0 to 8);
// only for 32-bit and 24-bit pictures without the second read circuit.
@compute @workgroup_size(8, 8)
fn hw_display(@builtin(global_invocation_id) gid: vec3<u32>) {
    let w = prm(5u) * SCALE;
    let h = prm(6u) * SCALE;
    if (gid.x >= w || gid.y >= h) {
        return;
    }
    var sy = gid.y;
    if (prm(7u) != 0u) {
        sy = gid.y / 2u;
    }
    let t = textureLoad(color_in, vec2<i32>(i32(prm(3u) * SCALE + gid.x), i32(prm(4u) * SCALE + sy)), 0);
    var o = vec4<u32>(clamp(t * 255.0 + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
    if (prm(2u) == 0x02u || prm(2u) == 0x0Au) {  // a 16-bit picture: memory keeps 5 bits of each colour (display in gs.wgsl)
        o = o & vec4<u32>(0xF8u);
    }
    scratch[prm(8u) + gid.y * w + gid.x] = o.x | (o.y << 8u) | (o.z << 16u) | 0xFF000000u;
}
