export module vui.examples.gallery:canvas_svg;
import :style;
import vui.svg;
import vui.compose;
import vui.examples;
import rstd;

namespace examples::gallery::detail {
enum class SvgSample { Fill, Caps, Joins, Gradients, Use, Clips, Composite, Stroke, Effects };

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

constexpr auto gradients_svg = R"svg(
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 508 210">
  <defs>
    <linearGradient id="spectrum" x2="64%" y2="100%">
      <stop offset="0" stop-color="currentColor"/>
      <stop offset=".54" stop-color="#9565E8"/>
      <stop offset="1" stop-color="#EA8F77"/>
    </linearGradient>
    <linearGradient id="ribbon" href="#spectrum" gradientTransform="rotate(-14 .5 .5)"/>
    <linearGradient id="trace" gradientUnits="userSpaceOnUse" x1="36" x2="106" spreadMethod="reflect">
      <stop offset="0" stop-color="#FFE5CD"/>
      <stop offset="1" stop-color="#502B94" stop-opacity=".45"/>
    </linearGradient>
    <radialGradient id="aura" cx="54%" cy="57%" r="64%" fx="33%" fy="29%" fr="7%">
      <stop offset="0" stop-color="#D4FFF2"/>
      <stop offset=".32" stop-color="#7DE5CF"/>
      <stop offset=".68" stop-color="#3972BF"/>
      <stop offset="1" stop-color="#1A2444"/>
    </radialGradient>
  </defs>
  <rect x="8" y="12" width="238" height="186" rx="24" fill="url(#ribbon)"/>
  <path d="M36 135C74 135 81 67 124 67S174 135 218 135" fill="none" stroke="url(#trace)"
        stroke-width="9" stroke-linecap="round"/>
  <rect x="262" y="12" width="238" height="186" rx="24" fill="#151C32"/>
  <ellipse cx="381" cy="105" rx="92" ry="80" fill="url(#aura)"/>
</svg>
)svg"_str;

constexpr auto use_svg = R"svg(
<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" viewBox="0 0 508 210">
  <g fill="currentColor">
    <use href="#rosette" x="86" y="108"/>
    <use xlink:href="#rosette" x="254" y="108" color="#6CDECC"/>
    <use href="#rosette" x="422" y="108" color="#F4B08B"/>
  </g>
  <use href="#sparkle" x="18" y="41" width="24" height="24" fill="#E5E1FF"/>
  <use href="#sparkle" x="466" y="147" width="24" height="24" fill="#FFE9D8"/>
  <defs>
    <g id="rosette">
      <circle r="66" fill="#151C32"/>
      <circle r="56" fill="none" stroke="currentColor" stroke-opacity=".22" stroke-width="1.5"/>
      <use href="#petal"/>
      <use href="#petal" transform="rotate(60)"/>
      <use href="#petal" transform="rotate(120)"/>
      <use href="#petal" transform="rotate(180)"/>
      <use href="#petal" transform="rotate(240)"/>
      <use href="#petal" transform="rotate(300)"/>
      <circle r="7" fill="#F4F3FF"/>
    </g>
    <path id="petal" d="M0-15C-17-21-15-39 0-48C15-39 17-21 0-15Z"/>
    <symbol id="sparkle" viewBox="0 0 24 24">
      <path d="M12 0Q14 10 24 12Q14 14 12 24Q10 14 0 12Q10 10 12 0Z"/>
    </symbol>
  </defs>
</svg>
)svg"_str;

constexpr auto clips_svg = R"svg(
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 508 210">
  <defs>
    <path id="ring" d="M121 30a75 75 0 1 0 0 150a75 75 0 1 0 0-150Z
                        M121 64a41 41 0 1 0 0 82a41 41 0 1 0 0-82Z"/>
    <clipPath id="orbit">
      <use href="#ring" clip-rule="evenodd"/>
      <circle cx="172" cy="128" r="27"/>
    </clipPath>
    <clipPath id="leaf" clipPathUnits="objectBoundingBox">
      <path d="M.09.64C.18.22.52.03.94.10C.90.57.59.88.17.91Z"/>
    </clipPath>
    <clipPath id="window" transform="rotate(-10 117 95)">
      <rect x="30" y="27" width="175" height="134" rx="30"/>
    </clipPath>
    <linearGradient id="night" x2="90%" y2="100%">
      <stop stop-color="currentColor"/>
      <stop offset="1" stop-color="#6555DF"/>
    </linearGradient>
    <linearGradient id="tide" x2="100%" y2="100%">
      <stop stop-color="#B6F7D7"/>
      <stop offset="1" stop-color="#287CB2"/>
    </linearGradient>
  </defs>
  <rect x="8" y="12" width="228" height="186" rx="24" fill="#151C32"/>
  <g clip-path="url(#orbit)">
    <rect x="31" y="22" width="180" height="164" fill="url(#night)"/>
    <path d="M25 136Q104 67 210 131" fill="none" stroke="#EBC3FF" stroke-width="12"/>
    <path d="M20 163Q105 90 220 151" fill="none" stroke="#F5AE9F" stroke-width="8"/>
  </g>
  <rect x="262" y="12" width="238" height="186" rx="24" fill="#151C32"/>
  <g transform="translate(262 12)" clip-path="url(#window)">
    <rect x="13" y="10" width="210" height="164" fill="url(#tide)" clip-path="url(#leaf)"/>
  </g>
</svg>
)svg"_str;

