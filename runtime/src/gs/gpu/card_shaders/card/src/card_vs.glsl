// Card path vertex stage (hwdraw.wgsl vs): GS pixel x,y is the centre of pixel x,y, hence the + 0.5.
layout(location = 0) in vec2 a_pos;
layout(location = 1) in float a_z;
layout(location = 2) in vec4 a_col;
layout(location = 3) in vec3 a_st;
layout(location = 4) in float a_fog;
layout(location = 5) in uint a_si;
layout(std140, binding = 0) uniform View {
    vec4 view;
    uvec4 mode;
};
layout(location = 0) out vec4 v_col;
layout(location = 1) out vec3 v_st;
layout(location = 2) out float v_fog;
layout(location = 3) flat out uint v_si;
void main() {
    gl_Position = vec4((a_pos.x + 0.5) / view.x * 2.0 - 1.0, 1.0 - (a_pos.y + 0.5) / view.y * 2.0, a_z, 1.0);
    v_col = a_col;
    v_st = a_st;
    v_fog = a_fog;
    v_si = a_si;
}
