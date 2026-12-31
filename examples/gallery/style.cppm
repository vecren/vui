export module vui.examples.gallery:style;
import :glass;
import vui.compose;
import rstd;

namespace examples::gallery::detail {
using namespace vui;
using namespace rstd::prelude;
using namespace rstd::literals;
namespace cx = vui::compose;

inline const auto panel_surface = Color::from_srgba8(40, 40, 41).unwrap();
inline const auto field_surface = Color::from_srgba8(20, 20, 21).unwrap();
inline const auto control_surface = Color::from_srgba8(60, 60, 62).unwrap();
inline const auto selected_surface = Color::from_srgba8(45, 51, 59).unwrap();
inline const auto pressed_surface = Color::from_srgba8(67, 78, 92).unwrap();
inline const auto accent = Color::from_srgba8(153, 189, 228).unwrap();
inline const auto on_accent = Color::from_srgba8(18, 34, 54).unwrap();
inline const auto pressed_accent = Color::from_srgba8(123, 161, 204).unwrap();
inline const auto track_surface = Color::from_srgba8(64, 70, 74).unwrap();
inline constexpr auto edge = white(.04f);
inline const auto foreground = Color::from_srgba8(243, 245, 246).unwrap();
inline const auto muted = Color::from_srgba8(170, 177, 183).unwrap();
constexpr Scalar panel_padding = 20;
constexpr Scalar panel_gap = 16;
constexpr Scalar column_min = 340;

auto paired(Scalar width) -> bool { return width >= 2 * column_min + panel_gap; }
auto panel_width(Scalar width) -> Scalar { return paired(width) ? (width - panel_gap) / 2 : width; }

auto fill_size() -> cx::Modifier {
    return cx::Modifier {}.size(cx::SizeSpec { .width = { .prefer = cx::Fill }, .height = { .prefer = cx::Fill } });
}

auto label_style() -> NodeStyleBuilder {
    return NodeStyleBuilder {}.hit_test_visible(false);
}

auto text_format(Scalar size, bool bold = false, bool digits = false) -> TextFormat {
    return TextFormatBuilder {}.family(digits ? "monospace"_str : "Noto Sans"_str).size(size).wrap(TextWrap::None).bold(bold).build();
}

auto label(ref<str> text, Scalar size = 14, Color color = foreground, bool bold = false) -> cx::Element {
    return cx::with_semantics(cx::text(text).format(text_format(size, bold)).color(color).style(label_style().build()),
                              { .role = SemanticsRole::Text, .label = String::make(text) });
}

auto button_label(ref<str> text, Color color = foreground) -> cx::Element {
    return label(text, 13, color, true);
}

auto button_style(bool active = false) -> ButtonStyle {
    return ButtonStyleBuilder {}.normal(active ? selected_surface : control_surface).pressed(pressed_surface).focused(active ? selected_surface : control_surface).radius(8).build();
}

auto keycap(ref<str> title) -> cx::Element {
    return cx::row({ .modifier = cx::Modifier {}.height(23).background(control_surface, 5).padding(Insets { 7, 0, 7, 0 }), .align = cx::Align::Center },
                   { label(title, 11, muted) });
}

auto primary_style() -> ButtonStyle {
    return ButtonStyleBuilder {}.normal(accent).focused(accent).pressed(pressed_accent).radius(8).build();
}

auto split(cx::Element start, cx::Element end, Scalar height = 36) -> cx::Element {
    return cx::row({ .modifier = cx::Modifier {}.width(cx::Fill).height(height),
                     .arrangement = MainAxisArrangement::SpaceBetween,
                     .align = cx::Align::Center,
                     .hit_self = false },
                   { rstd::move(start), rstd::move(end) });
}

auto panel_column(Vec<cx::Element> content, Scalar gap = panel_gap, Scalar min_height = 0) -> cx::Element {
    return glass(cx::elements({ cx::column({ .modifier = cx::Modifier {}.width(cx::Fill).height({ .min = min_height }).padding(panel_padding), .gap = gap, .hit_self = false }, rstd::move(content)) }))
        .modifier(cx::Modifier {}.width(cx::Fill));
}

auto panel_pair(Scalar width, cx::Element first, cx::Element second) -> cx::Element {
    if (!paired(width))
        return cx::column({ .modifier = cx::Modifier {}.width(cx::Fill), .gap = panel_gap }, { rstd::move(first), rstd::move(second) });
    return cx::row({ .modifier = cx::Modifier {}.width(cx::Fill), .gap = panel_gap },
                   { cx::row_item({ .weight = 1 }, rstd::move(first)), cx::row_item({ .weight = 1 }, rstd::move(second)) });
}

enum class Glyph { Controls,
                   Lists,
                   Motion,
                   Canvas,
                   Text,
                   Portals,
                   Menu,
                   Search,
                   File,
                   Folder,
                   Mouse,
                   Screen };

struct GalleryIcon {
    using Node = GalleryIcon;
    Glyph glyph;
    Color color;

