export module vui.controls:split_view;
import vui;
import :types;
using namespace rstd::prelude;

export namespace vui {
struct SplitViewParts {
    UiId leading, trailing;
    Option<UiId> divider;
};

struct SplitViewStatus {
    SplitOrientation orientation { SplitOrientation::Horizontal };
    bool resizable {}, resizing {}, hovered {};
    auto operator==(const SplitViewStatus &) const -> bool = default;
};

enum class SplitPaneMotion { Resize,
                             Slide };

struct SplitPaneStatus {
    bool expanded { true }, transitioning {};
    Scalar progress { 1 };
};

struct SplitPaneCompletion {
    SplitSide side;
    bool expanded;
};

struct SplitCollapseAnchors {
    bool leading {}, trailing {};
    // Extra travel past the expanded minimum, or inward travel from a collapsed edge.
    Scalar threshold { 24 };
    auto operator==(const SplitCollapseAnchors &) const -> bool = default;
};

class SplitView {
    using Observer = Box<rstd::dyn<rstd::FnMut<void(SplitViewStatus)>>>;
    using CompletionObserver = Box<rstd::dyn<rstd::FnMut<void(SplitPaneCompletion)>>>;
    static auto observe(UiDocument &, UiId, Observer) -> Result<Binding, ControlError>;
    static auto observe_completion(UiDocument &, UiId, CompletionObserver) -> Result<Binding, ControlError>;

  public:
    // The panes are retained hosts with at most one content child. The control owns their visibility and input.
    static auto attach(UiSession &, UiId view, SplitViewParts, SplitLayout) -> Result<empty, ControlError>;
    static auto configure(UiDocument &, UiId view, SplitLayout) -> Result<empty, ControlError>;
    static auto status(UiDocument &, UiId view) -> Result<SplitViewStatus, UiError>;
    static auto set_divider_cursors(UiDocument &, UiId view, PointerCursors) -> Result<empty, ControlError>;
    static auto set_collapse_anchors(UiDocument &, UiId view, SplitCollapseAnchors, Option<SpringSpec> = {})
        -> Result<empty, ControlError>;
    static auto pane_status(UiDocument &, UiId view, SplitSide) -> Result<SplitPaneStatus, UiError>;
    static auto set_expanded(UiDocument &, UiId view, SplitSide, bool expanded, Option<SpringSpec> = {},
                             SplitPaneMotion = SplitPaneMotion::Resize)
        -> Result<empty, ControlError>;
    template <class F>
    static auto on_status_changed(UiDocument &ui, UiId view, F callback) -> Result<Binding, ControlError> {
        return observe(ui, view, Observer::make(rstd::move(callback)));
    }
    template <class F>
    static auto on_pane_completed(UiDocument &ui, UiId view, F callback) -> Result<Binding, ControlError> {
        return observe_completion(ui, view, CompletionObserver::make(rstd::move(callback)));
    }
};
} // namespace vui
