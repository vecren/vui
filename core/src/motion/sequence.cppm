export module vui:motion.sequence;
import :document.interface;
using namespace rstd::prelude;
using rstd::rc::Rc;

export namespace vui {
enum class AnimationSequenceFailure { Closed,
                                      Inactive,
                                      Reentrant,
                                      InvalidValue,
                                      Limit,
                                      Animation,
                                      Ui };
struct AnimationSequenceError {
    AnimationSequenceFailure kind;
    Option<AnimationError> animation;
    Option<UiError> ui;
};
template <class T>
using AnimationSequenceResult = Result<T, AnimationSequenceError>;
enum class AnimationRunEndReason { Finished,
                                   Cancelled,
                                   Replaced,
                                   TargetDetached,
                                   Failed,
                                   ScopeClosed };
struct AnimationRunResult {
    AnimationRunEndReason reason;
    Option<AnimationSequenceError> error;
};
struct AnimationTrack {
    UiId target;
    AnimationProperty property;
    AnimationValue to;
    AnimationOptions options;
    Option<AnimationValue> from;
    static auto transform(UiId id, Transform to, AnimationOptions options = {}, Option<Transform> from = {})
        -> AnimationTrack {
        return { id, AnimationProperty::Transform, AnimationValue::Matrix(to), options, from.is_some() ? Some(AnimationValue::Matrix(*from)) : None<AnimationValue>() };
    }
    static auto opacity(UiId id, Scalar to, AnimationOptions options = {}, Option<Scalar> from = {}) -> AnimationTrack {
        return { id, AnimationProperty::Opacity, AnimationValue::Number(to), options, from.is_some() ? Some(AnimationValue::Number(*from)) : None<AnimationValue>() };
    }
    static auto width(UiId id, Scalar to, AnimationOptions options = {}, Option<Scalar> from = {}) -> AnimationTrack {
        return { id, AnimationProperty::Width, AnimationValue::Number(to), options, from.is_some() ? Some(AnimationValue::Number(*from)) : None<AnimationValue>() };
    }
    static auto height(UiId id, Scalar to, AnimationOptions options = {}, Option<Scalar> from = {}) -> AnimationTrack {
        return { id, AnimationProperty::Height, AnimationValue::Number(to), options, from.is_some() ? Some(AnimationValue::Number(*from)) : None<AnimationValue>() };
    }
    static auto background(UiId id, Color to, AnimationOptions options = {}, Option<Color> from = {})
        -> AnimationTrack {
        return { id, AnimationProperty::Background, AnimationValue::Tint(to), options, from.is_some() ? Some(AnimationValue::Tint(*from)) : None<AnimationValue>() };
    }
};
using AnimationGroup = Vec<AnimationTrack>;
namespace animation_detail {
struct RunState;
}
class AnimationGate {
    struct State {
        Serial id { new_session() };
        bool signaled {};
        Vec<rstd::rc::Weak<animation_detail::RunState>> waiters;
    };
    Rc<State> state_ { rstd::rc::make_rc<State>() };
    friend struct animation_detail::RunState;

  public:
    auto id() const -> Serial { return state_->id; }
    auto ready() const -> bool { return state_->signaled; }
    auto signal() const -> AnimationSequenceResult<bool>;
};
namespace animation_detail {
struct GroupFactory {
    Box<rstd::dyn<rstd::FnMut<AnimationSequenceResult<AnimationGroup>(UiDocument &)>>> invoke;
    template <class F>
    explicit GroupFactory(F factory)
        : invoke(Box<rstd::dyn<rstd::FnMut<AnimationSequenceResult<AnimationGroup>(UiDocument &)>>>::make(
              rstd::move(factory))) {}
};
struct Action {
    Box<rstd::dyn<rstd::FnMut<AnimationSequenceResult<empty>(UiDocument &)>>> invoke;
    template <class F>
    explicit Action(F action)
        : invoke(Box<rstd::dyn<rstd::FnMut<AnimationSequenceResult<empty>(UiDocument &)>>>::make(rstd::move(action))) {}
};
struct Completion {
    Box<rstd::dyn<rstd::FnMut<void(const AnimationRunResult &)>>> invoke;
    template <class F>
    explicit Completion(F callback)
        : invoke(Box<rstd::dyn<rstd::FnMut<void(const AnimationRunResult &)>>>::make(rstd::move(callback))) {}
};
struct Step {
    Option<Box<GroupFactory>> group;
    Option<Box<Action>> action;
    Option<AnimationGate> gate;
};
}
class AnimationSequence {
    Vec<animation_detail::Step> steps_;
    friend struct animation_detail::RunState;
    friend class AnimationScope;

