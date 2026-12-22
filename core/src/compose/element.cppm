export module vui.compose:element;
import :types;
import :inputs;
import vui;
export import :modifier.element;
import :modifier.value;
import :environment;
import :saveable;
using namespace rstd::prelude;
using vui::compose::detail::make_composition_rc;
using vui::compose::detail::composition_allocator;
using vui::compose::detail::CompositionBox;
using namespace rstd::literals;
using rstd::rc::Rc;

namespace vui::compose {
struct ElementData;
struct ElementAccess;
}

export namespace vui::compose {
struct ComponentParameters {
    virtual ~ComponentParameters() = default;
    virtual auto type() const -> rstd::any::TypeId = 0;
    virtual auto equal(const ComponentParameters &) const -> bool = 0;
    // False when equal() conservatively rejects inputs it cannot compare.
    virtual auto comparable() const -> bool { return true; }
};
struct ElementAdapter {
    template <class Self, class Delegate = void>
    struct Api {
        using Trait = ElementAdapter;
        auto prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style) -> ComposeResult<UiNodeRef> {
            return rstd::trait_call<0>(this, context, previous, style);
        }
    };
    template <class T>
    using Funcs = rstd::TraitFuncs<&T::prepare>;
};
struct ElementFocusRoute {
    Box<FocusRoute> callback;
};
struct ElementFocus {
    Option<FocusProperties> properties;
    Option<Focusability> target;
    Option<FocusDestination> restorer;
    Rc<ElementFocusRoute> route, restore_route;
    bool group {};
};
}

namespace vui::compose {
struct AdapterFunction {
    rstd::any::TypeId type;
    CompositionBox<rstd::dyn<ElementAdapter>> value;
    template <class T>
    explicit AdapterFunction(T config)
        : type(rstd::any::TypeId::of<T>()), value(decltype(value)::make_in(composition_allocator(), rstd::move(config))) {}
};
enum class ElementKind { Native,
                         Fragment,
                         Component,
                         Observer,
                         Custom,
                         Provider,
                         Movable };
enum class ModifierKind {
    Style,
    Layout,
    HitSelf,
    HitTestVisible,
    Gap,
    Padding,
    Format,
    Color,
    Reference,
    Behavior,
    OuterChain,
    Focus,
    LinearLayout,
    Arrangement,
    CrossAxisAlignment,
    Weight,
    Width,
    Height,
    MinWidth,
    MinHeight,
    MaxWidth,
    MaxHeight,
    AlignX,
    AlignY,
    Background
};
struct ElementModifier {
    ModifierKind kind;
    NodeStyle style;
    Option<UiTextValue> text;
    Color color;
    Option<NodeRef> reference;
    Option<BehaviorDeclaration> behavior;
    Modifier chain;
    Rc<ElementFocus> focus;
    explicit ElementModifier(ModifierKind value) : kind(value) {}
    ElementModifier(const ElementModifier &other)
        : kind(other.kind), style(other.style),
          text(other.text.is_some() ? Some(UiTextValue(*other.text)) : None<UiTextValue>()), color(other.color),
          reference(other.reference.is_some() ? Some(NodeRef(*other.reference)) : None<NodeRef>()),
          behavior(other.behavior.is_some() ? Some(BehaviorDeclaration(*other.behavior))
                                            : None<BehaviorDeclaration>()),
          chain(other.chain), focus(other.focus) {}
    ElementModifier(ElementModifier &&) = default;
    auto operator=(ElementModifier other) -> ElementModifier & {
        kind = other.kind;
        style = other.style;
        text = rstd::move(other.text);
        color = other.color;
        reference = rstd::move(other.reference);
        behavior = rstd::move(other.behavior);
        chain = rstd::move(other.chain);
        focus = rstd::move(other.focus);
        return *this;
    }
};
}

export namespace vui::compose {
enum class OverlayRole { None,
                         Host,
                         SingleChildHost,
                         Portal };
class [[clang::annotate("vui.compose.element.v1")]] Element {
    Rc<ElementData> data_;
    auto copy() const -> Element;
    auto owned() && -> Element;
    template <ModifierKind Kind, class Update>
    auto with_style_update(Update update) && -> Element;
    template <ModifierKind Kind, class T, class Style>
    auto with_style_field(T Style::*field, T value) && -> Element;
    auto with_behavior(BehaviorDeclaration value, ModifierKind kind) && -> Element;
    friend auto apply_modifiers(Element, slice<ElementModifier>) -> ComposeResult<Element>;
    friend auto with_saved_item(Element, Rc<SaveableStateHolder>, Key, SaveableAccess) -> Element;
    friend auto set_overlay_role(Element, OverlayRole) -> Element;

