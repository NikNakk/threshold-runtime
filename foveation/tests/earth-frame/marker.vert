#version 450
layout(push_constant) uniform P { vec4 rect; vec4 color; } p;
layout(location = 0) out vec4 c;
void main() {
    vec2 corners[6] = vec2[](vec2(0,0), vec2(1,0), vec2(0,1), vec2(1,0), vec2(1,1), vec2(0,1));
    vec2 t = corners[gl_VertexIndex];
    gl_Position = vec4(mix(p.rect.xy, p.rect.zw, t), 0, 1);
    c = p.color;
}
