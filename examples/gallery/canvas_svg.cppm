export module vui.examples.gallery:canvas_svg;
import :style;
import vui.svg;
import vui.compose;
import rstd;

namespace examples::gallery::detail {
enum class SvgSample { Fill, Caps, Joins };

struct CanvasSvgOptions {
    SvgSample sample{SvgSample::Fill};
    bool alternate_ink{};
    friend auto operator==(CanvasSvgOptions, CanvasSvgOptions) -> bool = default;
};

namespace {
constexpr auto fill_svg = R"svg(
<svg xmlns="http://www.w3.org/2000/svg" viewBox="-80 -80 160 160">
  <circle r="70" fill="#151C32"/>
  <path fill="currentColor" fill-rule="evenodd"
        d="M0-53 15-20 52-16 25 9 32 46 0 28-32 46-25 9-52-16-15-20Z
           M0-13a13 13 0 1 0 0 26 13 13 0 1 0 0-26Z"/>
  <g fill="#EA9A71">
    <rect x="-3" y="-65" width="6" height="6" rx="2"/>
    <rect x="-3" y="-65" width="6" height="6" rx="2" transform="rotate(90)"/>
    <rect x="-3" y="-65" width="6" height="6" rx="2" transform="rotate(180)"/>
    <rect x="-3" y="-65" width="6" height="6" rx="2" transform="rotate(270)"/>
  </g>
</svg>
)svg"_str;

constexpr auto caps_svg = R"svg(
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 360 100">
  <g fill="#151C32">
    <rect x="8" y="10" width="104" height="80" rx="16"/>
    <rect x="128" y="10" width="104" height="80" rx="16"/>
    <rect x="248" y="10" width="104" height="80" rx="16"/>
  </g>
  <g fill="none" stroke="currentColor" stroke-width="18">
    <path d="M34 50h52" stroke-linecap="butt"/>
    <path d="M154 50h52" stroke-linecap="round"/>
    <path d="M274 50h52" stroke-linecap="square"/>
  </g>
</svg>
)svg"_str;

constexpr auto joins_svg = R"svg(
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 360 100">
  <g fill="#151C32">
    <rect x="8" y="10" width="104" height="80" rx="16"/>
    <rect x="128" y="10" width="104" height="80" rx="16"/>
    <rect x="248" y="10" width="104" height="80" rx="16"/>
  </g>
  <g fill="none" stroke="currentColor" stroke-width="16" stroke-linecap="round">
    <path d="M34 70l26-33 26 33" stroke-linejoin="miter"/>
    <path d="M154 70l26-33 26 33" stroke-linejoin="round"/>
    <path d="M274 70l26-33 26 33" stroke-linejoin="bevel"/>
  </g>
</svg>
)svg"_str;

auto load_svg(ref<str> xml) -> Option<svg::Picture> {
    auto doc = vecsvg::read(xml.as_bytes());
    if (doc.is_err()) {
        auto error = doc.unwrap_err();
        rstd::io::eprintln("SVG at {}:{}: {}", error.line, error.column, error.detail.as_str());
        return None();
    }
    auto prepared = svg::prepare(*doc);
    if (prepared.is_err())
        return None();
    return Some(prepared.unwrap());
}

auto svg_picture(SvgSample sample) -> const Option<svg::Picture> & {
    switch (sample) {
    case SvgSample::Fill: {
        static const auto picture = load_svg(fill_svg);
        return picture;
    }
    case SvgSample::Caps: {
        static const auto picture = load_svg(caps_svg);
        return picture;
    }
    case SvgSample::Joins: {
        static const auto picture = load_svg(joins_svg);
        return picture;
    }
    }
}

struct SvgPainter {
    using State = SvgPainter;
    CanvasSvgOptions options;

    auto create() const -> State { return *this; }
    void update(State &state, cx::BehaviorContext &) const { state = *this; }

    auto draw(ModifierDrawContext &context) -> Result<empty, UiError> {
        auto &paint = context.paint();
        auto &ink = paint.canvas();
        const auto size = paint.size();
        const auto stage = Shape::rounded_rect({0, 0, size.width, size.height}, panel_radius);
        ink.fill(stage, Color::from_srgba8(11, 14, 23).unwrap());
        ink.border(stage, 1, white(.14f));
        if (size.width < 24 || size.height < 24)
            return Ok(empty{});

        const auto &picture = svg_picture(options.sample);
        if (!picture)
            return Err(UiError::PaintFailed);
        const auto accent = options.alternate_ink ? Color::from_srgba8(123, 225, 203).unwrap()
                                                  : Color::from_srgba8(170, 168, 255).unwrap();
        const auto width = rstd::min(size.width - 24, options.sample == SvgSample::Fill ? 300. : 520.);
        const auto height = rstd::min(size.height - 24, 300.);
        return svg::draw(ink, *picture, {(size.width - width) / 2, (size.height - height) / 2, width, height},
                         {.current_color = accent});
    }
};
}

auto svg_canvas(CanvasSvgOptions options) -> cx::Element {
    return cx::native(LayoutKind::Leaf)
        .style(fill().hit_test_visible(false).build())
        .behavior(cx::Key{"canvas-svg"_str}, SvgPainter{options});
}
}