    friend struct ElementAccess;
    explicit Element(Rc<ElementData> data);

  public:
    Element();
    Element(const Element &);
    Element(Element &&) noexcept;
    auto operator=(const Element &) -> Element &;
    auto operator=(Element &&) noexcept -> Element &;
    ~Element() noexcept;
    auto source() const -> rstd::source_location;
    auto style(NodeStyle) const & -> Element;
    auto style(NodeStyle) && -> Element;
    // Replaces the root layout without changing its other style fields.
    auto layout(LayoutStyle) const & -> Element;
    auto layout(LayoutStyle) && -> Element;
    auto linear_layout(LinearLayoutOptions) const & -> Element;
    auto linear_layout(LinearLayoutOptions) && -> Element;
    auto arrangement(MainAxisArrangement) const & -> Element;
    auto arrangement(MainAxisArrangement) && -> Element;
    auto cross_axis_alignment(Option<Alignment>) const & -> Element;
    auto cross_axis_alignment(Option<Alignment>) && -> Element;
    auto cross_axis_alignment(Alignment) const & -> Element;
    auto cross_axis_alignment(Alignment) && -> Element;
    auto weight(Scalar, bool fill = true) const & -> Element;
    auto weight(Scalar, bool fill = true) && -> Element;
    auto width(Option<Scalar>) const & -> Element;
    auto width(Option<Scalar>) && -> Element;
    auto width(IntrinsicSize) const & -> Element;
    auto width(IntrinsicSize) && -> Element;
    auto width(Scalar) const & -> Element;
    auto width(Scalar) && -> Element;
    auto height(Option<Scalar>) const & -> Element;
    auto height(Option<Scalar>) && -> Element;
    auto height(IntrinsicSize) const & -> Element;
    auto height(IntrinsicSize) && -> Element;
    auto height(Scalar) const & -> Element;
    auto height(Scalar) && -> Element;
    auto min_width(Scalar) const & -> Element;
    auto min_width(Scalar) && -> Element;
    auto min_height(Scalar) const & -> Element;
    auto min_height(Scalar) && -> Element;
    auto max_width(Option<Scalar>) const & -> Element;
    auto max_width(Option<Scalar>) && -> Element;
    auto max_width(Scalar) const & -> Element;
    auto max_width(Scalar) && -> Element;
    auto max_height(Option<Scalar>) const & -> Element;
    auto max_height(Option<Scalar>) && -> Element;
    auto max_height(Scalar) const & -> Element;
    auto max_height(Scalar) && -> Element;
    auto align_x(Alignment) const & -> Element;
    auto align_x(Alignment) && -> Element;
    auto align_y(Alignment) const & -> Element;
    auto align_y(Alignment) && -> Element;
    auto background(Color) const & -> Element;
    auto background(Color) && -> Element;
    auto hit_self(bool) const & -> Element;
    auto hit_self(bool) && -> Element;
    auto hit_test_visible(bool) const & -> Element;
    auto hit_test_visible(bool) && -> Element;
    auto gap(Scalar) const & -> Element;
    auto gap(Scalar) && -> Element;
    auto padding(Scalar) const & -> Element;
    auto padding(Scalar) && -> Element;
    auto format(TextFormat) const & -> Element;
    auto format(TextFormat) && -> Element;
    auto color(Color) const & -> Element;
    auto color(Color) && -> Element;
    auto key(Key) const & -> Element;
    auto key(Key) && -> Element;
    // The label must have static storage duration.
    auto diagnostic_name(const char *) && -> Element;
    auto identity(CallIdentity) const & -> Element;
    auto identity(CallIdentity) && -> Element;
    auto reference(NodeRef) const & -> Element;
    auto reference(NodeRef) && -> Element;
    auto behavior(BehaviorDeclaration) const & -> Element;
    auto behavior(BehaviorDeclaration) && -> Element;
    // Wraps this element's existing modifier chain.
    auto modifier(const Modifier &) const & -> Element;
    auto modifier(const Modifier &) && -> Element;
    auto with_focus(ElementFocus) && -> Element;
    template <class T>
    auto behavior(T value) const & -> Element {
        return behavior(BehaviorDeclaration(rstd::move(value)));
    }
    template <class T>
    auto behavior(T value) && -> Element {
        return rstd::move(*this).behavior(BehaviorDeclaration(rstd::move(value)));
    }
};
struct ViewFunction {
    struct Observer {};
    CompositionBox<rstd::dyn<rstd::FnMut<Option<Element>(CompositionContext &)>>> invoke;
    bool observer {};
    template <class F>
    explicit ViewFunction(F callback)
        : invoke(decltype(invoke)::make_in(composition_allocator(),
                                           [callback = rstd::move(callback)](CompositionContext &context) mutable -> Option<Element> {
                                               return Some(Element(callback(context)));
                                           })) {}
    template <class F>
    ViewFunction(Observer, F callback)
        : invoke(decltype(invoke)::make_in(composition_allocator(),
                                           [callback = rstd::move(callback)](CompositionContext &context) mutable -> Option<Element> {
                                               callback(context);
                                               return None();
                                           })),
          observer(true) {}
};
struct MovableIdentity {
    Serial identity { new_session() };
    Rc<ViewFunction> view;
    rstd::rc::Weak<ComposeSignal> owner;
    rstd::source_location source;
    MovableIdentity(Rc<ViewFunction> content, rstd::source_location location)
        : view(rstd::move(content)), source(location) {}
};
}

