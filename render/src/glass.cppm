export module vui.render.glass;
#if LITO_FEAT_VULKAN && !LITO_FEAT_WEBGPU
export import vui.render.effect;
export import vecdraw.render.glass;
export namespace vui {
using vecdraw::GlassLens;
using vecdraw::GlassMaterial;
using vecdraw::make_glass_effect;
using vecdraw::max_glass_lenses;
}
#endif
