export module vui.render:common.plan;
import vui;
import vecdraw.render;
import rstd;

using namespace rstd::prelude;

export namespace vui::canvas {
using namespace vecdraw::canvas;
using vecdraw::canvas::plan;

auto plan(const DisplayList &list, SurfaceInfo target, Color current = { 0, 0, 0, 1 }) -> Result<FramePlan, Error>;

#if LITO_FEAT_CPU || LITO_FEAT_COMPUTE
using vecdraw::canvas::encode;
inline auto encode(const DisplayList &list, SurfaceInfo target, Color current = { 0, 0, 0, 1 }) -> Result<Scene, Error> {
    auto frame = canvas::plan(list, target, current);
    if (!frame)
        return Err(frame.unwrap_err());
    return vecdraw::canvas::encode(*frame);
}
#endif

#if LITO_FEAT_CPU || LITO_FEAT_COMPUTE || (LITO_FEAT_VULKAN && !LITO_FEAT_WEBGPU)
using vecdraw::canvas::rasterize;
template <class Backend>
auto rasterize(Backend &&backend, const DisplayList &list, SurfaceInfo target, Color current = { 0, 0, 0, 1 })
    -> Result<vecdraw::Bitmap, RenderError> {
    auto frame = canvas::plan(list, target, current);
    if (!frame)
        return Err(rstd::into<RenderError>(frame.unwrap_err()));
    return vecdraw::canvas::rasterize(backend, frame.unwrap());
}
#endif
}