  public:
    AnimationSequence() = default;
    AnimationSequence(AnimationSequence &&) = default;
    auto operator=(AnimationSequence &&) -> AnimationSequence & = default;
    void parallel(AnimationGroup group) {
        parallel([group = rstd::move(group)](UiDocument &) mutable -> AnimationSequenceResult<AnimationGroup> {
            return Ok(rstd::move(group));
        });
    }
    template <class F>
    void parallel(F factory) {
        steps_.push({ Some(Box<animation_detail::GroupFactory>::make(rstd::move(factory))), {}, {} });
    }
    template <class F>
    void then(F action) {
        steps_.push({ {}, Some(Box<animation_detail::Action>::make(rstd::move(action))), {} });
    }
    void wait(AnimationGate gate) { steps_.push({ {}, {}, Some(rstd::move(gate)) }); }
};
namespace animation_detail {
struct RunState {
    struct Track {
        AnimationId id;
        UiId target;
        AnimationProperty property;
        bool completed {};
    };
    UiDocument *document;
    BindingGuard lifetime;
    Serial id { new_session() };
    AnimationSequence sequence;
    Option<Box<Completion>> completion;
    Vec<Track> tracks;
    usize next {}, remaining {};
    Option<AnimationGate> waiting;
    Option<AnimationRunResult> result;
    bool driving {};
    RunState(UiDocument &ui, AnimationSequence value, Box<Completion> callback)
        : document(&ui), lifetime(ui.lifetime()), sequence(rstd::move(value)), completion(Some(rstd::move(callback))) {}
    auto active() const -> bool { return result.is_none() && lifetime.alive(); }
    void finish(AnimationRunEndReason reason, Option<AnimationSequenceError> error = {});
    auto write_from(const AnimationTrack &track) -> Result<empty, UiError>;
    auto start(const AnimationTrack &track) -> Result<AnimationId, AnimationError>;
    void ended(const AnimationEvent &event, rstd::rc::Weak<RunState> self);
    void advance(rstd::rc::Weak<RunState> self);
};
}
class AnimationRun {
    Rc<animation_detail::RunState> state_;
    friend class AnimationScope;
    explicit AnimationRun(Rc<animation_detail::RunState> state) : state_(rstd::move(state)) {}

  public:
    AnimationRun() = default;
    auto id() const -> Serial { return state_ ? state_->id : 0; }
    auto active() const -> bool { return state_ && state_->active(); }
    auto result() const -> Option<AnimationRunResult> {
        if (!state_)
            return None();
        if (state_->result.is_some())
            return state_->result;
        return state_->lifetime.alive() ? None<AnimationRunResult>()
                                        : Some(AnimationRunResult { AnimationRunEndReason::ScopeClosed });
    }
    auto cancel() const -> AnimationSequenceResult<empty>;
    auto retarget(UiId target, AnimationProperty property, AnimationValue value,
                  Option<AnimationOptions> options = {}) const -> AnimationSequenceResult<empty>;
};
class AnimationScope {
    UiDocument *document_;
    BindingGuard lifetime_;
    Vec<Rc<animation_detail::RunState>> runs_;
    bool activated_ {}, closed_ {};
    AnimationScope(UiDocument &document, bool active)
        : document_(&document), lifetime_(document.lifetime()), activated_(active) {}

  public:
    static auto create(UiDocument &document, bool activated = true) -> Rc<AnimationScope> {
        return Rc<AnimationScope>(new AnimationScope(document, activated));
    }
    ~AnimationScope() { close(); }
    auto activate() -> AnimationSequenceResult<empty>;
    auto active() const -> bool {
        for (const auto &run : runs_)
            if (run->active())
                return true;
        return false;
    }
    template <class F>
    auto play(AnimationSequence sequence, F on_end) -> AnimationSequenceResult<AnimationRun> {
        if (closed_ || !lifetime_.alive())
            return Err(AnimationSequenceError { AnimationSequenceFailure::Closed });
        if (!activated_)
            return Err(AnimationSequenceError { AnimationSequenceFailure::Inactive });
        if (!document_->can_animate())
            return Err(AnimationSequenceError { AnimationSequenceFailure::Reentrant });
        runs_.retain([](const auto &run) {
            return run->active();
        });
        if (runs_.len() >= usize(4096) || sequence.steps_.len() > usize(4096))
            return Err(AnimationSequenceError { AnimationSequenceFailure::Limit });
        auto run = rstd::rc::make_rc<animation_detail::RunState>(
            *document_,
            rstd::move(sequence),
            Box<animation_detail::Completion>::make(rstd::move(on_end)));
        runs_.push(run.clone());
        run.get()->advance(run.downgrade());
        return Ok(AnimationRun(rstd::move(run)));
    }
    auto play(AnimationSequence sequence) -> AnimationSequenceResult<AnimationRun> {
        return play(rstd::move(sequence), [](const AnimationRunResult &) {});
    }
    auto cancel() -> AnimationSequenceResult<empty>;
    void close();
};
} // namespace vui
