export module vui.render.effect;
export import vui;
export import vecdraw.render.effect;
export namespace vui {
#if LITO_FEAT_WEBGPU
using vecdraw::WgslEffectAsset;
using vecdraw::load_wgsl_effect;
#elif LITO_FEAT_VULKAN
using vecdraw::SpirvEffectAsset;
using vecdraw::load_spirv_effect;
#endif
}
