export module vui.host.menu;
import vui.host;
import vui.compose;
using namespace rstd::prelude;

export namespace vui::host {
class WindowMenu {
    struct Popup {
        Serial request;
        Point position;
        NativeMenu menu;
    };

  public:
    struct Presentation {
        rstd::rc::Rc<Popup> popup;
        auto operator==(const Presentation &other) const -> bool { return popup.get() == other.popup.get(); }
    };

  private:
    rstd::rc::Rc<state::Cell<Presentation>> state_;

  public:
    explicit WindowMenu(state::Graph &graph);
    auto value() const -> state::Value<Presentation> { return state_->value(); }
    auto show(Window &window, Serial request, Point position, NativeMenu menu) -> DesktopResult;
    auto overlay(const Presentation &presentation, compose::Action<void(DesktopEvent)> dispatch) const -> compose::Element;
};
} // namespace vui::host
