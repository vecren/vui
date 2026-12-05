export module vui.examples.gallery:canvas_gradient;
import :style;
import vui.compose;
import rstd;

namespace examples::gallery::detail {
struct CanvasGradientOptions {
    bool perceptual{};
    Index turns{};
    friend auto operator==(CanvasGradientOptions, CanvasGradientOptions) -> bool = default;
};

namespace {
struct Channels {
    Scalar r, g, b;
};

auto oklab(Channels rgb) -> Channels {
    const auto l = __builtin_cbrt(.4122214708 * rgb.r + .5363325363 * rgb.g + .0514459929 * rgb.b);
    const auto m = __builtin_cbrt(.2119034982 * rgb.r + .6806995451 * rgb.g + .1073969566 * rgb.b);
    const auto s = __builtin_cbrt(.0883024619 * rgb.r + .2817188376 * rgb.g + .6299787005 * rgb.b);
    return {.2104542553 * l + .7936177850 * m - .0040720468 * s, 1.9779984951 * l - 2.4285922050 * m + .4505937099 * s,
            .0259040371 * l + .7827717662 * m - .8086757660 * s};
}

auto linear_color(Channels lab) -> Color {
    const auto cube = [](Scalar value) { return value * value * value; };
    const auto l = cube(lab.r + .3963377774 * lab.g + .2158037573 * lab.b);
    const auto m = cube(lab.r - .1055613458 * lab.g - .0638541728 * lab.b);
    const auto s = cube(lab.r - .0894841775 * lab.g - 1.2914855480 * lab.b);
    const auto clamp = [](Scalar value) { return rstd::min(Scalar(1), rstd::cmp::max(Scalar(0), value)); };
    return Color::from_linear(clamp(4.0767416621 * l - 3.3077115913 * m + .2309699292 * s),
                              clamp(-1.2684380046 * l + 2.6097574011 * m - .3413193965 * s),
                              clamp(-.0041960863 * l - .7034186147 * m + 1.7076147010 * s))
        .unwrap();
}

struct Stop {
    Scalar offset;
    Channels color;
};

struct Swatch {
    Scalar angle;
    Index count;
    Stop stops[4];
};

constexpr Swatch swatches[]{
    {.52, 3, {{0, {.99, .32, .39}}, {.52, {.98, .60, .89}}, {1, {.28, .37, .98}}}},
    {1.57, 3, {{0, {.16, .84, .79}}, {.30, {.04, .61, .79}}, {1, {.21, .28, .88}}}},
    {-.74, 2, {{0, {.99, .70, .31}}, {1, {.96, .31, .52}}}},
    {0, 3, {{.18, {.36, .74, .95}}, {.58, {.98, .89, .67}}, {.82, {.99, .44, .17}}}},
    {0, 2, {{.54, {.93, .29, .48}}, {.54, {.36, .89, .71}}}},
    {.71, 4, {{.12, {.56, .44, .96}}, {.38, {.65, .61, .96}}, {.66, {.56, .86, .88}}, {.88, {.91, .88, .67}}}},
};
constexpr Scalar eighth_turn = .7853981633974483;

auto swatch_gradient(const Swatch &swatch, bool perceptual, bool radial) -> Gradient {
    Vec<GradientStop> stops;
    Color previous;
    Scalar previous_offset{};
    for (Index i{}; i < swatch.count; ++i) {
        const auto &entry = swatch.stops[i];
        const auto color = Color::from_srgba(entry.color.r, entry.color.g, entry.color.b).unwrap();
        if (perceptual && i > 0 && entry.offset > previous_offset) {
            // Approximate the perceptual curve with color stops, independent of the output size.
            const auto first = oklab({previous.r, previous.g, previous.b});
            const auto last = oklab({color.r, color.g, color.b});
            constexpr Index steps = 16;
            for (Index j = 1; j < steps; ++j) {
                const auto mix = [j](Scalar a, Scalar b) { return a + (b - a) * j / steps; };
                stops.push({mix(previous_offset, entry.offset),
                            linear_color({mix(first.r, last.r), mix(first.g, last.g), mix(first.b, last.b)})});
            }
        }
        stops.push({entry.offset, color});
        previous = color;
        previous_offset = entry.offset;
    }
    const auto space = perceptual ? GradientInterpolation::LinearRgb : GradientInterpolation::Srgb;
    return (radial ? Gradient::radial({-.19, -.17}, 0, {}, .52, stops.as_slice(), GradientSpread::Pad, space)
                   : Gradient::linear({}, {1, 0}, stops.as_slice(), GradientSpread::Pad, space))
        .unwrap();
}

struct GradientPainter {
    struct Node {
        CanvasGradientOptions options;
        DrawCache<Vec<Gradient>> cache;

        auto draw(ModifierDrawContext &context) -> Result<empty, UiError> {
            auto &paint = context.paint();
            auto &ink = paint.canvas();
            const auto size = paint.size();
            constexpr Scalar gap = 8;
            const Index columns = size.width >= 470 ? 3 : 2;
            const auto rows = Index(6) / columns;
            const auto width = (size.width - (columns - 1) * gap) / columns;
            const auto height = (size.height - (rows - 1) * gap) / rows;
            if (width <= 0 || height <= 0)
                return Ok(empty{});
            auto cached = cache.get(context, [&](Size) -> Result<Vec<Gradient>, UiError> {
                Vec<Gradient> gradients;
                for (Index i{}; i < 6; ++i)
                    gradients.push(swatch_gradient(swatches[i], options.perceptual, i == 5));
                return Ok(rstd::move(gradients));
            });
            if (cached.is_err())
                return Err(cached.unwrap_err());
            const auto &gradients = **cached;
            for (Index i{}; i < 6; ++i) {
                const Rect cell{(i % columns) * (width + gap), (i / columns) * (height + gap), width, height};
                const auto mask = i == 5 ? Shape::ellipse(cell) : Shape::rounded_rect(cell, panel_radius);
                const auto angle = swatches[i].angle + options.turns * eighth_turn;
                const auto c = __builtin_cos(angle), s = __builtin_sin(angle);
                const auto span = __builtin_fabs(c) * width + __builtin_fabs(s) * height;
                const auto x = cell.x + width / 2, y = cell.y + height / 2;
                const Transform mapping =
                    i == 5 ? Transform{c * width, s * width, -s * height, c * height, x, y}
                           : Transform{c * span, s * span, -s, c, x - c * span / 2, y - s * span / 2};
                ink.fill(mask, GradientPaint{gradients[usize(i)], mapping});
                ink.border(mask, 1, white(.24f));
            }
            return Ok(empty{});
        }
    };

    CanvasGradientOptions options;
    auto eq(const GradientPainter &other) const noexcept -> bool { return options == other.options; }
    auto ne(const GradientPainter &other) const noexcept -> bool { return !eq(other); }
    auto create() const -> cx::ComposeResult<Node> { return Ok(Node { options }); }
    auto update(Node &node, cx::BehaviorContext &) const -> cx::ComposeResult<empty> {
        const auto changed_space = node.options.perceptual != options.perceptual;
        node.options = options;
        if (changed_space)
            node.cache.invalidate();
        return Ok(empty {});
    }
};
} // namespace

auto gradient_canvas(CanvasGradientOptions options) -> cx::Element {
    return cx::native(LayoutKind::Leaf)
        .style(fill().hit_test_visible(false).build())
        .behavior(GradientPainter{options});
}
} // namespace examples::gallery::detail