constexpr auto composite_svg = R"svg(
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 508 210">
  <defs><clipPath id="shell"><rect x="8" y="12" width="238" height="186" rx="24"/></clipPath></defs>
  <rect x="8" y="12" width="238" height="186" rx="24" fill="#151C32"/>
  <g opacity=".58" clip-path="url(#shell)">
    <circle cx="101" cy="102" r="64" fill="currentColor"/>
    <circle cx="151" cy="119" r="68" fill="#55DDBD"/>
    <circle cx="221" cy="119" r="42" fill="#F1B7A1"/>
  </g>
  <rect x="262" y="12" width="238" height="186" rx="24" fill="#151C32"/>
  <g style="isolation:isolate">
    <circle cx="352" cy="104" r="61" fill="#BCA9FF"/>
    <circle cx="407" cy="104" r="61" fill="#F5C19B" style="mix-blend-mode:multiply"/>
    <circle cx="379" cy="131" r="40" fill="#2C8784" style="mix-blend-mode:screen"/>
  </g>
</svg>
)svg"_str;

constexpr auto stroke_svg = R"svg(
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 508 210">
  <defs>
    <marker id="tip" viewBox="0 0 10 10" markerWidth="4" markerHeight="4" refX="8" refY="5" orient="auto">
      <path d="M0 0L10 5L0 10Z" fill="#F5BC9E"/>
    </marker>
  </defs>
  <rect x="8" y="12" width="238" height="186" rx="24" fill="#151C32"/>
  <path d="M31 135C73 37 120 41 151 104S194 161 224 75" fill="none" stroke="currentColor"
        stroke-width="7" stroke-linecap="round" stroke-dasharray="7 4" stroke-dashoffset="2"
        pathLength="100" marker-end="url(#tip)"/>
  <rect x="262" y="12" width="238" height="186" rx="24" fill="#151C32"/>
  <g transform="translate(283 52) scale(1.8 .6)" fill="#243152" stroke="#74E0CB" stroke-width="6">
    <rect width="100" height="54" x="4" y="4" rx="13"/>
    <rect width="100" height="54" x="4" y="124" rx="13" vector-effect="non-scaling-stroke"
          stroke="#F0B898" paint-order="stroke fill"/>
  </g>
</svg>
)svg"_str;

constexpr auto effects_svg = R"svg(
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 508 210">
  <defs>
    <linearGradient id="fade">
      <stop stop-color="#fff"/>
      <stop offset="1" stop-color="#000"/>
    </linearGradient>
    <mask id="veil" maskUnits="userSpaceOnUse" x="16" y="20" width="144" height="172" mask-type="luminance">
      <rect x="20" y="25" width="136" height="160" fill="url(#fade)"/>
    </mask>
    <pattern id="tiles" patternUnits="userSpaceOnUse" width="20" height="20" patternTransform="rotate(15)">
      <circle cx="10" cy="10" r="4" fill="#8CE5CA"/>
    </pattern>
    <filter id="shadow" filterUnits="userSpaceOnUse" x="339" y="22" width="148" height="166"
            color-interpolation-filters="sRGB">
      <feDropShadow dx="3" dy="12" stdDeviation="8" flood-color="#9A6FFE" flood-opacity=".85"/>
    </filter>
  </defs>
  <rect x="8" y="12" width="155" height="186" rx="24" fill="#151C32"/>
  <rect x="173" y="12" width="162" height="186" rx="24" fill="#151C32"/>
  <rect x="345" y="12" width="155" height="186" rx="24" fill="#151C32"/>
  <g mask="url(#veil)">
    <circle cx="73" cy="96" r="50" fill="currentColor"/>
    <circle cx="96" cy="124" r="47" fill="#EFA48E"/>
  </g>
  <circle cx="254" cy="105" r="63" fill="#29365F"/>
  <circle cx="254" cy="105" r="60" fill="url(#tiles)"/>
  <rect x="376" y="57" width="94" height="83" rx="20" fill="#D3BBFA" filter="url(#shadow)"/>
</svg>
)svg"_str;

auto load_svg(ref<str> xml) -> Option<svg::Picture> {
    auto doc = vecsvg::read(xml.as_bytes());
    if (doc.is_err()) {
        auto error = doc.unwrap_err();
        examples::report_error(rstd::format("SVG at {}:{}: {}", error.line, error.column, error.detail.as_str()));
        return None();
    }
    auto prepared = svg::prepare(*doc);
    if (prepared.is_err()) {
        examples::report_error(rstd::format("SVG preparation failed with UI error {}", unsigned(prepared.unwrap_err())));
        return None();
    }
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
    case SvgSample::Gradients: {
        static const auto picture = load_svg(gradients_svg);
        return picture;
    }
    case SvgSample::Use: {
        static const auto picture = load_svg(use_svg);
        return picture;
    }
    case SvgSample::Clips: {
        static const auto picture = load_svg(clips_svg);
        return picture;
    }
    case SvgSample::Composite: {
        static const auto picture = load_svg(composite_svg);
        return picture;
    }
    case SvgSample::Stroke: {
        static const auto picture = load_svg(stroke_svg);
        return picture;
    }
    case SvgSample::Effects: {
        static const auto picture = load_svg(effects_svg);
        return picture;
    }
    }
}

struct SvgPainter {
    using Node = SvgPainter;
    CanvasSvgOptions options;

    auto eq(const SvgPainter &other) const noexcept -> bool { return options == other.options; }
    auto ne(const SvgPainter &other) const noexcept -> bool { return !eq(other); }

    auto create() const -> cx::ComposeResult<Node> { return Ok(Node(*this)); }
    auto update(Node &node, cx::BehaviorContext &) const -> cx::ComposeResult<empty> {
        node.options = options;
        return Ok(empty {});
    }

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
        .hit_test_visible(false)
        .modifier(fill_size())
        .behavior(SvgPainter { options });
}
}
