export module vui.controls:text_field;
import vui;
using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Rc;

export namespace vui {
struct TextFieldError {
    Option<UiError> ui;
    Option<InputError> input;
    Option<TextEditError> edit;
    Option<ClipboardError> clipboard;
    Option<state::StateError> state;
};
struct TextFieldStyle {
    TextFormat format { .wrap = TextWrap::None };
    Color text { 1, 1, 1, 1 }, placeholder { .6, .6, .6, 1 };
    Color selection { .075, .2, .4, .5 }, caret { 1, 1, 1, 1 }, composition { 1, 1, 1, 1 };
    Scalar caret_width { 1 }, caret_blink_rate {};
    bool caret_with_selection { true };
    TextEffects effects;
    // UTF-8 ranges on committed text, hidden for secure input, preedit and transformed output.
    TextColors colors;
    auto valid() const -> bool;
};
enum class TextObfuscationMode { Hidden,
                                 Visible };

struct TextFieldOptions {
    bool select_all_on_focus {}, restore_text_on_escape {}, blur_on_submit {}, blur_on_cancel {};
    bool read_only {};
    Index min_lines { 1 }, max_lines {};
    bool propagate_escape {};
    TextInputAction input_action {};
    // Secure input requires a single-line TextEdit.
    bool secure {};
    TextObfuscationMode obfuscation { TextObfuscationMode::Hidden };
    bool wheel_scroll {};
    // Multiline fields may submit on Enter while Shift+Enter still inserts a newline.
    bool submit_on_enter {};
    bool accept_images {};
    auto valid() const -> bool {
        return min_lines > 0 && (!max_lines || max_lines >= min_lines) && valid_text_input_action(input_action) &&
               (obfuscation == TextObfuscationMode::Hidden || obfuscation == TextObfuscationMode::Visible);
    }
    auto valid_for(const TextEditOptions &edit) const -> bool { return valid() && (!secure || edit.single_line); }
};
struct TextFieldMetrics {
    Rect caret;
    Scalar offset {};
    Serial layout {};
    bool focused {}, caret_visible {};
    Scalar vertical_offset {};
};
class TextFieldLines {
    Option<TextLayout> layout_;

  public:
    slice<TextLine> lines;
    Index first {};
    Scalar origin_y {};

    TextFieldLines() = default;
    TextFieldLines(const TextLayout &layout, usize begin, usize count, Scalar y)
        : layout_(Some(TextLayout(layout))), lines(layout_->lines().subslice(begin, count)),
          first(Index(begin.to_primitive())), origin_y(y) {}
};
enum class TextFieldCommand { Cut,
                              Copy,
                              Paste,
                              SelectAll };

class TextFieldMenu {
    struct Request {
        UiSession &session;
        UiId target;
        Serial mount;
        state::Version version;
        bool opening;
        Serial ticket { new_session() };
        bool closed {};
        Option<TextFieldCommand> command;
    };
    rstd::rc::Weak<Request> pending_;
    friend class TextFieldState;
    auto finish(Option<TextFieldCommand> command) const -> bool;

  public:
    Point position;
    bool copy {}, cut {}, paste {}, select_all {};
    // True means accepted. Clipboard completion belongs to the original editor.
    auto choose(TextFieldCommand command) const -> bool;
    auto cancel() const -> bool { return finish(None()); }
};

class TextFieldState {
    struct Blink {
        UiSession &session;
        UiId id;
        auto sample(MotionContext &context, FrameTiming) -> Result<MotionStatus, MotionError> {
            auto field = session.document().state<TextFieldState>(id);
            return field ? field->sample_blink(id, context)
                         : Result<MotionStatus, MotionError>(Ok(MotionStatus::Finished));
        }
    };
    struct SelectionScroll {
        UiSession &session;
        UiId id;
        MotionRegistration motion;
        bool started {};
        auto sample(MotionContext &context, FrameTiming) -> Result<MotionStatus, MotionError>;
    };
    TextEdit edit_;
    TextColors colors_;
    Color selection_color_, caret_color_, composition_color_;
    Scalar caret_width_, caret_blink_rate_;
    bool caret_with_selection_;
    TextAlignment alignment_;
    TextFieldOptions options_;
    Scalar line_height_;
    Option<TextBoundaries> original_;
    UiId label_, placeholder_;
    String semantic_label_;
    TextEditState displayed_;
    Option<TextDisplayProjection> projection_;
    Option<TextPlacement> placement_;
    Point origin_;
    Rect content_clip_, caret_;
    Vec<TextRangeBox> selection_, underline_;
    Point offset_, maximum_offset_;
    Scalar minimum_x_ {};
    bool follow_caret_ { true };
    Option<Scalar> vertical_cursor_x_;
    TextAffinity caret_affinity_ { TextAffinity::Downstream };
    bool focused_ {}, native_commit_ {}, reset_requested_ {};
    bool caret_visible_ { true };
    UiSession *session_ {};
    UiId id_;
    Option<Serial> blink_started_;
    Rc<Blink> blink_;
    MotionRegistration motion_;
    Option<PointerKey> pointer_;
    Option<Point> drag_position_;
    Rc<SelectionScroll> selection_scroll_;
    bool selection_scroll_pending_ {};
    struct Transfer {
        Serial request;
        state::Version version;
        TextFieldCommand command;
        ClipboardScope scope;
    };
    Option<Transfer> paste_, write_;
    Rc<TextFieldMenu::Request> menu_;
    bool restore_selection_ {};
    friend class TextFieldMenu;
    void run_command(EventContext &context, TextFieldCommand command, const TextEditState &value, ClipboardScope scope = ClipboardScope::Focus);
    Option<TextFieldError> error_;
    Signal<void(EventContext &, const TextEditState &)> submitted_, cancelled_, edited_;
    Signal<void(EventContext &, const ClipboardImage &)> image_pasted_;
    Option<StateBinding<TextEditState>> binding_;

