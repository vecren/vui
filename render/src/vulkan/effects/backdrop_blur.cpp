module vui.render;
import :vulkan.effects.backdrop_blur;

using rstd::f64;

namespace vui::gpu::detail {
namespace {
auto pixels(VkExtent2D extent) -> Serial { return Serial(extent.width) * extent.height; }

void cover(DrawData &draw, VkExtent2D extent) {
    draw.rect[2] = draw.surface[0] = static_cast<float>(extent.width);
    draw.rect[3] = draw.surface[1] = static_cast<float>(extent.height);
    draw.row0[0] = draw.row1[1] = draw.row0[3] = draw.row1[3] = draw.surface[2] = 1;
    draw.params[3] = 1;
}

void trim(RasterBounds &bounds, double RasterBounds::*edge, double RasterBounds::*opposite, const GpuClip &clip,
          visibility::ClipTolerance tolerance, float scale_x, float scale_y) {
    // Retain every strip that cannot be conservatively rejected by the clip test.
    auto first = bounds.*edge;
    auto last = bounds.*opposite;
    auto strip = bounds;
    strip.*opposite = first;
    if (!visibility::clipped(strip, clip, tolerance, scale_x, scale_y))
        return;
    while (f64(last - first).abs() > f64(1)) {
        auto middle = (first + last) * .5;
        strip.*opposite = middle;
        if (visibility::clipped(strip, clip, tolerance, scale_x, scale_y))
            first = middle;
        else
            last = middle;
    }
    bounds.*edge = first;
}
}

auto BackdropBlur::plan(const DrawData &draw, Scalar sigma, Size logical, VkExtent2D target, slice<GpuClip> clips,
                        slice<visibility::ClipCoverage> coverage, Index clip_index) -> Option<BackdropBlur> {
    auto bounds = visibility::QuadMapping(draw)
                      .quad(draw, target)
                      .unwrap_or(RasterBounds { 0, 0, double(target.width), double(target.height) });
    bounds = { f64(bounds.left).max(f64(0)).to_primitive(), f64(bounds.top).max(f64(0)).to_primitive(), f64(bounds.right).min(f64(target.width)).to_primitive(), f64(bounds.bottom).min(f64(target.height)).to_primitive() };
    if (bounds.empty())
        return None();
    const auto scale_x = draw.row0[3];
    const auto scale_y = draw.row1[3];
    while (clip_index != no_clip) {
        const auto index = usize(clip_index);
        const auto &clip = clips[index];
        const auto tolerance = coverage.is_empty() || coverage[index].empty
                                   ? visibility::clip_tolerance(clip, scale_x, scale_y)
                                   : coverage[index].tolerance;
        if (visibility::clipped(bounds, clip, tolerance, scale_x, scale_y))
            return None();
        trim(bounds, &RasterBounds::left, &RasterBounds::right, clip, tolerance, scale_x, scale_y);
        trim(bounds, &RasterBounds::right, &RasterBounds::left, clip, tolerance, scale_x, scale_y);
        trim(bounds, &RasterBounds::top, &RasterBounds::bottom, clip, tolerance, scale_x, scale_y);
        trim(bounds, &RasterBounds::bottom, &RasterBounds::top, clip, tolerance, scale_x, scale_y);
        clip_index = clip.params[1] < 0 ? no_clip : static_cast<Index>(clip.params[1]);
    }

    BackdropBlur result;
    result.mirror = draw.uv[2] != 0;
    result.srgb = draw.uv[3] != 0;
    if (result.mirror) {
        // The culling quad includes AA guards. Mirror the input at the actual mask edges.
        const auto axis = [&](const float *row, double &low, double &high, Index limit) {
            const double start = row[0] * draw.rect[0] + row[1] * draw.rect[1] + row[2];
            const double x = row[0] * draw.rect[2], y = row[1] * draw.rect[3];
            const auto center = (start + (x + y) * .5) * row[3];
            const auto radius = (__builtin_fabs(x) + __builtin_fabs(y)) * .5 * row[3];
            low = f64(center - radius + .5).floor().max(f64(0)).to_primitive();
            high = f64(center + radius + .5).floor().min(f64(limit)).to_primitive();
        };
        axis(draw.row0, bounds.left, bounds.right, target.width);
        axis(draw.row1, bounds.top, bounds.bottom, target.height);
        if (bounds.empty())
            return None();
    }
    auto roi = [mirror = result.mirror](double first, double last, double deviation, Index limit, Index &origin) {
        auto margin = mirror ? 0. : f64(3 * deviation).ceil().to_primitive() + 4;
        origin = static_cast<Index>(f64(first - margin).floor().max(f64(0)).to_primitive());
        return static_cast<Index>(f64(last + margin).ceil().min(f64(limit)).to_primitive()) - origin;
    };
    const auto sigma_x = sigma * (target.width / logical.width);
    const auto sigma_y = sigma * (target.height / logical.height);
    result.capture.width = roi(bounds.left, bounds.right, sigma_x, target.width, result.x);
    result.capture.height = roi(bounds.top, bounds.bottom, sigma_y, target.height, result.y);
    result.filtered = result.capture;
    if (pixels(result.capture) >= 16 * 1024) {
        if (sigma_x >= 8)
            result.filtered.width = (result.capture.width + 1) / 2;
        if (sigma_y >= 8)
            result.filtered.height = (result.capture.height + 1) / 2;
    }
    auto kernel = [](double sigma, Index filtered, Index captured) -> Option<Kernel> {
        auto deviation = sigma * (double(filtered) / captured);
        auto radius = f64(3 * deviation).ceil().to_primitive();
        if (!finite(radius) || radius > 0x1p24)
            return None();
        auto value = static_cast<float>(deviation);
        return Some(Kernel { value, value > 0 ? static_cast<Index>(radius) : 0 });
    };
    const auto horizontal = kernel(sigma_x, result.filtered.width, result.capture.width);
    const auto vertical = kernel(sigma_y, result.filtered.height, result.capture.height);
    if (!horizontal || !vertical)
        return None();
    result.horizontal = *horizontal;
    result.vertical = *vertical;
    return Some(result);
}

auto backdrop_snapshot(VkExtent2D extent, Index x, Index y) -> DrawData {
    DrawData draw {};
    cover(draw, extent);
    draw.params[1] = 1;
    draw.uv[0] = static_cast<float>(x);
    draw.uv[1] = static_cast<float>(y);
    return draw;
}

void BackdropBlur::filter(DrawData &draw, bool vertical_pass) const {
    cover(draw, filtered);
    const auto kernel = vertical_pass ? vertical : horizontal;
    draw.uv[2] = mirror;
    draw.uv[3] = srgb;
    draw.uv[0] = vertical_pass ? 1 : float(capture.width) / filtered.width;
    draw.uv[1] = vertical_pass ? 1 : float(capture.height) / filtered.height;
    draw.color[0] = vertical_pass ? 0 : draw.uv[0];
    draw.color[1] = vertical_pass ? 1 : 0;
    draw.color[2] = kernel.sigma;
    draw.color[3] = static_cast<float>(kernel.radius);
}

void BackdropBlur::composite(DrawData &draw) const {
    draw.uv[0] = static_cast<float>(x);
    draw.uv[1] = static_cast<float>(y);
}
} // namespace vui::gpu::detail
