// Dual-source blending: output 0 colour and RAW alpha, output 1 the blend factor (rgb) and "alpha is written" (a).
layout(location = 0, index = 0) out vec4 o_c;
layout(location = 0, index = 1) out vec4 o_f;
void main() {
    Shaded s = shade();
    o_c = vec4(s.rgb, s.alpha);
    o_f = vec4(s.factor, s.factor, s.factor, s.awrite);
}
