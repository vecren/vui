export module vui.render.effect;
export import vui;
#if LITO_FEAT_WEBGPU
export import :wgsl;
#else
export import :spirv;
#endif
