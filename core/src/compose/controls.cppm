export module vui.compose:controls;
export import vui.controls;
import :callables;
import :runtime;
import :element;
import :focus;
using namespace rstd::prelude;
using rstd::rc::Rc;

export namespace vui::compose {
class ActionContext {
    EventContext &native_;
    UiId target_;
    BindingGuard guard_;

  public:
    ActionContext(EventContext &context, UiId target, BindingGuard guard)
        : native_(context), target_(target), guard_(guard) {}
    ActionContext(const ActionContext &) = delete;
    auto native() -> EventContext & { return native_; }
    auto document() -> UiDocument & { return native_.document(); }
    auto guard() const -> BindingGuard { return guard_; }
    template <class F>
    auto defer([[clang::annotate("vui.compose.deferred.v2")]] F callback) -> ComposeResult<Serial> {
        auto result = document().defer(target_, guard_, rstd::move(callback));
        return result.is_ok()
                   ? ComposeResult<Serial>(Ok(result.unwrap()))
                   : ComposeResult<Serial>(Err(ComposeError(ComposeStage::Action, Some(result.unwrap_err()))));
    }
};
struct ClickFunction {
    Box<rstd::dyn<rstd::FnMut<ComposeResult<empty>(ActionContext &, const ClickEvent &)>>> invoke;
    template <class F>
    explicit ClickFunction(F callback)
        : invoke(Box<rstd::dyn<rstd::FnMut<ComposeResult<empty>(ActionContext &, const ClickEvent &)>>>::make(
              [callback = rstd::move(callback)](ActionContext &context,
                                                const ClickEvent &event) mutable -> ComposeResult<empty> {
                  if constexpr (requires { callback(context, event); }) {
                      if constexpr (rstd::mtp::same_as<decltype(callback(context, event)), void>) {
                          callback(context, event);
                          return Ok(empty {});
                      } else
                          return callback(context, event);
                  } else {
                      if constexpr (rstd::mtp::same_as<decltype(callback()), void>) {
                          callback();
                          return Ok(empty {});
                      } else
                          return callback();
                  }
              })) {}
};
struct ButtonClickSlot {
    Rc<ClickFunction> callback;
    rstd::rc::Weak<ComposeSignal> signal;
    Option<Binding> binding;
    Binding action;
    rstd::source_location source;
    Serial revision {};
    void invoke(EventContext &, const ClickEvent &);
};
struct ButtonElement {
    Rc<ClickFunction> clicked;
    ButtonStyle appearance;
    ButtonOptions options;
    bool positioned_input {};
    auto prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style) -> ComposeResult<UiNodeRef>;
};
namespace detail {
auto ordered_button(Element content, Rc<ClickFunction>, ButtonStyle, ButtonOptions, rstd::source_location) -> Element;
auto clickable(Rc<ClickFunction>, ButtonOptions, rstd::source_location) -> Modifier;
}
template <class F>
auto clickable([[clang::annotate("vui.compose.deferred.v2")]] F clicked,
               ButtonOptions options = { .focus_on_press = false },
               rstd::source_location source = rstd::source_location::current()) -> Modifier {
    return detail::clickable(rstd::rc::make_rc<ClickFunction>(rstd::move(clicked)), options, source);
}
template <class F>
auto button(Element content, [[clang::annotate("vui.compose.deferred.v2")]] F clicked, ButtonStyle appearance = {},
            ButtonOptions options = { .focus_on_press = false },
            rstd::source_location source = rstd::source_location::current()) -> Element {
    return detail::ordered_button(rstd::move(content), rstd::rc::make_rc<ClickFunction>(rstd::move(clicked)),
                                  appearance, options, source);
}
template <class F>
auto button(ref<str> title, [[clang::annotate("vui.compose.deferred.v2")]] F clicked, ButtonStyle appearance = {},
            ButtonOptions options = { .focus_on_press = false },
            rstd::source_location source = rstd::source_location::current()) -> Element {
    auto label = with_semantics(text(title).style(NodeStyleBuilder {}
                                                      .hit_test_visible(false)
                                                      .horizontal(Alignment::Center)
                                                      .vertical(Alignment::Center)
                                                      .build()),
                                { .role = SemanticsRole::Text, .label = String::make(title) });
    return button(rstd::move(label), rstd::move(clicked), appearance, options, source);
}
template <class F>
auto pressable(Element content, [[clang::annotate("vui.compose.deferred.v2")]] F clicked,
               ButtonOptions options = { .focus_on_press = false },
               rstd::source_location source = rstd::source_location::current()) -> Element {
    options.appearance = ButtonAppearance::Custom;
    return button(rstd::move(content), rstd::move(clicked), {}, options, source);
}
using TextFieldSubmitAction = Action<void(const TextEditState &)>;
using TextFieldEditedAction = Action<void(const TextEditState &)>;
struct BasicTextFieldOptions {
    TextFieldStyle appearance;
    String placeholder, semantic_label;
    bool read_only {};
    Index min_lines { 1 }, max_lines {};
    bool select_all_on_focus {}, blur_on_submit {}, propagate_escape {};
    TextInputAction input_action {};
    Option<TextFieldSubmitAction> submitted;
    Option<TextFieldEditedAction> edited;
    bool secure {};
    TextObfuscationMode obfuscation { TextObfuscationMode::Hidden };
    // Escape first cancels preedit, then releases focus without changing the committed text.
    bool blur_on_cancel {};
};
auto basic_text_field(const TextEdit &model, BasicTextFieldOptions options = {},
                      rstd::source_location source = rstd::source_location::current()) -> Element;

struct ScrollElement {
    ScrollStyle scroll;
    auto prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style) -> ComposeResult<UiNodeRef>;
};
auto scroll_view(Element content, ScrollStyle scroll = {},
                 rstd::source_location source = rstd::source_location::current()) -> Element;
struct SaveableScrollOptions {
    bool content_ready { true };
    bool write { true };
};
// Binds a stable scroll node and returns whether it has moved away from the start.
[[clang::annotate("vui.compose.hook.v2")]]
auto bind_saveable_scroll(Key key, NodeRef viewport, SaveableScrollOptions options = {}, CallSite site = {})
    -> vui::state::Value<bool>;
struct ScrollbarElement {
    ScrollbarOptions options;
    auto prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style) -> ComposeResult<UiNodeRef>;
};
auto scrollbar(Element thumb, ScrollbarOptions options = {},
               rstd::source_location source = rstd::source_location::current()) -> Element;
} // namespace vui::compose
