module vui.compose;
import :element;
import :callables;
import :focus;
import :types;
using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Rc;
using vui::compose::detail::composition_allocator;
using vui::compose::detail::make_composition_rc;

namespace vui::compose {
namespace {
auto forwards_modifiers(ElementKind kind) -> bool {
    return kind == ElementKind::Component || kind == ElementKind::Fragment || kind == ElementKind::Provider ||
           kind == ElementKind::Movable;
}

struct SemanticsModifier {
    struct Node {
        auto attach(BehaviorContext &context, rstd::rc::Weak<Node>) -> ComposeResult<EffectLease> {
            return Ok(EffectLease([&session = context.session(), id = context.target(), role = context.role()] {
                session.semantics().clear_modifier(id, role);
            }));
        }
    };
    SemanticsPatch patch;
    SemanticsMerge merge;

    auto operator==(const SemanticsModifier &) const -> bool = default;
    auto create() const -> ComposeResult<Node> { return Ok(Node {}); }
    auto update(Node &, BehaviorContext &context) const -> ComposeResult<empty> {
        auto described = context.session().semantics().set_modifier(context.target(), context.role(), patch.clone(), merge);
        if (described.is_err())
            return Err(ComposeError(ComposeStage::Effect, Some(described.unwrap_err())));
        return Ok(empty {});
    }
};
}
ElementData::ElementData() = default;
ElementData::~ElementData() = default;

ElementData::ElementData(const ElementData &other)
    : kind(other.kind), layout(other.layout), style(other.style),
      key(other.key.is_some() ? Some(Key(*other.key)) : None<Key>()),
      identity(other.identity.is_some() ? Some(CallIdentity(*other.identity)) : None<CallIdentity>()),
      text(other.text.is_some() ? Some(UiTextValue(*other.text)) : None<UiTextValue>()),
      component_type(other.component_type), dynamic_type(other.dynamic_type), view(other.view),
      movable(other.movable), parameters(other.parameters),
      evaluation(other.evaluation), evaluated_call(other.evaluated_call), adapter(other.adapter), focus(other.focus),
      reference(other.reference.is_some() ? Some(NodeRef(*other.reference)) : None<NodeRef>()),
      premeasure(other.premeasure),
      saved_item(other.saved_item ? Some(SavedItemSource(*other.saved_item)) : None<SavedItemSource>()),
      activation_reason(other.activation_reason), overlay(other.overlay),
      retain_native(other.retain_native), reuse_when_shared(other.reuse_when_shared), precompose(other.precompose),
      invalid(other.invalid), source(other.source), diagnostic_label(other.diagnostic_label) {
    if (other.image.is_some()) {
        const auto &source = *other.image;
        image = Some(UiImageValue { source.data.is_some() ? Some(ImageData(*source.data)) : None<ImageData>(), source.fit, source.sampling, source.tint, source.radial });
    }
    modifiers.reserve(other.modifiers.len());
    for (const auto &modifier : other.modifiers)
        modifiers.push(ElementModifier(modifier));
    behaviors.reserve(other.behaviors.len());
    for (const auto &behavior : other.behaviors)
        behaviors.push(BehaviorDeclaration(behavior));
    locals.reserve(other.locals.len());
    for (const auto &local : other.locals)
        locals.push(LocalBinding(local));
    children.reserve(other.children.len());
    for (const auto &child : other.children)
        children.push(Element(child));
}

Element::Element() : data_(make_composition_rc<ElementData>()) {}
Element::Element(Rc<ElementData> data) : data_(rstd::move(data)) {}
Element::Element(const Element &other) : data_(other.data_.clone()) {}
Element::Element(Element &&) noexcept = default;
auto Element::operator=(const Element &other) -> Element & {
    data_ = other.data_.clone();
    return *this;
}
auto Element::operator=(Element &&) noexcept -> Element & = default;
Element::~Element() noexcept = default;
auto Element::copy() const -> Element { return Element(make_composition_rc<ElementData>(*data_.get())); }
auto Element::owned() && -> Element { return data_.is_unique() ? rstd::move(*this) : copy(); }

auto set_overlay_role(Element value, OverlayRole role) -> Element {
    auto result = rstd::move(value).owned();
    result.data_.get()->overlay = role;
    return result;
}

auto with_saved_item(Element value, Rc<SaveableStateHolder> holder, Key key, SaveableAccess access) -> Element {
    auto item = rstd::move(value).owned();
    item.data_.get()->saved_item = Some(SavedItemSource { rstd::move(holder), rstd::move(key), access });
    return item;
}

auto saveable_state_scope(const SaveableScope &scope, const Key &key, Content content, SaveableAccess access)
    -> Element {
    auto body = content.compose(Key { "saveable-content"_str });
    return with_saved_item(fragment({ rstd::move(body) }), scope.holder_.clone(), Key(key), access);
}

template <ModifierKind Kind, class Update>
auto Element::with_style_update(Update update) && -> Element {
    auto next = rstd::move(*this).owned();
    if (forwards_modifiers(next.data_->kind)) {
        auto modifier = ElementModifier(Kind);
        update(modifier.style);
        next.data_.get()->modifiers.push(rstd::move(modifier));
    } else
        update(next.data_.get()->style);
    return next;
}

auto Element::style(NodeStyle value) && -> Element {
    return rstd::move(*this).with_style_update<ModifierKind::Style>([&](NodeStyle &style) {
        style = rstd::move(value);
    });
}

template <ModifierKind Kind, class T, class Style>
auto Element::with_style_field(T Style::*field, T value) && -> Element {
    return rstd::move(*this).with_style_update<Kind>([&](NodeStyle &style) {
        if constexpr (rstd::mtp::same_as<Style, LinearLayoutOptions>)
            style.layout.linear.*field = rstd::move(value);
        else if constexpr (rstd::mtp::same_as<Style, LayoutStyle>)
            style.layout.*field = rstd::move(value);
        else
            style.*field = rstd::move(value);
    });
}

auto Element::layout(LayoutStyle value) && -> Element {
    return rstd::move(*this).with_style_field<ModifierKind::Layout>(&NodeStyle::layout, rstd::move(value));
}

auto Element::linear_layout(LinearLayoutOptions value) && -> Element {
    return rstd::move(*this).with_style_field<ModifierKind::LinearLayout>(&LayoutStyle::linear, rstd::move(value));
}

auto Element::arrangement(MainAxisArrangement value) && -> Element {
    return rstd::move(*this).with_style_field<ModifierKind::Arrangement>(&LinearLayoutOptions::arrangement, value);
}

auto Element::cross_axis_alignment(Option<Alignment> value) && -> Element {
    return rstd::move(*this).with_style_field<ModifierKind::CrossAxisAlignment>(
        &LinearLayoutOptions::cross_axis_alignment,
        value);
}

auto Element::weight(Scalar value, bool fill) && -> Element {
    return rstd::move(*this).with_style_update<ModifierKind::Weight>([&](NodeStyle &style) {
        style.layout.weight = value;
        style.layout.weight_fill = fill;
    });
}

auto Element::width(Option<Scalar> value) && -> Element {
    return rstd::move(*this).with_style_update<ModifierKind::Width>([&](NodeStyle &style) {
        style.layout.width = value;
        style.layout.intrinsic_width = IntrinsicSize::Auto;
    });
}

auto Element::width(IntrinsicSize value) && -> Element {
    return rstd::move(*this).with_style_update<ModifierKind::Width>([&](NodeStyle &style) {
        style.layout.width = None();
        style.layout.intrinsic_width = value;
    });
}

auto Element::height(Option<Scalar> value) && -> Element {
    return rstd::move(*this).with_style_update<ModifierKind::Height>([&](NodeStyle &style) {
        style.layout.height = value;
        style.layout.intrinsic_height = IntrinsicSize::Auto;
    });
}

auto Element::height(IntrinsicSize value) && -> Element {
    return rstd::move(*this).with_style_update<ModifierKind::Height>([&](NodeStyle &style) {
        style.layout.height = None();
        style.layout.intrinsic_height = value;
    });
}

auto Element::min_width(Scalar value) && -> Element {
    return rstd::move(*this).with_style_field<ModifierKind::MinWidth>(&LayoutStyle::min_width, value);
}

auto Element::min_height(Scalar value) && -> Element {
    return rstd::move(*this).with_style_field<ModifierKind::MinHeight>(&LayoutStyle::min_height, value);
}

auto Element::max_width(Option<Scalar> value) && -> Element {
    return rstd::move(*this).with_style_field<ModifierKind::MaxWidth>(&LayoutStyle::max_width, value);
}

auto Element::max_height(Option<Scalar> value) && -> Element {
    return rstd::move(*this).with_style_field<ModifierKind::MaxHeight>(&LayoutStyle::max_height, value);
}

auto Element::align_x(Alignment value) && -> Element {
    return rstd::move(*this).with_style_field<ModifierKind::AlignX>(&LayoutStyle::horizontal, value);
}

auto Element::align_y(Alignment value) && -> Element {
    return rstd::move(*this).with_style_field<ModifierKind::AlignY>(&LayoutStyle::vertical, value);
}

auto Element::background(Color value) && -> Element {
    return rstd::move(*this).with_style_field<ModifierKind::Background>(&NodeStyle::background, value);
}

auto Element::hit_self(bool value) && -> Element {
    return rstd::move(*this).with_style_field<ModifierKind::HitSelf>(&NodeStyle::hit_self, value);
}

auto Element::hit_test_visible(bool value) && -> Element {
    return rstd::move(*this).with_style_field<ModifierKind::HitTestVisible>(&NodeStyle::hit_test_visible, value);
}

auto Element::gap(Scalar value) && -> Element {
    return rstd::move(*this).with_style_field<ModifierKind::Gap>(&LayoutStyle::gap, value);
}

auto Element::padding(Scalar value) && -> Element {
    return rstd::move(*this).with_style_field<ModifierKind::Padding>(&LayoutStyle::padding, value);
}

auto Element::format(TextFormat value) && -> Element {
    auto next = rstd::move(*this).owned();
    if (forwards_modifiers(next.data_->kind)) {
        auto modifier = ElementModifier(ModifierKind::Format);
        modifier.text = Some(UiTextValue {});
        modifier.text->set_format(value);
        next.data_.get()->modifiers.push(rstd::move(modifier));
    } else if (next.data_->text.is_some())
        next.data_.get()->text->set_format(value);
    else
        next.data_.get()->invalid = true;
    return next;
}

auto Element::color(Color value) && -> Element {
    auto next = rstd::move(*this).owned();
    if (forwards_modifiers(next.data_->kind)) {
        auto modifier = ElementModifier(ModifierKind::Color);
        modifier.color = value;
        next.data_.get()->modifiers.push(rstd::move(modifier));
    } else if (next.data_->text.is_some())
        next.data_.get()->text->color = value;
    else
        next.data_.get()->invalid = true;
    return next;
}

auto Element::reference(NodeRef value) && -> Element {
    auto next = rstd::move(*this).owned();
    if (forwards_modifiers(next.data_->kind)) {
        auto modifier = ElementModifier(ModifierKind::Reference);
        modifier.reference = Some(rstd::move(value));
        next.data_.get()->modifiers.push(rstd::move(modifier));
    } else
        next.data_.get()->reference = Some(rstd::move(value));
    return next;
}

auto Element::behavior(BehaviorDeclaration value) && -> Element {
    return rstd::move(*this).with_behavior(rstd::move(value), ModifierKind::Behavior);
}

auto Element::modifier(const Modifier &value) const & -> Element { return Element(*this).modifier(value); }

auto Element::modifier(const Modifier &value) && -> Element {
    if (value.is_empty())
        return rstd::move(*this);
    auto next = rstd::move(*this).owned();
    auto &data = *next.data_.get();
    if (forwards_modifiers(data.kind)) {
        ElementModifier pending(ModifierKind::OuterChain);
        pending.chain = value;
        data.modifiers.push(rstd::move(pending));
    } else {
        MemoryVector<BehaviorDeclaration> chain { composition_allocator() };
        chain.reserve(value.elements().len() + data.behaviors.len());
        chain.extend_from_slice(value.elements());
        chain.append(data.behaviors);
        data.behaviors = rstd::move(chain);
    }
    return next;
}

auto Element::with_behavior(BehaviorDeclaration value, ModifierKind kind) && -> Element {
    auto next = rstd::move(*this).owned();
    auto &data = *next.data_.get();
    if (forwards_modifiers(data.kind)) {
        auto modifier = ElementModifier(kind);
        modifier.behavior = Some(rstd::move(value));
        data.modifiers.push(rstd::move(modifier));
    } else {
        data.behaviors.push(rstd::move(value));
    }
    return next;
}

auto Element::with_focus(ElementFocus value) && -> Element {
    auto next = rstd::move(*this).owned();
    auto &data = *next.data_.get();
    if (forwards_modifiers(data.kind)) {
        auto modifier = ElementModifier(ModifierKind::Focus);
        modifier.focus = make_composition_rc<ElementFocus>(rstd::move(value));
        data.modifiers.push(rstd::move(modifier));
        return next;
    }
    auto focus = data.focus ? *data.focus : ElementFocus {};
    if (value.properties) {
        focus.properties = value.properties;
        focus.route = rstd::move(value.route);
    }
    if (value.target)
        focus.target = value.target;
    if (value.restorer) {
        focus.restorer = value.restorer;
        focus.restore_route = rstd::move(value.restore_route);
    }
    focus.group |= value.group;
    auto declaration = focus_policy_behavior(focus);
    data.focus = make_composition_rc<ElementFocus>(rstd::move(focus));
    for (auto &behavior : data.behaviors) {
        if (behavior.element->type() == declaration.element->type()) {
            behavior = rstd::move(declaration);
            return next;
        }
    }
    data.behaviors.push(rstd::move(declaration));
    return next;
}

auto semantics(SemanticsPatch patch) -> BehaviorDeclaration {
    return BehaviorDeclaration(SemanticsModifier { rstd::move(patch), SemanticsMerge::Merge });
}

auto clear_and_set_semantics(SemanticsPatch patch) -> BehaviorDeclaration {
    return BehaviorDeclaration(SemanticsModifier { rstd::move(patch), SemanticsMerge::ClearAndSet });
}

auto with_semantics(Element element, SemanticsProperties properties) -> Element {
    SemanticsPatch patch {
        .role = Some(properties.role),
        .label = Some(rstd::move(properties.label)),
        .value = Some(rstd::move(properties.value)),
        .actions = properties.actions,
        .merge_descendants = properties.merge_descendants,
        .checked = properties.checked,
        .collection = properties.collection,
        .exclude_subtree = Some(properties.exclude_subtree),
        .progress = properties.progress,
        .indeterminate = Some(properties.indeterminate),
        .selected = properties.selected,
        .collection_position = properties.collection_position,
        .password = Some(properties.password),
        .expanded = properties.expanded,
        .live_region = Some(properties.live_region),
        .long_press_label = Some(rstd::move(properties.long_press_label)),
    };
    auto modifier = Modifier {}.then(SemanticsModifier { rstd::move(patch), SemanticsMerge::Replace });
    return rstd::move(element).modifier(modifier);
}

auto native(LayoutKind kind, Vec<Element> children, rstd::source_location source) -> Element {
    return detail::native_with_children(kind, detail::into_composition_vector(rstd::move(children)), source);
}

namespace {
template <class T>
struct ChildPlacement {
    struct Node {};
    const ParentDataKey<T> *key;
    T value;
    auto create() const -> ComposeResult<Node> { return Ok(Node {}); }
    auto update(Node &, BehaviorContext &) const -> ComposeResult<empty> { return Ok(empty {}); }
    auto operator==(const ChildPlacement &) const -> bool = default;
    void modify_parent_data(ParentData &data) const {
        // Parent data is collected inside-out. The last scoped request wins.
        if (!data.get(*key))
            data.set(*key, T(value));
    }
};

struct ChildWeight : ChildPlacement<Scalar> {
    const ParentDataKey<bool> *fill_key;
    bool fill;
    auto operator==(const ChildWeight &) const -> bool = default;
    void modify_parent_data(ParentData &data) const {
        if (!data.get(*key)) {
            data.set(*key, value);
            data.set(*fill_key, fill);
        }
    }
};

auto child_weight(const ParentDataKey<Scalar> &key, const ParentDataKey<bool> &fill_key, Scalar value, bool fill) -> Modifier {
    require(finite(value) && value > 0, "child weight must be finite and positive"_str);
    return Modifier {}.then(ChildWeight { { &key, value }, &fill_key, fill });
}
auto child_alignment(const ParentDataKey<Alignment> &key, Alignment value) -> Modifier {
    require(valid_alignment(value), "invalid child alignment"_str);
    return Modifier {}.then(ChildPlacement<Alignment> { &key, value });
}
auto describe_container(LayoutKind kind, const auto &options, LayoutStyle layout, MemoryVector<Element> children,
                        rstd::source_location source) -> Element {
    NodeStyle style;
    style.layout = layout;
    style.hit_self = options.hit_self;
    style.hit_test_visible = options.hit_test_visible;
    return detail::apply_native_options(detail::native_with_children(kind, rstd::move(children), source),
                                        style,
                                        options.modifier,
                                        options.reference);
}
}

auto RowScope::weight(Scalar value, bool fill) const -> Modifier {
    return child_weight(row_child_weight, row_child_weight_fill, value, fill);
}
auto ColumnScope::weight(Scalar value, bool fill) const -> Modifier {
    return child_weight(column_child_weight, column_child_weight_fill, value, fill);
}
auto RowScope::align(Alignment value) const -> Modifier { return child_alignment(row_child_alignment, value); }
auto ColumnScope::align(Alignment value) const -> Modifier { return child_alignment(column_child_alignment, value); }
auto StackScope::align(Alignment horizontal, Alignment vertical) const -> Modifier {
    require(valid_alignment(horizontal) && valid_alignment(vertical), "invalid stack alignment"_str);
    return Modifier {}.then(ChildPlacement<StackChildAlignment> { &stack_child_alignment, { horizontal, vertical } });
}
auto detail::container_element(const RowOptions &options, MemoryVector<Element> children, rstd::source_location source) -> Element {
    return describe_container(LayoutKind::Row, options, { .gap = options.gap, .linear = { options.arrangement, options.vertical } }, rstd::move(children), source);
}
auto detail::container_element(const ColumnOptions &options, MemoryVector<Element> children, rstd::source_location source) -> Element {
    return describe_container(LayoutKind::Column, options, { .gap = options.gap, .linear = { options.arrangement, options.horizontal } }, rstd::move(children), source);
}
auto detail::container_element(const StackOptions &options, MemoryVector<Element> children, rstd::source_location source) -> Element {
    return describe_container(LayoutKind::Stack, options, {}, rstd::move(children), source);
}
auto native(LayoutKind kind, NativeOptions options, Vec<Element> children, rstd::source_location source) -> Element {
    return detail::apply_native_options(native(kind, rstd::move(children), source), options.style, options.modifier, options.reference);
}
auto detail::apply_native_options(Element value, NodeStyle style, const Modifier &modifier,
                                  const Option<NodeRef> &reference) -> Element {
    auto root = rstd::move(value).style(style).modifier(modifier);
    if (reference)
        return rstd::move(root).reference(*reference);
    return root;
}

auto detail::composition_elements(initializer_list<Element> values) -> MemoryVector<Element> {
    auto result = MemoryVector<Element>::with_capacity_in(usize(values.size()), composition_allocator());
    for (const auto &value : values)
        result.push(Element(value));
    return result;
}

auto detail::native_with_children(LayoutKind kind, MemoryVector<Element> children, rstd::source_location source)
    -> Element {
    auto data = make_composition_rc<ElementData>();
    data.get()->kind = ElementKind::Native;
    data.get()->source = source;
    data.get()->layout = kind;
    data.get()->children = rstd::move(children);
    return ElementAccess::make(rstd::move(data));
}

auto fragment(Vec<Element> children, rstd::source_location source) -> Element {
    return detail::fragment_with_children(detail::into_composition_vector(rstd::move(children)), source);
}

auto detail::fragment_with_children(MemoryVector<Element> children, rstd::source_location source) -> Element {
    auto data = make_composition_rc<ElementData>();
    data.get()->source = source;
    data.get()->children = rstd::move(children);
    return ElementAccess::make(rstd::move(data));
}

auto text(ref<str> value, rstd::source_location source) -> Element { return text(UiTextValue(value), source); }

auto text(UiTextValue value, rstd::source_location source) -> Element {
    auto data = make_composition_rc<ElementData>();
    data.get()->kind = ElementKind::Native;
    data.get()->source = source;
    data.get()->layout = LayoutKind::Text;
    data.get()->text = Some(rstd::move(value));
    return ElementAccess::make(rstd::move(data));
}

auto image(ImageData value, rstd::source_location source) -> Element {
    return image(rstd::move(value), ImageFit::Contain, source);
}

auto image(ImageData value, ImageFit fit, rstd::source_location source) -> Element {
    auto data = make_composition_rc<ElementData>();
    data.get()->kind = ElementKind::Native;
    data.get()->source = source;
    data.get()->layout = LayoutKind::Image;
    data.get()->image = Some(UiImageValue { Some(rstd::move(value)), fit });
    return ElementAccess::make(rstd::move(data));
}

auto resident_image(ImageResidentRef image, Serial ticket, ImageFit fit, rstd::source_location source) -> Element {
    auto data = make_composition_rc<ElementData>();
    data.get()->kind = ElementKind::Native;
    data.get()->source = source;
    data.get()->layout = LayoutKind::Image;
    data.get()->image = Some(UiImageValue { .fit = fit, .resident = Some(ImageResidentRequest { image, ticket }) });
    return ElementAccess::make(rstd::move(data));
}

auto provide(Vec<LocalBinding> values, Element content, rstd::source_location source) -> Element {
    return detail::provide_with_bindings(detail::into_composition_vector(rstd::move(values)), rstd::move(content), source);
}

auto detail::provide_with_bindings(MemoryVector<LocalBinding> values, Element content, rstd::source_location source)
    -> Element {
    auto data = make_composition_rc<ElementData>();
    data.get()->kind = ElementKind::Provider;
    data.get()->source = source;
    data.get()->locals = rstd::move(values);
    data.get()->children.push(rstd::move(content));
    return ElementAccess::make(rstd::move(data));
}

auto apply_modifiers(Element value, slice<ElementModifier> modifiers) -> ComposeResult<Element> {
    if (modifiers.is_empty())
        return Ok(rstd::move(value));
    if (forwards_modifiers(element_data(value).kind)) {
        auto data = make_composition_rc<ElementData>(element_data(value));
        for (const auto &modifier : modifiers)
            data.get()->modifiers.push(ElementModifier(modifier));
        return Ok(ElementAccess::make(rstd::move(data)));
    }
    for (const auto &modifier : modifiers) {
        switch (modifier.kind) {
        case ModifierKind::Style:
            value = rstd::move(value).style(modifier.style);
            break;
        case ModifierKind::Layout:
            value = rstd::move(value).layout(modifier.style.layout);
            break;
        case ModifierKind::LinearLayout:
            value = rstd::move(value).linear_layout(modifier.style.layout.linear);
            break;
        case ModifierKind::Arrangement:
            value = rstd::move(value).arrangement(modifier.style.layout.linear.arrangement);
            break;
        case ModifierKind::CrossAxisAlignment:
            value = rstd::move(value).cross_axis_alignment(modifier.style.layout.linear.cross_axis_alignment);
            break;
        case ModifierKind::Weight:
            value = rstd::move(value).weight(modifier.style.layout.weight, modifier.style.layout.weight_fill);
            break;
        case ModifierKind::Width:
            value = modifier.style.layout.width ? rstd::move(value).width(modifier.style.layout.width)
                                                : rstd::move(value).width(modifier.style.layout.intrinsic_width);
            break;
        case ModifierKind::Height:
            value = modifier.style.layout.height ? rstd::move(value).height(modifier.style.layout.height)
                                                 : rstd::move(value).height(modifier.style.layout.intrinsic_height);
            break;
        case ModifierKind::MinWidth:
            value = rstd::move(value).min_width(modifier.style.layout.min_width);
            break;
        case ModifierKind::MinHeight:
            value = rstd::move(value).min_height(modifier.style.layout.min_height);
            break;
        case ModifierKind::MaxWidth:
            value = rstd::move(value).max_width(modifier.style.layout.max_width);
            break;
        case ModifierKind::MaxHeight:
            value = rstd::move(value).max_height(modifier.style.layout.max_height);
            break;
        case ModifierKind::AlignX:
            value = rstd::move(value).align_x(modifier.style.layout.horizontal);
            break;
        case ModifierKind::AlignY:
            value = rstd::move(value).align_y(modifier.style.layout.vertical);
            break;
        case ModifierKind::Background:
            value = rstd::move(value).background(modifier.style.background);
            break;
        case ModifierKind::HitSelf:
            value = rstd::move(value).hit_self(modifier.style.hit_self);
            break;
        case ModifierKind::HitTestVisible:
            value = rstd::move(value).hit_test_visible(modifier.style.hit_test_visible);
            break;
        case ModifierKind::Gap:
            value = rstd::move(value).gap(modifier.style.layout.gap);
            break;
        case ModifierKind::Padding:
            value = rstd::move(value).padding(modifier.style.layout.padding);
            break;
        case ModifierKind::Format:
            value = rstd::move(value).format(modifier.text->format());
            break;
        case ModifierKind::Color:
            value = rstd::move(value).color(modifier.color);
            break;
        case ModifierKind::Reference:
            if (element_data(value).reference.is_some() &&
                element_data(value).reference->link().get() != modifier.reference->link().get()) {
                auto error = ComposeError(ComposeStage::Type);
                error.operation = String::make("component reference conflicts with its root reference"_str);
                return Err(rstd::move(error));
            }
            value = rstd::move(value).reference(*modifier.reference);
            break;
        case ModifierKind::Behavior:
            value = rstd::move(value).with_behavior(BehaviorDeclaration(*modifier.behavior), modifier.kind);
            break;
        case ModifierKind::OuterChain:
            value = rstd::move(value).modifier(modifier.chain);
            break;
        case ModifierKind::Focus:
            value = rstd::move(value).with_focus(*modifier.focus);
            break;
        }
        if (element_data(value).invalid) {
            auto error = ComposeError(ComposeStage::Type);
            error.operation = String::make("component text modifier requires a text root"_str);
            return Err(rstd::move(error));
        }
    }
    return Ok(rstd::move(value));
}
} // namespace vui::compose
