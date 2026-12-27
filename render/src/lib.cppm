export module vui.render;
export import vui;
export import vecdraw.render;
export import :common.plan;
#if LITO_FEAT_VULKAN && !LITO_FEAT_WEBGPU
export import :vulkan.renderer;
#endif
#if LITO_FEAT_SVG
export import vui.svg;
#endif

export namespace vui {
using vecdraw::Bitmap;
}

#if LITO_FEAT_WEBGPU
export namespace vui::gpu {
namespace wg = vrento::webgpu;
using vecdraw::gpu::DrawStats;
using vecdraw::gpu::GraphSample;
using vecdraw::gpu::Renderer;
using vecdraw::gpu::WebGPUTextureFrame;
using vecdraw::gpu::frame_clip_culling;
}
#endif