    auto describe() -> Result<empty, UiError>;
    auto show_colors() -> Result<empty, UiError>;
    auto show_text() -> Result<empty, UiError>;
    void update_surrounding(const TextEditState &value, bool resend = false);
    auto observe() -> Result<empty, TextFieldError>;
    auto replace_model(const TextEdit &edit) -> Result<empty, TextFieldError>;
    auto configure_style(TextFieldStyle appearance, ref<str> placeholder, TextFieldOptions options)
        -> Result<empty, TextFieldError>;
    auto caret_visible() const -> bool;
    auto obscured() const -> bool { return options_.secure && options_.obfuscation == TextObfuscationMode::Hidden; }
    void reset_blink();
    void finish_focus(bool blur);
    auto sample_blink(UiId id, MotionContext &context) -> Result<MotionStatus, MotionError>;

    void consume(EventContext &context) {
        context.prevent_default();
        context.stop_propagation();
    }
    auto accept(Result<bool, TextEditError> result) -> bool {
        if (result.is_err()) {
            error_ = Some(TextFieldError { .edit = Some(result.unwrap_err()) });
            return false;
        }
        error_ = None();
        return true;
    }
    void reset_native(EventContext &context, bool composing);
    void notify_edited(EventContext &context, const TextBoundaries &previous);
    auto layout_index(Index index, TextBoundaryBias bias = TextBoundaryBias::After) const -> Index;
    auto committed_index(Index index) const -> Result<Index, TextError>;
    auto hit(Point point) -> Option<Index>;
    void scroll_wheel(EventContext &context, ScrollUnit unit);
    void end_selection_drag();
    void queue_selection_scroll();
    auto scroll_selection() -> bool;
    auto range_boxes(TextRange range) const -> Vec<TextRangeBox>;
    auto move_in_lines(Key key, const TextEditState &value, bool extend) -> bool;

