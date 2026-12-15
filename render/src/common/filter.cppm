module vui.render:common.filter;
import vui;
import rstd;

using namespace rstd::prelude;

namespace vui::gpu::detail {
struct FilterSpace {
    Transform transform;
    Scalar sx, sy;

    auto pixel_vector(Scalar x, Scalar y) const -> Point {
        return { sx * (transform.a * x + transform.c * y), sy * (transform.b * x + transform.d * y) };
    }
};

struct BlurAxis {
    Point direction;
    Scalar sigma {}, radius {};
};
struct BlurKernel {
    BlurAxis axes[2];

    static auto make(Point dx, Point dy) -> Option<BlurKernel> {
        BlurKernel kernel {};
        for (unsigned i = 0; i < 2; ++i) {
            const auto v = i ? dy : dx;
            const auto sigma = f64(v.x).hypot(f64(v.y)).to_primitive();
            if (sigma == 0)
                continue;
            const auto radius = f64(3 * sigma).ceil().to_primitive();
            if (!finite(radius) || radius > 0x1p24)
                return None();
            kernel.axes[i] = { { v.x / sigma, v.y / sigma }, sigma, radius };
        }
        return Some(rstd::move(kernel));
    }
};

auto filter_operator(const FilterStep &step) -> unsigned {
    if (step.kind == FilterKind::Blend)
        return unsigned(step.blend);
    return unsigned(step.kind == FilterKind::Merge ? FilterComposite::Over : step.composite);
}

struct FilterMatrix {
    GradientWord rows[4], bias;

    static auto from(const FilterStep &step) -> FilterMatrix {
        FilterMatrix result {};
        for (unsigned i = 0; i < 4; ++i) {
            const auto *m = step.matrix + 5 * i;
            result.rows[i] = { { m[0], m[1], m[2], m[3] } };
            result.bias.value[i] = m[4];
        }
        return result;
    }
};
} // namespace vui::gpu::detail
