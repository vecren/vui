export module vui.js:layout;
import :engine;
import :native;
import vui.compose;
import vecjs;

using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vui::js::detail {
auto create_node_ref(Engine &, slice<Value>) -> Value;
auto root_bindings(cx::Element, const Props &) -> cx::Element;
void validate_layout_props(const JsString &, const Props &);
auto layout_item(const JsString &, const Props &, cx::Element) -> cx::Element;
auto layout_container(const JsString &, const Props &, Vec<cx::Element>) -> cx::Element;
auto lazy_arrangement(const Props &) -> cx::LazyArrangement;
auto popup_placement(cx::PopupOptions &, const Props &, cx::CompositionContext &) -> void;
}

namespace vui::js::detail {
namespace {
enum class Placement { BelowStart,
                       BelowEnd,
                       AboveStart,
                       AboveEnd };

struct LayoutEnums {
    static constexpr auto describe(cx::Align *) {
        return NativeEnum<NativeCase<cx::Align::Start, "start">, NativeCase<cx::Align::Center, "center">, NativeCase<cx::Align::End, "end">> {};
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

auto record(Engine &vm, Value value) -> Props {
    cx::require(value.is_Object() && !vm.runtime.heap().is_array(value).unwrap_or(true) && !vm.callable(value),
                "expected a layout record"_str);
    return { vm.weak.upgrade().unwrap(), vm.pin(value) };
}

template <class F>
void each_field(const Props &props, F visit) {
    auto keys = props.engine.get()->runtime.heap().own_keys(props.values.value().as_Object().id);
    cx::require(keys.is_ok(), "cannot enumerate layout properties"_str);
    for (const auto &key : *keys)
        if (key.is_string())
            visit(key.string());
}

void fields(const Props &props, rstd::initializer_list<ref<str>> accepted) {
    each_field(props, [&](const JsString &key) {
        for (auto field : accepted)
            if (key.equals_ascii(field))
                return;
        error(rstd::format("unknown layout property {}", key.to_utf8_lossy().as_str()));
    });
}

auto preferred(const Value &value) -> cx::Preferred {
    if (value.is_Number())
        return dimension(value);
    if (value.is_String()) {
        const auto &text = value.as_String().value;
        if (text.equals_ascii("auto"_str))
            return cx::Auto;
        if (text.equals_ascii("fill"_str))
            return cx::Fill;
        if (text.equals_ascii("max-content"_str))
            return cx::MaxContent;
    }
    error(String::make("expected a nonnegative dimension, auto, fill or max-content"_str));
}

auto axis(Engine &vm, Value value) -> cx::Axis {
    if (!value.is_Object())
        return { .prefer = preferred(value) };
    auto input = record(vm, value);
    fields(input, { "min"_str, "max"_str, "prefer"_str });
    cx::Axis spec { .min = input.number("min"_str) };
    if (auto max = input.get("max"_str); !max.is_Undefined())
        spec.max = dimension(max);
    if (auto prefer = input.get("prefer"_str); !prefer.is_Undefined())
        spec.prefer = preferred(prefer);
    cx::require(spec.valid(), "invalid size interval"_str);
    return spec;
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
        if (kind.equals_ascii("width"_str))
            chain = rstd::move(chain).width(axis(vm, vm.at(op, 1)));
        else if (kind.equals_ascii("height"_str))
            chain = rstd::move(chain).height(axis(vm, vm.at(op, 1)));
        else if (kind.equals_ascii("size"_str)) {
            auto size = record(vm, vm.at(op, 1));
            fields(size, { "width"_str, "height"_str });
            auto width = size.get("width"_str);
            auto height = size.get("height"_str);
            cx::SizeSpec spec;
            if (!width.is_Undefined())
                spec.width = axis(vm, width);
            if (!height.is_Undefined())
                spec.height = axis(vm, height);
            chain = rstd::move(chain).size(spec);
        } else if (kind.equals_ascii("padding"_str)) {
            auto padding = vm.at(op, 1);
            if (padding.is_Number())
                chain = rstd::move(chain).padding(dimension(padding));
            else {
                auto edges = record(vm, padding);
                fields(edges, { "horizontal"_str, "vertical"_str, "left"_str, "right"_str, "top"_str, "bottom"_str });
                chain = rstd::move(chain).padding(insets(edges));
            }
        } else if (kind.equals_ascii("clip"_str))
            chain = rstd::move(chain).clip(arg(1));
        else if (kind.equals_ascii("background"_str)) {
            auto radius = vm.at(op, 2);
            chain = rstd::move(chain).background(rgb(arg(1)), radius.is_Undefined() ? 0 : dimension(radius));
        } else if (kind.equals_ascii("border"_str))
            chain = rstd::move(chain).then(Decoration { Decoration::Kind::Border, arg(3), arg(1), rgb(arg(2)) });
        else if (kind.equals_ascii("shadow"_str))
            chain = rstd::move(chain).then(shadow(Props { vm.weak.upgrade().unwrap(), vm.pin(vm.at(op, 1)) }));
        else if (kind.equals_ascii("opacity"_str))
            chain = rstd::move(chain).then(cx::graphics_layer(GraphicsLayerProperties { .opacity = alpha(arg(1)) }));
        else if (kind.equals_ascii("animateContentSize"_str))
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

void validate_layout_props(const JsString &tag, const Props &props) {
    // Generated components own their domain parameters, even when named width or height.
    static constexpr ref<str> legacy[] {
        "width"_str,
        "height"_str,
        "minWidth"_str,
        "minHeight"_str,
        "maxWidth"_str,
        "maxHeight"_str,
        "fillWidth"_str,
        "fillHeight"_str,
        "weightFill"_str,
        "alignX"_str,
        "alignY"_str,
        "crossAxisAlignment"_str,
        "padding"_str,
        "fitWidth"_str,
        "fitHeight"_str,
        "position"_str,
        "anchor"_str,
        "anchorGap"_str,
        "matchAnchorWidth"_str
    };
    if (tag.equals_ascii("RowItem"_str) || tag.equals_ascii("ColumnItem"_str))
        return fields(props, { "weight"_str, "align"_str, "children"_str });
    if (tag.equals_ascii("StackItem"_str))
        return fields(props, { "matchParent"_str, "align"_str, "children"_str });
    const auto linear = tag.equals_ascii("Row"_str) || tag.equals_ascii("Column"_str);
    each_field(props, [&](const JsString &key) {
        auto reject = [&]() {
            error(rstd::format("unsupported property {}.{}", tag.to_utf8_lossy().as_str(), key.to_utf8_lossy().as_str()));
        };
        for (const auto &old : legacy)
            if (key.equals_ascii(old))
                reject();
        if (key.equals_ascii("weight"_str) || key.equals_ascii("matchParent"_str) ||
            (!linear && (key.equals_ascii("gap"_str) ||
                         (key.equals_ascii("arrangement"_str) && !tag.equals_ascii("LazyColumn"_str)) ||
                         (key.equals_ascii("align"_str) && !tag.equals_ascii("Stack"_str)))) ||
            (key.equals_ascii("axis"_str) && !tag.equals_ascii("ScrollView"_str)) ||
            (key.equals_ascii("role"_str) && !linear && !tag.equals_ascii("Stack"_str) && !tag.equals_ascii("Button"_str)) ||
            (key.equals_ascii("placement"_str) && !tag.equals_ascii("Popup"_str)) ||
            (key.equals_ascii("modifier"_str) && (tag.equals_ascii("Popup"_str) || tag.equals_ascii("PopupHost"_str) ||
                                                  tag.equals_ascii("Slot"_str) || tag.equals_ascii("Provider"_str))))
            reject();
    });
}

auto root_bindings(cx::Element value, const Props &props) -> cx::Element {
    const NativeProps p(props);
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

namespace {
void stack_alignment(const Props &props, auto &align) {
    auto value = props.get("align"_str);
    if (value.is_Undefined())
        return;
    auto pair = record(*props.engine.get(), value);
    fields(pair, { "x"_str, "y"_str });
    const NativeProps input(pair);
    if (auto x = enum_prop<cx::Align>(input, "x"_str))
        align.x = *x;
    if (auto y = enum_prop<cx::Align>(input, "y"_str))
        align.y = *y;
}
}

auto layout_item(const JsString &tag, const Props &props, cx::Element child) -> cx::Element {
    if (tag.equals_ascii("StackItem"_str)) {
        cx::StackItemOptions options;
        options.match_parent = props.boolean("matchParent"_str, false);
        cx::require(!options.match_parent || props.get("align"_str).is_Undefined(),
                    "matchParent cannot specify alignment"_str);
        stack_alignment(props, options.align);
        return cx::stack_item(options, rstd::move(child)).into_element();
    }
    cx::LinearItemOptions options;
    if (auto align = enum_prop<cx::Align>(NativeProps(props), "align"_str))
        options.align = *align;
    if (auto weight = props.get("weight"_str); !weight.is_Undefined()) {
        if (weight.is_Number()) {
            auto w = dimension(weight);
            cx::require(w > 0, "weight must be positive"_str);
            options.weight = w;
        } else {
            auto loose = record(*props.engine.get(), weight);
            fields(loose, { "loose"_str });
            auto w = dimension(loose.get("loose"_str));
            cx::require(w > 0, "weight must be positive"_str);
            options.weight = cx::loose(w);
        }
    }
    if (tag.equals_ascii("RowItem"_str))
        return cx::row_item(options, rstd::move(child)).into_element();
    return cx::column_item(options, rstd::move(child)).into_element();
}

auto layout_container(const JsString &tag, const Props &props, Vec<cx::Element> children) -> cx::Element {
    if (tag.equals_ascii("WithConstraints"_str))
        return constraint_content(props);
    if (tag.equals_ascii("Stack"_str)) {
        cx::StackOptions options;
        stack_alignment(props, options.align);
        return cx::stack(options, rstd::move(children));
    }
    const NativeProps p(props);
    const auto main = enum_prop<MainAxisArrangement>(p, "arrangement"_str).unwrap_or(MainAxisArrangement::Start);
    const auto cross = enum_prop<cx::Align>(p, "align"_str).unwrap_or(cx::Align::Start);
    const auto gap = props.number("gap"_str);
    if (tag.equals_ascii("Row"_str))
        return cx::row(cx::RowOptions { .gap = gap, .arrangement = main, .align = cross }, rstd::move(children));
    return cx::column(cx::ColumnOptions { .gap = gap, .arrangement = main, .align = cross }, rstd::move(children));
}

auto popup_placement(cx::PopupOptions &options, const Props &props, cx::CompositionContext &scope) -> void {
    auto value = props.get("placement"_str);
    if (value.is_Undefined())
        return;
    auto input = record(*props.engine.get(), value);
    const NativeProps p(input);
    auto kind = p.string("kind"_str);
    if (kind.as_str() == "center"_str)
        return fields(input, { "kind"_str });
    auto rtl = cx::read_locale(scope).layout_direction == cx::LayoutDirection::RightToLeft;
    if (kind.as_str() == "point"_str) {
        fields(input, { "kind"_str, "x"_str, "y"_str });
        cx::require(p.has("x"_str), "missing placement.x"_str);
        cx::require(p.has("y"_str), "missing placement.y"_str);
        options.point_placement = Some(cx::PopupPointPlacement { { p.number("x"_str), p.number("y"_str) }, rtl });
        return;
    }
    cx::require(kind.as_str() == "anchor"_str, "unsupported popup placement"_str);
    fields(input, { "kind"_str, "anchor"_str, "side"_str, "gap"_str, "widthPolicy"_str });
    auto trigger = p.required<cx::NodeRef>("anchor"_str);
    auto placement = enum_prop<Placement>(p, "side"_str).unwrap_or(Placement::BelowStart);
    bool above = placement == Placement::AboveStart || placement == Placement::AboveEnd;
    bool end = placement == Placement::AboveEnd || placement == Placement::BelowEnd;
    auto gap = input.number("gap"_str);
    auto locate = [above, right = end != rtl, gap](Rect bounds, Rect area, Size panel) {
        auto before = bounds.y - area.y - gap;
        auto after = area.y + area.height - bounds.y - bounds.height - gap;
        auto up = above ? before >= panel.height || before >= after : after < panel.height && before > after;
        return Point { right ? bounds.x + bounds.width - panel.width : bounds.x,
                       up ? bounds.y - gap - panel.height : bounds.y + bounds.height + gap };
    };
    cx::PopupPlacement anchored { trigger, cx::Action<Point(Rect, Rect, Size)> { locate } };
    if (p.has("widthPolicy"_str)) {
        auto policy = p.string("widthPolicy"_str);
        if (policy.as_str() == "anchor"_str || policy.as_str() == "atLeastAnchor"_str)
            anchored.match_width = Some(cx::PopupAnchorWidth { .at_least = policy.as_str() == "atLeastAnchor"_str });
        else
            cx::require(policy.as_str() == "content"_str, "unsupported anchor width policy"_str);
    }
    options.placement = Some(rstd::move(anchored));
}
}

auto vui::js::NativeProps::decode(compose::Modifier *, const vecjs::Value &value) const -> compose::Modifier {
    return detail::modifier_chain(*props_.engine.get(), value);
}