  public:
    TextFieldState(TextEdit edit, TextFieldStyle appearance, UiId label, UiId placeholder,
                   TextFieldOptions options = {}, ref<str> semantic_label = ""_str)
        : edit_(rstd::move(edit)), colors_(rstd::move(appearance.colors)),
          selection_color_(appearance.selection), caret_color_(appearance.caret),
          composition_color_(appearance.composition), caret_width_(appearance.caret_width),
          caret_blink_rate_(appearance.caret_blink_rate), caret_with_selection_(appearance.caret_with_selection),
          alignment_(appearance.format.alignment), options_(options),
          line_height_(appearance.format.line_height.unwrap_or(appearance.format.size)), label_(label),
          placeholder_(placeholder), semantic_label_(String::make(semantic_label)) {}
    auto open_menu(EventContext &context, const ContextMenuRequest &request, bool select_word = false) -> Option<TextFieldMenu>;
    auto model() -> TextEdit & { return edit_; }
    auto last_error() const -> Option<TextFieldError> { return error_; }
    auto visible_lines() const -> TextFieldLines;
    auto metrics() const -> TextFieldMetrics {
        return { caret_, offset_.x, placement_.is_some() ? placement_->layout.id() : 0, focused_, caret_visible(), offset_.y };
    }
    template <class F>
    auto on_submitted(BindingRegistry &registry, F callback) -> Result<Binding, SignalError> {
        return submitted_.connect(registry, rstd::move(callback));
    }
    template <class F>
    auto on_cancelled(BindingRegistry &registry, F callback) -> Result<Binding, SignalError> {
        return cancelled_.connect(registry, rstd::move(callback));
    }
    template <class F>
    auto on_edited(BindingRegistry &registry, F callback) -> Result<Binding, SignalError> {
        return edited_.connect(registry, rstd::move(callback));
    }
    template <class F>
    auto on_image_pasted(BindingRegistry &registry, F callback) -> Result<Binding, SignalError> {
        return image_pasted_.connect(registry, rstd::move(callback));
    }
    auto bind(UiSession &session, UiId id) -> Result<empty, TextFieldError>;
    auto set_read_only(bool read_only) -> Result<empty, TextFieldError>;
    auto reset_model(ref<str> text) -> Result<empty, TextFieldError>;
    auto configure(const TextEdit &edit, TextFieldStyle appearance, ref<str> placeholder, TextFieldOptions options,
                   ref<str> semantic_label) -> Result<empty, TextFieldError>;
    auto measure(LayoutMeasureContext &context, LayoutConstraints constraints) -> Result<Size, UiError>;
    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError>;
    auto paint(PaintContext &context) -> Result<empty, UiError>;
    void handle(EventContext &context, const RoutedEvent &event);
};
class TextField {
  public:
    static auto create(UiSession &session, NodeStyle style, ref<str> text = ""_str, TextFieldStyle appearance = {},
                       TextEditOptions options = {}, ref<str> placeholder = ""_str, TextFieldOptions behavior = {})
        -> Result<UiId, TextFieldError>;
    static auto model(UiDocument &ui, UiId id) -> TextEdit * {
        auto field = ui.state<TextFieldState>(id);
        return field ? &field->model() : nullptr;
    }
    static auto metrics(UiDocument &ui, UiId id) -> Option<TextFieldMetrics> {
        auto field = ui.state<TextFieldState>(id);
        return field ? Some(field->metrics()) : None<TextFieldMetrics>();
    }
    static auto visible_lines(UiDocument &ui, UiId id) -> TextFieldLines {
        auto field = ui.state<TextFieldState>(id);
        return field ? field->visible_lines() : TextFieldLines {};
    }
    static auto last_error(UiDocument &ui, UiId id) -> Option<TextFieldError> {
        auto field = ui.state<TextFieldState>(id);
        return field ? field->last_error() : Some(TextFieldError { .ui = Some(UiError::InvalidId) });
    }
    template <class F>
    static auto on_submitted(UiDocument &ui, UiId id, F callback) -> Result<Binding, TextFieldError> {
        auto field = ui.state<TextFieldState>(id);
        if (!field)
            return Err(TextFieldError { .ui = Some(UiError::InvalidId) });
        auto result = field->on_submitted(ui.bindings(), rstd::move(callback));
        if (result.is_err())
            return Err(TextFieldError { .ui = Some(UiError::Limit) });
        return Ok(rstd::move(result).unwrap());
    }
    template <class F>
    static auto on_image_pasted(UiDocument &ui, UiId id, F callback) -> Result<Binding, TextFieldError> {
        auto field = ui.state<TextFieldState>(id);
        if (!field)
            return Err(TextFieldError { .ui = Some(UiError::InvalidId) });
        auto result = field->on_image_pasted(ui.bindings(), rstd::move(callback));
        if (result.is_err())
            return Err(TextFieldError { .ui = Some(UiError::Limit) });
        return Ok(rstd::move(result).unwrap());
    }
    template <class F>
    static auto on_cancelled(UiDocument &ui, UiId id, F callback) -> Result<Binding, TextFieldError> {
        auto field = ui.state<TextFieldState>(id);
        if (!field)
            return Err(TextFieldError { .ui = Some(UiError::InvalidId) });
        auto result = field->on_cancelled(ui.bindings(), rstd::move(callback));
        if (result.is_err())
            return Err(TextFieldError { .ui = Some(UiError::Limit) });
        return Ok(rstd::move(result).unwrap());
    }
    // Reports user changes to committed text, not changes to the TextEdit model from callers.
    template <class F>
    static auto on_edited(UiDocument &ui, UiId id, F callback) -> Result<Binding, TextFieldError> {
        auto field = ui.state<TextFieldState>(id);
        if (!field)
            return Err(TextFieldError { .ui = Some(UiError::InvalidId) });
        auto result = field->on_edited(ui.bindings(), rstd::move(callback));
        if (result.is_err())
            return Err(TextFieldError { .ui = Some(UiError::Limit) });
        return Ok(rstd::move(result).unwrap());
    }
};
} // namespace vui
