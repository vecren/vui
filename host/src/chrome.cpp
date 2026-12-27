module vui.host.chrome;
import vui.host;
import vui.compose;
import vui.compose.window_caption;

using namespace rstd::prelude;
using rstd::rc::make_rc;

namespace vui::host {
namespace {
auto caption_bounds(const InputSnapshot &snapshot, const compose::NodeRef &node) -> Option<Rect> {
    auto id = node.id();
    if (!id)
        return None();
    const auto *visual = snapshot.get(*id);
    if (!visual)
        return None();
    auto transform = snapshot.local_to_surface(*id);
    if (!transform)
        return None();
    const auto bounds = visual->layout_bounds;
    const auto origin = transform->map({ bounds.x, bounds.y });
    return Some(Rect { origin.x, origin.y, bounds.width, bounds.height });
}
} // namespace

WindowCaption::WindowCaption(Application &app, state::Graph &graph, WindowDecoration requested)
    : app_(app), requested_(requested), current_ { .visible = requested == WindowDecoration::Client },
      state_(graph.cell(current_).unwrap()) {}

auto WindowCaption::update(Size surface, Scalar caption_height) -> Size {
    auto &window = app_.window();
    const auto decoration = window.decoration().unwrap_or(requested_);
    const auto visible = decoration == WindowDecoration::Client && window.mode() != Some(WindowMode::Fullscreen);
    const WindowCaptionState next { visible, visible ? window.maximized() : None<bool>(), visible ? window.capabilities() : WindowCapabilities {} };
    if (current_ != next) {
        if (next.visible && !current_.visible)
            regions_ = {};
        if (next.show_minimize() != current_.show_minimize() || next.show_maximize() != current_.show_maximize() ||
            next.maximize_enabled() != current_.maximize_enabled())
            generation_ = {};
        current_ = next;
        state_.set(next).unwrap();
    }
    if (next.visible)
        surface.height = rstd::cmp::max(Scalar(0), surface.height - caption_height);
    return surface;
}

auto WindowCaption::controls(const WindowCaptionState &state) const -> compose::WindowCaptionControls {
    return controls(state, regions_);
}

auto WindowCaption::controls(compose::CompositionContext &scope, compose::Key key, const WindowCaptionState &state)
    -> compose::WindowCaptionControls {
    auto memory = compose::require(scope.remember<Regions>(
        rstd::move(key),
        compose::EffectKeys { state.visible, state.show_maximize() },
        []() -> compose::ComposeResult<Regions> {
            return Ok(Regions {});
        }));
    const auto &regions = *compose::require(memory.get());
    scope.on_commit([this, regions](compose::CommittedContext &) -> compose::ComposeResult<empty> {
        if (regions_.bar != regions.bar) {
            regions_ = regions;
            generation_ = {};
        }
        return Ok(empty {});
    });
    return controls(state, regions);
}

auto WindowCaption::controls(const WindowCaptionState &state, const Regions &regions) const -> compose::WindowCaptionControls {
    using Action = compose::WindowCaptionAction;
    auto *app = &app_;
    compose::WindowCaptionControls controls { regions.bar, regions.actions, {}, regions.center };
    if (!state.visible)
        return controls;
    Vec<compose::WindowCaptionButton> buttons;
    buttons.reserve(usize(3));
    if (state.show_minimize())
        buttons.push({ Action::Minimize, compose::Action<void()> { [app] {
                           (void)app->window().minimize();
                       } } });
    if (state.show_maximize())
        buttons.push({ state.maximized == Some(true) ? Action::Restore : Action::Maximize,
                       compose::Action<void()> { [app] {
                           if (auto maximized = app->window().maximized())
                               (void)app->window().set_maximized(!*maximized);
                       } },
                       Some(compose::NodeRef(regions.maximize)),
                       state.maximize_enabled() });
    buttons.push({ Action::Close, compose::Action<void()> { [app] {
                       app->request_close();
                   } } });
    controls.buttons = make_rc<Vec<compose::WindowCaptionButton>>(rstd::move(buttons)).to_const();
    return controls;
}

auto WindowCaption::publish(Serial generation, bool covered) -> Result<empty, WindowActionError> {
    auto &window = app_.window();
    auto &input = app_.session().input();
    auto snapshot = input.snapshot();
    if (!generation || !snapshot || !window.configured())
        return Ok(empty {});
    auto bar_id = regions_.bar.id();
    const bool enabled = current_.visible && !covered && bar_id && input.pointer_scope_allows(*bar_id);
    if (generation_ == generation && layout_revision_ == snapshot->layout_revision() && regions_visible_ == enabled)
        return Ok(empty {});

    Vec<WindowChromeRegion> regions;
    if (enabled) {
        auto bar = caption_bounds(*snapshot, regions_.bar);
        auto buttons = caption_bounds(*snapshot, regions_.actions);
        auto maximize = current_.maximize_enabled() ? caption_bounds(*snapshot, regions_.maximize) : None<Rect>();
        if (!bar || !buttons || (current_.maximize_enabled() && !maximize))
            return Ok(empty {});
        regions.push({ *bar, WindowChromeRole::Drag });
        if (auto center = caption_bounds(*snapshot, regions_.center); center && center->width > 0)
            regions.push({ *center, WindowChromeRole::Client });
        regions.push({ *buttons, WindowChromeRole::Client });
        if (maximize)
            regions.push({ *maximize, WindowChromeRole::Maximize });
    } else if (!regions_visible_) {
        return Ok(empty {});
    }

    auto applied = window.set_chrome_regions(regions.as_slice(), generation);
    if (applied.is_err()) {
        auto error = applied.unwrap_err();
        if (error != WindowActionError::Unsupported)
            return Err(error);
    }
    generation_ = generation;
    layout_revision_ = snapshot->layout_revision();
    regions_visible_ = enabled;
    return Ok(empty {});
}
} // namespace vui::host
