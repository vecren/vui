export module vui.render:svg;
export import vui.svg;
import :common.bitmap;
import :common.plan;
import :offscreen;
import rstd;
#if LITO_FEAT_COMPUTE
import :common.scene;
import :compute.renderer;
import vrento;
#endif

using namespace rstd::prelude;

namespace vui::svg {
inline auto bitmap_frame(const Picture &picture, PixelSize size, DrawOptions options)
    -> Result<FramePlan, canvas::RenderError> {
    if (!size.width || !size.height)
        return Err(canvas::RenderError(UiError::InvalidValue));
    const Size extent { Scalar(size.width), Scalar(size.height) };
    auto list = record(picture, { 0, 0, extent.width, extent.height }, options);
    if (!list)
        return Err(canvas::RenderError(list.unwrap_err()));
    return canvas::plan(list.unwrap(), { extent }, options.current_color)
        .map_err([](canvas::Error e) {
            return canvas::RenderError(e);
        });
}

export template <class Backend>
auto rasterize(Backend &&backend, const Picture &picture, PixelSize size, DrawOptions options = {})
    -> Result<Bitmap, canvas::RenderError> {
    auto frame = bitmap_frame(picture, size, options);
    if (!frame)
        return Err(frame.unwrap_err());
    return canvas::rasterize(backend, frame.unwrap());
}

#if LITO_FEAT_COMPUTE
inline auto bitmap_scene(const Picture &picture, PixelSize size, DrawOptions options)
    -> Result<canvas::Scene, canvas::RenderError> {
    auto frame = bitmap_frame(picture, size, options);
    if (!frame)
        return Err(frame.unwrap_err());
    return canvas::encode(*frame).map_err([](canvas::Error e) {
        return canvas::RenderError(e);
    });
}

export inline auto rasterize_async(canvas::Compute &backend, const Picture &picture, PixelSize size, DrawOptions options = {})
    -> Result<canvas::PendingBitmap, canvas::RenderError> {
    auto scene = bitmap_scene(picture, size, options);
    if (!scene)
        return Err(scene.unwrap_err());
    return backend.pixels_async(*scene).map_err([](auto e) {
        return canvas::RenderError(rstd::move(e));
    });
}

export inline auto render_texture(canvas::Compute &backend, const Picture &picture, PixelSize size, DrawOptions options = {})
    -> Result<vrento::texture::TextureViewRef, canvas::RenderError> {
    auto scene = bitmap_scene(picture, size, options);
    if (!scene)
        return Err(scene.unwrap_err());
    return backend.render(*scene).map_err([](auto e) {
        return canvas::RenderError(rstd::move(e));
    });
}
#endif
}
