export module vui.host.chrome;
import vui.host;
import vui.compose;
import vui.compose.window_caption;

using namespace rstd::prelude;

export namespace vui::host {
struct WindowCaptionState {
    bool visible {};
    Option<bool> maximized;
    WindowCapabilities capabilities;
    auto show_minimize() const -> bool { return capabilities.minimize != Some(false); }
    auto show_maximize() const -> bool { return capabilities.maximize != Some(false); }
    auto maximize_enabled() const -> bool { return show_maximize() && maximized.is_some(); }
    auto operator==(const WindowCaptionState &) const -> bool = default;
};

class WindowCaption {
    Application &app_;
    WindowDecoration requested_;
    WindowCaptionState current_;
    state::Cell<WindowCaptionState> state_;
    struct Regions {
        compose::NodeRef bar, actions, maximize, center;
    };
    Regions regions_;
    auto controls(const WindowCaptionState &state, const Regions &regions) const -> compose::WindowCaptionControls;
    Serial generation_ {}, layout_revision_ {};
    bool regions_visible_ {};

  public:
    WindowCaption(Application &app, state::Graph &graph, WindowDecoration requested);
    auto value() const -> state::Value<WindowCaptionState> { return state_.value(); }
    auto update(Size surface, Scalar caption_height) -> Size;
    auto controls(const WindowCaptionState &state) const -> compose::WindowCaptionControls;
    auto controls(compose::CompositionContext &scope, compose::Key key, const WindowCaptionState &state) -> compose::WindowCaptionControls;
    auto publish(Serial generation, bool covered = false) -> Result<empty, WindowActionError>;
};
} // namespace vui::host
