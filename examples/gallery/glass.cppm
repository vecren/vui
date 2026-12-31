export module vui.examples.gallery:glass;
import vui.compose;
import vui.render.glass;
import vui;
import rstd;

using namespace rstd::prelude;
using namespace vui;
namespace cx = vui::compose;

namespace examples::gallery::detail {
constexpr Scalar panel_radius = 14;
inline const auto navigation_surface = Color::from_srgba8(14, 14, 15).unwrap().opacity(.46f);
constexpr auto white(float opacity) -> Color { return { opacity, opacity, opacity, opacity }; }

enum class GlassSurface { Panel,
                          Rail,
                          Floating,
                          Drawer,
                          Lens };

namespace {
auto radial_light(Color center, Color edge, float edge_opacity) -> Gradient {
    const GradientStop stops[] { { 0, center }, { 1, edge, edge_opacity } };
    return Gradient::radial({}, 0, {}, 1, slice<GradientStop>::from_array(stops), GradientSpread::Pad, GradientInterpolation::Srgb).unwrap();
}

auto radial_fill(const Gradient &light, Rect bounds, float opacity) -> GradientPaint {
    return GradientPaint(light, { .a = bounds.width / 2, .d = bounds.height / 2, .tx = bounds.x + bounds.width / 2, .ty = bounds.y + bounds.height / 2 }, white(opacity));
}

auto floating_fill(Rect bounds, bool drawer) -> GradientPaint {
    const auto start = drawer ? Color::from_srgba8(57, 57, 59).unwrap() : Color::from_srgba8(68, 68, 70).unwrap();
    const GradientStop stops[] { { 0, start }, { 1, Color::from_srgba8(38, 38, 39).unwrap(), .82f } };
    const auto angle = rstd::f64(78 * 0.017453292519943295);
    const auto x = angle.cos().to_primitive(), y = angle.sin().to_primitive();
    const auto half = (x * bounds.width + y * bounds.height) / 2;
    const Point center { bounds.width / 2, bounds.height / 2 };
    const Point from { center.x - x * half, center.y - y * half };
    const Point to { center.x + x * half, center.y + y * half };
    return GradientPaint(Gradient::linear(from, to, slice<GradientStop>::from_array(stops), GradientSpread::Pad, GradientInterpolation::Srgb).unwrap(), {}, white(.77f));
}

struct GlassPaint {
    Shape shape;
    Option<BackdropEffect> effect;
    Option<GradientPaint> gradient;
    Color tint { white(0) }, border { white(0) };
    bool shadow {};
};

struct BuildGlass {
    GlassSurface surface;
    Scalar radius;
    friend auto operator==(BuildGlass, BuildGlass) -> bool = default;

