export module vui.compose:popup;
export import vui.controls;
import :runtime;
import :element;
import :callables;
using namespace rstd::prelude;
using rstd::rc::Rc;

export namespace vui::compose {
enum class PopupPresentation { Inline,
                               Overlay };

// Presents content at the nearest popup or window_popup_host in this composition.
// The declaration owns the content and contributes no roots to its local layout.
auto overlay_portal(Element content, rstd::source_location source = rstd::source_location::current()) -> Element;

struct PopupAnchorWidth {
    Option<Scalar> maximum;
    friend auto operator==(const PopupAnchorWidth &, const PopupAnchorWidth &) -> bool = default;
};
struct PopupPointPlacement {
    // Window coordinates in logical pixels, independent of the host's offset.
    Point position;
    bool right_to_left {};
    friend auto operator==(const PopupPointPlacement &, const PopupPointPlacement &) -> bool = default;
};

struct PopupPlacement {
    NodeRef anchor;
    // Receives anchor bounds, available bounds and measured content size in popup coordinates.
    Action<Point(Rect, Rect, Size)> position;
    bool outside_press_anchor_inside {};
    Option<PopupAnchorWidth> match_width;
    Option<NodeStateKey> anchor_modifier;
};
struct PopupOptions {
    bool modal { true };
    Option<NodeRef> initial_focus;
    Option<ScopeId> parent_scope;
    RestoreFocus restore_focus { RestoreFocus::Previous };
    EscapePolicy escape { EscapePolicy::RequestClose };
    OutsidePressPolicy outside_press { OutsidePressPolicy::RequestClose };
    Color backdrop { 0, 0, 0, .28f };
    Insets content_insets;
    Option<PopupPlacement> placement;
    Option<PopupPointPlacement> point_placement;
    PopupInputOptions input;
    PopupPresentation presentation { PopupPresentation::Inline };
    PopupOptions() = default;
    PopupOptions(const PopupOptions &other)
        : modal(other.modal),
          initial_focus(other.initial_focus.is_some() ? Some(NodeRef(*other.initial_focus)) : None<NodeRef>()),
          parent_scope(other.parent_scope), restore_focus(other.restore_focus), escape(other.escape),
          outside_press(other.outside_press), backdrop(other.backdrop), content_insets(other.content_insets),
          placement(other.placement.is_some() ? Some(PopupPlacement(*other.placement)) : None<PopupPlacement>()),
          point_placement(other.point_placement), input(other.input), presentation(other.presentation) {}
    PopupOptions(PopupOptions &&) = default;
    auto operator=(PopupOptions other) -> PopupOptions & {
        modal = other.modal;
        initial_focus = rstd::move(other.initial_focus);
        parent_scope = other.parent_scope;
        restore_focus = other.restore_focus;
        escape = other.escape;
        outside_press = other.outside_press;
        backdrop = other.backdrop;
        content_insets = other.content_insets;
        placement = rstd::move(other.placement);
        point_placement = other.point_placement;
        input = other.input;
        presentation = other.presentation;
        return *this;
    }
};
struct PopupFunction {
    Box<rstd::dyn<rstd::FnMut<ComposeResult<empty>(PopupCloseReason)>>> invoke;
    template <class F>
    explicit PopupFunction(F callback)
        : invoke(Box<rstd::dyn<rstd::FnMut<ComposeResult<empty>(PopupCloseReason)>>>::make(
              [callback = rstd::move(callback)](PopupCloseReason reason) mutable -> ComposeResult<empty> {
                  if constexpr (rstd::mtp::same_as<decltype(callback(reason)), void>) {
                      callback(reason);
                      return Ok(empty {});
                  } else
                      return callback(reason);
              })) {}
};
struct PopupElement {
    Rc<PopupFunction> callback;
    PopupOptions options;
    auto prepare(PrepareContext &, Option<UiId>, NodeStyle) -> ComposeResult<UiNodeRef>;
};
// The panel must produce one root node; overlays are siblings in popup coordinates.
template <class F>
auto popup_with_overlays(Element panel, Vec<Element> overlays,
                         [[clang::annotate("vui.compose.deferred.v2")]] F on_close_requested,
                         PopupOptions options = {}, rstd::source_location source = rstd::source_location::current())
    -> Element {
    Vec<Element> children;
    children.push(rstd::move(panel));
    for (auto &overlay : overlays)
        children.push(rstd::move(overlay));
    auto style = NodeStyleBuilder {}
                     .background(options.backdrop)
                     .visible(false)
                     .hit_self(options.input.pointer_boundary(options.modal) == PointerBoundary::BlockOutside)
                     .horizontal(Alignment::Stretch)
                     .vertical(Alignment::Stretch)
                     .build();
    const auto presentation = options.presentation;
    auto root = element(PopupElement { rstd::rc::make_rc<PopupFunction>(rstd::move(on_close_requested)), rstd::move(options) },
                        rstd::move(children),
                        source)
                    .style(style);
    auto hosted = set_overlay_role(rstd::move(root),
                                   overlays.is_empty() ? OverlayRole::SingleChildHost : OverlayRole::Host);
    if (presentation == PopupPresentation::Overlay)
        return overlay_portal(rstd::move(hosted), source);
    return hosted;
}
template <class F>
auto popup(Element content, [[clang::annotate("vui.compose.deferred.v2")]] F on_close_requested,
           PopupOptions options = {}, rstd::source_location source = rstd::source_location::current()) -> Element {
    return popup_with_overlays(rstd::move(content), {}, rstd::move(on_close_requested), rstd::move(options), source);
}
template <class F>
auto dialog(Element content, [[clang::annotate("vui.compose.deferred.v2")]] F on_close_requested,
            PopupOptions options = {}, rstd::source_location source = rstd::source_location::current()) -> Element {
    options.modal = true;
    return popup(rstd::move(content), rstd::move(on_close_requested), rstd::move(options), source);
}
auto popup_host(Element body, Vec<Element> overlays = {},
                rstd::source_location source = rstd::source_location::current()) -> Element;
inline auto popup_host(Element body, initializer_list<Element> overlays,
                       rstd::source_location source = rstd::source_location::current()) -> Element {
    return popup_host(rstd::move(body), elements(overlays), source);
}
auto window_popup_host(Element body, Vec<Element> overlays = {},
                       rstd::source_location source = rstd::source_location::current()) -> Element;
inline auto window_popup_host(Element body, initializer_list<Element> overlays,
                              rstd::source_location source = rstd::source_location::current()) -> Element {
    return window_popup_host(rstd::move(body), elements(overlays), source);
}
}
