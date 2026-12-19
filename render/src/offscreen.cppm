export module vui.render:offscreen;
import :common.bitmap;
import :common.plan;
import vui;
import rstd;
#if LITO_FEAT_CPU || LITO_FEAT_COMPUTE
import :common.scene;
#endif
#if LITO_FEAT_CPU
import :cpu.renderer;
#endif
#if LITO_FEAT_COMPUTE
import :compute.renderer;
import vrento;
#endif
#if LITO_FEAT_VULKAN && !LITO_FEAT_WEBGPU
import :vulkan.renderer;
#endif

using namespace rstd::prelude;

export namespace vui::canvas {
struct RenderError {
    Option<UiError> drawing;
    Option<Error> scene;
    explicit RenderError(UiError value) : drawing(Some(value)) {}
    explicit RenderError(Error value) : scene(Some(value)) {}
#if LITO_FEAT_COMPUTE
    Option<vrento::texture::Error> compute;
    explicit RenderError(vrento::texture::Error value) : compute(Some(rstd::move(value))) {}
#endif
#if LITO_FEAT_VULKAN && !LITO_FEAT_WEBGPU
    Option<gpu::Error> raster;
    explicit RenderError(gpu::Error value) : raster(Some(rstd::move(value))) {}
#endif
};

#if LITO_FEAT_CPU
struct Cpu {};
inline auto rasterize(Cpu, const FramePlan &frame) -> Result<Bitmap, RenderError> {
    auto scene = encode(frame);
    if (!scene)
        return Err(RenderError(scene.unwrap_err()));
    return render_cpu(*scene).map_err([](Error e) {
        return RenderError(e);
    });
}
#endif
#if LITO_FEAT_COMPUTE
inline auto rasterize(Compute &backend, const FramePlan &frame) -> Result<Bitmap, RenderError> {
    auto scene = encode(frame);
    if (!scene)
        return Err(RenderError(scene.unwrap_err()));
    return backend.pixels(*scene).map_err([](auto e) {
        return RenderError(rstd::move(e));
    });
}
#endif
#if LITO_FEAT_VULKAN && !LITO_FEAT_WEBGPU
inline auto rasterize(gpu::Renderer &backend, FramePlan frame) -> Result<Bitmap, RenderError> {
    return backend.rasterize(rstd::move(frame)).map_err([](auto e) {
        return RenderError(rstd::move(e));
    });
}
#endif

template <class Backend>
auto rasterize(Backend &&backend, DisplayList list, SurfaceInfo target, Color current = { 0, 0, 0, 1 })
    -> Result<Bitmap, RenderError> {
    auto frame = plan(rstd::move(list), target, current);
    if (!frame)
        return Err(RenderError(frame.unwrap_err()));
    return rasterize(backend, frame.unwrap());
}
}
