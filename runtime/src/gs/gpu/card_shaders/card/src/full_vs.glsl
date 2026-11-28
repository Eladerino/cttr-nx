// A full-screen triangle (cut to the wanted rectangle by the scissor), for the colour and depth loads.
void main() {
    uint i = uint(gl_VertexID);
    vec2 p = vec2(float((i << 1u) & 2u), float(i & 2u));
    gl_Position = vec4(p * 2.0 - vec2(1.0, 1.0), 0.0, 1.0);
}
