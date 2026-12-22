export module vui.js:layout;
import :engine;
import :native;
import vui.compose;
import vecjs;

using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vui::js::detail {
auto create_node_ref(Engine &, slice<Value>) -> Value;
auto styled_layout(cx::Element, const Props &, cx::CompositionContext &) -> cx::Element;
auto layout_container(const JsString &, const Props &, Vec<cx::Element>) -> cx::Element;
auto lazy_arrangement(const Props &) -> cx::LazyArrangement;
auto anchor_popup(cx::PopupOptions &, const Props &, cx::CompositionContext &) -> void;
}

namespace vui::js::detail {
namespace {
enum class Placement { BelowStart,
                       BelowEnd,
                       AboveStart,
                       AboveEnd };

struct LayoutEnums {
    static constexpr auto describe(Alignment *) {
        return NativeEnum<NativeCase<Alignment::Start, "start">, NativeCase<Alignment::Center, "center">, NativeCase<Alignment::End, "end">, NativeCase<Alignment::Stretch, "stretch">> {};
    }
    template <class A>
    static constexpr auto arrangement() {
        return NativeEnum<NativeCase<A::Start, "start">, NativeCase<A::Center, "center">, NativeCase<A::End, "end">, NativeCase<A::SpaceBetween, "spaceBetween">, NativeCase<A::SpaceAround, "spaceAround">, NativeCase<A::SpaceEvenly, "spaceEvenly">> {};
    }
    static constexpr auto describe(MainAxisArrangement *) { return arrangement<MainAxisArrangement>(); }
    static constexpr auto describe(cx::LazyArrangement *) { return arrangement<cx::LazyArrangement>(); }
    static constexpr auto describe(CursorShape *) {
        return NativeEnum<NativeCase<CursorShape::Arrow, "arrow">, NativeCase<CursorShape::Grab, "grab">, NativeCase<CursorShape::Grabbing, "grabbing">, NativeCase<CursorShape::PointingHand, "pointingHand">> {};
    }
    static constexpr auto describe(Placement *) {
        return NativeEnum<NativeCase<Placement::BelowStart, "belowStart">, NativeCase<Placement::BelowEnd, "belowEnd">, NativeCase<Placement::AboveStart, "aboveStart">, NativeCase<Placement::AboveEnd, "aboveEnd">> {};
    }
};

struct Decoration {
    using Node = Decoration;
    enum class Kind { Border,
                      Shadow };
    Kind kind;
    Scalar radius, width;
    Color color;
    Point offset {};

    auto operator==(const Decoration &) const -> bool = default;
    auto create() const -> cx::ComposeResult<Node> { return Ok(*this); }
    auto update(Node &node, cx::BehaviorContext &) const -> cx::ComposeResult<empty> {
        node = *this;
        return Ok(empty {});
    }