namespace vui::compose {
struct ElementData {
    ElementKind kind { ElementKind::Fragment };
    LayoutKind layout { LayoutKind::Item };
    NodeStyle style;
    Option<Key> key;
    Option<CallIdentity> identity;
    MemoryVector<ElementModifier> modifiers { composition_allocator() };
    MemoryVector<BehaviorDeclaration> behaviors { composition_allocator() };
    MemoryVector<LocalBinding> locals { composition_allocator() };
    Option<UiTextValue> text;
    Option<UiImageValue> image;
    MemoryVector<Element> children { composition_allocator() };
    rstd::any::TypeId component_type { rstd::any::TypeId::of<void>() };
    DynamicComponentType dynamic_type;
    Rc<ViewFunction> view;
    Rc<MovableIdentity> movable;
    Rc<ComponentParameters> parameters;
    Serial evaluation {};
    usize evaluated_call {};
    Rc<AdapterFunction> adapter;
    Rc<ElementFocus> focus;
    Option<NodeRef> reference;
    Option<LayoutConstraints> premeasure;
    Option<SavedItemSource> saved_item;
    RecomposeReason activation_reason {};
    OverlayRole overlay { OverlayRole::None };
    bool retain_native {};
    bool reuse_when_shared {};
    bool precompose {};
    bool invalid {};
    rstd::source_location source;
    const char *diagnostic_label {};
    ElementData();
    ElementData(const ElementData &other);
    ~ElementData();
    auto diagnostic_call_name() const -> const char * {
        return diagnostic_label ? diagnostic_label : identity ? identity->diagnostic_name
                                                              : nullptr;
    }
};
struct ElementAccess {
    static auto read(const Element &value) -> const ElementData & { return *value.data_.get(); }
    static auto make(Rc<ElementData> data) -> Element { return Element(rstd::move(data)); }
};
inline auto element_data(const Element &value) -> const ElementData & { return ElementAccess::read(value); }
}

