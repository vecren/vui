export module vui.render.effect;
export import vui;
#if LITO_FEAT_WEBGPU
export import :wgsl;
#elif LITO_FEAT_VULKAN
export import vecdraw.render.effect;
export namespace vui {
using vecdraw::SpirvEffectAsset;
using vecdraw::load_spirv_effect;
}
#endif
