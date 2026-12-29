export module vui:input.protocol;
import :diagnostics;
import :types;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vui {
enum class PlatformBackPhase { Begin,
                               Progress,
                               Cancel,
                               Commit };

struct PlatformBackGesture {
    PlatformBackPhase phase;
    Scalar progress {};
};

enum class EventType {
    PointerMove,
    PointerDown,
    PointerUp,
    PointerCancel,
    PointerEnter,
    PointerLeave,
    CaptureGained,
    CaptureLost,
    KeyDown,
    KeyUp,
    FocusGained,
    FocusLost,
    WindowFocusLost,
    WindowFocusGained,
    Wheel,
    DeviceLost,
    TextInput,
    TextEditing,
    TextInputCancelled,
    WindowPointerEnter,
    WindowPointerLeave,
    TextTransaction,
    ClipboardResult,
    ClipboardWriteResult,
    // Cancels active input after a gap; window_focused is the last known native state.
    InputReset,
    SemanticAction,
    ControlAction
};
enum class SemanticsAction { Activate,
                             Increment,
                             Decrement,
                             ScrollForward,
                             ScrollBackward,
                             Focus,
                             ScrollToPosition,
                             LongPress };
enum class HapticFeedback { LongPress };
struct SemanticsPosition {
    Index row {}, column {};
    friend auto operator==(const SemanticsPosition &, const SemanticsPosition &) -> bool = default;
};
constexpr auto semantics_action_mask(SemanticsAction action) -> unsigned {
    auto index = static_cast<unsigned>(action);
    return index <= static_cast<unsigned>(SemanticsAction::LongPress) ? 1u << index : 0u;
}
enum class InputDelivery { EverySample,
                           LatestWithHistory };
enum class RoutePhase { Capture,
                        Target,
                        Bubble };
enum class PointerButton { None,
                           Primary,
                           Secondary,
                           Middle,
                           Back,
                           Forward };
enum class PointerKind { Mouse,
                         Pen,
                         Touch };
enum class CursorShape { Arrow,
                         Grab,
                         Grabbing,
                         PointingHand,
                         Text };
struct PointerCursors {
    Option<CursorShape> hover, capture;
    auto operator==(const PointerCursors &) const -> bool = default;
};
struct PointerCursorState {
    CursorShape shape;
    bool captured {};
    auto operator==(const PointerCursorState &) const -> bool = default;
};
enum class Key {
    Unknown,
    Tab,
    Enter,
    Space,
    Escape,
    Left,
    Right,
    Up,
    Down,
    Home,
    End,
    PageUp,
    PageDown,
    A,
    B,
    C,
    D,
    E,
    F,
    G,
    H,
    I,
    J,
    K,
    L,
    M,
    N,
    O,
    P,
    Q,
    R,
    S,
    T,
    U,
    V,
    W,
    X,
    Y,
    Z,
    Backspace,
    Delete,
    F4,
    Back,
    Cancel,
    Close,
    Exit,
    F10,
    Menu
};
enum class ScrollUnit { Pixels,
                        Lines };
struct Modifiers {
    bool shift {}, control {}, alt {}, meta {};
    auto operator==(const Modifiers &) const -> bool = default;
};
enum class ContextMenuTrigger { Press,
                                Release };
struct ContextMenuRequest {
    // Logical coordinates in the window and in the receiving node.
    Point position;
    Point local;
    bool keyboard {};
    Transform local_to_window;
    auto window_position(Point local_point) const -> Point { return local_to_window.map(local_point); }
};
using DeviceId = Serial;
using SequenceId = Serial;
enum class TimeOrigin { Native,
                        Received };
struct SampleTime {
    Serial clock {}, nanoseconds {};
    Serial precision_ns { 1'000'000 };
    TimeOrigin origin { TimeOrigin::Received };
};
enum class CancelReason {
    None,
    Native,
    FocusLost,
    Detached,
    Superseded,
    ReceiverLost,
    Explicit,
    DeviceLost,
    Closed,
    ScopeChanged,
    InputLost
};
enum class NativeCaptureResult { Succeeded,
                                 Failed,
                                 Unsupported };
enum class NativeTextInputResult { Succeeded,
                                   Failed,
                                   Unsupported };
enum class ClipboardError { Unavailable,
                            Failed,
                            Unsupported,
                            InvalidText,
                            Limit };
enum class InputError { InvalidId,
                        InvalidEvent,
                        InvalidSequence,
                        Unavailable,
                        Reentrant,
                        Limit,
                        FocusCaptured,
                        FocusCancelled };
enum class ClipboardRead { Text,
                           ImageOrText };
enum class ClipboardImageFormat { Png,
                                  Jpeg,
                                  Webp,
                                  Gif };

class ClipboardImage {
    struct Data {
        ClipboardImageFormat format;
        rstd::bytes::Bytes bytes;
        Data(ClipboardImageFormat type, rstd::bytes::Bytes value) : format(type), bytes(rstd::move(value)) {}
    };
    Option<rstd::sync::Arc<Data>> data_;

  public:
    static constexpr Index limit = 64 * 1024 * 1024;
    static constexpr const char *mime_types[] { "image/png", "image/jpeg", "image/webp", "image/gif" };
    static constexpr unsigned format_count = sizeof(mime_types) / sizeof(*mime_types);
    ClipboardImage() = default;
    ClipboardImage(ClipboardImageFormat format, rstd::bytes::Bytes bytes)
        : data_(Some(rstd::sync::Arc<Data>::make(format, rstd::move(bytes)))) {}
    ClipboardImage(const ClipboardImage &other) : data_(other.data_ ? Some(other.data_->clone()) : None<rstd::sync::Arc<Data>>()) {}
    auto operator=(const ClipboardImage &other) -> ClipboardImage & {
        if (this != &other)
            data_ = other.data_ ? Some(other.data_->clone()) : None<rstd::sync::Arc<Data>>();
        return *this;
    }
    ClipboardImage(ClipboardImage &&) = default;
    auto operator=(ClipboardImage &&) -> ClipboardImage & = default;
    auto present() const -> bool { return data_.is_some(); }
    auto format() const -> ClipboardImageFormat { return (*data_)->format; }
    static auto media_type(ClipboardImageFormat format) -> ref<str> {
        return rstd::ffi::CStr::from_ptr(mime_types[unsigned(format)]).to_str().unwrap();
    }
    auto media_type() const -> ref<str> { return media_type(format()); }
    auto bytes() const -> const rstd::bytes::Bytes & { return (*data_)->bytes; }
    auto valid() const -> bool {
        return present() && unsigned(format()) < format_count && !bytes().is_empty() && bytes().len() <= usize(limit);
    }
};

enum class ClipFormat { Text,
                        Image };
using ClipEntry = rstd::Choice<rstd::choice_case<ClipFormat::Text, String>,
                               rstd::choice_case<ClipFormat::Image, ClipboardImage>>;

template <class T>
using ClipboardResult = Result<rstd::task::Poll<T>, ClipboardError>;

// Pending operations complete through the input queue with the supplied request id.
struct Clipboard {
    template <class Self, class Delegate = void>
    struct Api {
        using Trait = Clipboard;
        auto get_clip_entry(Serial id, ClipboardRead read) -> ClipboardResult<ClipEntry> {
            return rstd::trait_call<0>(this, id, read);
        }
        auto set_text(Serial id, Serial activation, ref<str> text) -> ClipboardResult<void> {
            return rstd::trait_call<1>(this, id, activation, text);
        }
    };
    template <class T>
    using Funcs = rstd::TraitFuncs<&T::get_clip_entry, &T::set_text>;
};

struct TextInputSelection {
    Index start {};
    Option<Index> end;
    auto operator==(const TextInputSelection &) const -> bool = default;
};
class TextInput {
    struct Data {
        String text;
        Option<TextInputSelection> selection;
        Data(ref<str> value, Option<TextInputSelection> range) : text(String::make(value)), selection(range) {}
    };
    Option<rstd::sync::Arc<Data>> data_;
    TextInput(ref<str> text, Option<TextInputSelection> selection)
        : data_(Some(rstd::sync::Arc<Data>::make(text, selection))) {}

  public:
    TextInput() = default;
    TextInput(const TextInput &other)
        : data_(other.data_.is_some() ? Some(other.data_->clone()) : None<rstd::sync::Arc<Data>>()) {}
    auto operator=(const TextInput &other) -> TextInput & {
        if (this != &other)
            data_ = other.data_.is_some() ? Some(other.data_->clone()) : None<rstd::sync::Arc<Data>>();
        return *this;
    }
    TextInput(TextInput &&) = default;
    auto operator=(TextInput &&) -> TextInput & = default;
    static auto create(ref<str> text, Option<TextInputSelection> selection = {}) -> Result<TextInput, InputError> {
        if (text->len() > usize(~Index {}))
            return Err(InputError::Limit);
        if (selection.is_some() &&
            (usize(selection->start) > text->len() || !text->is_char_boundary(usize(selection->start)) ||
             (selection->end.is_some() && (*selection->end < selection->start || usize(*selection->end) > text->len() ||
                                           !text->is_char_boundary(usize(*selection->end))))))
            return Err(InputError::InvalidEvent);
        return Ok(TextInput(text, selection));
    }
    auto present() const -> bool { return data_.is_some(); }
    auto text() const -> ref<str> { return data_.is_some() ? (*data_)->text.as_str() : ""_str; }
    auto selection() const -> Option<TextInputSelection> {
        return data_.is_some() ? (*data_)->selection : None<TextInputSelection>();
    }
};
struct TextPreeditCursor {
    Index anchor {}, cursor {};
    bool visible { true };
    bool has_range {};
    auto operator==(const TextPreeditCursor &) const -> bool = default;
};
struct [[pmacro::derive("rstd::PartialEq", "rstd::Eq", "rstd::Hash")]] TextSurroundingRevision {
    Serial text {};
    Index anchor {}, cursor {};
};
struct TextInputEditing {
    TextInput text;
    Index anchor {}, cursor {};
    Option<TextInputSelection> composition;
    auto present() const -> bool { return text.present(); }
    auto valid() const -> bool {
        if (!text.present())
            return anchor == 0 && cursor == 0 && composition.is_none();
        auto value = text.text();
        if (usize(anchor) > value->len() || usize(cursor) > value->len() || !value->is_char_boundary(usize(anchor)) ||
            !value->is_char_boundary(usize(cursor)))
            return false;
        if (composition.is_some()) {
            auto range = *composition;
            if (range.end.is_none() || *range.end < range.start || usize(*range.end) > value->len() ||
                !value->is_char_boundary(usize(range.start)) || !value->is_char_boundary(usize(*range.end)))
                return false;
        }
        return true;
    }
};
struct TextInputTransaction {
    TextInput commit;
    TextInput preedit;
    Option<TextPreeditCursor> preedit_cursor;
    Index delete_before {}, delete_after {};
    Option<TextSurroundingRevision> expected_surrounding;
    TextInputEditing editing;
    auto valid() const -> bool {
        if (!editing.valid())
            return false;
        if (editing.present())
            return !commit.present() && !preedit.present() && !delete_before && !delete_after &&
                   preedit_cursor.is_none() && (expected_surrounding.is_none() || expected_surrounding->text != 0);
        if ((expected_surrounding.is_some() && expected_surrounding->text == 0) ||
            (commit.present() && commit.selection().is_some()) ||
            (preedit.present() && preedit.selection().is_some()) || (preedit_cursor.is_some() && !preedit.present()))
            return false;
        if (preedit_cursor.is_some() && preedit_cursor->visible) {
            auto text = preedit.text();
            if (usize(preedit_cursor->anchor) > text->len() || usize(preedit_cursor->cursor) > text->len() ||
                !text->is_char_boundary(usize(preedit_cursor->anchor)) ||
                !text->is_char_boundary(usize(preedit_cursor->cursor)))
                return false;
        }
        return true;
    }
};
class TextTransaction {
    Option<rstd::sync::Arc<TextInputTransaction>> data_;
    explicit TextTransaction(TextInputTransaction transaction)
        : data_(Some(rstd::sync::Arc<TextInputTransaction>::make(rstd::move(transaction)))) {}

  public:
    TextTransaction() = default;
    TextTransaction(const TextTransaction &other)
        : data_(other.data_.is_some() ? Some(other.data_->clone()) : None<rstd::sync::Arc<TextInputTransaction>>()) {}
    auto operator=(const TextTransaction &other) -> TextTransaction & {
        if (this != &other)
            data_ = other.data_.is_some() ? Some(other.data_->clone()) : None<rstd::sync::Arc<TextInputTransaction>>();
        return *this;
    }
    TextTransaction(TextTransaction &&) = default;
    auto operator=(TextTransaction &&) -> TextTransaction & = default;
    static auto create(TextInputTransaction transaction) -> Result<TextTransaction, InputError> {
        if (!transaction.valid())
            return Err(InputError::InvalidEvent);
        return Ok(TextTransaction(rstd::move(transaction)));
    }
    auto get() const -> const TextInputTransaction * {
        return data_.is_some() ? data_->as_ptr().as_raw_ptr() : nullptr;
    }
};
enum class TextChangeCause { InputMethod,
                             Other };
struct TextSurroundingRange {
    TextBoundaries text;
    Index start {}, end {}, anchor {}, cursor {};
    auto view() const -> ref<str> { return text.text()->get(usize(start), usize(end)).unwrap(); }
};
struct TextSurrounding {
    TextBoundaries text;
    Index anchor {}, cursor {};
    auto present() const -> bool { return text.present(); }
    auto valid() const -> bool {
        if (!present())
            return anchor == 0 && cursor == 0;
        auto content = text.text();
        return content->len() <= usize(~Index {}) && usize(anchor) <= content->len() &&
               usize(cursor) <= content->len() && content->is_char_boundary(usize(anchor)) &&
               content->is_char_boundary(usize(cursor));
    }
    auto window(Index max_bytes) const -> Option<TextSurroundingRange> {
        if (!present() || !valid())
            return None();
        auto content = text.text();
        Index length = Index(content->len().to_primitive());
        auto low = rstd::cmp::min(anchor, cursor), high = rstd::cmp::max(anchor, cursor);
        if (high - low > max_bytes)
            return None();
        auto room = max_bytes - (high - low);
        auto left = rstd::cmp::min(low, room / 2);
        auto right = rstd::cmp::min(length - high, room - left);
        left += rstd::cmp::min(low - left, room - left - right);
        auto start = low - left, end = high + right;
        while (start < low && !content->is_char_boundary(usize(start)))
            ++start;
        while (end > high && !content->is_char_boundary(usize(end)))
            --end;
        return Some(TextSurroundingRange { TextBoundaries(text), start, end, anchor - start, cursor - start });
    }
    auto operator==(const TextSurrounding &) const -> bool = default;
};
struct TextInputComposition {
    TextSurrounding display;
    Index start {}, end {};
    auto present() const -> bool { return display.present(); }
    auto valid() const -> bool {
        if (!present())
            return start == 0 && end == 0 && display.valid();
        return display.valid() && start <= end && usize(end) <= display.text.text()->len() &&
               display.text.text()->is_char_boundary(usize(start)) && display.text.text()->is_char_boundary(usize(end));
    }
    auto operator==(const TextInputComposition &) const -> bool = default;
};
enum class TextInputAction { Default,
                             Search };
constexpr auto valid_text_input_action(TextInputAction action) -> bool {
    return action == TextInputAction::Default || action == TextInputAction::Search;
}
struct TextInputRequest {
    Serial session {};
    Rect area;
    TextInputAction action {};
    bool secure {};
    auto valid() const -> bool { return session != 0 && area.valid() && valid_text_input_action(action); }
    auto operator==(const TextInputRequest &) const -> bool = default;
};
struct TextInputState {
    TextInputRequest request;
    TextSurrounding surrounding;
    TextChangeCause change_cause { TextChangeCause::Other };
    TextInputComposition composition;
    auto valid() const -> bool {
        return request.valid() && surrounding.valid() && (!request.secure || !surrounding.present()) &&
               composition.valid() && (!composition.present() || surrounding.present()) &&
               unsigned(change_cause) <= unsigned(TextChangeCause::Other);
    }
    auto operator==(const TextInputState &) const -> bool = default;
};
enum class ScrollPhase { Unknown,
                         Begin,
                         Update,
                         End };
struct PointerSample {
    SampleTime time;
    Point position;
    Option<Scalar> pressure;
    Option<Point> tilt;
    Option<Scalar> twist;
};
struct InputWork {
    Serial routes {}, observations {}, claims {}, handlers_examined {}, behaviors_examined {};
};
struct InputEvent {
    EventType type { EventType::PointerMove };
    Index pointer {};
    Point position {};
    PointerButton button {};
    PointerKind pointer_kind {};
    Key key {};
    Modifiers modifiers {};
    bool repeat {};
    Point scroll_delta;
    ScrollUnit scroll_unit { ScrollUnit::Pixels };
    Option<InputStamp> stamp;
    DeviceId device {};
    SequenceId sequence {};
    SampleTime sample_time;
    // Borrowed for the current input batch and callbacks.
    slice<PointerSample> history;
    Option<Scalar> pressure;
    ScrollPhase scroll_phase { ScrollPhase::Unknown };
    Option<bool> momentum;
    Serial coordinate_generation {};
    CancelReason cancel_reason { CancelReason::None };
    Option<Serial> age_at_receipt_ns;
    Serial history_lost {};
    Option<Point> tilt;
    Option<Scalar> twist;
    TextInput text;
    Serial text_session {};
    TextTransaction transaction;
    Serial clipboard_request {};
    Option<ClipboardError> clipboard_error;
    ClipboardImage clipboard_image;
    Serial activation {};
    Serial control_action {};
    Option<bool> window_focused;
    SemanticsAction semantic_action {};
    Option<SemanticsPosition> semantic_position;
    Option<Serial> semantic_text_link;
    bool scroll_discrete {};
};
struct RoutedEvent {
    InputEvent input;
    UiId target, current;
    RoutePhase phase {};
    Point local;
    Serial ui_revision {};
};
struct InputPacket {
    const InputEvent &input;
    UiId target;
};
} // namespace vui
