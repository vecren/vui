module vui.host:platform.linux.icon;
import :window;
import vui.render;
import rstd;

using namespace rstd::prelude;

namespace vui::host::detail {
// Calls visit(size, bytes) for every size WindowIcon::rasterize produces, where bytes holds straight-alpha
// RGBA8 rows of a size x size image. The renderer, when given, lends its device to the offscreen renderer.
template <typename Visit>
void rasterize_icon(const WindowIcon &image, const gpu::Renderer *renderer, Visit &&visit) {
    if (!image.rasterize)
        return;
    gpu::Renderer offscreen;
    auto initialize = [&] {
        if (!renderer)
            return offscreen.initialize().is_ok();
        auto session = renderer->device_session();
        return session && offscreen.initialize(session.unwrap()).is_ok();
    };
    if (!initialize())
        return;
    constexpr Index sizes[] { 16, 24, 32, 48, 64, 128, 256 };
    for (auto size : sizes) {
        auto bitmap = image.rasterize(offscreen, size);
        if (!bitmap || bitmap->size() != PixelSize { size, size })
            continue;
        visit(size, bitmap->bytes());
    }
}
} // namespace vui::host::detail