export namespace vui::compose {
auto set_overlay_role(Element, OverlayRole) -> Element;
inline auto Element::source() const -> rstd::source_location { return data_->source; }
inline auto Element::style(NodeStyle value) const & -> Element { return copy().style(value); }
inline auto Element::layout(LayoutStyle value) const & -> Element { return copy().layout(value); }
inline auto Element::linear_layout(LinearLayoutOptions value) const & -> Element { return copy().linear_layout(value); }
inline auto Element::arrangement(MainAxisArrangement value) const & -> Element { return copy().arrangement(value); }
inline auto Element::cross_axis_alignment(Option<Alignment> value) const & -> Element {
    return copy().cross_axis_alignment(value);
}
inline auto Element::cross_axis_alignment(Alignment value) const & -> Element {
    return cross_axis_alignment(Some(value));
}
inline auto Element::cross_axis_alignment(Alignment value) && -> Element {
    return rstd::move(*this).cross_axis_alignment(Some(value));
}
inline auto Element::weight(Scalar value, bool fill) const & -> Element { return copy().weight(value, fill); }
inline auto Element::width(Option<Scalar> value) const & -> Element { return copy().width(value); }
inline auto Element::width(IntrinsicSize value) const & -> Element { return copy().width(value); }
inline auto Element::width(Scalar value) const & -> Element { return width(Some(value)); }
inline auto Element::width(Scalar value) && -> Element { return rstd::move(*this).width(Some(value)); }
inline auto Element::height(Option<Scalar> value) const & -> Element { return copy().height(value); }
inline auto Element::height(IntrinsicSize value) const & -> Element { return copy().height(value); }
inline auto Element::height(Scalar value) const & -> Element { return height(Some(value)); }
inline auto Element::height(Scalar value) && -> Element { return rstd::move(*this).height(Some(value)); }
inline auto Element::min_width(Scalar value) const & -> Element { return copy().min_width(value); }
inline auto Element::min_height(Scalar value) const & -> Element { return copy().min_height(value); }
inline auto Element::max_width(Option<Scalar> value) const & -> Element { return copy().max_width(value); }
inline auto Element::max_width(Scalar value) const & -> Element { return max_width(Some(value)); }
inline auto Element::max_width(Scalar value) && -> Element { return rstd::move(*this).max_width(Some(value)); }
inline auto Element::max_height(Option<Scalar> value) const & -> Element { return copy().max_height(value); }
inline auto Element::max_height(Scalar value) const & -> Element { return max_height(Some(value)); }
inline auto Element::max_height(Scalar value) && -> Element { return rstd::move(*this).max_height(Some(value)); }
inline auto Element::align_x(Alignment value) const & -> Element { return copy().align_x(value); }
inline auto Element::align_y(Alignment value) const & -> Element { return copy().align_y(value); }
inline auto Element::background(Color value) const & -> Element { return copy().background(value); }
inline auto Element::hit_self(bool value) const & -> Element { return copy().hit_self(value); }
inline auto Element::hit_test_visible(bool value) const & -> Element { return copy().hit_test_visible(value); }
inline auto Element::gap(Scalar value) const & -> Element { return copy().gap(value); }
inline auto Element::padding(Scalar value) const & -> Element { return copy().padding(value); }
inline auto Element::format(TextFormat value) const & -> Element { return copy().format(value); }
inline auto Element::color(Color value) const & -> Element { return copy().color(value); }
inline auto Element::key(Key value) const & -> Element { return copy().key(rstd::move(value)); }
inline auto Element::identity(CallIdentity value) const & -> Element { return copy().identity(rstd::move(value)); }
inline auto Element::reference(NodeRef value) const & -> Element { return copy().reference(rstd::move(value)); }
inline auto Element::behavior(BehaviorDeclaration value) const & -> Element {
    return copy().behavior(rstd::move(value));
}

inline auto Element::key(Key value) && -> Element {
    auto next = rstd::move(*this).owned();
    next.data_.get()->key = Some(rstd::move(value));
    return next;
}
inline auto Element::diagnostic_name(const char *name) && -> Element {
    auto next = rstd::move(*this).owned();
    next.data_.get()->diagnostic_label = name;
    return next;
}
inline auto Element::identity(CallIdentity value) && -> Element {
    auto next = rstd::move(*this).owned();
    next.data_.get()->identity = Some(rstd::move(value));
    next.data_.get()->key = None<Key>();
    return next;
}

// Replaces the semantics of the element's root, including defaults supplied by a component.
auto with_semantics(Element element, SemanticsProperties properties) -> Element;
// Outer patches take precedence for supplied properties and combine their actions.
auto semantics(SemanticsPatch patch) -> BehaviorDeclaration;
// Replaces inner semantics and hides descendants in the accessibility snapshot.
auto clear_and_set_semantics(SemanticsPatch patch = {}) -> BehaviorDeclaration;
auto native(LayoutKind kind, Vec<Element> children = {},
            rstd::source_location source = rstd::source_location::current()) -> Element;
inline auto elements(initializer_list<Element> values) -> Vec<Element> {
    Vec<Element> result;
    for (const auto &value : values)
        result.push(Element(value));
    return result;
}
namespace detail {
auto native_with_children(LayoutKind kind, MemoryVector<Element> children, rstd::source_location source) -> Element;
auto composition_elements(initializer_list<Element> values) -> MemoryVector<Element>;
}
struct NativeOptions {
    NodeStyle style {};
    Modifier modifier {};
    Option<NodeRef> reference {};
};

auto native(LayoutKind kind, NativeOptions options, Vec<Element> children,
            rstd::source_location source = rstd::source_location::current()) -> Element;

struct RowOptions {
    Modifier modifier {};
    Scalar gap {};
    MainAxisArrangement arrangement { MainAxisArrangement::Start };
    Option<Alignment> vertical {};
    bool hit_self { true }, hit_test_visible { true };
    Option<NodeRef> reference {};
};
struct ColumnOptions {
    Modifier modifier {};
    Scalar gap {};
    MainAxisArrangement arrangement { MainAxisArrangement::Start };
    Option<Alignment> horizontal {};
    bool hit_self { true }, hit_test_visible { true };
    Option<NodeRef> reference {};
};
struct StackOptions {
    Modifier modifier {};
    bool hit_self { true }, hit_test_visible { true };
    Option<NodeRef> reference {};
};

namespace detail {
struct BuildChildren;
}
class Children {
    friend struct detail::BuildChildren;
    MemoryVector<Element> values_ { composition_allocator() };

