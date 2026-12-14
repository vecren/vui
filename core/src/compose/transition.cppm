export module vui.compose:transition;
import :callables;
import :runtime;
using namespace rstd::prelude;
using rstd::rc::Rc;

export namespace vui::compose {
enum class LayerOrder { IncomingAbove,
                        OutgoingAbove };
enum class ExitRendering { Live,
                           SnapshotIfPossible };

struct LayerPose {
    Transform transform;
    Scalar opacity { 1 };
};
struct TransitionSample {
    Scalar progress;
    Size incoming_size, outgoing_size;
    Serial duration_ns {};
};
struct TransitionFrame {
    LayerPose incoming, outgoing;
};
struct TransitionSpec {
    Action<TransitionFrame(const TransitionSample &)> sample;
    LayerOrder order { LayerOrder::IncomingAbove };
    ExitRendering exit_rendering { ExitRendering::Live };
};
struct TimedTransition {
    TransitionSpec visual;
    Serial duration_ns;
    // Resolve once at the first frame when the page sizes are available.
    OptionalAction<Serial(Size, Size)> duration_for_size {};

    auto enabled() const -> bool { return duration_ns || duration_for_size; }
};
struct PredictiveTransition {
    TransitionSpec visual;
    SpringSpec settle;
};
struct NavTransitions {
    Option<TimedTransition> push, pop, replace, reset;
    Option<PredictiveTransition> predictive_pop;

    auto clone() const -> NavTransitions;
};
struct ContentTransitionEvent {
    Key from, to;
    AnimationEndReason reason;
};
struct SizeTransformSample {
    Scalar progress;
    Size initial_size, target_size;
    bool predictive;
};
struct SizeTransform {
    // A missing sampler keeps the primary layer's size and skips per-frame layout.
    OptionalAction<Size(const SizeTransformSample &)> sample;
    bool clip { true };
};
struct AnimatedContentOptions {
    Option<TimedTransition> transition;
    OptionalAction<void(const ContentTransitionEvent &)> on_end;
    SizeTransform size_transform {};

    auto clone() const -> AnimatedContentOptions;
};

[[vui::compose]]
auto animated_content(const Key &target, Content content, const AnimatedContentOptions &options = {}) -> Element;

namespace detail {
enum class TransitionLayerRole { Current,
                                 Incoming,
                                 Outgoing,
                                 Preview,
                                 Parked };
struct ParkedTransitionLayer {
    Key key;
    Content content;
};
using TransitionLayerResolver = Action<Option<Content>(const Key &, TransitionLayerRole)>;

struct TransitionPreview {
    Key target;
    Content content;
    PredictiveTransition transition;
    Serial request_id {};
};

class TransitionPlayback {
    struct State;
    Rc<State> state_;
    friend struct TransitionHost;

  public:
    TransitionPlayback();
    ~TransitionPlayback();
    TransitionPlayback(const TransitionPlayback &) = delete;
    auto operator=(const TransitionPlayback &) -> TransitionPlayback & = delete;

    // Queue progress for the next matching preview, even before composition mounts it.
    auto expect_preview(Serial request_id) -> bool;
    auto seek(Scalar progress) -> bool;
    auto cancel(Scalar velocity = 0) -> bool;
    // Does not change the target. The owner must publish the matching key to finish the gesture.
    auto commit(Scalar velocity = 0) -> bool;
    auto progress() const -> Scalar;
    // True only after publication, until the visual pair is retired. An unmounted cancel does not emit on_end.
    auto preview_active(Serial request_id) const -> bool;
    auto presents_outgoing(const Key &key) const -> bool;
};

[[vui::compose]]
auto transition_content(const Key &target, Content content, const AnimatedContentOptions &options,
                        Option<TransitionPreview> preview, Rc<TransitionPlayback> playback,
                        Vec<ParkedTransitionLayer> parked = {}, OptionalAction<TransitionLayerResolver::Signature> resolve = {},
                        bool allow_preview_handoff = true) -> Element;
} // namespace detail
} // namespace vui::compose

export template <>
struct rstd::Impl<rstd::clone::Clone, vui::compose::AnimatedContentOptions>
    : rstd::DefaultInImpl<rstd::clone::Clone, vui::compose::AnimatedContentOptions> {
    auto clone() const -> vui::compose::AnimatedContentOptions { return self().clone(); }
};

export template <>
struct rstd::Impl<rstd::clone::Clone, vui::compose::NavTransitions>
    : rstd::DefaultInImpl<rstd::clone::Clone, vui::compose::NavTransitions> {
    auto clone() const -> vui::compose::NavTransitions { return self().clone(); }
};
