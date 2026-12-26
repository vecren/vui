export module vui.render;
export import vui;
export import vecdraw.render;
export import :common.plan;
#if LITO_FEAT_WEBGPU
export import :webgpu.renderer;
#elif LITO_FEAT_VULKAN
export import :vulkan.renderer;
#endif
#if LITO_FEAT_SVG
export import vui.svg;
#endif

export namespace vui {
using vecdraw::Bitmap;
}