  protected:
    Children() = default;

  public:
    Children(const Children &) = delete;
    auto operator=(const Children &) -> Children & = delete;
    void add(Element value) { values_.push(rstd::move(value)); }
};

class RowScope final : public Children {
    friend struct detail::BuildChildren;
    RowScope() = default;

  public:
    auto weight(Scalar value, bool fill = true) const -> Modifier;
    auto align(Alignment value) const -> Modifier;
};
class ColumnScope final : public Children {
    friend struct detail::BuildChildren;
    ColumnScope() = default;

  public:
    auto weight(Scalar value, bool fill = true) const -> Modifier;
    auto align(Alignment value) const -> Modifier;
};
class StackScope final : public Children {
    friend struct detail::BuildChildren;
    StackScope() = default;

  public:
    auto align(Alignment horizontal, Alignment vertical) const -> Modifier;
};

namespace detail {
template <class F, class Scope>
concept ChildrenBody = requires(F &body, Scope &children) {
    { body(children) } -> rstd::mtp::same_as<void>;
};
struct BuildChildren {
    template <class Scope, class F>
    static auto collect(F &body) -> MemoryVector<Element> {
        Scope children;
        body(children);
        return rstd::move(children.values_);
    }
};
auto container_element(const RowOptions &, MemoryVector<Element>, rstd::source_location) -> Element;
auto container_element(const ColumnOptions &, MemoryVector<Element>, rstd::source_location) -> Element;
auto container_element(const StackOptions &, MemoryVector<Element>, rstd::source_location) -> Element;
}

inline auto row(const RowOptions &options, Vec<Element> children,
                rstd::source_location source = rstd::source_location::current()) -> Element {
    return detail::container_element(options, detail::into_composition_vector(rstd::move(children)), source);
}
inline auto row(const RowOptions &options, initializer_list<Element> children,
                rstd::source_location source = rstd::source_location::current()) -> Element {
    return detail::container_element(options, detail::composition_elements(children), source);
}
template <class F>
    requires detail::ChildrenBody<F, RowScope>
auto row(const RowOptions &options, [[clang::annotate("vui.compose.synchronous.v1")]] F &&body,
         rstd::source_location source = rstd::source_location::current()) -> Element {
    return detail::container_element(options, detail::BuildChildren::collect<RowScope>(body), source);
}
inline auto row(Vec<Element> children, rstd::source_location source = rstd::source_location::current()) -> Element {
    return native(LayoutKind::Row, rstd::move(children), source);
}
inline auto row(initializer_list<Element> children,
                rstd::source_location source = rstd::source_location::current()) -> Element {
    return detail::native_with_children(LayoutKind::Row, detail::composition_elements(children), source);
}
template <class F>
    requires detail::ChildrenBody<F, RowScope>
auto row([[clang::annotate("vui.compose.synchronous.v1")]] F &&body,
         rstd::source_location source = rstd::source_location::current()) -> Element {
    return detail::native_with_children(LayoutKind::Row, detail::BuildChildren::collect<RowScope>(body), source);
}

inline auto column(const ColumnOptions &options, Vec<Element> children,
                   rstd::source_location source = rstd::source_location::current()) -> Element {
    return detail::container_element(options, detail::into_composition_vector(rstd::move(children)), source);
}
inline auto column(const ColumnOptions &options, initializer_list<Element> children,
                   rstd::source_location source = rstd::source_location::current()) -> Element {
    return detail::container_element(options, detail::composition_elements(children), source);
}
template <class F>
    requires detail::ChildrenBody<F, ColumnScope>
auto column(const ColumnOptions &options, [[clang::annotate("vui.compose.synchronous.v1")]] F &&body,
            rstd::source_location source = rstd::source_location::current()) -> Element {
    return detail::container_element(options, detail::BuildChildren::collect<ColumnScope>(body), source);
}
inline auto column(Vec<Element> children, rstd::source_location source = rstd::source_location::current()) -> Element {
    return native(LayoutKind::Column, rstd::move(children), source);
}
inline auto column(initializer_list<Element> children,
                   rstd::source_location source = rstd::source_location::current()) -> Element {
    return detail::native_with_children(LayoutKind::Column, detail::composition_elements(children), source);
}
template <class F>
    requires detail::ChildrenBody<F, ColumnScope>
auto column([[clang::annotate("vui.compose.synchronous.v1")]] F &&body,
            rstd::source_location source = rstd::source_location::current()) -> Element {
    return detail::native_with_children(LayoutKind::Column, detail::BuildChildren::collect<ColumnScope>(body), source);
}

inline auto stack(const StackOptions &options, Vec<Element> children,
                  rstd::source_location source = rstd::source_location::current()) -> Element {
    return detail::container_element(options, detail::into_composition_vector(rstd::move(children)), source);
}
inline auto stack(const StackOptions &options, initializer_list<Element> children,
                  rstd::source_location source = rstd::source_location::current()) -> Element {
    return detail::container_element(options, detail::composition_elements(children), source);
}
template <class F>
    requires detail::ChildrenBody<F, StackScope>
auto stack(const StackOptions &options, [[clang::annotate("vui.compose.synchronous.v1")]] F &&body,
           rstd::source_location source = rstd::source_location::current()) -> Element {
    return detail::container_element(options, detail::BuildChildren::collect<StackScope>(body), source);
}
inline auto stack(Vec<Element> children, rstd::source_location source = rstd::source_location::current()) -> Element {
    return native(LayoutKind::Stack, rstd::move(children), source);
}
inline auto stack(initializer_list<Element> children,
                  rstd::source_location source = rstd::source_location::current()) -> Element {
    return detail::native_with_children(LayoutKind::Stack, detail::composition_elements(children), source);
}
template <class F>
    requires detail::ChildrenBody<F, StackScope>
auto stack([[clang::annotate("vui.compose.synchronous.v1")]] F &&body,
           rstd::source_location source = rstd::source_location::current()) -> Element {
    return detail::native_with_children(LayoutKind::Stack, detail::BuildChildren::collect<StackScope>(body), source);
}
struct Row final : Element {
    explicit Row(initializer_list<Element> children, rstd::source_location source = rstd::source_location::current())
        : Element(row(children, source)) {}
    explicit Row(Vec<Element> children, rstd::source_location source = rstd::source_location::current())
        : Element(row(rstd::move(children), source)) {}
};
struct Column final : Element {
    explicit Column(initializer_list<Element> children, rstd::source_location source = rstd::source_location::current())
        : Element(column(children, source)) {}
    explicit Column(Vec<Element> children, rstd::source_location source = rstd::source_location::current())
        : Element(column(rstd::move(children), source)) {}
};
struct Stack final : Element {
    explicit Stack(initializer_list<Element> children, rstd::source_location source = rstd::source_location::current())
        : Element(stack(children, source)) {}
    explicit Stack(Vec<Element> children, rstd::source_location source = rstd::source_location::current())
        : Element(stack(rstd::move(children), source)) {}
};
namespace detail {
auto fragment_with_children(MemoryVector<Element> children, rstd::source_location source) -> Element;
auto provide_with_bindings(MemoryVector<LocalBinding> values, Element content, rstd::source_location source)
    -> Element;
}
auto fragment(Vec<Element> children = {}, rstd::source_location source = rstd::source_location::current())
    -> Element;
inline auto fragment(initializer_list<Element> children,
                     rstd::source_location source = rstd::source_location::current()) -> Element {
    return detail::fragment_with_children(detail::composition_elements(children), source);
}
auto provide(Vec<LocalBinding> values, Element content, rstd::source_location source = rstd::source_location::current())
    -> Element;
inline auto provide(initializer_list<LocalBinding> values, Element content,
                    rstd::source_location source = rstd::source_location::current()) -> Element {
    auto owned = MemoryVector<LocalBinding>::with_capacity_in(usize(values.size()), composition_allocator());
    for (const auto &value : values)
        owned.push(LocalBinding(value));
    return detail::provide_with_bindings(rstd::move(owned), rstd::move(content), source);
}
auto text(ref<str> value, rstd::source_location source = rstd::source_location::current()) -> Element;
auto text(UiTextValue value, rstd::source_location source = rstd::source_location::current()) -> Element;
auto image(ImageData value, rstd::source_location source = rstd::source_location::current()) -> Element;
auto image(ImageData value, ImageFit fit, rstd::source_location source = rstd::source_location::current())
    -> Element;
auto resident_image(ImageResidentRef image, Serial ticket, ImageFit fit = ImageFit::Contain,
                    rstd::source_location source = rstd::source_location::current()) -> Element;
}