    auto operator()(Size size) const -> Result<GlassPaint, UiError> {
        GlassPaint paint { .shape = Shape::rounded_rect({ 0, 0, size.width, size.height }, radius) };
        if (paint.shape.empty())
            return Ok(rstd::move(paint));

        GlassMaterial material { .blur = 10, .saturation = 1.06, .brightness = 1.02, .noise = .022, .highlight = .034 };
        switch (surface) {
        case GlassSurface::Panel: {
            static const auto light = radial_light(Color::from_srgba8(62, 62, 63).unwrap(), Color::from_srgba8(40, 40, 41).unwrap(), .68f);
            paint.gradient = Some(radial_fill(light, paint.shape.bounds, .56f));
            paint.border = Color::from_srgba8(221, 229, 237).unwrap().opacity(.044f);
            break;
        }
        case GlassSurface::Rail:
            material.blur = 8;
            material.noise = .01;
            material.highlight = 0;
            paint.tint = navigation_surface;
            break;
        case GlassSurface::Floating:
        case GlassSurface::Drawer:
            material.blur = 26;
            material.noise = .028;
            material.highlight = .085;
            paint.gradient = Some(floating_fill(paint.shape.bounds, surface == GlassSurface::Drawer));
            paint.border = Color::from_srgba8(233, 239, 245).unwrap().opacity(.105f);
            paint.shadow = true;
            break;
        case GlassSurface::Lens:
            material = { .blur = 16, .highlight = .085 };
            paint.tint = { 0, 0, 0, .16f };
            paint.border = white(.09f);
            break;
        }
        auto effect = make_glass_effect(paint.shape, material);
        if (effect.is_err())
            return Err(UiError::PaintFailed);
        paint.effect = Some(effect.unwrap());
        return Ok(rstd::move(paint));
    }
};

auto draw_glass(ModifierDrawContext &context, const GlassPaint &paint) -> Result<empty, UiError> {
    if (!paint.effect)
        return context.draw_content();
    auto &canvas = context.paint().canvas();
    canvas.backdrop_effect(paint.shape, *paint.effect);
    if (paint.shadow)
        canvas.shadow(paint.shape, { .color = { 0, 0, 0, .3f }, .offset = { 0, 12 }, .sigma = 16, .outer = true });
    if (paint.gradient)
        canvas.fill(paint.shape, *paint.gradient);
    else
        canvas.fill(paint.shape, paint.tint);
    auto drawn = context.draw_content();
    if (drawn.is_err())
        return drawn;
    if (paint.border.a > 0)
        canvas.border(paint.shape, 1, paint.border);
    return Ok(empty {});
}
} // namespace

auto glass(Vec<cx::Element> children, GlassSurface surface = GlassSurface::Panel, Scalar radius = panel_radius) -> cx::Element {
    return cx::stack(rstd::move(children))
        .style(NodeStyleBuilder {}.radius(radius).build())
        .behavior(cx::draw_with_cache(BuildGlass { surface, radius }, draw_glass));
}

void glass_sheen(Canvas &canvas, Shape shape) {
    if (shape.empty())
        return;
    static const auto sheen = [] {
        const GradientStop stops[] { { 0, white(1) }, { .45, white(1), 0 } };
        return Gradient::linear({}, { 0, 1 }, slice<GradientStop>::from_array(stops)).unwrap();
    }();
    canvas.fill(shape, GradientPaint(sheen, { .d = shape.bounds.height, .ty = shape.bounds.y }, white(.012f)));
}

struct BackdropPaint {
    state::Value<Rect> desktop_content;

    auto paint(PaintContext &context) -> Result<empty, UiError> {
        const auto [w, h] = context.size();
        if (w > 0 && h > 0) {
            static const auto base = Color::from_srgba8(16, 16, 17).unwrap();
            static const auto side = radial_light(Color::from_srgba8(32, 32, 33).unwrap(), base, 0);
            static const auto halo = radial_light(Color::from_srgba8(46, 46, 47).unwrap(), base, 0);
            const auto area = Shape::rectangle({ 0, 0, w, h });
            auto &canvas = context.canvas();
            canvas.fill(area, base);
            auto bounds = state::read(desktop_content);
            if (bounds.is_err())
                return Err(UiError::PaintFailed);
            const auto &content = bounds->value();
            if (content.width > 0) {
                static const auto light = radial_light(Color::from_srgba8(40, 40, 41).unwrap(), base, 0);
                const auto center = content.x + content.width * .46;
                const auto radius = rstd::min(Scalar(1080), content.width * .86);
                canvas.fill(area, radial_fill(light, { center - radius, content.y - 420, 2 * radius, 1320 }, .82f));
            } else {
                canvas.fill(area, radial_fill(side, { -.6 * w, -.51 * h, 1.43 * w, 1.52 * h }, .85f));
                canvas.fill(area, radial_fill(halo, { .01 * w, -.37 * h, 1.19 * w, 1.36 * h }, .75f));
            }
        }
        context.children();
        return Ok(empty {});
    }
};
} // namespace examples::gallery::detail
