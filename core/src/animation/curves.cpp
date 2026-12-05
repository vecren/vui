module vui;
import :animation.curves;

namespace vui {
namespace {
auto coordinate(Scalar t, Scalar control1, Scalar control2) -> Scalar {
    const auto u = 1 - t;
    return 3 * u * t * (u * control1 + t * control2) + t * t * t;
}

auto derivative(Scalar t, Scalar control1, Scalar control2) -> Scalar {
    const auto u = 1 - t;
    if (control1 == 1 && control2 == 0)
        return 3 * (u - t) * (u - t);
    return 3 * (u * u * control1 + 2 * u * t * (control2 - control1) + t * t * (1 - control2));
}

auto parameter(Scalar x, Scalar control1, Scalar control2) -> Scalar {
    if (x == .5 && control1 == 1 && control2 == 0)
        return .5;
    Scalar low {}, high { 1 };
    for (unsigned i {}; i < 32; ++i) {
        const auto mid = (low + high) / 2;
        if (coordinate(mid, control1, control2) < x)
            low = mid;
        else
            high = mid;
    }
    return (low + high) / 2;
}

auto start_slope(Scalar x1, Scalar y1, Scalar x2, Scalar y2) -> Scalar {
    if (x1 != 0 || y1 != 0)
        return y1 / x1;
    if (x2 != 0 || y2 != 0)
        return y2 / x2;
    return 1;
}
}

auto CubicBezier::valid() const -> bool { return 0 <= x1 && x1 <= 1 && 0 <= x2 && x2 <= 1 && finite(y1) && finite(y2); }

auto CubicBezier::sample(Scalar progress) const -> Scalar {
    if (!(0 < progress && progress < 1) || (x1 == y1 && x2 == y2))
        return progress;
    return coordinate(parameter(progress, x1, x2), y1, y2);
}

auto CubicBezier::sample_with_derivative(Scalar progress) const -> CubicBezierSample {
    if (!(0 <= progress && progress <= 1) || (x1 == y1 && x2 == y2))
        return { progress, 1 };
    if (progress == 0)
        return { 0, start_slope(x1, y1, x2, y2) };
    if (progress == 1)
        return { 1, start_slope(1 - x2, 1 - y2, 1 - x1, 1 - y1) };
    const auto t = parameter(progress, x1, x2);
    return { coordinate(t, y1, y2), derivative(t, y1, y2) / derivative(t, x1, x2) };
}

auto CubicBezierPath::valid() const -> bool {
    if (segments.is_empty())
        return false;
    Point previous;
    for (auto segment : segments) {
        const auto [start, control1, control2, end] = segment;
        if (start != previous || !finite(end.y) || start.x >= end.x || end.x > 1 ||
            !(start.x <= control1.x && control1.x <= end.x) || !(start.x <= control2.x && control2.x <= end.x) ||
            !finite(control1.y) || !finite(control2.y))
            return false;
        previous = end;
    }
    return previous == Point { 1, 1 };
}

auto CubicBezierPath::sample(Scalar progress) const -> Scalar {
    if (!(0 < progress && progress < 1))
        return progress;
    for (auto segment : segments) {
        const auto [start, control1, control2, end] = segment;
        if (end.x == progress)
            return end.y;
        if (end.x < progress)
            continue;
        const auto width = end.x - start.x;
        const auto t =
            parameter((progress - start.x) / width, (control1.x - start.x) / width, (control2.x - start.x) / width);
        const auto u = 1 - t;
        return u * u * u * start.y + 3 * u * t * (u * control1.y + t * control2.y) + t * t * t * end.y;
    }
    return progress;
}
} // namespace vui