    auto eq(const Node &other) const -> bool { return glyph == other.glyph && color == other.color; }
    auto ne(const Node &other) const -> bool { return !eq(other); }
    auto create() const -> cx::ComposeResult<Node> { return Ok(*this); }
    auto update(Node &node, cx::BehaviorContext &) const -> cx::ComposeResult<empty> {
        node = *this;
        return Ok(empty {});
    }
    auto draw(ModifierDrawContext &context) -> Result<empty, UiError> {
        auto &out = context.paint().canvas();
        auto stroke = [&](initializer_list<Point> points) {
            PathCommand commands[8];
            if (points.size() > 8)
                return;
            unsigned count = 0;
            for (auto point : points) {
                commands[count] = { count ? PathVerb::Line : PathVerb::Move, point };
                ++count;
            }
            out.stroke_path(Path::create(slice<PathCommand>::from_raw_parts(commands, usize(count))).unwrap(),
                            color,
                            { .width = 1.6, .cap = StrokeCap::Round, .join = StrokeJoin::Round });
        };
        switch (glyph) {
        case Glyph::Search:
            out.border(Shape::circle({ 8, 8 }, 6), 1.6, color);
            stroke({ { 12, 12 }, { 18, 18 } });
            break;
        case Glyph::File:
            out.rect({ 3, 1, 14, 18 }, color, 2);
            out.rect({ 6, 8, 8, 1.5 }, on_accent);
            out.rect({ 6, 12, 6, 1.5 }, on_accent);
            break;
        case Glyph::Folder:
            out.rect({ 0, 3, 8, 6 }, color, 2);
            out.rect({ 0, 5, 20, 12 }, color, 2);
            out.rect({ 1, 7, 18, 1.5 }, on_accent);
            break;
        case Glyph::Mouse:
            out.border(Shape::rounded_rect({ 4, 1, 12, 18 }, 6), 1.5, color);
            out.rect({ 11, 4, 3, 5 }, accent, 1);
            break;
        case Glyph::Screen:
            out.border(Shape::rounded_rect({ 1, 2, 18, 13 }, 2), 1.5, color);
            stroke({ { 10, 15 }, { 10, 18 } });
            stroke({ { 6, 18 }, { 14, 18 } });
            break;
        case Glyph::Controls:
            for (Scalar y : { 3., 10., 17. }) {
                out.rect({ 1, y - 1, 18, 2 }, color);
                out.fill(Shape::rounded_rect({ y == 10 ? 11. : 4., y - 3, 5, 6 }, 2), color);
            }
            break;
        case Glyph::Lists:
        case Glyph::Menu:
            for (Scalar y : { 4., 10., 16. }) {
                if (glyph == Glyph::Lists)
                    out.rect({ 1, y - 1, 3, 2 }, color);
                const Scalar x = glyph == Glyph::Lists ? 6 : 1;
                out.rect({ x, y - 1, 19 - x, 2 }, color);
            }
            break;
        case Glyph::Motion:
            for (Scalar x : { 1., 10. })
                stroke({ { x, 3 }, { x + 8, 10 }, { x, 17 } });
            break;
        case Glyph::Canvas:
            out.border(Shape::rounded_rect({ 1, 1, 18, 18 }, 3), 1.6, color);
            stroke({ { 2, 15 }, { 7, 9 }, { 10, 12 }, { 14, 8 }, { 18, 12 } });
            break;
        case Glyph::Text:
            stroke({ { 3, 7 }, { 3, 3 }, { 17, 3 }, { 17, 7 } });
            stroke({ { 10, 3 }, { 10, 17 } });
            stroke({ { 6, 17 }, { 14, 17 } });
            break;
        case Glyph::Portals:
            stroke({ { 9, 3 }, { 2, 3 }, { 2, 18 }, { 17, 18 }, { 17, 11 } });
            stroke({ { 8, 12 }, { 18, 2 } });
            stroke({ { 11, 2 }, { 18, 2 }, { 18, 9 } });
            break;
        }
        return context.draw_content();
    }
};

auto icon(Glyph glyph, Color color) -> cx::Element {
    return cx::native(LayoutKind::Leaf).modifier(cx::Modifier {}.size(20, 20)).hit_test_visible(false).behavior(GalleryIcon { glyph, color });
}

struct ControlFinish {
    using Node = ControlFinish;
    bool highlight {}, focused {};
    Option<Scalar> radius;

    auto eq(const ControlFinish &other) const noexcept -> bool {
        return highlight == other.highlight && radius == other.radius;
    }
    auto ne(const ControlFinish &other) const noexcept -> bool { return !eq(other); }

