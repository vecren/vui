export module vui:animation.state;
import :animation.curves;
using namespace rstd::prelude;
export namespace vui {
enum class StateAnimationError { InvalidValue,
                                 InvalidState,
                                 InvalidParameter,
                                 Timing,
                                 Limit };
enum class StateAnimationParameterKind { Float,
                                         Int,
                                         Bool,
                                         Trigger };
enum class StateAnimationConditionMode { If,
                                         IfNot,
                                         Greater,
                                         Less,
                                         Equal,
                                         NotEqual };
enum class StateAnimationInterruption { None,
                                        Current,
                                        Next,
                                        CurrentThenNext,
                                        NextThenCurrent };
struct StateAnimationParameter {
    StateAnimationParameterKind kind { StateAnimationParameterKind::Float };
    Scalar initial {};
};
struct StateAnimationCondition {
    Index parameter {};
    StateAnimationConditionMode mode { StateAnimationConditionMode::If };
    Scalar threshold {};
};
struct StateAnimationTransition {
    Index target {};
    Vec<StateAnimationCondition> conditions;
    Scalar duration {}, offset {}, exit_time {};
    bool fixed_duration { true }, has_exit_time {};
    StateAnimationInterruption interruption { StateAnimationInterruption::None };
    bool ordered { true }, self_transition { true };
};
struct StateAnimationCurve {
    Option<Scalar> constant;
    Vec<ScalarCurveKey> keys;
};
struct StateAnimationTrack {
    Index channel {};
    StateAnimationCurve curve;
};
struct StateAnimationMarker {
    Scalar time {};
    Index id {};
};
enum class StateAnimationClipSampling { Mathematical,
                                        NormalizedFloat32Ceil };
struct StateAnimationClip {
    Scalar start {}, stop {};
    Vec<StateAnimationTrack> tracks;
    ScalarCurveArithmetic arithmetic {};
    StateAnimationClipSampling sampling {};
    Vec<StateAnimationMarker> markers;
};
struct StateAnimationState {
    StateAnimationClip clip;
    Scalar speed { 1 };
    bool loop {}, write_defaults { true };
    Vec<StateAnimationTransition> transitions;
};
struct StateAnimationDefinition {
    Vec<Scalar> defaults;
    Vec<StateAnimationParameter> parameters;
    Vec<StateAnimationState> states;
    Vec<StateAnimationTransition> transitions;
    Index initial {};
};
enum class StateAnimationSampleSide { After,
                                      Before };
struct StateAnimationTime {
    Scalar now {}, started {}, offset {};
    StateAnimationSampleSide side {};
};
class StateAnimationProgram {
    struct Data;
    rstd::sync::Arc<Data> data_;
    explicit StateAnimationProgram(StateAnimationDefinition value);
    static auto parameter_value(StateAnimationParameterKind kind, Scalar value) -> bool;
    auto period(Index index) const -> Scalar;
    auto position(Index index, Scalar elapsed, Scalar offset) const -> Scalar;
    friend class StateAnimationPlayer;

