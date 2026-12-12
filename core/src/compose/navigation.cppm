export module vui.compose:navigation;

import rstd;
import vui.controls;
import :inputs;
import :callables;
import :transition;
import :types;
import vui;

using namespace rstd::prelude;
using rstd::rc::Rc;

export namespace vui::compose {
enum class PageRetention { SaveState,
                           KeepMounted };
enum class BackDisposition { Pop,
                             Block,
                             Bubble };
enum class BackSource { Action,
                        Keyboard,
                        EdgeGesture,
                        PlatformGesture };
enum class PopDecision { Accepted,
                         Rejected };

struct PageEntry {
    PageId id;
    Content content;
    PageRetention retention { PageRetention::SaveState };
};

struct NavSnapshot {
    Rc<const Vec<PageEntry>> pages;
    Option<BackDisposition> back;
};

struct PopRequest {
    PageId from, to;
    BackSource source;
};
using PopAction = Action<PopDecision(const PopRequest &)>;

enum class PagePhase { Entering,
                       Current,
                       Covered,
                       Exiting,
                       BackPreview };
enum class BackInputError { Blocked,
                            Bubble,
                            NoPreview,
                            Busy,
                            InvalidSample,
                            Stale };

class BackGesture {
    using Driver = Action<Result<empty, BackInputError>(Scalar, Option<bool>)>;
    Option<Driver> driver_;
    friend struct NavDisplayState;
    explicit BackGesture(Driver driver) : driver_(Some(rstd::move(driver))) {}

  public:
    BackGesture(const BackGesture &) = delete;
    BackGesture(BackGesture &&other) noexcept;
    auto operator=(const BackGesture &) -> BackGesture & = delete;
    auto operator=(BackGesture &&other) noexcept -> BackGesture &;
    ~BackGesture();

    auto seek(Scalar progress) -> Result<empty, BackInputError>;
    auto commit(Scalar progress_per_second = 0) -> Result<empty, BackInputError>;
    auto cancel(Scalar progress_per_second = 0) -> Result<empty, BackInputError>;
};

struct PageScope {
    PageId id;
    PagePhase phase;
    Action<bool(BackSource)> request_back;
    Action<Result<BackGesture, BackInputError>(BackSource)> begin_back;

    auto operator==(const PageScope &other) const -> bool {
        return id == other.id && phase == other.phase && request_back.same_instance(other.request_back) &&
               begin_back.same_instance(other.begin_back);
    }
};

[[vui::compose]]
auto current_page() -> Option<PageScope>;

using ActivePageEffect = Action<ComposeResult<EffectLease>(CommittedContext &)>;
[[vui::compose]]
auto on_page_active(EffectKeys keys, ActivePageEffect start) -> void;

struct PageDecorator {
    ContentFor<const PageScope &, Content> wrap;
    OptionalAction<void(PageId)> on_removed;
};

struct NavDisplayOptions {
    NavTransitions transitions;
    Index saved_state_capacity { 128 };
    Rc<const Vec<PageDecorator>> decorators;

    auto clone() const -> NavDisplayOptions { return { transitions.clone(), saved_state_capacity, decorators }; }
};

[[vui::compose]]
auto nav_display(const NavSnapshot &snapshot, PopAction on_pop_request, const NavDisplayOptions &options = {})
    -> Element;
}

export template <>
struct rstd::Impl<rstd::clone::Clone, vui::compose::NavDisplayOptions>
    : rstd::DefaultInImpl<rstd::clone::Clone, vui::compose::NavDisplayOptions> {
    auto clone() const -> vui::compose::NavDisplayOptions { return self().clone(); }
};
