module vui.render:common.visibility;
import vui;
import rstd;

using namespace rstd::prelude;

namespace vui::gpu::detail {
using RasterBounds = FrameClipBounds;

namespace visibility {
inline constexpr double interval_error = 0x1p-20;

inline auto finite_bounds(RasterBounds value) -> bool {
    return finite(value.left) && finite(value.top) && finite(value.right) && finite(value.bottom);
}

// Bound float operations, including fused multiply-add and rounding near cancellation.
struct Range {
    double low, high;
    Range(double value) : low(value), high(value) {
        if (__builtin_fabs(value) < 0x1p-126) {
            low = value < 0 ? value : 0;
            high = value > 0 ? value : 0;
        }
    }
    Range(double low, double high) : low(low), high(high) {}

    static auto unbounded() -> Range {
        return { f64::NEG_INFINITY.to_primitive(), f64::INFINITY_.to_primitive() };
    }
    static auto rounded(double low, double high) -> Range {
        if (!finite(low) || !finite(high))
            return unbounded();
        auto magnitude = rstd::cmp::max(__builtin_fabs(low), __builtin_fabs(high));
        if (magnitude > 3.0e38)
            return unbounded();
        auto error = magnitude * interval_error + 0x1p-120;
        return { low - error, high + error };
    }
    friend auto operator+(Range a, Range b) -> Range { return rounded(a.low + b.low, a.high + b.high); }
    friend auto operator-(Range a, Range b) -> Range { return rounded(a.low - b.high, a.high - b.low); }
    friend auto operator*(Range a, Range b) -> Range {
        double values[] { a.low * b.low, a.low * b.high, a.high * b.low, a.high * b.high };
        double low = values[0], high = values[0];
        for (auto value : values) {
            if (!finite(value))
                return unbounded();
            low = low < value ? low : value;
            high = high > value ? high : value;
        }
        return rounded(low, high);
    }
    friend auto operator/(Range a, Range b) -> Range {
        if (b.low <= 0 && b.high >= 0)
            return unbounded();
        return a * rounded(1 / b.high, 1 / b.low);
    }
    auto absolute() const -> Range {
        auto left = __builtin_fabs(low), right = __builtin_fabs(high);
        return { low <= 0 && high >= 0 ? 0 : (left < right ? left : right), left > right ? left : right };
    }
};

inline auto pixel_bounds(Range x, Range y) -> Option<RasterBounds> {
    RasterBounds bounds { x.low - 2, y.low - 2, x.high + 2, y.high + 2 };
    if (!finite_bounds(bounds))
        return None();
    return Some(RasterBounds(bounds));
}

inline auto project(Range x, Range y, Size logical, PixelSize extent) -> Option<RasterBounds> {
    const auto to_pixels = [](Range p, Scalar size, Index pixels) {
        return (p / Range(size) * Range(2) - Range(1) + Range(1)) * Range(double(pixels) / 2);
    };
    return pixel_bounds(to_pixels(x, logical.width, extent.width), to_pixels(y, logical.height, extent.height));
}

inline auto outside(RasterBounds a, RasterBounds b) -> bool {
    return a.right < b.left || a.left > b.right || a.bottom < b.top || a.top > b.bottom;
}

// Center tests can only retain work. Rejection always uses conservative bounds.
inline auto contains(RasterBounds bounds, Point point) -> bool {
    return point.x >= bounds.left && point.x <= bounds.right && point.y >= bounds.top && point.y <= bounds.bottom;
}

enum class Cull { Keep,
                  Surface,
                  Clip };
struct CullResult {
    Cull result;
    RasterBounds pixels;
};

inline auto cull(const Option<RasterBounds> &bounds, RasterBounds surface, const RasterBounds *outer, bool empty = false)
    -> CullResult {
    if (bounds && outside(*bounds, surface))
        return { Cull::Surface, {} };
    const auto pixels = bounds ? surface.intersect(*bounds) : surface;
    if (empty || (outer && outside(pixels, *outer)))
        return { Cull::Clip, {} };
    return { Cull::Keep, pixels };
}

auto clip_policy(const SurfaceInfo &surface, decltype(FrameClipCulling::restrict_bounds) restrict_bounds)
    -> FrameClipCulling {
    const auto size = surface.raster_size();
    if (!surface.valid() || size.width < 1 || size.height < 1 || size.width > Scalar(~Index {}) ||
        size.height > Scalar(~Index {}))
        return {};
    const auto scale_x = Index(size.width) / static_cast<float>(surface.logical_size.width);
    const auto scale_y = Index(size.height) / static_cast<float>(surface.logical_size.height);
    if (!finite(scale_x) || !finite(scale_y) || scale_x <= 0 || scale_y <= 0)
        return {};
    return { { { 0, 0, size.width, size.height } }, scale_x, scale_y, restrict_bounds };
}
} // namespace visibility
} // namespace vui::gpu::detail
