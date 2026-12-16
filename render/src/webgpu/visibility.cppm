module vui.render:webgpu.visibility;
import :common.visibility;
import vui;
import rstd;

using namespace rstd::prelude;

namespace vui::gpu::detail::visibility {
// The analytic clip shader floors its logical pixel footprint even at very high raster scales.
constexpr double clip_footprint = 1e-6;

auto web_clip(RasterBounds parent, const ClipInstance &source, float sx, float sy) -> FrameClipCoverage {
    if (source.path || !source.shape.valid() || !source.transform.valid() || sx < 0x1p-126 || sy < 0x1p-126)
        return { parent };
    const auto &t = source.transform;
    const auto rect = source.shape.bounds;
    const auto x = Range(rect.x) + Range(0, rect.width);
    const auto y = Range(rect.y) + Range(0, rect.height);
    const auto axis = [&](double a, double b, double offset, float scale) {
        const auto p = Range(a) * x + Range(b) * y + Range(offset);
        return (p + Range(-clip_footprint, clip_footprint)) * Range::rounded(scale, scale);
    };
    const auto bounds = pixel_bounds(axis(t.a, t.c, t.tx, sx), axis(t.b, t.d, t.ty, sy));
    if (!bounds)
        return { parent };
    return { parent.intersect(*bounds), outside(parent, *bounds) };
}

template <class Row>
auto web_quad(const Row &origin, const Row &axes, const Row &margin, PixelSize extent) -> Option<RasterBounds> {
    // vs_main mixes the two expanded UV endpoints before applying the packed axes.
    const auto u = Range::rounded(-margin.x, 1. + margin.z);
    const auto v = Range::rounded(-margin.y, 1. + margin.w);
    const auto x = Range(origin.x) + Range(axes.x) * u + Range(axes.z) * v;
    const auto y = Range(origin.y) + Range(axes.y) * u + Range(axes.w) * v;
    return project(x, y, { origin.z, origin.w }, extent);
}

template <class Row>
auto web_cull(const Row &origin, const Row &axes, const Row &margin, const Row &clip, PixelSize extent) -> Cull {
    const Point center { origin.x + (double(axes.x) + axes.z) * .5, origin.y + (double(axes.y) + axes.w) * .5 };
    if (contains({ clip.x, clip.y, clip.z, clip.w }, center) && contains({ 0, 0, origin.z, origin.w }, center))
        return Cull::Keep;
    const auto bounds = web_quad(origin, axes, margin, extent);
    if (!bounds)
        return Cull::Keep;
    const auto outer = project({ clip.x - clip_footprint, clip.z + clip_footprint },
                               { clip.y - clip_footprint, clip.w + clip_footprint },
                               { origin.z, origin.w },
                               extent);
    const RasterBounds surface { 0, 0, double(extent.width), double(extent.height) };
    return cull(bounds, surface, outer ? &*outer : nullptr).result;
}
} // namespace vui::gpu::detail::visibility
