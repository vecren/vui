#include "shape.glsl"
#include "path_coverage.glsl"
struct ClipData { vec4 rect; vec4 row0; vec4 row1; vec4 params; vec4 radii; };
layout(std430,set=0,binding=1) readonly buffer Clips { ClipData clips[]; };

uint path_clip_mask(uint first, uint count) {
    uint stack[16];
    int depth = 0;
    for (uint i = first; i < first + count; ++i) {
        vec4 op = edges[i];
        if (op.x <= 1) {
            stack[depth++] = op.x == 0 ? 0u : path_mask(uint(op.y), uint(op.z), op.w != 0);
        } else {
            uint right = stack[--depth];
            stack[depth - 1] = op.x == 2 ? stack[depth - 1] | right : stack[depth - 1] & right;
        }
    }
    return stack[0];
}

float clip_coverage(inout uint mask) {
    int index = int(pc.params.z);
    if (index < 0) return 1;
    float result = 1;
    vec3 screen = vec3(gl_FragCoord.xy / vec2(pc.row0.w, pc.row1.w), 1);
    while (index >= 0) {
        ClipData c = clips[index];
        if (c.params.z == 0) return 0;
        if (c.params.x == 3) {
            if (any(lessThan(gl_FragCoord.xy, c.rect.xy)) || any(greaterThan(gl_FragCoord.xy, c.rect.zw)))
                mask = 0;
            else if (mask != 0)
                mask &= path_clip_mask(uint(c.params.w), uint(c.row0.w));
        } else {
            vec2 local = vec2(dot(c.row0.xyz,screen),dot(c.row1.xyz,screen));
            result *= shape_coverage(local, c.rect, c.params.x, c.radii);
        }
        index = int(c.params.y);
    }
    return result;
}

float clip_coverage() {
    uint mask = all_path_samples;
    float analytic = clip_coverage(mask);
    return analytic * path_coverage(mask);
}
