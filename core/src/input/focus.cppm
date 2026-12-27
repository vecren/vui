export module vui:input.focus;
import :types;

using namespace rstd::prelude;

export namespace vui {
enum class FocusDirection { Next,
                            Previous,
                            Left,
                            Right,
                            Up,
                            Down,
                            Enter,
                            Exit };
enum class FocusStep { First,
                       Previous,
                       Next,
                       Last };
enum class Focusability { Inherit,
                          Always,
                          SystemDefined,
                          Never };
enum class FocusOrigin { Programmatic,
                         Keyboard,
                         Pointer,
                         Restored };
enum class InputMode { Keyboard,
                       Touch };
enum class AutoClearFocusBehavior { None,
                                    CursorBased,
                                    Default = CursorBased };

struct FocusState {
    bool is_focused {}, has_focus {}, is_captured {}, is_focus_visible {};
    Option<Serial> text_link;
    FocusOrigin origin { FocusOrigin::Programmatic };
    auto operator==(const FocusState &) const -> bool = default;
};

struct FocusDestination {
    enum class Kind { Default,
                      Cancel,
                      Target };
    Kind kind { Kind::Default };
    UiId target;

    static auto cancel() -> FocusDestination { return { Kind::Cancel, {} }; }
    static auto to(UiId id) -> FocusDestination { return { Kind::Target, id }; }
    auto operator==(const FocusDestination &) const -> bool = default;
};

struct FocusProperties {
    Focusability focusability { Focusability::Inherit };
    bool group {}, right_to_left {}, restore {};
    FocusDestination next, previous, left, right, up, down, start, end, enter, exit, fallback;
    Serial restoration_key {};
    Option<Rect> focus_rect;
    bool retain_on_pointer_press_inside {};
    // Tab leaves the group. Explicit traversal within it can still reach every child.
    bool single_tab_stop {};

    auto operator==(const FocusProperties &) const -> bool = default;
};

enum class FocusRoutePhase { Move,
                             Enter,
                             Exit,
                             Restore };

struct FocusRouteRequest {
    FocusRoutePhase phase;
    FocusDirection direction;
    Option<UiId> from, to;
};

using FocusRoute = rstd::dyn<rstd::Fn<FocusDestination(const FocusRouteRequest &)>>;
}
