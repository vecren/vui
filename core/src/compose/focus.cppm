export module vui.compose:focus;
import :callables;
import :element;
import :runtime;
import :types;
import vui;

using namespace rstd::prelude;
using rstd::rc::Rc;

namespace vui::compose {
auto focus_policy_behavior(const ElementFocus &) -> BehaviorDeclaration;
struct FocusRequesterBehavior;
}

export namespace vui::compose {
using FocusRouteAction = Action<FocusDestination(const FocusRouteRequest &)>;
using FocusChangedAction = Action<void(FocusState)>;

class FocusRequester {
    struct Attachment {
        UiSession &session;
        UiId id;
        Serial mount;
        Binding lifetime;

        auto active() const -> bool;
    };
    struct Targets {
        Vec<rstd::rc::Weak<Attachment>> entries;
    };
    Rc<Targets> targets_;

    friend struct FocusRequesterBehavior;
    template <class F>
    auto invoke(F callback) const -> decltype(callback(rstd::mtp::declval<const Attachment &>())) {
        auto error = InputError::Unavailable;
        if (targets_) {
            auto entries = targets_->entries.clone();
            for (auto &entry : entries) {
                auto attachment = entry.upgrade();
                if (!attachment || !attachment->get()->active())
                    continue;
                auto result = callback(*attachment->get());
                if (result.is_ok())
                    return result;
                error = result.unwrap_err();
            }
        }
        return Err(error);
    }

  public:
    FocusRequester();
    auto target() const -> Option<UiId>;
    auto destination() const -> FocusDestination;
    auto request_focus(FocusDirection direction = FocusDirection::Enter) const -> Result<empty, InputError>;
    auto request_focus_when_ready(Option<ScopeId> scope = {}) const -> Result<FocusRequestId, InputError>;
    auto capture_focus() const -> Result<empty, InputError>;
    auto free_focus() const -> Result<empty, InputError>;
    auto same_instance(const FocusRequester &other) const -> bool { return targets_.get() == other.targets_.get(); }
    friend auto operator==(const FocusRequester &left, const FocusRequester &right) -> bool {
        return left.same_instance(right);
    }
};

[[clang::annotate("vui.compose.hook.v2")]]
auto remember_focus_requester(CallSite site = {}) -> Remembered<FocusRequester>;
auto focusable(Element element, Focusability mode = Focusability::Always) -> Element;
auto focus_group(Element element) -> Element;
auto focus_properties(Element element, FocusProperties properties) -> Element;
// The route computes a destination for an in-flight focus change and does not dispatch input itself.
auto focus_properties(Element element, FocusProperties properties, FocusRouteAction route) -> Element;
auto focus_restorer(Element element, FocusDestination fallback = {}) -> Element;
auto focus_restorer(Element element, FocusRequester fallback) -> Element;
auto focus_requester(Element element, FocusRequester requester) -> Element;
auto on_focus_changed(Element element, FocusChangedAction changed) -> Element;
}

export template class vui::compose::Remembered<vui::compose::FocusRequester>;
