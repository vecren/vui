#version 450
layout(push_constant) uniform RoiMapping {
    vec4 row0;
    vec4 row1;
} roi;
layout(location = 0) out vec2 effect_uv;

void main() {
    const vec2 points[6] = vec2[](vec2(0, 0), vec2(1, 0), vec2(0, 1),
                                  vec2(0, 1), vec2(1, 0), vec2(1, 1));
    vec2 p = points[gl_VertexIndex];
    effect_uv = vec2(dot(roi.row0.xyz, vec3(p, 1)), dot(roi.row1.xyz, vec3(p, 1)));
    gl_Position = vec4(2 * p - 1, 0, 1);
}
