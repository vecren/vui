export module vui.render.effect;
export import vui;
#if LITO_FEAT_WEBGPU
export import :wgsl;
#elif LITO_FEAT_VULKAN
export import :spirv;
#endif