  public:
    StateAnimationProgram(const StateAnimationProgram &other);
    StateAnimationProgram(StateAnimationProgram &&) noexcept;
    auto operator=(const StateAnimationProgram &other) -> StateAnimationProgram &;
    auto operator=(StateAnimationProgram &&) noexcept -> StateAnimationProgram &;
    ~StateAnimationProgram();
    auto definition() const -> const StateAnimationDefinition &;
    // Sampling a state does not evaluate transitions or produce playback events.
    auto sample_state(Index index, StateAnimationTime time, slice<Scalar> inherited = {}) const
        -> Result<Vec<Scalar>, StateAnimationError>;
    auto sample_state(Index index, Scalar elapsed, Scalar offset = 0, slice<Scalar> inherited = {},
                      StateAnimationSampleSide side = StateAnimationSampleSide::After) const
        -> Result<Vec<Scalar>, StateAnimationError>;
    auto next_state_boundary(Index index, StateAnimationTime begin, Scalar end) const
        -> Result<Option<Scalar>, StateAnimationError>;
    static auto create(StateAnimationDefinition value) -> Result<StateAnimationProgram, StateAnimationError>;
};
enum class StateAnimationEventKind { Entered,
                                     TransitionFinished,
                                     Completed,
                                     Interrupted,
                                     Exited,
                                     Stopped,
                                     Marker };
struct StateAnimationEvent {
    StateAnimationEventKind kind;
    Serial owner {}, run {}, time_ns {};
    Index state {}, marker {}, marker_index {};
};
struct StateAnimationStatus {
    bool running {};
    Index state {};
    Serial run {};
    Option<Index> target;
    Option<Serial> target_run;
};
class StateAnimationPlayer {
    struct Cursor {
        Index state {};
        Serial run {}, started {};
        Scalar offset {};
        Vec<Scalar> inherited;
        bool completed {};
        Option<Serial> evaluated, marker_seen;
    };
    struct Origin {
        bool any {};
        Index state {}, index {};
    };
    struct Blend {
        Cursor next;
        Origin origin;
        Scalar duration {};
        Serial started {};
        StateAnimationInterruption interruption { StateAnimationInterruption::None };
        bool ordered {}, frozen {};
        Vec<Scalar> pose;
    };
    enum class Mode { Ready,
                      Running,
                      Stopped };
    StateAnimationProgram program_;
    Serial owner_ {}, next_run_ { 1 };
    Mode mode_ { Mode::Ready };
    Cursor current_;
    Option<Blend> blend_;
    Vec<Scalar> parameters_, values_;
    Vec<StateAnimationEvent> events_;
    Option<Serial> sampled_;
    struct Snapshot {};
    StateAnimationPlayer(StateAnimationProgram program, Snapshot);
    static auto copy_cursor(const Cursor &value) -> Cursor;
    auto copy() const -> StateAnimationPlayer;
    auto definition() const -> const StateAnimationDefinition & { return program_.definition(); }
    auto state(const Cursor &cursor) const -> const StateAnimationState & {
        return definition().states[usize(cursor.state)];
    }
    auto period(const Cursor &cursor) const -> Scalar { return program_.period(cursor.state); }
    auto position(const Cursor &cursor, Serial time) const -> Scalar {
        return program_.position(cursor.state, Scalar(time >= cursor.started ? time - cursor.started : 0) / 1e9, cursor.offset);
    }
    auto values_at(const Cursor &cursor, Serial time) const -> Result<Vec<Scalar>, StateAnimationError> {
        return program_.sample_state(cursor.state, Scalar(time >= cursor.started ? time - cursor.started : 0) / 1e9, cursor.offset, cursor.inherited.as_slice());
    }
    auto emit(StateAnimationEventKind kind, const Cursor &cursor, Serial time) -> Result<empty, StateAnimationError> {
        if (events_.len() >= usize(4096))
            return Err(StateAnimationError::Limit);
        events_.push({ kind, owner_, cursor.run, time, cursor.state });
        return Ok(empty {});
    }
    auto marker_fraction(const Cursor &cursor, StateAnimationMarker marker) const -> Scalar;
    auto marker_time(const Cursor &cursor, Scalar point) const -> Result<Option<Serial>, StateAnimationError>;
    auto markers(Cursor &cursor, Serial time) -> Result<empty, StateAnimationError>;
    auto collect_markers(Serial time) -> Result<empty, StateAnimationError>;
    auto cursor(Index index, Serial time, Scalar offset) -> Result<Cursor, StateAnimationError>;
    auto complete(Cursor &cursor, Serial time) -> Result<empty, StateAnimationError>;
    auto render(Serial time) -> Result<empty, StateAnimationError>;
    auto condition(const StateAnimationCondition &c) const -> bool;
    auto eligible(const StateAnimationTransition &t, const Cursor &source, Serial time) const -> bool;
    auto choose(Serial time) const -> Option<Origin>;
    auto transition(const Origin &origin) const -> const StateAnimationTransition &;
    auto begin(Origin origin, Serial time) -> Result<empty, StateAnimationError>;
    auto advance_impl(Serial time) -> Result<empty, StateAnimationError>;
    auto dynamic(const Cursor &cursor) const -> bool;

  public:
    explicit StateAnimationPlayer(StateAnimationProgram program);
    StateAnimationPlayer(const StateAnimationPlayer &) = delete;
    StateAnimationPlayer(StateAnimationPlayer &&) = default;
    auto operator=(StateAnimationPlayer &&) -> StateAnimationPlayer & = default;
    auto clone() const -> StateAnimationPlayer;
    auto values() const -> slice<Scalar> { return values_.as_slice(); }
    auto owner() const -> Serial { return owner_; }
    auto status() const -> StateAnimationStatus;
    auto parameter(Index index) const -> Result<Scalar, StateAnimationError>;
    auto set_parameter(Index index, Scalar value) -> Result<empty, StateAnimationError>;
    auto trigger(Index index) -> Result<empty, StateAnimationError>;
    auto reset_trigger(Index index) -> Result<empty, StateAnimationError>;
    auto advance(Serial time) -> Result<empty, StateAnimationError>;
    auto play(Index index, Serial time, Scalar offset = 0) -> Result<Serial, StateAnimationError>;
    auto stop(Serial time) -> Result<empty, StateAnimationError>;
    auto restart(Serial time) -> Result<empty, StateAnimationError>;
    auto poll_events() -> Vec<StateAnimationEvent>;
    auto next_tick(Serial interval) const -> Result<Option<Serial>, StateAnimationError>;
};
} // namespace vui