namespace vui::compose::detail {
auto apply_native_options(Element, NodeStyle, const Modifier &, const Option<NodeRef> &) -> Element;
template <class Tag, class F>
auto component_data(Option<Key> key, F &&evaluate, rstd::source_location source, Rc<ComponentParameters> parameters,
                    bool precompose) -> Rc<ElementData> {
    auto data = make_composition_rc<ElementData>();
    data.get()->kind = ElementKind::Component;
    data.get()->key = rstd::move(key);
    data.get()->component_type = rstd::any::TypeId::of<Tag>();
    data.get()->source = source;
    data.get()->view = make_composition_rc<ViewFunction>(rstd::forward<F>(evaluate));
    data.get()->parameters = rstd::move(parameters);
    data.get()->precompose = precompose;
    return data;
}
}

export namespace vui::compose {
template <class Tag, class F>
auto component(Key key, F evaluate, rstd::source_location source = rstd::source_location::current(),
               Rc<ComponentParameters> parameters = {}, bool precompose = false) -> Element {
    return ElementAccess::make(detail::component_data<Tag>(Some(rstd::move(key)), rstd::move(evaluate), source, rstd::move(parameters), precompose));
}
template <class Tag, class F>
auto component(CallIdentity identity, F evaluate, rstd::source_location source = rstd::source_location::current(),
               Rc<ComponentParameters> parameters = {}) -> Element {
    return ElementAccess::make(detail::component_data<Tag>({}, rstd::move(evaluate), source, rstd::move(parameters), false))
        .identity(rstd::move(identity));
}
template <class F>
auto component(DynamicComponentType type, Option<Key> key, F evaluate,
               rstd::source_location source = rstd::source_location::current(), Rc<ComponentParameters> parameters = {}) -> Element {
    auto data = detail::component_data<DynamicComponentType>(
        rstd::move(key),
        rstd::move(evaluate),
        source,
        rstd::move(parameters),
        false);
    data.get()->dynamic_type = rstd::move(type);
    return ElementAccess::make(rstd::move(data));
}
template <class F>
auto component(DynamicComponentType type, CallIdentity identity, F evaluate,
               rstd::source_location source = rstd::source_location::current(), Rc<ComponentParameters> parameters = {}) -> Element {
    return component(rstd::move(type), None<Key>(), rstd::move(evaluate), source, rstd::move(parameters))
        .identity(rstd::move(identity));
}
template <class T>
    requires rstd::Impled<T, ElementAdapter>
auto element(T config, Vec<Element> children = {}, rstd::source_location source = rstd::source_location::current())
    -> Element {
    auto data = make_composition_rc<ElementData>();
    data.get()->kind = ElementKind::Custom;
    data.get()->source = source;
    data.get()->adapter = make_composition_rc<AdapterFunction>(rstd::move(config));
    data.get()->children = detail::into_composition_vector(rstd::move(children));
    return ElementAccess::make(rstd::move(data));
}
template <class T>
    requires rstd::Impled<T, ElementAdapter>
auto element(T config, NativeOptions options, Vec<Element> children,
             rstd::source_location source = rstd::source_location::current()) -> Element {
    return detail::apply_native_options(element(rstd::move(config), rstd::move(children), source),
                                        options.style,
                                        options.modifier,
                                        options.reference);
}
auto with_saved_item(Element value, Rc<SaveableStateHolder> holder, Key key,
                     SaveableAccess access = SaveableAccess::ReadWrite) -> Element;
} // namespace vui::compose

namespace vui::compose {
auto apply_modifiers(Element value, slice<ElementModifier> modifiers) -> ComposeResult<Element>;
}
