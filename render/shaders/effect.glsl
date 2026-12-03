#ifndef VUI_EFFECT_GLSL
#define VUI_EFFECT_GLSL

#ifndef VUI_EFFECT_ABI
#define VUI_EFFECT_ABI 1
#endif
#if VUI_EFFECT_ABI == 1
#define VUI_EFFECT_SLOTS 4
#elif VUI_EFFECT_ABI == 2
#define VUI_EFFECT_SLOTS 8
#else
#error Unsupported Vui effect ABI
#endif

struct VuiEffectTexture {
    vec4 row0;
    vec4 row1;
    vec4 bounds;
    vec4 extent;
};

layout(std140, set = 0, binding = 0) uniform VuiEffectGeometry {
    vec4 output_size;
    VuiEffectTexture inputs[VUI_EFFECT_SLOTS];
} vui_effect;

vec2 vui_effect_uv(int slot, vec2 uv) {
    vec3 p = vec3(uv, 1.0);
    return vec2(dot(vui_effect.inputs[slot].row0.xyz, p),
                dot(vui_effect.inputs[slot].row1.xyz, p));
}

vec2 vui_effect_texel(int slot) {
    return vui_effect.inputs[slot].extent.zw;
}

vec2 vui_effect_clamp(int slot, vec2 uv) {
    vec4 bounds = vui_effect.inputs[slot].bounds;
    vec2 half_texel = 0.5 * vui_effect_texel(slot);
    vec2 center = 0.5 * (bounds.xy + bounds.zw);
    return clamp(uv, min(bounds.xy + half_texel, center),
                     max(bounds.zw - half_texel, center));
}

#endif
