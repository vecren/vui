struct DrawData {
    vec4 rect;
    vec4 color;
    vec4 row0;
    vec4 row1;
    vec4 params;
    vec3 surface;
    float image_edges;
    vec4 uv;
    vec4 radial;
};
layout(std430,set=0,binding=2) readonly buffer Instances { DrawData instances[]; };
layout(push_constant) uniform TargetViewport { vec4 bounds; } target_viewport;
#ifdef VUI_VERTEX
layout(location=1) flat out uint instance_index;
#define pc instances[gl_InstanceIndex]
vec4 raster_position(vec2 position) {
    vec4 bounds = target_viewport.bounds;
    vec2 normalized = bounds.z == 0 ? position / pc.surface.xy
        : (position * vec2(pc.row0.w, pc.row1.w) - bounds.xy) / bounds.zw;
    return vec4(normalized * 2 - 1, 0, 1);
}
#else
layout(location=1) flat in uint instance_index;
#define pc instances[instance_index]
vec2 surface_pixel() {
    return gl_FragCoord.xy + target_viewport.bounds.xy;
}
#endif