    auto draw(ModifierDrawContext &context) -> Result<empty, UiError> {
        const auto size = context.paint().size();
        const auto shape = Shape::rounded_rect({ 0, 0, size.width, size.height }, radius);
        if (kind == Kind::Shadow) {
            context.paint().canvas().shadow(shape, { color, offset, width, true });
            return context.draw_content();
        }
        auto result = context.draw_content();
        if (result && width > 0)
            context.paint().canvas().border(shape, width, color);
        return result;
    }
};

template <class T>
auto enum_prop(const NativeProps &props, ref<str> key) -> Option<T> {
    if (!props.has(key))
        return None();
    return props.optional<T, LayoutEnums>(key);
}

auto dimension(const Value &v) -> Scalar {
    cx::require(v.is_Number() && finite(v.as_Number().value) && v.as_Number().value >= 0,
                "expected a nonnegative dimension"_str);
    return v.as_Number().value;
}

void layout_size(const Value &v, auto apply) {
    if (v.is_Undefined())
        return;
    if (v.is_String()) {
        cx::require(v.as_String().value == name("max-content"_str), "expected a nonnegative dimension or max-content"_str);
        apply(IntrinsicSize::Max);
    } else
        apply(dimension(v));
}

auto alpha(Scalar value) -> Scalar {
    cx::require(value <= 1, "expected alpha between 0 and 1"_str);
    return value;
}

auto insets(const Props &p) -> Insets {
    auto x = p.number("horizontal"_str);
    auto y = p.number("vertical"_str);
    return { p.number("left"_str, x), p.number("top"_str, y), p.number("right"_str, x), p.number("bottom"_str, y) };
}

auto shadow(const Props &p) -> Decoration {
    const auto color = rgb(dimension(p.get("color"_str)));
    const NativeProps fields(p);
    return { Decoration::Kind::Shadow, p.number("radius"_str), dimension(p.get("blur"_str)), color.opacity(float(alpha(p.number("alpha"_str, 1)))), { fields.number("offsetX"_str), fields.number("offsetY"_str) } };
}

auto modifier_chain(Engine &vm, Value modifier) -> cx::Modifier {
    auto ops = vm.field(modifier, name("ops"_str));
    auto count = vm.length(ops);
    cx::require(count <= 1024, "too many modifiers"_str);
    cx::Modifier chain;
    for (Index i {}; i < count; ++i) {
        auto op = vm.at(ops, i);
        auto tag = vm.at(op, 0);
        cx::require(tag.is_String(), "invalid modifier"_str);
        const auto &kind = tag.as_String().value;
        auto arg = [&](Index index) {
            return dimension(vm.at(op, index));
        };
        if (kind == name("padding"_str)) {
            auto padding = vm.at(op, 1);
            if (padding.is_Number())
                chain = rstd::move(chain).padding(dimension(padding));
            else
                chain = rstd::move(chain).padding(insets(Props { vm.weak.upgrade().unwrap(), vm.pin(padding) }));
        } else if (kind == name("clip"_str))
            chain = rstd::move(chain).clip(arg(1));
        else if (kind == name("background"_str)) {
            auto radius = vm.at(op, 2);
            chain = rstd::move(chain).background(rgb(arg(1)), radius.is_Undefined() ? 0 : dimension(radius));
        } else if (kind == name("border"_str))
            chain = rstd::move(chain).then(Decoration { Decoration::Kind::Border, arg(3), arg(1), rgb(arg(2)) });
        else if (kind == name("shadow"_str))
            chain = rstd::move(chain).then(shadow(Props { vm.weak.upgrade().unwrap(), vm.pin(vm.at(op, 1)) }));
        else if (kind == name("opacity"_str))
            chain = rstd::move(chain).then(cx::graphics_layer(GraphicsLayerProperties { .opacity = alpha(arg(1)) }));
        else if (kind == name("animateContentSize"_str))
            chain = rstd::move(chain).animate_content_size();
        else
            error(String::make("unknown modifier"_str));
    }
    return chain;
}

auto constraint_content(const Props &props) -> cx::Element {
    auto &vm = *props.engine.get();
    auto body = props.get("children"_str);
    cx::require(vm.callable(body), "WithConstraints expects a content function"_str);
    return cx::with_constraints(cx::Key { 0 }, [owner = props.engine.clone(), fn = vm.pin(body)](cx::CompositionContext &scope, LayoutConstraints bounds) mutable {
        auto &engine = *owner.get();
        auto value = frozen_record(engine, [&](auto define) {
            define("minWidth"_str, Value::Number(bounds.min_width));
            define("minHeight"_str, Value::Number(bounds.min_height));
            if (bounds.max_width)
                define("maxWidth"_str, Value::Number(*bounds.max_width));
            if (bounds.max_height)
                define("maxHeight"_str, Value::Number(*bounds.max_height));
        });
        auto result = engine.call(fn.value(), { value.value() });
        return engine.render(result.value(), scope);
    });
}
}

auto create_node_ref(Engine &vm, slice<Value> args) -> Value {
    cx::require(args.is_empty(), "createNodeRef expects no arguments"_str);
    return make_handle(vm, cx::NodeRef {}).value();
}

auto styled_layout(cx::Element value, const Props &props, cx::CompositionContext &) -> cx::Element {
    const NativeProps p(props);
    layout_size(props.get("width"_str), [&](auto width) {
        value = rstd::move(value).width(width);
    });
    layout_size(props.get("height"_str), [&](auto height) {
        value = rstd::move(value).height(height);
    });
    if (p.has("minWidth"_str))
        value = rstd::move(value).min_width(props.number("minWidth"_str));
    if (p.has("minHeight"_str))
        value = rstd::move(value).min_height(props.number("minHeight"_str));
    if (p.has("maxWidth"_str))
        value = rstd::move(value).max_width(props.number("maxWidth"_str));
    if (p.has("maxHeight"_str))
        value = rstd::move(value).max_height(props.number("maxHeight"_str));
    if (auto weight = props.get("weight"_str); !weight.is_Undefined())
        value = rstd::move(value).weight(dimension(weight), props.boolean("weightFill"_str, true));
    if (p.has("gap"_str))
        value = rstd::move(value).gap(props.number("gap"_str));
    if (p.has("padding"_str))
        value = rstd::move(value).padding(props.number("padding"_str));
    if (props.boolean("fillWidth"_str, false))
        value = rstd::move(value).align_x(Alignment::Stretch);
    else if (auto align = enum_prop<Alignment>(p, "alignX"_str))
        value = rstd::move(value).align_x(*align);
    if (props.boolean("fillHeight"_str, false))
        value = rstd::move(value).align_y(Alignment::Stretch);
    else if (auto align = enum_prop<Alignment>(p, "alignY"_str))
        value = rstd::move(value).align_y(*align);
    if (p.has("nodeRef"_str))
        value = rstd::move(value).reference(p.required<cx::NodeRef>("nodeRef"_str));
    auto hover = enum_prop<CursorShape>(p, "cursor"_str);
    auto capture = enum_prop<CursorShape>(p, "captureCursor"_str);
    if (hover || capture)
        value = cx::with_pointer_cursors(rstd::move(value), { hover, capture });
    if (p.has("modifier"_str))
        value = rstd::move(value).modifier(p.required<cx::Modifier>("modifier"_str));
    return value;
}

auto lazy_arrangement(const Props &props) -> cx::LazyArrangement {
    return enum_prop<cx::LazyArrangement>(NativeProps(props), "arrangement"_str).unwrap_or(cx::LazyArrangement::Default);
}

auto layout_container(const JsString &tag, const Props &props, Vec<cx::Element> children) -> cx::Element {
    if (tag == name("WithConstraints"_str))
        return constraint_content(props);
    const NativeProps p(props);
    const auto arrangement = enum_prop<MainAxisArrangement>(p, "arrangement"_str);
    const auto cross = enum_prop<Alignment>(p, "crossAxisAlignment"_str);
    const auto main = arrangement ? *arrangement : MainAxisArrangement::Start;
    if (tag == name("Row"_str))
        return cx::row(cx::RowOptions { .arrangement = main, .vertical = cross }, rstd::move(children));
    if (tag == name("Column"_str))
        return cx::column(cx::ColumnOptions { .arrangement = main, .horizontal = cross }, rstd::move(children));
    cx::require(tag == name("Stack"_str), "unknown container tag"_str);
    cx::require(!arrangement && !cross, "Stack does not arrange children along an axis"_str);
    return cx::stack(rstd::move(children));
}

auto anchor_popup(cx::PopupOptions &options, const Props &props, cx::CompositionContext &scope) -> void {
    const NativeProps p(props);
    auto anchor = p.optional<cx::NodeRef>("anchor"_str);
    if (!anchor) {
        cx::require(!p.has("placement"_str) && !p.has("anchorGap"_str) && !p.has("matchAnchorWidth"_str),
                    "popup placement options require an anchor"_str);
        return;
    }
    cx::require(!options.point_placement, "Popup accepts either anchor or position"_str);
    auto trigger = anchor.unwrap();
    auto placement = enum_prop<Placement>(p, "placement"_str).unwrap_or(Placement::BelowStart);
    bool above = placement == Placement::AboveStart || placement == Placement::AboveEnd;
    bool end = placement == Placement::AboveEnd || placement == Placement::BelowEnd;
    auto rtl = cx::read_locale(scope).layout_direction == cx::LayoutDirection::RightToLeft;
    auto gap = props.number("anchorGap"_str);
    auto locate = [above, right = end != rtl, gap](Rect bounds, Rect area, Size panel) {
        auto before = bounds.y - area.y - gap;
        auto after = area.y + area.height - bounds.y - bounds.height - gap;
        auto up = above ? before >= panel.height || before >= after : after < panel.height && before > after;
        return Point { right ? bounds.x + bounds.width - panel.width : bounds.x,
                       up ? bounds.y - gap - panel.height : bounds.y + bounds.height + gap };
    };
    cx::PopupPlacement anchored { trigger, cx::Action<Point(Rect, Rect, Size)> { locate } };
    if (props.boolean("matchAnchorWidth"_str, false))
        anchored.match_width = Some(cx::PopupAnchorWidth {});
    options.placement = Some(rstd::move(anchored));
}
}

auto vui::js::NativeProps::decode(compose::Modifier *, const vecjs::Value &value) const -> compose::Modifier {
    return detail::modifier_chain(*props_.engine.get(), value);
}