    auto create() const -> cx::ComposeResult<Node> { return Ok(Node { .highlight = highlight, .radius = radius }); }
    auto update(Node &node, cx::BehaviorContext &) const -> cx::ComposeResult<empty> {
        node.highlight = highlight;
        node.radius = radius;
        return Ok(empty {});
    }

    void handle(EventContext &context, const RoutedEvent &event) {
        if (event.current != event.target)
            return;
        if (event.input.type != EventType::FocusGained && event.input.type != EventType::FocusLost)
            return;
        focused = event.input.type == EventType::FocusGained;
        context.document().invalidate_paint(event.current).unwrap();
    }

    auto draw(ModifierDrawContext &context) -> Result<empty, UiError> {
        auto &paint = context.paint();
        auto &canvas = paint.canvas();
        const auto size = paint.size();
        const auto shape = Shape::rounded_rect({ 0, 0, size.width, size.height }, radius.unwrap_or(paint.style().radius));
        if (highlight)
            glass_sheen(canvas, shape);
        auto drawn = context.draw_content();
        if (drawn.is_err())
            return drawn;
        if (focused)
            canvas.border(shape, 1.5, accent);
        else if (highlight)
            canvas.border(shape, 1, white(.012f));
        return Ok(empty {});
    }
};

auto control_finish(cx::Element control, bool highlight = true, Option<Scalar> radius = {}) -> cx::Element {
    return rstd::move(control).behavior(ControlFinish { .highlight = highlight, .radius = radius });
}

auto finished_button(cx::Element content, [[clang::annotate("vui.compose.deferred.v2")]] auto action,
                     ButtonStyle appearance, bool highlight = true, ButtonOptions options = { .focus_on_press = false },
                     rstd::source_location source = rstd::source_location::current()) -> cx::Element {
    return control_finish(cx::button(rstd::move(content), rstd::move(action), appearance, options, source),
                          highlight,
                          Some(Scalar(appearance.radius)));
}

struct SliderTrackPaint {
    UiSession &session;

    auto paint(PaintContext &context) -> Result<empty, UiError> {
        auto state = Slider::status(session.document(), context.id());
        if (state.is_err())
            return Err(state.unwrap_err());
        auto &canvas = context.canvas();
        const auto size = context.size();
        const auto radius = rstd::min(Scalar(10), rstd::min(size.width, size.height) / 2);
        if (radius <= 0)
            return Ok(empty {});
        const auto x = radius + (size.width - 2 * radius) * state->ratio;
        const auto y = size.height / 2;
        const auto thickness = rstd::min(Scalar(6), radius);
        canvas.fill(Shape::capsule({ 0, y - thickness / 2, size.width, thickness }), selected_surface);
        canvas.fill(Shape::capsule({ 0, y - thickness / 2, x, thickness }), muted);
        if (session.input().focused() == Some(context.id())) {
            const auto inset = radius * .88;
            canvas.fill(Shape::ellipse({ x - inset, y - inset, 2 * inset, 2 * inset }), panel_surface);
            canvas.border(Shape::ellipse({ x - radius, y - radius, 2 * radius, 2 * radius }), radius - inset, foreground);
        }
        const auto grip = radius * .7;
        canvas.fill(Shape::ellipse({ x - grip, y - grip, 2 * grip, 2 * grip }), foreground);
        return Ok(empty {});
    }
};

auto divider() -> cx::Element {
    return cx::native(LayoutKind::Leaf).style(NodeStyleBuilder {}.background(edge).build()).hit_test_visible(false).modifier(cx::Modifier {}.width(cx::Fill).height(1));
}

auto touch_scroll() -> ScrollStyle {
    return ScrollStyleBuilder {}.motion(ScrollMotionOptionsBuilder {}.enabled(true).build()).build();
}

struct PageLayout {
    Scalar width;
    Insets content_padding;
    friend auto operator==(PageLayout, PageLayout) -> bool = default;

    auto scroll(cx::Element content, rstd::source_location source = rstd::source_location::current()) const -> cx::Element {
        auto body = rstd::move(content).modifier(cx::Modifier {}.width(cx::Fill).padding(content_padding));
        return cx::scroll_view(rstd::move(body), touch_scroll(), source).modifier(fill_size());
    }
};

auto append_label(UiDocument &ui, UiId parent, ref<str> value, NodeStyle style,
                  TextFormat format, Color color) -> Result<UiId, UiError> {
    auto added = ui.append<Text>(parent, style);
    if (added.is_err())
        return Err(added.unwrap_err());
    auto id = added.unwrap();
    auto text = ui.set_text(id, value);
    if (text.is_err())
        return Err(text.unwrap_err());
    auto formatted = ui.set_text_format(id, format);
    if (formatted.is_err())
        return Err(formatted.unwrap_err());
    auto colored = ui.set_text_color(id, color);
    if (colored.is_err())
        return Err(colored.unwrap_err());
    return Ok(id);
}

} // namespace examples::gallery::detail
