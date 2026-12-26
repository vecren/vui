#ifndef VUI_EFFECT_GLSL
#define VUI_EFFECT_GLSL

#ifdef VUI_EFFECT_ABI
#define VECDRAW_EFFECT_ABI VUI_EFFECT_ABI
#endif
#include "vecdraw/effect.glsl"

#ifndef VUI_EFFECT_ABI
#define VUI_EFFECT_ABI VECDRAW_EFFECT_ABI
#endif
#define VUI_EFFECT_SLOTS VECDRAW_EFFECT_SLOTS
#define VuiEffectTexture VecDrawEffectTexture
#define VuiEffectGeometry VecDrawEffectGeometry
#define vui_effect vecdraw_effect
#define vui_effect_uv vecdraw_effect_uv
#define vui_effect_texel vecdraw_effect_texel
#define vui_effect_clamp vecdraw_effect_clamp

#endif
