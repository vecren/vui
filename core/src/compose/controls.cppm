export module vui.compose:controls;
export import vui.controls;
import :callables;
import :runtime;
import :element;
import :focus;
using namespace rstd::prelude;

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
    auto defer([[clang::annotate("vui.compose.event.v1"), clang::annotate("vui.compose.deferred.v2")]] F callback)
        -> ComposeResult<Serial> {
        auto result = document().defer(target_, guard_, rstd::move(callback));
        return result.is_ok()
                   ? ComposeResult<Serial>(Ok(result.unwrap()))
                   : ComposeResult<Serial>(Err(ComposeError(ComposeStage::Action, Some(result.unwrap_err()))));
    }
};
using ClickAction = Action<ComposeResult<empty>(ActionContext &, const ClickEvent &)>;
template <class F>
concept ClickCallback = EventCallback<F, ActionContext &, const ClickEvent &> || EventCallback<F>;

template <ClickCallback F>
auto click_action([[clang::annotate("vui.compose.event.v1"), clang::annotate("vui.compose.deferred.v2")]] F callback)
    -> ClickAction {
    if constexpr (EventCallback<F, ActionContext &, const ClickEvent &>)
        return rstd::move(callback);
    else
        return [callback = rstd::move(callback)](ActionContext &, const ClickEvent &) mutable {
            return callback();
        };
}

struct ButtonClickSlot {
    OptionalAction<ClickAction::Signature> callback;
    rstd::rc::Weak<ComposeSignal> signal;
    Option<Binding> binding;
    Binding action;
    rstd::source_location source;
    Serial revision {};
    void invoke(EventContext &, const ClickEvent &);
};
struct ButtonElement {
    ClickAction clicked;
    ButtonStyle appearance;
    ButtonOptions options;
    bool positioned_input {};
    auto prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style) -> ComposeResult<UiNodeRef>;
};
namespace detail {
auto ordered_button(Element content, ClickAction, ButtonStyle, ButtonOptions, rstd::source_location) -> Element;
auto clickable(ClickAction, ButtonOptions, rstd::source_location) -> Modifier;
}
template <ClickCallback F>
auto clickable([[clang::annotate("vui.compose.event.v1"), clang::annotate("vui.compose.deferred.v2")]] F clicked,
               ButtonOptions options = { .focus_on_press = false },
               rstd::source_location source = rstd::source_location::current()) -> Modifier {
    return detail::clickable(click_action(rstd::move(clicked)), options, source);
}
template <ClickCallback F>
auto button(Element content,
            [[clang::annotate("vui.compose.event.v1"), clang::annotate("vui.compose.deferred.v2")]] F clicked,
            ButtonStyle appearance = {},
            ButtonOptions options = { .focus_on_press = false },
            rstd::source_location source = rstd::source_location::current()) -> Element {
    return detail::ordered_button(rstd::move(content), click_action(rstd::move(clicked)), appearance, options, source);
}
template <ClickCallback F>
auto button(ref<str> title,
            [[clang::annotate("vui.compose.event.v1"), clang::annotate("vui.compose.deferred.v2")]] F clicked,
            ButtonStyle appearance = {},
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
template <ClickCallback F>
auto pressable(Element content,
               [[clang::annotate("vui.compose.event.v1"), clang::annotate("vui.compose.deferred.v2")]] F clicked,
               ButtonOptions options = { .focus_on_press = false },
               rstd::source_location source = rstd::source_location::current()) -> Element {
    options.appearance = ButtonAppearance::Custom;
    return button(rstd::move(content), rstd::move(clicked), {}, options, source);
}
using TextFieldSubmitAction = Action<void(const TextEditState &)>;
using TextFieldEditedAction = Action<void(const TextEditState &)>;
struct TextFieldInputOptions {
    // Secure input requires a single-line TextEdit.
    bool secure {};
    // Let ancestors handle Escape when no IME composition is active.
    bool propagate_escape {};
    TextObfuscationMode obfuscation { TextObfuscationMode::Hidden };
    bool select_all_on_focus {}, blur_on_submit {}, blur_on_cancel {};
    bool wheel_scroll {}, submit_on_enter {};
};
struct BasicTextFieldOptions {
    TextFieldStyle appearance;
    String placeholder, semantic_label;
    bool read_only {};
    Index min_lines { 1 }, max_lines {};
    bool select_all_on_focus {}, blur_on_submit {}, propagate_escape {};
    TextInputAction input_action {};
    OptionalAction<TextFieldSubmitAction::Signature> submitted;
    OptionalAction<TextFieldEditedAction::Signature> edited;
    bool secure {};
    TextObfuscationMode obfuscation { TextObfuscationMode::Hidden };
    // Escape first cancels preedit, then releases focus without changing the committed text.
    bool blur_on_cancel {};
    bool wheel_scroll {};
    bool submit_on_enter {};
    auto with_input(TextFieldInputOptions input) && -> BasicTextFieldOptions;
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
